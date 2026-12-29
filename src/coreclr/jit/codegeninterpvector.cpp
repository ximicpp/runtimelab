// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// Calls of the methods of Vector128<T>, Vector4 and similar types, see InterpVectorCall.

#include "jitpch.h"
#ifdef _MSC_VER
#pragma hdrstop
#endif

#include "codegen.h"
#include "codegeninterp.h"

namespace
{
using Op = InterpVectorOp;

struct VectorMethod
{
    const char* name;
    Op          op;
    uint8_t     operandCount;
    bool        swap;
};

// Methods that do one operation. The names are the same in all classes, except for the square root.
const VectorMethod s_vectorMethods[] = {
    {"op_Addition", Op::Add, 2},
    {"Add", Op::Add, 2},
    {"op_Subtraction", Op::Subtract, 2},
    {"Subtract", Op::Subtract, 2},
    {"op_Multiply", Op::Multiply, 2},
    {"Multiply", Op::Multiply, 2},
    {"op_Division", Op::Divide, 2},
    {"Divide", Op::Divide, 2},
    {"Min", Op::Min, 2},
    {"Max", Op::Max, 2},
    {"op_BitwiseAnd", Op::And, 2},
    {"BitwiseAnd", Op::And, 2},
    {"op_BitwiseOr", Op::Or, 2},
    {"BitwiseOr", Op::Or, 2},
    {"op_ExclusiveOr", Op::Xor, 2},
    {"Xor", Op::Xor, 2},
    {"AndNot", Op::AndNot, 2},
    {"Equals", Op::Equals, 2},
    {"GreaterThan", Op::GreaterThan, 2},
    {"GreaterThanOrEqual", Op::GreaterThanOrEqual, 2},
    {"LessThan", Op::GreaterThan, 2, true},
    {"LessThanOrEqual", Op::GreaterThanOrEqual, 2, true},
    {"ConditionalSelect", Op::Select, 3},
    {"Clamp", Op::Clamp, 3},
    {"op_OnesComplement", Op::Not, 1},
    {"OnesComplement", Op::Not, 1},
    {"op_UnaryNegation", Op::Negate, 1},
    {"Negate", Op::Negate, 1},
    {"Abs", Op::Abs, 1},
    {"Sqrt", Op::Sqrt, 1},
    {"SquareRoot", Op::Sqrt, 1},
    {"Floor", Op::Floor, 1},
    {"Ceiling", Op::Ceiling, 1},
    {"Truncate", Op::Truncate, 1},
    {"ConvertToSingle", Op::ToFloating, 1},
    {"ConvertToDouble", Op::ToFloating, 1},
    {"ConvertToInt32", Op::ToSigned, 1},
    {"ConvertToInt64", Op::ToSigned, 1},
    {"ConvertToUInt32", Op::ToUnsigned, 1},
    {"ConvertToUInt64", Op::ToUnsigned, 1},
    {"op_LeftShift", Op::ShiftLeft, 2},
    {"ShiftLeft", Op::ShiftLeft, 2},
    {"op_RightShift", Op::ShiftRight, 2},
    {"ShiftRightArithmetic", Op::ShiftRight, 2},
    {"op_UnsignedRightShift", Op::ShiftRight, 2},
    {"ShiftRightLogical", Op::ShiftRight, 2},
    {"Create", Op::Create, 1},
    {"Normalize", Op::Normalize, 1},
    {"Sum", Op::Sum, 1},
    {"Dot", Op::Dot, 2},
    {"Length", Op::Length, 1},
    {"LengthSquared", Op::Dot, 1},
    {"DistanceSquared", Op::DistanceSquared, 2},
    {"Distance", Op::Distance, 2},
    {"op_Equality", Op::EqualsAll, 2},
    {"EqualsAll", Op::EqualsAll, 2},
    {"op_Inequality", Op::NotEqualsAll, 2},
    {"EqualsAny", Op::EqualsAny, 2},
    {"GreaterThanAll", Op::GreaterThanAll, 2},
    {"GreaterThanAny", Op::GreaterThanAny, 2},
    {"GreaterThanOrEqualAll", Op::GreaterThanOrEqualAll, 2},
    {"GreaterThanOrEqualAny", Op::GreaterThanOrEqualAny, 2},
    {"LessThanAll", Op::GreaterThanAll, 2, true},
    {"LessThanAny", Op::GreaterThanAny, 2, true},
    {"LessThanOrEqualAll", Op::GreaterThanOrEqualAll, 2, true},
    {"LessThanOrEqualAny", Op::GreaterThanOrEqualAny, 2, true},
    {"ExtractMostSignificantBits", Op::ExtractMostSignificantBits, 1},
};

// Does the operation compute each element of the result from the same elements of the operands?
bool IsElementwise(Op op)
{
    return (op < Op::Create);
}

bool IsFloating(InterpVectorType type)
{
    return type >= InterpVectorType::R4;
}

unsigned ElementSize(InterpVectorType type)
{
    static const uint8_t sizes[] = {1, 1, 2, 2, 4, 4, 8, 8, 4, 8};
    return sizes[(int)type];
}

InterpVectorType IntegerOf(InterpVectorType type)
{
    return (type == InterpVectorType::R4)   ? InterpVectorType::I4
           : (type == InterpVectorType::R8) ? InterpVectorType::I8
                                            : type;
}

InterpVectorType SignedOf(InterpVectorType type)
{
    return IsFloating(type) ? type : (InterpVectorType)((int)type & ~1);
}

InterpVectorType UnsignedOf(InterpVectorType type)
{
    return IsFloating(type) ? type : (InterpVectorType)((int)type | 1);
}

bool GetElementType(CorInfoType jitType, InterpVectorType* type)
{
    switch (jitType)
    {
        case CORINFO_TYPE_BYTE:
            *type = InterpVectorType::I1;
            return true;
        case CORINFO_TYPE_UBYTE:
            *type = InterpVectorType::U1;
            return true;
        case CORINFO_TYPE_SHORT:
            *type = InterpVectorType::I2;
            return true;
        case CORINFO_TYPE_USHORT:
            *type = InterpVectorType::U2;
            return true;
        case CORINFO_TYPE_INT:
            *type = InterpVectorType::I4;
            return true;
        case CORINFO_TYPE_UINT:
            *type = InterpVectorType::U4;
            return true;
        case CORINFO_TYPE_LONG:
            *type = InterpVectorType::I8;
            return true;
        case CORINFO_TYPE_ULONG:
            *type = InterpVectorType::U8;
            return true;
        case CORINFO_TYPE_NATIVEINT:
            *type = (TARGET_POINTER_SIZE == 8) ? InterpVectorType::I8 : InterpVectorType::I4;
            return true;
        case CORINFO_TYPE_NATIVEUINT:
            *type = (TARGET_POINTER_SIZE == 8) ? InterpVectorType::U8 : InterpVectorType::U4;
            return true;
        case CORINFO_TYPE_FLOAT:
            *type = InterpVectorType::R4;
            return true;
        case CORINFO_TYPE_DOUBLE:
            *type = InterpVectorType::R8;
            return true;
        default:
            return false;
    }
}

// The value of all elements for the properties One and AllBitsSet
int64_t OneOf(InterpVectorType type)
{
    return (type == InterpVectorType::R4) ? 0x3F800000 : (type == InterpVectorType::R8) ? 0x3FF0000000000000 : 1;
}
} // namespace

