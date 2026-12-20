#include "emitter.hpp"
#include <algorithm>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace cobolv {

// If expr is a numeric literal under any number of unary +/- signs, returns the
// literal token with the sign folded into its lexeme (e.g. -(5.0) -> "-5.0").
static std::optional<Token> foldSignedNumber(const ExpressionNode& expr) {
    bool negative = false;
    const ExpressionNode* e = &expr;
    while (auto unary = dynamic_cast<const UnaryExpressionNode*>(e)) {
        if (unary->op == TokenType::MINUS) negative = !negative;
        else if (unary->op != TokenType::PLUS) return std::nullopt;
        e = unary->expr.get();
    }
    auto lit = dynamic_cast<const LiteralNode*>(e);
    if (!lit || lit->token.type != TokenType::NUMBER) return std::nullopt;
    Token folded = lit->token;
    if (negative) folded.lexeme = "-" + folded.lexeme;
    return folded;
}

uint32_t Emitter::emitExpression(const ExpressionNode& expr, uint32_t expectedTypeId, bool asPointer) {
    if (auto lit = dynamic_cast<const LiteralNode*>(&expr)) return getOrCreateConstant(*lit, expectedTypeId);
    if (auto ident = dynamic_cast<const IdentifierNode*>(&expr)) {
        // Handle unqualified member lookup (fallback to blocks/push constants)
        uint32_t typeId = 0;
        uint32_t varId = 0;
        bool found = false;

        if (variableIds.count(ident->name)) {
            varId = variableIds.at(ident->name);
            typeId = variableTypeIds.at(ident->name);
            found = true;
        } else {
            for (auto const& [blockName, info] : uniformBlocks) {
                if (info.members.count(ident->name)) {
                    auto const& member = info.members.at(ident->name);
                    Token t = {TokenType::NUMBER, std::to_string(member.index), 0, 0};
                    uint32_t indexId = getOrCreateConstant(LiteralNode(t), getOrCreateBaseType(BaseType::INT));
                    spirv::StorageClass sc = idStorageClasses.count(info.varId) ? idStorageClasses.at(info.varId) : spirv::StorageClassUniform;
                    uint32_t ptrTypeId = getOrCreatePointerType(member.typeId, sc);
                    uint32_t memberPtrId = allocateId();
                    emitOp(spirv::OpAccessChain, {ptrTypeId, memberPtrId, info.varId, indexId});
                    idStorageClasses[memberPtrId] = sc;
                    varId = memberPtrId;
                    typeId = member.typeId;
                    found = true;
                    break;
                }
            }
            if (!found && pushConstantMembers.count(ident->name)) {
                auto const& member = pushConstantMembers.at(ident->name);
                Token t = {TokenType::NUMBER, std::to_string(member.index), 0, 0};
                uint32_t indexId = getOrCreateConstant(LiteralNode(t), getOrCreateBaseType(BaseType::INT));
                uint32_t ptrTypeId = getOrCreatePointerType(member.typeId, spirv::StorageClassPushConstant);
                uint32_t memberPtrId = allocateId();
                emitOp(spirv::OpAccessChain, {ptrTypeId, memberPtrId, pushConstantId, indexId});
                idStorageClasses[memberPtrId] = spirv::StorageClassPushConstant;
                varId = memberPtrId;
                typeId = member.typeId;
                found = true;
            }
        }

        if (!found) throw std::runtime_error("Undeclared identifier (in emitter): " + ident->name);

        // Hack for BuiltIn array wrapping (SampleMask, ClipDistance, CullDistance)
        if (builtInMappings.count(ident->name)) {
            std::string hw = builtInMappings[ident->name];
            if (builtInTable.count(hw)) {
                spirv::BuiltIn bi = builtInTable.at(hw).builtInId;
                if ((bi == spirv::BuiltInSampleMask || bi == spirv::BuiltInClipDistance || bi == spirv::BuiltInCullDistance) && 
                    !ident->subscript && arrayElementTypeIds.count(typeId)) {
                    uint32_t intType = getOrCreateBaseType(BaseType::INT);
                    uint32_t zeroId = getOrCreateConstant(0, intType);
                    spirv::StorageClass sc = idStorageClasses[varId];
                    uint32_t elementTypeId = arrayElementTypeIds.at(typeId);
                    uint32_t ptrTypeId = getOrCreatePointerType(elementTypeId, sc);
                    uint32_t elementPtrId = allocateId();
                    emitOp(spirv::OpAccessChain, {ptrTypeId, elementPtrId, varId, zeroId});
                    idStorageClasses[elementPtrId] = sc;
                    varId = elementPtrId;
                    typeId = elementTypeId;
                }
            }
        }

        if (ident->subscript) {
            uint32_t subId = emitExpression(*ident->subscript);
            uint32_t elementTypeId = arrayElementTypeIds[typeId];
            uint32_t ptrTypeId = getOrCreatePointerType(elementTypeId, idStorageClasses[varId]);
            uint32_t elementPtrId = allocateId();
            emitOp(spirv::OpAccessChain, {ptrTypeId, elementPtrId, varId, subId});
            idStorageClasses[elementPtrId] = idStorageClasses[varId];
            varId = elementPtrId;
            typeId = elementTypeId;
        }

        if (asPointer) return varId;
        if (isConstant(varId)) return varId;

        return emitLoad(typeId, varId);
    }
    if (auto addr = dynamic_cast<const AddressOfNode*>(&expr)) {
        const auto& info = basedRecords.at(addr->recordName);
        return emitLoad(info.physPtrTypeId, info.varId);
    }
    if (dynamic_cast<const NullLiteralNode*>(&expr)) {
        uint32_t typeId = (expectedTypeId != 0) ? expectedTypeId : getOrCreateGenericPointerType();
        return getOrCreateNullConstant(typeId);
    }
    if (auto pcast = dynamic_cast<const PointerCastNode*>(&expr)) {
        uint32_t dstTypeId = getOrCreateBasedRecordPointerType(pcast->targetName);
        if (dynamic_cast<const NullLiteralNode*>(pcast->expr.get())) {
            return getOrCreateNullConstant(dstTypeId);
        }
        uint32_t innerId = emitExpression(*pcast->expr, dstTypeId);
        uint32_t innerTypeId = getExpressionType(*pcast->expr);
        return emitPointerBitcast(innerId, innerTypeId, dstTypeId);
    }
    if (auto qident = dynamic_cast<const QualifiedIdentifierNode*>(&expr)) {
        if (auto parentIdent = dynamic_cast<const IdentifierNode*>(qident->parent.get())) {
            if (basedRecords.count(parentIdent->name)) {
                const auto& info = basedRecords.at(parentIdent->name);
                const auto& member = info.members.at(qident->name);
                uint32_t basePtrId = emitLoad(info.physPtrTypeId, info.varId);
                uint32_t memberIndexId = getOrCreateConstant((int)member.index, getOrCreateBaseType(BaseType::INT));

                uint32_t finalTypeId = member.typeId;
                std::vector<uint32_t> indices = { memberIndexId };
                if (qident->subscript) {
                    indices.push_back(emitExpression(*qident->subscript));
                    finalTypeId = arrayElementTypeIds.at(member.typeId);
                }

                spirv::StorageClass sc = spirv::StorageClassPhysicalStorageBuffer;
                if (parentIdent->subscript) {
                    uint32_t elemIdxId = emitExpression(*parentIdent->subscript);
                    uint32_t elemIdxTypeId = getExpressionType(*parentIdent->subscript);
                    basePtrId = emitAdvanceBasedPointer(parentIdent->name, basePtrId, elemIdxId, elemIdxTypeId, false);
                }
                uint32_t ptrTypeId = getOrCreatePointerType(finalTypeId, sc);
                uint32_t memberPtrId = allocateId();
                std::vector<uint32_t> operands = { ptrTypeId, memberPtrId, basePtrId };
                operands.insert(operands.end(), indices.begin(), indices.end());
                emitOp(spirv::OpAccessChain, operands);
                idStorageClasses[memberPtrId] = sc;
                idAlignments[memberPtrId] = member.elementAlign;

                if (asPointer) return memberPtrId;
                return emitLoad(finalTypeId, memberPtrId);
            }
        }
        if (pushConstantMembers.count(qident->name)) {
            auto const& member = pushConstantMembers.at(qident->name);
            Token t = {TokenType::NUMBER, std::to_string(member.index), 0, 0};
            uint32_t memberIndexId = getOrCreateConstant(LiteralNode(t), getOrCreateBaseType(BaseType::INT));
            
            uint32_t typeId = member.typeId;
            uint32_t varId = pushConstantId;
            spirv::StorageClass sc = spirv::StorageClassPushConstant;
            
            std::vector<uint32_t> indices = { memberIndexId };
            uint32_t finalTypeId = typeId;
            
            if (qident->subscript) {
                indices.push_back(emitExpression(*qident->subscript));
                finalTypeId = arrayElementTypeIds.at(typeId);
            }
            
            uint32_t ptrTypeId = getOrCreatePointerType(finalTypeId, sc);
            uint32_t memberPtrId = allocateId();
            std::vector<uint32_t> operands = { ptrTypeId, memberPtrId, varId };
            operands.insert(operands.end(), indices.begin(), indices.end());
            emitOp(spirv::OpAccessChain, operands);
            idStorageClasses[memberPtrId] = sc;
            
            if (asPointer) return memberPtrId;
            uint32_t resId = allocateId();
            emitOp(spirv::OpLoad, {finalTypeId, resId, memberPtrId});
            return resId;
        }
        for (auto const& [blockName, info] : uniformBlocks) {
            if (info.members.count(qident->name)) {
                auto const& member = info.members.at(qident->name);
                Token t = {TokenType::NUMBER, std::to_string(member.index), 0, 0};
                uint32_t memberIndexId = getOrCreateConstant(LiteralNode(t), getOrCreateBaseType(BaseType::INT));
                spirv::StorageClass sc = idStorageClasses.count(info.varId) ? idStorageClasses.at(info.varId) : spirv::StorageClassUniform;

                uint32_t typeId = member.typeId;
                std::vector<uint32_t> indices = { memberIndexId };
                uint32_t finalTypeId = typeId;

                if (qident->subscript) {
                    indices.push_back(emitExpression(*qident->subscript));
                    finalTypeId = arrayElementTypeIds.at(typeId);
                }

                uint32_t ptrTypeId = getOrCreatePointerType(finalTypeId, sc);
                uint32_t memberPtrId = allocateId();
                std::vector<uint32_t> operands = { ptrTypeId, memberPtrId, info.varId };
                operands.insert(operands.end(), indices.begin(), indices.end());
                emitOp(spirv::OpAccessChain, operands);
                idStorageClasses[memberPtrId] = sc;

                if (asPointer) return memberPtrId;
                uint32_t resId = allocateId();
                emitOp(spirv::OpLoad, {finalTypeId, resId, memberPtrId});
                return resId;
            }
        }
    }
    if (auto swiz = dynamic_cast<const SwizzleNode*>(&expr)) return emitSwizzle(*swiz, asPointer);
    if (auto binary = dynamic_cast<const BinaryExpressionNode*>(&expr)) return emitBinaryExpression(*binary, expectedTypeId);
    if (auto unary = dynamic_cast<const UnaryExpressionNode*>(&expr)) return emitUnaryExpression(*unary, expectedTypeId);
    if (auto vec = dynamic_cast<const VectorLiteralNode*>(&expr)) return emitVectorLiteral(*vec, expectedTypeId);
    if (auto conv = dynamic_cast<const ConversionNode*>(&expr)) return emitConversion(*conv);
    return 0;
}

