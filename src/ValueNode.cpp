#include "integer_literal.h"
#include "codegen.h"

#include "ValueNode.h"
#include "ASTVisitor.h"

#include "token.h"

#include <cerrno>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <stdexcept>

#include <llvm/IR/Constants.h>

static llvm::APInt integerMagnitude(const IntegerLiteral& literal) {
    llvm::APInt magnitude;
    unsigned radix = literal.base ? literal.base : (literal.digits[0] == '0' ? 8 : 10);
    if (llvm::StringRef(literal.digits).getAsInteger(radix, magnitude))
        throw std::invalid_argument("invalid integer literal");
    return magnitude;
}

bool ValueNode::setIntegerType(const Type& target, bool negative) {
    unsigned bits = fixedIntegerWidth(target.getName());
    if (!bits || (valueType != TokenType::INTEGER_LITERAL && valueType != TokenType::HEX_LITERAL &&
                  valueType != TokenType::OCTAL_LITERAL && valueType != TokenType::BINARY_LITERAL)) return true;
    if (type && fixedIntegerWidth(type->getName())) return true;
    auto magnitude = integerMagnitude(IntegerLiteral(valueType, value));
    type = std::make_unique<BasicType>(target.getName());
    if (isUnsignedInteger(target.getName())) return (!negative || magnitude.isZero()) && magnitude.isIntN(bits);
    return magnitude.isIntN(bits - 1) ||
           (negative && magnitude.isPowerOf2() && magnitude.getActiveBits() == bits);
}

void ValueNode::accept(ASTVisitor& visitor) {
	visitor.visit(*this);
}

llvm::Value* ValueNode::codegen() {
	auto& cg = tessera::currentSession().codegen();

	try {
		if (valueType == TokenType::INTEGER_LITERAL || valueType == TokenType::BINARY_LITERAL ||
            valueType == TokenType::HEX_LITERAL || valueType == TokenType::OCTAL_LITERAL) {
            const IntegerLiteral literal(valueType, value);
            if (unsigned bits = type ? fixedIntegerWidth(type->getName()) : 0)
                return llvm::ConstantInt::get(cg.context, integerMagnitude(literal).zextOrTrunc(bits));
			// strtoll never throws (std::stoll does, on a literal beyond 2^63). A literal too large for
			// i64 is only meaningful when the target is Nat, where coerceToNat() reparses this node's
			// exact text via from_decimal and ignores this placeholder.
			errno = 0;
			const long long parsed = std::strtoll(literal.digits, nullptr, literal.base);
			const bool requiresLong = errno == ERANGE ||
				parsed < std::numeric_limits<int>::min() ||
				parsed > std::numeric_limits<int>::max();
			return llvm::ConstantInt::get(requiresLong ? llvm::Type::getInt64Ty(cg.context)
				: llvm::Type::getInt32Ty(cg.context), parsed, true);
		}
		else if (valueType == TokenType::FLOAT_LITERAL) {
			// strtof/strtod, not std::stof/stod: a literal beyond the range is +-inf (or 0 / a denormal
			// below it) as IEEE rounding gives and the self-host compiler emits; stof throws instead.
			return llvm::ConstantFP::get(llvm::Type::getFloatTy(cg.context), std::strtof(value.c_str(), nullptr));
		}
		else if (valueType == TokenType::EXPONENTIAL_LITERAL) {
			// A decimal literal is a Double unless the type checker narrowed it to Float (`x * 0.5`
			// with a Float `x`, `val f: Float = 0.5`).
			if (type && type->isFloatTy()) {
				return llvm::ConstantFP::get(llvm::Type::getFloatTy(cg.context), std::strtof(value.c_str(), nullptr));
			}
			return llvm::ConstantFP::get(llvm::Type::getDoubleTy(cg.context), std::strtod(value.c_str(), nullptr));
		}
		else if (valueType == TokenType::STRING_LITERAL) {
			return cg.builder.CreateGlobalString(value);
		}
        else if (valueType == TokenType::REGEX_LITERAL) {
            return cg.builder.CreateGlobalString(value);
        }
        else if (valueType == TokenType::CHAR_LITERAL) {
            char ch = '\0';
            if (value.size() >= 3) {
                if (value[1] == '\\' && value.size() >= 4) {
                    switch (value[2]) {
                    case 'n': ch = '\n'; break;
                    case 't': ch = '\t'; break;
                    case 'r': ch = '\r'; break;
                    case '0': ch = '\0'; break;
                    case '\\': ch = '\\'; break;
                    case '\'': ch = '\''; break;
                    default: ch = value[2]; break;
                    }
                }
                else {
                    ch = value[1];
                }
            }
            return llvm::ConstantInt::get(llvm::Type::getInt8Ty(cg.context), static_cast<unsigned char>(ch));
        }
		else if (valueType == TokenType::BOOLEAN_LITERAL) {
			if (value == "true") {
				return llvm::ConstantInt::get(llvm::Type::getInt1Ty(cg.context), 1);
			}
			else {
				return llvm::ConstantInt::get(llvm::Type::getInt1Ty(cg.context), 0);
			}
		}
		else {
			tessera::codegenError() << "Invalid value type: " << value << std::endl;
			return nullptr;
		}
	}
	catch (const std::exception& e) {
		tessera::codegenError() << "Error: Failed to parse value '" << value << "': " << e.what() << std::endl;
		return nullptr;
	}
}

std::unique_ptr<Type> ValueNode::getType() {
	if (type) return type->clone();

	switch (valueType) {
	case TokenType::INTEGER_LITERAL:
	case TokenType::HEX_LITERAL:
	case TokenType::BINARY_LITERAL:
	case TokenType::OCTAL_LITERAL:
		try {
			const IntegerLiteral literal(valueType, value);
			const long long parsed = std::stoll(literal.digits, nullptr, literal.base);
			type = std::make_unique<BasicType>(parsed < std::numeric_limits<int>::min() ||
				parsed > std::numeric_limits<int>::max() ? "Long" : "Int");
		}
		catch (const std::exception&) {
			type = std::make_unique<BasicType>(std::string("Int"));
		}
		break;
	case TokenType::FLOAT_LITERAL:
		type = std::make_unique<BasicType>(std::string("Float"));
		break;
	case TokenType::EXPONENTIAL_LITERAL:
		type = std::make_unique<BasicType>(std::string("Double"));
		break;
	case TokenType::BOOLEAN_LITERAL:
		type = std::make_unique<BasicType>(std::string("Boolean"));
		break;
    case TokenType::CHAR_LITERAL:
        type = std::make_unique<BasicType>(std::string("Char"));
        break;
	case TokenType::STRING_LITERAL:
    case TokenType::REGEX_LITERAL:
		type = std::make_unique<BasicType>(std::string("String"));
		break;
	default:
		type = std::make_unique<UnknownType>();
		break;
	}

	return type->clone();
}
