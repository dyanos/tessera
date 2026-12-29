#include "compiler_session.h"
#include "dispatch.h"
#include "ast_walk.h"
#include "ctfe.h"
#include "verifier.h"
#include <algorithm>
#include <iostream>
#include <map>
#include <sstream>

namespace dispatch {
using Function = FunctionDeclarationNode;
struct Candidate {
    Function* fn;
    int priority;
    std::unique_ptr<ASTNode> shape;
    std::string feature;
    size_t conditions;
    std::string reason;
    std::set<std::string> requiredAxes;
};

struct Site {
    std::vector<const Candidate*> eligible;
    std::vector<Query> pending;
    std::string fallback = "conditions not proven";
};

struct Registry {
    std::map<const Function*, std::vector<Candidate>> groups;
    std::set<const Function*> members;
    std::map<const FunctionCallNode*, Site> sites;
    std::map<Function*, const Candidate*> byFunction;
    std::map<const FunctionCallNode*, Decision> selected;
    std::set<std::string> features;
    bool required = false;
};

namespace {
Registry& registry() { return tessera::currentSession().dispatches.get(); }

bool fail(const std::string& message) {
    std::cerr << "dispatch error: " << message << '\n';
    return false;
}

ParameterNode& parameter(Function& fn, size_t i) {
    return static_cast<ParameterNode&>(*fn.parameters.at(i));
}

bool compatible(Function& api, Function& impl) {
    if (!api.getType()->equals(*impl.getType())) return false;
    for (size_t i = 0; i < api.parameters.size(); ++i) {
        auto& a = parameter(api, i);
        auto& b = parameter(impl, i);
        if (a.name != b.name || a.isMutable != b.isMutable || a.label() != b.label()) return false;
    }
    auto effects = [](Function& f) -> std::optional<std::set<std::string>> {
        if (!f.metadata || !f.metadata->effects) return {};
        const auto& names = f.metadata->effects->names;
        return std::set<std::string>(names.begin(), names.end());
    };
    return effects(api) == effects(impl);
}

void inherit(Function& api, Function& impl) {
    if (!api.contracts) return;
    if (!impl.contracts) impl.contracts = std::make_shared<ContractClauses>();
    auto append = [](auto& dest, const auto& src) {
        for (auto& c : src) dest.push_back({c.expression->clone(), c.line, c.name, c.text});
    };
    append(impl.contracts->requiresClauses, api.contracts->requiresClauses);
    append(impl.contracts->ensuresClauses, api.contracts->ensuresClauses);
    for (const auto& def : api.contracts->definitions)
        impl.contracts->definitions.emplace_back(def->clone());
}

std::optional<int32_t> number(ASTNode* node) {
    auto* v = dynamic_cast<ValueNode*>(node);
    if (!v || v->valueType != TokenType::INTEGER_LITERAL) return {};
    try { return std::get<int32_t>(ctfe::evaluate(v, {}, {})); }
    catch (const std::exception&) { return {}; }
}

bool registerCandidate(Function& api, Function& fn, FunctionCallNode& attr) {
    auto& args = attr.arguments;
    auto priority = number(args[1].get());
    if (!priority) return fail("expected a nonnegative Int priority for " + fn.name);
    if (!compatible(api, fn)) return fail("signature or effects mismatch for " + fn.name);
    Candidate c{&fn, *priority, nullptr, {}, fn.contracts ? fn.contracts->requiresClauses.size() : 0, {}, {}};
    if (args.size() >= 3) {
        c.shape = std::move(args[2]);
        std::set<std::string> axes;
        for (size_t i = 0; i < api.parameters.size(); ++i)
            for (const auto& axis : TensorShape::variables(parameter(api, i).type.get()))
                axes.insert(axis.substr(1));
        bool valid = true;
        ast_walk::walk(c.shape.get(), nullptr, [&](ASTNode* n, auto*) {
            if (auto* id = dynamic_cast<IdentifierNode*>(n)) {
                c.requiredAxes.insert(id->value);
                valid &= axes.count(id->value) != 0;
            } else if (!dynamic_cast<ValueNode*>(n) && !dynamic_cast<BinaryExpressionNode*>(n) &&
                       !dynamic_cast<UnaryExpressionNode*>(n)) valid = false;
            return valid;
        });
        if (!valid || (c.requiredAxes.empty() && args.size() == 3))
            return fail("expected a named tensor axis expression for " + fn.name);
        c.reason = verifierExpressionText(c.shape.get());
    }
    if (args.size() == 4) {
        auto* feature = dynamic_cast<ValueNode*>(args[3].get());
        if (!feature || feature->valueType != TokenType::STRING_LITERAL || feature->value.empty())
            return fail("expected a target feature for " + fn.name);
        c.feature = feature->value;
        c.reason += " target " + c.feature;
    }
    if (!c.shape && !c.conditions) return fail("missing specialization condition for " + fn.name);
    for (size_t i = 0; i < c.conditions; ++i)
        c.reason += " requires " + fn.contracts->requiresClauses[i].text;
    if (fn.contracts && api.contracts && !fn.contracts->definitions.empty() && !api.contracts->definitions.empty())
        return fail("conflicting specification scopes for " + fn.name);
    inherit(api, fn);
    registry().groups.at(&api).push_back(std::move(c));
    return true;
}

std::optional<dispatch::Guard> guard(Function& fn, size_t conditions) {
    if (conditions != 1) return {};
    auto* cmp = dynamic_cast<BinaryExpressionNode*>(fn.contracts->requiresClauses[0].expression.get());
    static const std::set<std::string> ops{"==", "!=", "<", "<=", ">", ">="};
    if (!cmp || !ops.count(cmp->op)) return {};
    auto* id = dynamic_cast<IdentifierNode*>(cmp->left.get());
    auto value = number(cmp->right.get());
    if (!id || !value) return {};
    for (size_t i = 0; i < fn.parameters.size(); ++i) {
        auto& p = parameter(fn, i);
        if (p.name == id->value && p.type->getName() == "Int" && !p.isMutable) return Guard{i, cmp->op, *value};
    }
    return {};
}

std::optional<bool> evaluate(ASTNode* expr, const ctfe::Env& env) {
    try {
        auto value = ctfe::evaluate(expr, env, {});
        if (auto b = std::get_if<bool>(&value)) return *b;
    } catch (const std::exception&) {}
    return {};
}

std::optional<bool> scalarConditions(const Candidate& c, FunctionCallNode& call) {
    ctfe::Env env;
    for (size_t i = 0; i < call.arguments.size(); ++i) {
        auto& p = parameter(*c.fn, i);
        auto* arg = dynamic_cast<ValueNode*>(call.arguments[i].get());
        if (!arg) continue;
        if (p.type->getName() == "Int") {
            if (auto n = number(arg)) env[p.name] = *n;
        } else if ((p.type->getName() == "Bool" || p.type->getName() == "Boolean") &&
                   arg->valueType == TokenType::BOOLEAN_LITERAL) env[p.name] = arg->value == "true";
    }
    for (size_t i = 0; i < c.conditions; ++i) {
        auto value = evaluate(c.fn->contracts->requiresClauses[i].expression.get(), env);
        if (!value || !*value) return value;
    }
    return true;
}

bool rank(const FunctionCallNode& call, Site& site, bool valid) {
    for (auto& q : site.pending) {
        if (!valid || !q.seen || !q.proven) continue;
        site.eligible.push_back(registry().byFunction.at(q.candidate));
    }
    const Candidate* best = nullptr;
    bool tie = false;
    for (auto* c : site.eligible) {
        if (!best || c->priority > best->priority) {
            best = c;
            tie = false;
        } else if (c->priority == best->priority) tie = true;
    }
    if (tie) return fail("ambiguous specialization of " + call.functionName + " at line " + std::to_string(call.line));
    auto& out = registry().selected;
    if (best) out[&call] = {best->fn->name, {}};
    else if (options().runtime && site.pending.size() == 1) {
        auto& q = site.pending.front();
        if (auto test = guard(*q.candidate, q.conditions)) out[&call] = {q.candidate->name, test};
    }
    if (options().trace) {
        std::cerr << "dispatch line " << call.line << " " << call.functionName << " -> ";
        if (best) std::cerr << best->fn->name << " priority " << best->priority << " " << best->reason;
        else if (out.count(&call)) std::cerr << out.at(&call).name << " guarded by " <<
            site.pending.front().candidate->contracts->requiresClauses.front().text;
        else std::cerr << "general (" << site.fallback << ")";
        std::cerr << '\n';
    }
    return true;
}
}

Options& options() { return tessera::currentSession().dispatchOptions.get(); }

bool prepare(ASTNode* root, const std::string& features) {
    registry() = {};
    auto* program = dynamic_cast<ProgramNode*>(root);
    if (!program) return false;
    std::map<std::string, Function*> functions;
    std::map<Function*, std::unique_ptr<ASTNode>> registrations;
    for (auto& stmt : program->statements) {
        auto* attr = dynamic_cast<AttributeNode*>(stmt.get());
        auto* fn = dynamic_cast<Function*>(attr ? attr->target.get() : stmt.get());
        if (!attr) continue;
        auto* id = dynamic_cast<IdentifierNode*>(attr->expr.get());
        auto* call = dynamic_cast<FunctionCallNode*>(attr->expr.get());
        const auto name = id ? id->value : call ? call->functionName : "";
        if (name != "Dispatch" && name != "Specialize") continue;
        if (!fn || !fn->body || fn->isUnsafe || fn->isExternal || fn->isIntrinsic || fn->isAsync ||
            fn->isSpecification || fn->isConstexpr || fn->name == "main")
            return fail("registration requires an ordinary top-level function with a body");
        if (name == "Dispatch") {
            if (!id) return fail("expected [@Dispatch]");
            registry().groups.try_emplace(fn);
            if (fn->contracts && !fn->contracts->requiresClauses.empty()) registry().required = true;
        } else {
            if (!call || call->arguments.size() < 2 || call->arguments.size() > 4)
                return fail("expected [@Specialize(api, priority, shape?, feature?)]");
            registrations[fn] = std::move(attr->expr);
        }
        if (fn->contracts && !fn->contracts->ensuresClauses.empty()) registry().required = true;
        registry().members.insert(fn);
        auto target = std::move(attr->target);
        stmt = std::move(target);
    }
    if (registry().members.empty()) return true;
    for (auto& stmt : program->statements) {
        auto* node = stmt.get();
        while (auto* attr = dynamic_cast<AttributeNode*>(node)) node = attr->target.get();
        auto* fn = dynamic_cast<Function*>(node);
        if (fn && !functions.emplace(fn->name, fn).second) functions[fn->name] = nullptr;
    }
    for (auto* fn : registry().members)
        if (!functions[fn->name]) return fail("overloaded dispatch declaration " + fn->name);
    for (auto& entry : registrations) {
        auto& attr = static_cast<FunctionCallNode&>(*entry.second);
        auto* api = dynamic_cast<IdentifierNode*>(attr.arguments[0].get());
        auto* fn = api ? functions[api->value] : nullptr;
        if (!fn || !registry().groups.count(fn)) return fail("missing [@Dispatch] API for " + entry.first->name);
        if (!registerCandidate(*fn, *entry.first, attr)) return false;
    }
    for (const auto& group : registry().groups)
        for (const auto& c : group.second) registry().byFunction.emplace(c.fn, &c);
    std::istringstream input(features);
    for (std::string feature; std::getline(input, feature, ','); )
        if (!feature.empty() && feature.front() == '+') registry().features.insert(feature.substr(1));
    return true;
}

void bind(FunctionCallNode& call, const Function* target, const TensorShape::CallConstraints* axes) {
    auto group = registry().groups.find(target);
    if (group == registry().groups.end() || target->parameters.size() != call.arguments.size()) return;
    auto& site = registry().sites[&call];
    site = {};
    if (options().disabled) {
        site.fallback = "disabled";
        return;
    }
    ctfe::Env sizes;
    if (axes && axes->checks.empty()) {
        for (const auto& [name, type] : axes->bindings) {
            auto n = TensorShape::literal(type);
            if (n && *n > 0 && *n <= INT32_MAX) sizes[name.substr(1)] = static_cast<int32_t>(*n);
        }
    }
    for (auto& c : group->second) {
        if ((c.conditions || !c.feature.empty()) && !options().experimental) {
            site.fallback = "experimental mode off";
            continue;
        }
        if (!c.feature.empty() && !registry().features.count(c.feature)) {
            site.fallback = "target feature unavailable";
            continue;
        }
        if (std::any_of(c.requiredAxes.begin(), c.requiredAxes.end(),
                        [&](const auto& axis) { return !sizes.count(axis); })) {
            site.fallback = "axis not statically known";
            continue;
        }
        if (c.shape && !evaluate(c.shape.get(), sizes).value_or(false)) continue;
        if (!c.conditions) site.eligible.push_back(&c);
        else {
            auto result = scalarConditions(c, call);
            if (!result) site.pending.push_back({c.fn, c.conditions});
            else if (*result) site.eligible.push_back(&c);
        }
    }
}

bool participating(const Function* fn) { return registry().members.count(fn) != 0; }
bool mandatory() { return registry().required; }

std::vector<const Function*> alternatives(const FunctionCallNode* call) {
    std::vector<const Function*> targets;
    auto site = registry().sites.find(call);
    if (site != registry().sites.end()) {
        for (auto* c : site->second.eligible) targets.push_back(c->fn);
        for (const auto& q : site->second.pending) targets.push_back(q.candidate);
    }
    return targets;
}

bool needsVerification() {
    if (mandatory()) return true;
#ifdef CSEC_HAVE_Z3
    for (auto& site : registry().sites) if (!site.second.pending.empty()) return true;
#endif
    return false;
}

std::vector<Query>* queries(FunctionCallNode& call) {
    auto site = registry().sites.find(&call);
    return site == registry().sites.end() || site->second.pending.empty() ? nullptr : &site->second.pending;
}

bool finish(bool proofsValid) {
    for (auto& [call, site] : registry().sites) if (!rank(*call, site, proofsValid)) return false;
    return true;
}

const Decision* decision(const FunctionCallNode* call) {
    auto it = registry().selected.find(call);
    return it == registry().selected.end() ? nullptr : &it->second;
}
}