uint32_t Emitter::getExpressionType(const ExpressionNode& expr) {
    if (auto ident = dynamic_cast<const IdentifierNode*>(&expr)) {
        uint32_t typeId = 0;
        if (variableTypeIds.count(ident->name)) typeId = variableTypeIds.at(ident->name);
        else {
            // Check blocks
            for (auto const& [blockName, info] : uniformBlocks) {
                if (info.members.count(ident->name)) { typeId = info.members.at(ident->name).typeId; break; }
            }
            if (typeId == 0 && pushConstantMembers.count(ident->name)) typeId = pushConstantMembers.at(ident->name).typeId;
        }

        if (typeId == 0) throw std::runtime_error("Undeclared identifier (in emitter): " + ident->name);
        
        // Handle BuiltIn array wrapping in type resolution
        if (builtInMappings.count(ident->name)) {
            std::string hw = builtInMappings.at(ident->name);
            if (builtInTable.count(hw)) {
                spirv::BuiltIn bi = builtInTable.at(hw).builtInId;
                if ((bi == spirv::BuiltInSampleMask || bi == spirv::BuiltInClipDistance || bi == spirv::BuiltInCullDistance) && 
                    !ident->subscript && arrayElementTypeIds.count(typeId)) {
                    return arrayElementTypeIds.at(typeId);
                }
            }
        }

        if (ident->subscript) {
            if (arrayElementTypeIds.count(typeId)) return arrayElementTypeIds.at(typeId);
        }
        return typeId;
    }
    if (auto addr = dynamic_cast<const AddressOfNode*>(&expr)) {
        return basedRecords.at(addr->recordName).physPtrTypeId;
    }
    if (dynamic_cast<const NullLiteralNode*>(&expr)) {
        return 0; // Polymorphic null pointer; concrete type supplied by context
    }
    if (auto pcast = dynamic_cast<const PointerCastNode*>(&expr)) {
        return getOrCreateBasedRecordPointerType(pcast->targetName);
    }
    if (auto qident = dynamic_cast<const QualifiedIdentifierNode*>(&expr)) {
        if (auto parentIdent = dynamic_cast<const IdentifierNode*>(qident->parent.get())) {
            if (basedRecords.count(parentIdent->name)) {
                uint32_t typeId = basedRecords.at(parentIdent->name).members.at(qident->name).typeId;
                if (qident->subscript && arrayElementTypeIds.count(typeId)) return arrayElementTypeIds.at(typeId);
                return typeId;
            }
        }
        uint32_t typeId = 0;
        if (pushConstantMembers.count(qident->name)) typeId = pushConstantMembers.at(qident->name).typeId;
        else {
            for (auto const& [blockName, info] : uniformBlocks) {
                if (info.members.count(qident->name)) { typeId = info.members.at(qident->name).typeId; break; }
            }
        }
        if (typeId == 0) throw std::runtime_error("Undeclared qualified identifier: " + qident->name);
        if (qident->subscript && arrayElementTypeIds.count(typeId)) return arrayElementTypeIds.at(typeId);
        return typeId;
    }
    if (auto swiz = dynamic_cast<const SwizzleNode*>(&expr)) {
        uint32_t innerTypeId = getExpressionType(*swiz->inner);
        if (typeToDataType.count(innerTypeId)) {
            DataType varType = typeToDataType.at(innerTypeId);
            if (swiz->components.size() == 1) return getOrCreateBaseType(varType.baseType);
            DataType subType = varType; subType.vectorSize = (int)swiz->components.size();
            return getOrCreateType(subType);
        }
        if (swiz->components.size() == 1) return getOrCreateBaseType(BaseType::FLOAT);
        DataType subType = {BaseType::FLOAT, (int)swiz->components.size(), 0, 0};
        return getOrCreateType(subType);
    }
    if (auto vec = dynamic_cast<const VectorLiteralNode*>(&expr)) {
        // Vector elements are flattened, as in GLSL's vec4(v3, 1.0); the component type
        // comes from the first element.
        DataType type = {BaseType::UNKNOWN, 0, 0, 0};
        for (const auto& el : vec->elements) {
            uint32_t elTypeId = getExpressionType(*el);
            DataType et = typeToDataType.count(elTypeId) ? typeToDataType.at(elTypeId) : DataType{BaseType::FLOAT, 0, 0, 0};
            if (type.baseType == BaseType::UNKNOWN) type.baseType = et.baseType;
            type.vectorSize += et.vectorSize == 0 ? 1 : et.vectorSize;
        }
        return getOrCreateType(type);
    }
    if (auto binary = dynamic_cast<const BinaryExpressionNode*>(&expr)) {
        if (isRelational(binary->op) || binary->op == TokenType::AND || binary->op == TokenType::OR) return getOrCreateBaseType(BaseType::BOOL);
        
        if (binary->op == TokenType::STAR) {
            uint32_t leftTypeId = getExpressionType(*binary->left);
            uint32_t rightTypeId = getExpressionType(*binary->right);
            DataType leftDT = typeToDataType.count(leftTypeId) ? typeToDataType.at(leftTypeId) : DataType{BaseType::FLOAT, 0, 0, 0};
            DataType rightDT = typeToDataType.count(rightTypeId) ? typeToDataType.at(rightTypeId) : DataType{BaseType::FLOAT, 0, 0, 0};

            // Matrix-Vector Multiplication
            if (leftDT.matrixRows > 0 && rightDT.matrixRows == 0 && rightDT.vectorSize > 0) {
                return getOrCreateType({leftDT.baseType, leftDT.matrixRows, 0, 0});
            }
            // Vector-Matrix Multiplication
            if (leftDT.matrixRows == 0 && leftDT.vectorSize > 0 && rightDT.matrixRows > 0) {
                return getOrCreateType({leftDT.baseType, rightDT.matrixCols, 0, 0});
            }
            // Matrix-Matrix Multiplication
            if (leftDT.matrixRows > 0 && rightDT.matrixRows > 0) {
                return getOrCreateType({leftDT.baseType, 0, leftDT.matrixRows, rightDT.matrixCols});
            }
        }
        // Scalar op vector (in either order) produces the vector type.
        uint32_t leftTypeId = getExpressionType(*binary->left);
        uint32_t rightTypeId = getExpressionType(*binary->right);
        if (typeToDataType.count(leftTypeId) && typeToDataType.count(rightTypeId)) {
            const DataType& l = typeToDataType.at(leftTypeId);
            const DataType& r = typeToDataType.at(rightTypeId);
            if (l.vectorSize == 0 && l.matrixRows == 0 && r.vectorSize > 0) return rightTypeId;
        }
        return leftTypeId;
    }
    if (auto lit = dynamic_cast<const LiteralNode*>(&expr)) {
        if (lit->token.lexeme.find('.') != std::string::npos) return getOrCreateBaseType(BaseType::FLOAT);
        return getOrCreateBaseType(BaseType::INT);
    }
    if (auto unary = dynamic_cast<const UnaryExpressionNode*>(&expr)) {
        if (unary->op == TokenType::NOT) return getOrCreateBaseType(BaseType::BOOL);
        return getExpressionType(*unary->expr);
    }
    if (auto conv = dynamic_cast<const ConversionNode*>(&expr)) {
        uint32_t innerTypeId = getExpressionType(*conv->expr);
        if (typeToDataType.count(innerTypeId)) {
            DataType dt = typeToDataType.at(innerTypeId);
            switch (conv->convType) {
                case TokenType::FLOAT_TO_INT: dt.baseType = BaseType::INT; break;
                case TokenType::FLOAT_TO_UINT: dt.baseType = BaseType::UINT; break;
                case TokenType::INT_TO_FLOAT:
                case TokenType::UINT_TO_FLOAT: dt.baseType = BaseType::FLOAT; break;
                case TokenType::INT_TO_UINT: dt.baseType = BaseType::UINT; break;
                case TokenType::UINT_TO_INT: dt.baseType = BaseType::INT; break;
                case TokenType::FLOAT_TO_BITS: dt.baseType = BaseType::UINT; break;
                case TokenType::BITS_TO_FLOAT: dt.baseType = BaseType::FLOAT; break;
                default: break;
            }
            return getOrCreateType(dt);
        }
    }
    return 0;
}