//------------------------------------------------------------------------
// impGetInterpVectorType: Check whether a class is a vector.
//
// Arguments:
//   cls  - the class
//   type - [out] the type of its elements
//   size - [out] its size in bytes
//
bool Compiler::impGetInterpVectorType(CORINFO_CLASS_HANDLE cls, InterpVectorType* type, unsigned* size)
{
    const char* namespaceName = nullptr;
    const char* name          = info.compCompHnd->getClassNameFromMetadata(cls, &namespaceName);
    if ((name == nullptr) || (namespaceName == nullptr))
    {
        return false;
    }

    const bool isNumerics = strcmp(namespaceName, "System.Numerics") == 0;
    if (!isNumerics && (strcmp(namespaceName, "System.Runtime.Intrinsics") != 0))
    {
        return false;
    }
    *size = info.compCompHnd->getClassSize(cls);
    if ((*size != 8) && (*size != 12) && (*size != 16) && (*size != 32) && (*size != 64))
    {
        return false;
    }
    if (isNumerics &&
        ((strcmp(name, "Vector2") == 0) || (strcmp(name, "Vector3") == 0) || (strcmp(name, "Vector4") == 0) ||
         (strcmp(name, "Quaternion") == 0) || (strcmp(name, "Plane") == 0)))
    {
        *type = InterpVectorType::R4;
        return true;
    }
    if (strncmp(name, "Vector", 6) != 0)
    {
        return false;
    }
    CORINFO_CLASS_HANDLE elementClass = info.compCompHnd->getTypeInstantiationArgument(cls, 0);
    return (elementClass != NO_CLASS_HANDLE) &&
           GetElementType(info.compCompHnd->getTypeForPrimitiveNumericClass(elementClass), type);
}

