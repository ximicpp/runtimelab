// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// Operations on vectors for INTOP_J_VECTOR. The optimizing compiler for interpreted code uses them instead of calls of the
// precompiled methods of Vector128<T>, Vector4 and similar types. The runtime implements them, see interpvectorops.cpp.
//
// The operation and the type of the elements are one operand of the instruction. Each implementation deals with all sizes.

#ifndef _INTERPVECTOROPS_H_
#define _INTERPVECTOROPS_H_

#include <stdint.h>

enum class InterpVectorType : uint8_t
{
    I1,
    U1,
    I2,
    U2,
    I4,
    U4,
    I8,
    U8,
    R4,
    R8,
    Count
};

// INTERP_VECTOR_OP(name, types)
//
// The types are the ones of the elements of the first operand. Signed stands for operations that have the same result for
// the unsigned type of this size, Wide for int, uint, long and ulong, and Bits for operations that have no elements. They use U4 because a
// Vector3 has 12 bytes.
//
// The result of the operations from Sum on is not a vector of the size that the instruction holds.
#define INTERP_VECTOR_OPS \
    INTERP_VECTOR_OP(Add, Signed | Floating) \
    INTERP_VECTOR_OP(Subtract, Signed | Floating) \
    INTERP_VECTOR_OP(Multiply, Signed | Floating) \
    INTERP_VECTOR_OP(Divide, Floating) \
    INTERP_VECTOR_OP(Min, Signed | Unsigned | Floating) \
    INTERP_VECTOR_OP(Max, Signed | Unsigned | Floating) \
    INTERP_VECTOR_OP(And, Bits) \
    INTERP_VECTOR_OP(Or, Bits) \
    INTERP_VECTOR_OP(Xor, Bits) \
    INTERP_VECTOR_OP(AndNot, Bits) \
    INTERP_VECTOR_OP(Equals, Signed | Floating) \
    INTERP_VECTOR_OP(GreaterThan, Signed | Unsigned | Floating) \
    INTERP_VECTOR_OP(GreaterThanOrEqual, Signed | Unsigned | Floating) \
    INTERP_VECTOR_OP(Select, Bits) \
    INTERP_VECTOR_OP(Clamp, Signed | Unsigned | Floating) \
    INTERP_VECTOR_OP(Not, Bits) \
    INTERP_VECTOR_OP(Negate, Signed | Floating) \
    INTERP_VECTOR_OP(Abs, Signed | Floating) \
    INTERP_VECTOR_OP(Sqrt, Floating) \
    INTERP_VECTOR_OP(Floor, Floating) \
    INTERP_VECTOR_OP(Ceiling, Floating) \
    INTERP_VECTOR_OP(Truncate, Floating) \
    INTERP_VECTOR_OP(ToFloating, Wide) /* int to float, long to double */ \
    INTERP_VECTOR_OP(ToSigned, Floating) \
    INTERP_VECTOR_OP(ToUnsigned, Floating) \
    INTERP_VECTOR_OP(ShiftLeft, Signed) \
    INTERP_VECTOR_OP(ShiftRight, Signed | Unsigned) \
    INTERP_VECTOR_OP(Create, Signed) /* all elements have the same value */ \
    INTERP_VECTOR_OP(Normalize, Floating) \
    INTERP_VECTOR_OP(Sum, Signed | Unsigned | Floating) \
    INTERP_VECTOR_OP(Dot, Signed | Unsigned | Floating) \
    INTERP_VECTOR_OP(Length, Floating) \
    INTERP_VECTOR_OP(DistanceSquared, Floating) \
    INTERP_VECTOR_OP(Distance, Floating) \
    INTERP_VECTOR_OP(EqualsAll, Bits | Floating) \
    INTERP_VECTOR_OP(EqualsAllOrNaN, Floating) \
    INTERP_VECTOR_OP(NotEqualsAll, Bits | Floating) /* at least one element is not equal */ \
    INTERP_VECTOR_OP(EqualsAny, Signed | Floating) \
    INTERP_VECTOR_OP(GreaterThanAll, Signed | Unsigned | Floating) \
    INTERP_VECTOR_OP(GreaterThanAny, Signed | Unsigned | Floating) \
    INTERP_VECTOR_OP(GreaterThanOrEqualAll, Signed | Unsigned | Floating) \
    INTERP_VECTOR_OP(GreaterThanOrEqualAny, Signed | Unsigned | Floating) \
    INTERP_VECTOR_OP(ExtractMostSignificantBits, Signed)

enum class InterpVectorOp : uint8_t
{
#define INTERP_VECTOR_OP(name, types) name,
    INTERP_VECTOR_OPS
#undef INTERP_VECTOR_OP
    Count
};

namespace InterpVectorTypes
{
    // Bit i stands for the type i
    enum : unsigned
    {
        Signed   = 0b0001010101,
        Unsigned = 0b0010101010,
        Bits     = 0b0000100000,
        Wide     = 0b0011110000,
        Floating = 0b1100000000
    };

    constexpr bool IsSupported(InterpVectorOp op, InterpVectorType type)
    {
        constexpr unsigned types[] = {
#define INTERP_VECTOR_OP(name, types) types,
            INTERP_VECTOR_OPS
#undef INTERP_VECTOR_OP
        };
        return ((types[(unsigned)op] >> (unsigned)type) & 1) != 0;
    }
}

// The operand of the instruction for an operation on a type
constexpr int32_t InterpVectorFunctionIndex(InterpVectorOp op, InterpVectorType type)
{
    return (int32_t)op * (int32_t)InterpVectorType::Count + (int32_t)type;
}

// The operands are the addresses of frame slots. Operations have up to three of them and ignore the rest. The size is the
// one of the first operand: 8, 12 (only float), or a multiple of 16. The result may be in the slot of an operand of the
// same size, but it must not overlap with an operand in any other way.
typedef void (*InterpVectorFunction)(void* result, const void* a, const void* b, const void* c, uint32_t size);

extern const InterpVectorFunction g_interpVectorFunctions[(int)InterpVectorOp::Count * (int)InterpVectorType::Count];

#endif // _INTERPVECTOROPS_H_