bool Emitter::isRelational(TokenType op) {
    return op == TokenType::EQUALS || op == TokenType::EQUAL ||
           op == TokenType::NOT_EQUAL_SYM || op == TokenType::NOT_EQUAL ||
           op == TokenType::GREATER_SYM || op == TokenType::GREATER ||
           op == TokenType::LESS_SYM || op == TokenType::LESS ||
           op == TokenType::GREATER_EQUAL_SYM || op == TokenType::GREATER_EQUAL ||
           op == TokenType::LESS_EQUAL_SYM || op == TokenType::LESS_EQUAL;
}

bool Emitter::isBitwise(TokenType op) {
    return op == TokenType::BIT_AND || op == TokenType::BIT_OR || op == TokenType::BIT_XOR ||
           op == TokenType::BIT_LSHIFT || op == TokenType::BIT_RSHIFT;
}

uint32_t Emitter::emitBinaryExpression(const BinaryExpressionNode& binary, uint32_t expectedTypeId) {
    uint32_t leftTypeId = getExpressionType(*binary.left);
    uint32_t rightTypeId = getExpressionType(*binary.right);

    bool leftIsNull = dynamic_cast<const NullLiteralNode*>(binary.left.get()) != nullptr;
    bool rightIsNull = dynamic_cast<const NullLiteralNode*>(binary.right.get()) != nullptr;
    bool leftIsPtr = leftIsNull || (typeToDataType.count(leftTypeId) && typeToDataType.at(leftTypeId).baseType == BaseType::POINTER);
    bool rightIsPtr = rightIsNull || (typeToDataType.count(rightTypeId) && typeToDataType.at(rightTypeId).baseType == BaseType::POINTER);
    if (leftIsPtr || rightIsPtr) {
        uint32_t u64Type = getOrCreateUint64Type();
        auto toU64 = [&](const ExpressionNode& side, bool isNull, uint32_t sideTypeId) -> uint32_t {
            if (isNull) return getOrCreateUint64Constant(0);
            uint32_t ptrId = emitExpression(side, sideTypeId);
            uint32_t addrId = allocateId();
            emitOp(spirv::OpConvertPtrToU, {u64Type, addrId, ptrId});
            return addrId;
        };
        uint32_t lAddr = toU64(*binary.left, leftIsNull, leftTypeId);
        uint32_t rAddr = toU64(*binary.right, rightIsNull, rightTypeId);
        uint32_t boolType = getOrCreateBaseType(BaseType::BOOL);
        uint32_t resId = allocateId();
        spirv::Op cmpOp = (binary.op == TokenType::NOT_EQUAL || binary.op == TokenType::NOT_EQUAL_SYM)
                          ? spirv::OpINotEqual : spirv::OpIEqual;
        emitOp(cmpOp, {boolType, resId, lAddr, rAddr});
        return resId;
    }

    bool isLogical = binary.op == TokenType::AND || binary.op == TokenType::OR;
    uint32_t resTypeId = expectedTypeId ? expectedTypeId
                       : (isRelational(binary.op) || isLogical) ? leftTypeId
                       : getExpressionType(binary);
    if (isRelational(binary.op)) resTypeId = getOrCreateBaseType(BaseType::BOOL);
    uint32_t operandTypeId = isRelational(binary.op) ? leftTypeId : resTypeId;
    int vectorSize = 0;
    for (auto const& [key, id] : typeCache) { if (id == resTypeId) { size_t pos = key.find(","); if (pos != std::string::npos) { std::string sub = key.substr(pos + 1); vectorSize = std::stoi(sub.substr(0, sub.find(","))); } break; } }

    auto isScalarType = [&](uint32_t typeId) {
        if (!typeToDataType.count(typeId)) return false;
        const DataType& dt = typeToDataType.at(typeId);
        return dt.vectorSize == 0 && dt.matrixRows == 0;
    };
    // A scalar operand of a vector operation is evaluated as a scalar of the result's
    // component type and splatted below; handing it the vector type would promote its
    // own sub-expressions and then splat the (already vector) result a second time.
    auto operandExpectedType = [&](uint32_t sideTypeId) {
        if (!isRelational(binary.op) && vectorSize > 0 && isScalarType(sideTypeId) && typeToDataType.count(resTypeId)) {
            return getOrCreateBaseType(typeToDataType.at(resTypeId).baseType);
        }
        return operandTypeId;
    };
    uint32_t leftId = emitExpression(*binary.left, operandExpectedType(leftTypeId));
    uint32_t rightId = emitExpression(*binary.right, operandExpectedType(rightTypeId));
    uint32_t baseFloatId = getOrCreateBaseType(BaseType::FLOAT);
    
    // Check for specialized matrix/vector math
    if (binary.op == TokenType::STAR) {
        DataType leftDT = typeToDataType.count(leftTypeId) ? typeToDataType.at(leftTypeId) : DataType{BaseType::FLOAT, 0, 0, 0};
        DataType rightDT = typeToDataType.count(rightTypeId) ? typeToDataType.at(rightTypeId) : DataType{BaseType::FLOAT, 0, 0, 0};
        
        if (leftDT.matrixRows > 0 || rightDT.matrixRows > 0) {
            spirv::Op mOp = spirv::OpNop;
            if (leftDT.matrixRows > 0 && rightDT.matrixRows > 0) mOp = spirv::OpMatrixTimesMatrix;
            else if (leftDT.matrixRows > 0 && rightDT.vectorSize > 0) mOp = spirv::OpMatrixTimesVector;
            else if (leftDT.vectorSize > 0 && rightDT.matrixRows > 0) mOp = spirv::OpVectorTimesMatrix;
            
            if (mOp != spirv::OpNop) {
                uint32_t resId = allocateId();
                emitOp(mOp, {resTypeId, resId, leftId, rightId});
                return resId;
            }
        }
    }

    if (vectorSize > 0) {
        if (isScalarType(leftTypeId)) leftId = splatScalar(leftId, resTypeId, vectorSize);
        if (isScalarType(rightTypeId)) rightId = splatScalar(rightId, resTypeId, vectorSize);
    }
    spirv::Op opCode = spirv::OpNop;
    bool isFloat = (leftTypeId == baseFloatId);
    if (!isFloat) { for (auto const& [key, id] : typeCache) { if (id == leftTypeId && key.find(std::to_string((int)BaseType::FLOAT)) == 0) { isFloat = true; break; } } }
    switch (binary.op) {
        case TokenType::AND: opCode = spirv::OpLogicalAnd; break;
        case TokenType::OR: opCode = spirv::OpLogicalOr; break;
        case TokenType::PLUS: opCode = isFloat ? spirv::OpFAdd : spirv::OpIAdd; break;
        case TokenType::MINUS: opCode = isFloat ? spirv::OpFSub : spirv::OpISub; break;
        case TokenType::STAR: opCode = isFloat ? spirv::OpFMul : spirv::OpIMul; break;
        case TokenType::SLASH: opCode = isFloat ? spirv::OpFDiv : spirv::OpSDiv; break;
        case TokenType::MOD: {
            bool isUint = typeToDataType.count(leftTypeId) && typeToDataType.at(leftTypeId).baseType == BaseType::UINT;
            opCode = isFloat ? spirv::OpFRem : (isUint ? spirv::OpUMod : spirv::OpSRem);
            break;
        }
        case TokenType::EQUALS:
        case TokenType::EQUAL:
            opCode = isFloat ? spirv::OpFOrdEqual : spirv::OpIEqual; break;
        case TokenType::NOT_EQUAL_SYM:
        case TokenType::NOT_EQUAL:
            opCode = isFloat ? spirv::OpFOrdNotEqual : spirv::OpINotEqual; break;
        case TokenType::GREATER_SYM:
        case TokenType::GREATER:
            opCode = isFloat ? spirv::OpFOrdGreaterThan : spirv::OpSGreaterThan; break;
        case TokenType::LESS_SYM:
        case TokenType::LESS:
            opCode = isFloat ? spirv::OpFOrdLessThan : spirv::OpSLessThan; break;
        case TokenType::GREATER_EQUAL_SYM:
        case TokenType::GREATER_EQUAL:
            opCode = isFloat ? spirv::OpFOrdGreaterThanEqual : spirv::OpSGreaterThanEqual; break;
        case TokenType::LESS_EQUAL_SYM:
        case TokenType::LESS_EQUAL:
            opCode = isFloat ? spirv::OpFOrdLessThanEqual : spirv::OpSLessThanEqual; break;
        case TokenType::BIT_AND: opCode = spirv::OpBitwiseAnd; break;
        case TokenType::BIT_OR: opCode = spirv::OpBitwiseOr; break;
        case TokenType::BIT_XOR: opCode = spirv::OpBitwiseXor; break;
        case TokenType::BIT_LSHIFT: opCode = spirv::OpShiftLeftLogical; break;
        case TokenType::BIT_RSHIFT: {
            BaseType bt = BaseType::INT;
            if (typeToDataType.count(leftTypeId)) bt = typeToDataType.at(leftTypeId).baseType;
            opCode = (bt == BaseType::UINT) ? spirv::OpShiftRightLogical : spirv::OpShiftRightArithmetic;
            break;
        }
        default: break;
    }
    uint32_t resId = allocateId();
    emitOp(opCode, {resTypeId, resId, leftId, rightId});
    return resId;
}