//------------------------------------------------------------------------
// impGetInterpVectorCall: Check if a method is an operation on vectors that needs no call.
//
// Arguments:
//   method - an intrinsic method
//   sig    - its signature
//
// Return Value:
//   How to do the operation, or nullptr if the method has to be called.
//
// Notes:
//   The result has to be the same as the one of the machine code of the method, see impDependsOnHardware. That excludes
//   methods whose result depends on the processor, for example MultiplyAddEstimate and MinNative, and also division of
//   integers, which can throw an exception.
//
InterpVectorCall* Compiler::impGetInterpVectorCall(CORINFO_METHOD_HANDLE method, CORINFO_SIG_INFO* sig)
{
    const char* className     = nullptr;
    const char* namespaceName = nullptr;
    const char* methodName =
        info.compCompHnd->getMethodNameFromMetadata(method, &className, &namespaceName, nullptr, 0);
    if ((JitConfig.JitInterpVectors() == 0) || (methodName == nullptr) || (className == nullptr) ||
        (strncmp(className, "Vector", 6) != 0))
    {
        return nullptr;
    }

    struct Operand
    {
        bool             isVector;
        InterpVectorType type;
        CorInfoType      jitType;
        unsigned         size;
    };
    const unsigned MaxOperands = 32;
    Operand        operands[MaxOperands];
    unsigned       count = 0;
    if ((sig->numArgs + 1) > MaxOperands)
    {
        return nullptr;
    }

    const bool hasThis = sig->hasThis();
    if (hasThis)
    {
        Operand& operand = operands[count++];
        operand.isVector = true;
        operand.jitType  = CORINFO_TYPE_VALUECLASS;
        if (!impGetInterpVectorType(info.compCompHnd->getMethodClass(method), &operand.type, &operand.size))
        {
            return nullptr;
        }
    }
    CORINFO_ARG_LIST_HANDLE arg = sig->args;
    for (unsigned i = 0; i < sig->numArgs; i++, arg = info.compCompHnd->getArgNext(arg))
    {
        Operand&             operand = operands[count++];
        CORINFO_CLASS_HANDLE argClass;
        operand.jitType  = strip(info.compCompHnd->getArgType(sig, arg, &argClass));
        operand.isVector = operand.jitType == CORINFO_TYPE_VALUECLASS;
        operand.type     = InterpVectorType::Count;
        operand.size     = 0;
        if (operand.isVector)
        {
            if (!impGetInterpVectorType(info.compCompHnd->getArgClass(sig, arg), &operand.type, &operand.size))
            {
                return nullptr;
            }
        }
        else if (GetElementType(operand.jitType, &operand.type))
        {
            operand.size = ElementSize(operand.type);
        }
    }

    InterpVectorType resultType    = InterpVectorType::Count;
    unsigned         resultSize    = 0;
    const bool       returnsVector = sig->retType == CORINFO_TYPE_VALUECLASS;
    if (returnsVector && !impGetInterpVectorType(sig->retTypeClass, &resultType, &resultSize))
    {
        return nullptr;
    }

    InterpVectorCall call;
    call.kind          = InterpVectorCall::Operation;
    call.op            = Op::Count;
    call.type          = InterpVectorType::Count;
    call.swap          = false;
    call.hasIndex      = false;
    call.scalarOperand = -1;
    call.size          = 0;
    call.offset        = 0;
    call.value         = 0;

    auto result = [&]() {
        return new (this, CMK_ImpStack) InterpVectorCall(call);
    };

    if (count == 0)
    {
        if (!returnsVector)
        {
            return nullptr;
        }
        call.kind = InterpVectorCall::Fill;
        call.type = IntegerOf(SignedOf(resultType));
        call.size = (uint8_t)resultSize;
        if (strcmp(methodName, "get_One") == 0)
        {
            call.value = OneOf(resultType);
        }
        else if (strcmp(methodName, "get_AllBitsSet") == 0)
        {
            call.value = -1;
        }
        else if ((strncmp(methodName, "get_Unit", 8) == 0) && (resultType == InterpVectorType::R4))
        {
            const char* const names = "XYZW";
            const char* const name  = strchr(names, methodName[8]);
            if ((name == nullptr) || (*name == 0) || ((name - names) * 4 >= (int)resultSize))
            {
                return nullptr;
            }
            call.kind   = InterpVectorCall::Unit;
            call.offset = (uint8_t)((name - names) * 4);
            call.value  = OneOf(resultType);
        }
        else if (strcmp(methodName, "get_Zero") != 0)
        {
            return nullptr;
        }
        return result();
    }

    // Conversions between vector types, and vectors that consist of the arguments
    if (returnsVector && !hasThis && (count == 1) && operands[0].isVector)
    {
        const bool isSameSize = resultSize == operands[0].size;
        if (((strncmp(methodName, "As", 2) == 0) && (methodName[2] >= 'A') && (methodName[2] <= 'Z')) ||
            (strcmp(methodName, "As") == 0) || (strcmp(methodName, "op_Explicit") == 0) ||
            (strcmp(methodName, "op_UnaryPlus") == 0) ||
            ((strcmp(methodName, "Abs") == 0) && (UnsignedOf(operands[0].type) == operands[0].type) &&
             !IsFloating(operands[0].type)))
        {
            // The value of the additional elements is not always undefined, so only copy whole vectors or a part
            call.kind = InterpVectorCall::Extract;
            call.size = (uint8_t)operands[0].size;
            return (resultSize <= operands[0].size) ? result() : nullptr;
        }
        const bool isLower = strcmp(methodName, "GetLower") == 0;
        if (isLower || (strcmp(methodName, "GetUpper") == 0))
        {
            call.kind   = InterpVectorCall::Extract;
            call.size   = (uint8_t)operands[0].size;
            call.offset = (uint8_t)(isLower ? 0 : resultSize);
            return result();
        }
        if (isSameSize && (strcmp(methodName, "Create") == 0))
        {
            return nullptr;
        }
    }
    if (!hasThis && (count == 1) && operands[0].isVector && !returnsVector && (strcmp(methodName, "ToScalar") == 0))
    {
        call.kind = InterpVectorCall::Extract;
        call.type = operands[0].type;
        call.size = (uint8_t)operands[0].size;
        return result();
    }

    const bool isConstructor = strcmp(methodName, ".ctor") == 0;
    if (isConstructor || (returnsVector && (count > 1) && (strcmp(methodName, "Create") == 0)))
    {
        unsigned size = 0;
        for (unsigned i = isConstructor ? 1 : 0; i < count; i++)
        {
            if (operands[i].size == 0)
            {
                return nullptr;
            }
            size += operands[i].size;
        }
        call.kind = InterpVectorCall::Copy;
        call.size = (uint8_t)(isConstructor ? operands[0].size : resultSize);
        return (size == call.size) ? result() : nullptr;
    }

    // Loads and stores. An offset is a number of elements.
    const bool isStore = !returnsVector && operands[0].isVector;
    if ((returnsVector && !hasThis && ((strcmp(methodName, "LoadUnsafe") == 0) || (strcmp(methodName, "Load") == 0))) ||
        (isStore && !hasThis && ((strcmp(methodName, "StoreUnsafe") == 0) || (strcmp(methodName, "Store") == 0))))
    {
        const unsigned address = isStore ? 1 : 0;
        if ((count <= address) || (count > address + 2) ||
            ((operands[address].jitType != CORINFO_TYPE_BYREF) && (operands[address].jitType != CORINFO_TYPE_PTR)) ||
            ((count == address + 2) && (operands[address + 1].jitType != CORINFO_TYPE_NATIVEUINT)))
        {
            return nullptr;
        }
        call.kind     = isStore ? InterpVectorCall::Store : InterpVectorCall::Load;
        call.hasIndex = count == address + 2;
        call.type     = isStore ? operands[0].type : resultType;
        call.size     = (uint8_t)(isStore ? operands[0].size : resultSize);
        return result();
    }

    for (const VectorMethod& vectorMethod : s_vectorMethods)
    {
        if ((vectorMethod.operandCount != count) || (strcmp(vectorMethod.name, methodName) != 0))
        {
            continue;
        }

        const bool isCreate = vectorMethod.op == Op::Create;
        const bool isShift  = (vectorMethod.op == Op::ShiftLeft) || (vectorMethod.op == Op::ShiftRight);
        call.op             = vectorMethod.op;
        call.swap           = vectorMethod.swap;
        call.size           = (uint8_t)resultSize;
        for (unsigned i = 0; i < count; i++)
        {
            if (operands[i].isVector)
            {
                if ((call.type != InterpVectorType::Count) &&
                    ((call.type != operands[i].type) || (call.size != operands[i].size)))
                {
                    return nullptr;
                }
                call.type = operands[i].type;
                call.size = (uint8_t)operands[i].size;
            }
        }
        if (isCreate)
        {
            if (operands[0].isVector || !returnsVector || (operands[0].type != resultType))
            {
                return nullptr;
            }
            call.type = resultType;
        }
        else
        {
            for (unsigned i = 0; i < count; i++)
            {
                if (operands[i].isVector)
                {
                    continue;
                }
                if (isShift && (i == 1) && (operands[i].jitType == CORINFO_TYPE_INT))
                {
                    continue;
                }
                if ((count != 2) || (operands[i].type != call.type) || (call.scalarOperand != -1) ||
                    !((call.op == Op::Multiply) || ((call.op == Op::Divide) && (i == 1))))
                {
                    return nullptr;
                }
                call.scalarOperand = (int8_t)i;
            }
        }
        if (call.type == InterpVectorType::Count)
        {
            return nullptr;
        }
        if (hasThis && (call.op == Op::Equals))
        {
            // Vector4.Equals(Vector4) and similar methods. NaN is equal to NaN here.
            call.op = IsFloating(call.type) ? Op::EqualsAllOrNaN : Op::EqualsAll;
        }
        if (returnsVector != (isCreate || (call.op <= Op::Normalize)))
        {
            return nullptr;
        }

        if (IsFloating(call.type) &&
            ((call.op == Op::Sum) || ((call.op == Op::Dot) && (strcmp(className, "Vector64") == 0))))
        {
            // The order of the additions depends on whether the method was compiled for processors with such vectors
            return nullptr;
        }

        // Use the type that has a function
        if ((strcmp(methodName, "op_UnsignedRightShift") == 0) || (strcmp(methodName, "ShiftRightLogical") == 0))
        {
            call.type = UnsignedOf(call.type);
        }
        if (isCreate || (call.op == Op::ExtractMostSignificantBits))
        {
            call.type = IntegerOf(call.type);
        }
        const InterpVectorType types[] = {call.type, SignedOf(call.type), InterpVectorType::U4};
        for (InterpVectorType type : types)
        {
            const bool isBits = InterpVectorTypes::IsSupported(call.op, InterpVectorType::U4) &&
                                !InterpVectorTypes::IsSupported(call.op, InterpVectorType::I4);
            if (((type != InterpVectorType::U4) || (type == call.type) || isBits) &&
                InterpVectorTypes::IsSupported(call.op, type))
            {
                call.type = type;
                return result();
            }
        }
        return nullptr;
    }
    return nullptr;
}

