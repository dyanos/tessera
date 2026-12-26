#pragma once

#include "symbol.h"
#include "type_utils.h"
#include <algorithm>

struct ClassLayout {
    std::vector<const Symbol*> storage;
    std::vector<unsigned> indices;
    bool valid = true;

    explicit ClassLayout(const ClassSymbol& owner) {
        std::vector<const ClassSymbol*> chain;
        for (auto* current = &owner; current; current = current->isStruct ? nullptr : current->superClassSymbol) {
            if (std::find(chain.begin(), chain.end(), current) != chain.end()) {
                valid = false;
                return;
            }
            chain.push_back(current);
        }
        for (auto it = chain.rbegin(); it != chain.rend(); ++it) append(**it);
    }

private:
    void append(const ClassSymbol& owner) {
        const auto* parent = owner.isStruct ? nullptr : owner.superClassSymbol;
        std::vector<unsigned> inherited;
        inherited.swap(indices);
        auto bind = [&](const Symbol* field, size_t position) {
            if (!field || !field->type) valid = false;
            if (position < inherited.size()) {
                unsigned index = inherited[position];
                if (valid && templateArgumentName(storage[index]->type.get()) != templateArgumentName(field->type.get())) {
                    valid = false;
                }
                indices.push_back(index);
            } else {
                indices.push_back(static_cast<unsigned>(storage.size()));
                storage.push_back(field);
            }
        };
        size_t parentParams = parent ? parent->constructorParamOrder.size() : 0;
        size_t i = 0;
        for (const auto& name : owner.constructorParamOrder) {
            auto found = owner.constructorParams.find(name);
            bind(found == owner.constructorParams.end() ? nullptr : found->second.get(),
                i < parentParams ? i : inherited.size());
            ++i;
        }
        i = parentParams;
        for (const auto& name : owner.fieldOrder) {
            auto found = owner.fields.find(name);
            bind(found == owner.fields.end() ? nullptr : found->second.get(), i++);
        }
    }
};