uint32_t Emitter::emitUnaryExpression(const UnaryExpressionNode& unary, uint32_t expectedTypeId) {
    // Outside a function (VALUE initializers) only constants are allowed, so fold
    // signed numeric literals instead of emitting a negate instruction.
    if (!inFunctionBody) {
        if (auto folded = foldSignedNumber(unary)) {
            return getOrCreateConstant(LiteralNode(*folded), expectedTypeId);
        }
    }

    uint32_t innerId = emitExpression(*unary.expr);
    uint32_t resId = allocateId();
    uint32_t resTypeId = expectedTypeId ? expectedTypeId : getOrCreateBaseType(BaseType::BOOL);
    
    spirv::Op opCode = spirv::OpNop;
    if (unary.op == TokenType::PLUS) return innerId;
    if (unary.op == TokenType::MINUS) {
        resTypeId = getExpressionType(*unary.expr);
        DataType dt = typeToDataType.count(resTypeId) ? typeToDataType.at(resTypeId) : DataType{BaseType::FLOAT, 0, 0, 0};
        opCode = (dt.baseType == BaseType::FLOAT) ? spirv::OpFNegate : spirv::OpSNegate;
    } else if (unary.op == TokenType::NOT) {
        opCode = spirv::OpLogicalNot;
    } else if (unary.op == TokenType::BIT_NOT) {
        opCode = spirv::OpNot;
        resTypeId = getExpressionType(unary);
    }
    
    if (opCode != spirv::OpNop) {
        emitOp(opCode, {resTypeId, resId, innerId});
        return resId;
    }
    return innerId;
}