//------------------------------------------------------------------------
// AllocBlockTemp: Get memory in the frame until the current node is done.
//
int32_t InterpCodeGen::AllocBlockTemp(unsigned size)
{
    const int32_t index = AllocStructTemp(m_compiler->typGetBlkLayout(size));
    m_toRelease.push_back(EncodeRelease(TK_Count, index));
    return m_structTemps[index].offset;
}

//------------------------------------------------------------------------
// UseVector: Get the frame offset of an argument that is a vector.
//
// Arguments:
//   arg  - the argument. The `this` argument is the address of a vector.
//   size - the size of the vector
//
int32_t InterpCodeGen::UseVector(CallArg& arg, unsigned size)
{
    GenTree* const node = arg.GetNode();
    if (arg.GetWellKnownArg() == WellKnownArg::ThisPointer)
    {
        const AddrMode am = GetAddr(node);
        if (am.isLocal)
        {
            return am.localOffset;
        }
        const int32_t temp = AllocBlockTemp(size);
        EmitStructLoad(temp, am, size, nullptr);
        return temp;
    }
    if (node->OperIs(GT_FIELD_LIST) || (varTypeIsStruct(arg.GetSignatureType()) && node->IsIntegralConst(0)))
    {
        const int32_t temp = AllocBlockTemp(size);
        EmitStructTo(temp, node, arg.GetSignatureLayout());
        return temp;
    }
    return Use(node);
}