uint32_t Emitter::emitVectorLiteral(const VectorLiteralNode& vec, uint32_t expectedTypeId) {
    if (expectedTypeId == 0) expectedTypeId = getExpressionType(vec);
    uint32_t baseTypeId = 0;
    for (auto const& [key, id] : typeCache) { if (id == expectedTypeId) { size_t pos = key.find(","); BaseType bt = (BaseType)std::stoi(key.substr(0, pos)); baseTypeId = getOrCreateBaseType(bt); break; } }
    std::vector<uint32_t> elementIds;
    bool allConstant = true;
    for (const auto& el : vec.elements) {
        if (!foldSignedNumber(*el)) allConstant = false;
        // A vector element keeps its width but takes the literal's component type.
        uint32_t elTypeId = getExpressionType(*el);
        uint32_t elExpectedId = baseTypeId;
        if (typeToDataType.count(elTypeId) && typeToDataType.count(baseTypeId) && typeToDataType.at(elTypeId).vectorSize > 0) {
            elExpectedId = getOrCreateType({typeToDataType.at(baseTypeId).baseType, typeToDataType.at(elTypeId).vectorSize, 0, 0});
        }
        elementIds.push_back(emitExpression(*el, elExpectedId));
    }
    uint32_t resId = allocateId();
    std::vector<uint32_t> operands = {expectedTypeId, resId};
    operands.insert(operands.end(), elementIds.begin(), elementIds.end());
    if (allConstant && !inFunctionBody) emitOp(spirv::OpConstantComposite, operands);
    else emitOp(spirv::OpCompositeConstruct, operands);
    return resId;
}

uint32_t Emitter::splatScalar(uint32_t scalarId, uint32_t vectorTypeId, int size) {
    uint32_t resId = allocateId();
    std::vector<uint32_t> operands = {vectorTypeId, resId};
    for (int i = 0; i < size; ++i) operands.push_back(scalarId);
    emitOp(spirv::OpCompositeConstruct, operands);
    return resId;
}

uint32_t Emitter::emitSwizzle(const SwizzleNode& swizzle, bool asPointer) {
    uint32_t varId = emitExpression(*swizzle.inner, 0, true);
    uint32_t varTypeId = getExpressionType(*swizzle.inner);
    bool isConst = isConstant(varId);
    
    BaseType baseType = BaseType::FLOAT;
    if (typeToDataType.count(varTypeId)) baseType = typeToDataType.at(varTypeId).baseType;
    uint32_t baseTypeId = getOrCreateBaseType(baseType);
    
    if (asPointer) {
        if (isConst) throw std::runtime_error("Cannot take pointer to a constant swizzle");
        if (swizzle.components.size() == 1) {
            spirv::StorageClass sc = spirv::StorageClassPrivate;
            if (idStorageClasses.count(varId)) sc = idStorageClasses.at(varId);
            
            uint32_t ptrTypeId = getOrCreatePointerType(baseTypeId, sc);
            Token t = {TokenType::NUMBER, std::to_string(swizzle.components[0]), 0, 0};
            uint32_t idxId = getOrCreateConstant(LiteralNode(t), getOrCreateBaseType(BaseType::INT));
            uint32_t resId = allocateId();
            emitOp(spirv::OpAccessChain, {ptrTypeId, resId, varId, idxId});
            idStorageClasses[resId] = sc;
            if (sc == spirv::StorageClassPhysicalStorageBuffer) idAlignments[resId] = 4;
            return resId;
        } else throw std::runtime_error("Cannot take pointer to multi-component swizzle");
    } else {
        uint32_t fullValId;
        if (isConst) {
            fullValId = varId;
        } else {
            fullValId = emitLoad(varTypeId, varId);
        }
        if (swizzle.components.size() == 1) {
            uint32_t resId = allocateId();
            emitOp(spirv::OpCompositeExtract, {baseTypeId, resId, fullValId, (uint32_t)swizzle.components[0]});
            return resId;
        } else {
            uint32_t resId = allocateId();
            DataType resType = {baseType, (int)swizzle.components.size(), 0, 0};
            uint32_t resTypeId = getOrCreateType(resType);
            std::vector<uint32_t> operands = {resTypeId, resId, fullValId, fullValId};
            for (int idx : swizzle.components) operands.push_back((uint32_t)idx);
            emitOp(spirv::OpVectorShuffle, operands);
            return resId;
        }
    }
}
    