// EmitVectorMove: Copy a vector in the frame in one piece, see IsVector
void InterpCodeGen::EmitVectorMove(int32_t dst, int32_t src, unsigned size)
{
    if (dst == src)
    {
        return;
    }
    switch (size)
    {
        case 4:
            Emit(INTOP_MOV_4, dst, src);
            break;
        case 8:
            Emit(INTOP_MOV_8, dst, src);
            break;
        case 12:
            Emit(INTOP_J_MOV_12, dst, src);
            break;
        default:
            Emit(INTOP_MOV_VT, dst, src, (int32_t)size);
            break;
    }
}

void InterpCodeGen::EmitVectorStore(const AddrMode& am, int32_t src, unsigned size)
{
    if (am.isLocal)
    {
        EmitVectorMove(am.localOffset, src, size);
        return;
    }
    int32_t       offset;
    const int32_t base = EmitBase(am, &offset);
    switch (size)
    {
        case 8:
            Emit(INTOP_STIND_I8, base, src, offset);
            break;
        case 12:
            Emit(INTOP_J_STIND_12, base, src, offset);
            break;
        default:
            Emit(INTOP_STIND_VT_NOREF, base, src, offset, (int32_t)size);
            break;
    }
}

// EmitVectorFill: Set all elements to the same constant value
void InterpCodeGen::EmitVectorFill(int32_t dst, InterpVectorType type, int64_t value, unsigned size)
{
    const unsigned elementSize = ElementSize(type);
    uint8_t        bytes[8];
    for (unsigned i = 0; i < 8; i++)
    {
        bytes[i] = (uint8_t)(value >> ((i % elementSize) * 8));
    }
    int32_t parts[2];
    memcpy(parts, bytes, 8);
    if ((size == 12) || (size == 16))
    {
        EmitVectorConstant(dst, {parts[0], parts[1], parts[0], parts[1]}, size);
        return;
    }
    Emit(INTOP_J_FILL, dst, parts[0], parts[1], (int32_t)size);
}