uint32_t Emitter::emitConversion(const ConversionNode& conv) {
    uint32_t innerId = emitExpression(*conv.expr);
    uint32_t innerTypeId = getExpressionType(*conv.expr);
    uint32_t resTypeId = 0;
    spirv::Op op = spirv::OpNop;

    DataType innerDT = typeToDataType.at(innerTypeId);
    DataType resDT = innerDT;

    switch (conv.convType) {
        case TokenType::FLOAT_TO_INT:
            resDT.baseType = BaseType::INT;
            op = spirv::OpConvertFToS;
            break;
        case TokenType::FLOAT_TO_UINT:
            resDT.baseType = BaseType::UINT;
            op = spirv::OpConvertFToU;
            break;
        case TokenType::INT_TO_FLOAT:
            resDT.baseType = BaseType::FLOAT;
            op = spirv::OpConvertSToF;
            break;
        case TokenType::UINT_TO_FLOAT:
            resDT.baseType = BaseType::FLOAT;
            op = spirv::OpConvertUToF;
            break;
        case TokenType::INT_TO_UINT:
            resDT.baseType = BaseType::UINT;
            op = spirv::OpBitcast;
            break;
        case TokenType::UINT_TO_INT:
            resDT.baseType = BaseType::INT;
            op = spirv::OpBitcast;
            break;
        case TokenType::FLOAT_TO_BITS:
            resDT.baseType = BaseType::UINT;
            op = spirv::OpBitcast;
            break;
        case TokenType::BITS_TO_FLOAT:
            resDT.baseType = BaseType::FLOAT;
            op = spirv::OpBitcast;
            break;
        default:
            throw std::runtime_error("Unknown conversion type");
    }

    resTypeId = getOrCreateType(resDT);
    uint32_t resId = allocateId();
    emitOp(op, {resTypeId, resId, innerId});
    return resId;
}

} // namespace cobolv