// EmitVectorConstant: Set a vector of up to 16 bytes, which has whole slots
void InterpCodeGen::EmitVectorConstant(int32_t dst, const int32_t (&parts)[4], unsigned size)
{
    if (size == 8)
    {
        Emit(INTOP_LDC_I8, dst, parts[0], parts[1]);
        return;
    }
    assert((size == 12) || (size == 16));
    Emit(INTOP_J_LDC_16, dst, parts[0], parts[1], parts[2]);
    Emit(parts[3]);
}

void InterpCodeGen::EmitVectorOp(
    int32_t dst, InterpVectorOp op, InterpVectorType type, unsigned size, const int32_t (&operands)[3])
{
    assert(InterpVectorTypes::IsSupported(op, type));
    Emit(INTOP_J_VECTOR, dst, operands[0], operands[1], operands[2]);
    Emit(InterpVectorFunctionIndex(op, type));
    Emit((int32_t)size);
}

// GetVectorConstant: Get the value of a vector of 16 bytes whose elements are all constants
bool InterpCodeGen::GetVectorConstant(CallArg** args, unsigned count, int32_t (&parts)[4])
{
    unsigned offset = 0;
    for (unsigned i = (args[0]->GetWellKnownArg() == WellKnownArg::ThisPointer) ? 1 : 0; i < count; i++)
    {
        GenTree* const node = args[i]->GetNode();
        if (varTypeIsStruct(args[i]->GetSignatureType()) || !node->OperIs(GT_CNS_INT, GT_CNS_DBL))
        {
            return false;
        }
        const int64_t  bits = ConstantBits(node);
        const unsigned size = genTypeSize(args[i]->GetSignatureType());
        assert(offset + size <= sizeof(parts));
        memcpy((uint8_t*)parts + offset, &bits, size); // The interpreter has only little-endian targets
        offset += size;
    }
    assert(offset == sizeof(parts));
    return true;
}

//------------------------------------------------------------------------
// EmitVectorCall: Do a call without the call, see InterpVectorCall.
//
// Arguments:
//   call - the call
//   dst  - the frame offset for the result
//
void InterpCodeGen::EmitVectorCall(GenTreeCall* call, int32_t dst)
{
    const InterpVectorCall& vector = *call->gtInterpVectorCall;

    const unsigned MaxArgs = 32;
    CallArg*       args[MaxArgs];
    unsigned       count = 0;
    for (CallArg& arg : call->gtArgs.Args())
    {
        if (arg.GetWellKnownArg() != WellKnownArg::RetBuffer)
        {
            assert(count < MaxArgs);
            args[count++] = &arg;
        }
    }

    const unsigned resultSize =
        (call->gtRetClsHnd != NO_CLASS_HANDLE) ? m_compiler->typGetObjLayout(call->gtRetClsHnd)->GetSize() : 8;
    // The result may have the slot of an operand of the same size. Other operands must not change too early.
    int32_t target = dst;
    auto    avoid  = [&](int32_t operand, unsigned size, bool sameIsFine) {
        const bool isSame = sameIsFine && (operand == dst) && (size == resultSize);
        if (!isSame && (target == dst) && (operand < dst + (int32_t)resultSize) && (dst < operand + (int32_t)size))
        {
            target = AllocBlockTemp(resultSize);
        }
    };
    auto finish = [&]() {
        if (target != dst)
        {
            EmitVectorMove(dst, target, resultSize);
        }
    };

    switch (vector.kind)
    {
        case InterpVectorCall::Fill:
        {
            EmitVectorFill(dst, vector.type, vector.value, vector.size);
            return;
        }

        case InterpVectorCall::Unit:
        {
            int32_t parts[4]         = {};
            parts[vector.offset / 4] = (int32_t)vector.value;
            EmitVectorConstant(dst, parts, vector.size);
            return;
        }

        case InterpVectorCall::Extract:
        {
            const int32_t src = UseVector(*args[0], vector.size) + vector.offset;
            if (varTypeIsStruct(call->gtReturnType) || (call->gtRetClsHnd != NO_CLASS_HANDLE))
            {
                avoid(src, resultSize, true);
                EmitVectorMove(target, src, resultSize);
                finish();
                return;
            }
            Emit(LocalLoadOp((var_types)call->gtReturnType), dst, src);
            return;
        }

        case InterpVectorCall::Load:
        case InterpVectorCall::Store:
        {
            const bool    isStore = vector.kind == InterpVectorCall::Store;
            const int32_t src     = isStore ? UseVector(*args[0], vector.size) : -1;
            const int32_t next    = isStore ? 1 : 0;
            AddrMode      am      = GetAddr(args[next]->GetNode());
            if (vector.hasIndex)
            {
                if (am.isLocal || am.isAbs)
                {
                    // A constant or a local, such as the return buffer. They are contained in any case.
                    am      = AddrMode();
                    am.base = args[next]->GetNode();
                }
                assert(am.index == nullptr); // See AnalyzeBlock
                GenTree* const index = args[next + 1]->GetNode();
                assert(genTypeSize(index) == 8);
                am.scale = ElementSize(vector.type);
                if (index->IsIntegralConst() && FitsIn<int32_t>(index->AsIntCon()->IconValue()) &&
                    FitsIn<int32_t>(am.offset + index->AsIntCon()->IconValue() * am.scale))
                {
                    am.offset += index->AsIntCon()->IconValue() * am.scale;
                }
                else if (index->OperIs(GT_CAST) && Info(index).contained)
                {
                    am.index = index->AsCast()->CastOp(); // The instruction extends it
                }
                else
                {
                    am.index   = index;
                    am.index64 = true;
                }
            }
            if (isStore)
            {
                EmitVectorStore(am, src, vector.size);
            }
            else
            {
                EmitStructLoad(dst, am, vector.size, nullptr);
            }
            return;
        }

        case InterpVectorCall::Copy:
        {
            int32_t constant[4] = {};
            if ((vector.size == 16) && GetVectorConstant(args, count, constant))
            {
                if (args[0]->GetWellKnownArg() != WellKnownArg::ThisPointer)
                {
                    EmitVectorConstant(dst, constant, vector.size);
                    return;
                }
                const AddrMode am   = GetAddr(args[0]->GetNode());
                const int32_t  temp = am.isLocal ? am.localOffset : AllocBlockTemp(vector.size);
                EmitVectorConstant(temp, constant, vector.size);
                if (!am.isLocal)
                {
                    EmitVectorStore(am, temp, vector.size);
                }
                return;
            }

            const bool isConstructor = args[0]->GetWellKnownArg() == WellKnownArg::ThisPointer;
            AddrMode   address;
            int32_t    sources[MaxArgs];
            for (unsigned i = isConstructor ? 1 : 0; i < count; i++)
            {
                GenTree* const node = args[i]->GetNode();
                if (varTypeIsStruct(args[i]->GetSignatureType()))
                {
                    sources[i] = UseVector(*args[i], args[i]->GetSignatureLayout()->GetSize());
                }
                else
                {
                    sources[i] = node->OperIs(GT_CNS_INT, GT_CNS_DBL) ? -1 : Use(node);
                }
            }
            unsigned size = vector.size;
            if (isConstructor)
            {
                address = GetAddr(args[0]->GetNode());
                dst = target = address.isLocal ? address.localOffset : AllocBlockTemp(size);
            }
            auto argSize = [&](unsigned i) {
                return varTypeIsStruct(args[i]->GetSignatureType()) ? args[i]->GetSignatureLayout()->GetSize()
                                                                    : genTypeSize(args[i]->GetSignatureType());
            };
            for (unsigned i = isConstructor ? 1 : 0; i < count; i++)
            {
                if ((sources[i] >= 0) && (target == dst) && (sources[i] < dst + (int32_t)size) &&
                    (dst < sources[i] + (int32_t)argSize(i)))
                {
                    target = AllocBlockTemp(size);
                }
            }
            int32_t offset = target;
            for (unsigned i = isConstructor ? 1 : 0; i < count; i++)
            {
                const var_types type = args[i]->GetSignatureType();
                if (varTypeIsStruct(type))
                {
                    EmitVectorMove(offset, sources[i], argSize(i));
                }
                else
                {
                    const size_t mark   = m_toRelease.size();
                    int32_t      source = sources[i];
                    if (source < 0)
                    {
                        const int64_t bits = ConstantBits(args[i]->GetNode());
                        if (argSize(i) >= 4)
                        {
                            EmitConstant(offset, bits, argSize(i) == 8);
                            offset += (int32_t)argSize(i);
                            continue;
                        }
                        source = Constant(bits, false);
                    }
                    EmitLocalStore(type, offset, source);
                    ReleaseConsumed(mark);
                }
                offset += (int32_t)argSize(i);
            }
            if (isConstructor && !address.isLocal)
            {
                EmitVectorStore(address, target, size);
            }
            else if (target != dst)
            {
                EmitVectorMove(dst, target, size);
            }
            return;
        }

        case InterpVectorCall::Operation:
        {
            const bool isCreate = vector.op == InterpVectorOp::Create;
            const bool isShift  = (vector.op == InterpVectorOp::ShiftLeft) || (vector.op == InterpVectorOp::ShiftRight);
            int32_t    operands[3];
            assert((count >= 1) && (count <= 3));
            if (isCreate && args[0]->GetNode()->OperIs(GT_CNS_INT, GT_CNS_DBL))
            {
                EmitVectorFill(dst, vector.type, ConstantBits(args[0]->GetNode()), vector.size);
                return;
            }
            for (unsigned i = 0; i < count; i++)
            {
                if (isCreate || (isShift && (i == 1)))
                {
                    operands[i] = Use(args[i]->GetNode());
                    avoid(operands[i], 8, false);
                }
                else if ((int)i == vector.scalarOperand)
                {
                    GenTree* const node = args[i]->GetNode();
                    operands[i]         = AllocBlockTemp(vector.size);
                    if (node->OperIs(GT_CNS_INT, GT_CNS_DBL))
                    {
                        EmitVectorFill(operands[i], vector.type, ConstantBits(node), vector.size);
                        continue;
                    }
                    const int32_t value = Use(node);
                    EmitVectorOp(operands[i], InterpVectorOp::Create, IntegerOf(vector.type), vector.size,
                                 {value, value, value});
                }
                else
                {
                    operands[i] = UseVector(*args[i], vector.size);
                    avoid(operands[i], vector.size, IsElementwise(vector.op));
                }
            }
            for (unsigned i = count; i < 3; i++)
            {
                operands[i] = operands[0];
            }
            if (vector.swap)
            {
                std::swap(operands[0], operands[1]);
            }
            EmitVectorOp(target, vector.op, vector.type, vector.size, operands);
            finish();
            return;
        }

        default:
            unreached();
    }
}
