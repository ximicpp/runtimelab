// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// The functions that INTOP_J_CALL_<n> uses to call machine code, one for each InterpCallShape. Included in interpexec.cpp.

#include "interpcallshapes.h"

#ifdef INTERP_CALL_SHAPES
#include <immintrin.h>

// The operands are the frame offsets of the values for the integer registers, for the floating-point registers and for
// the stack, in this order.
typedef void (*InterpShapeCaller)(PCODE target, const int32_t* operands, int8_t* stack, int8_t* result);

template <InterpCallShape::Result> struct InterpCallResult          { typedef void Type; };
template <> struct InterpCallResult<InterpCallShape::Int>           { typedef int64_t Type; };
template <> struct InterpCallResult<InterpCallShape::Float>         { typedef double Type; };
template <> struct InterpCallResult<InterpCallShape::IntInt>        { struct Type { int64_t first; int64_t second; }; };
template <> struct InterpCallResult<InterpCallShape::FloatFloat>    { struct Type { double first; double second; }; };
template <> struct InterpCallResult<InterpCallShape::IntFloat>      { struct Type { int64_t first; double second; }; };
template <> struct InterpCallResult<InterpCallShape::FloatInt>      { struct Type { double first; int64_t second; }; };

template <int, typename T> using InterpIndexed = T;

template <int index, typename Ints, typename Floats, typename Unused, typename Stacks> struct InterpShapeCall;

// Vectors are passed on the stack if there is no register left. If there are arguments on the stack, the call gives values
// to the unused floating-point registers too, whatever is in them. A struct instead of a vector would be copied once more.
template <int index, int... I, int... F, int... U, int... S>
struct InterpShapeCall<index, std::integer_sequence<int, I...>, std::integer_sequence<int, F...>, std::integer_sequence<int, U...>,
                       std::integer_sequence<int, S...>>
{
    static constexpr InterpCallShape Shape = InterpCallShape::Decode(index);
    static constexpr int             BufferIndex = (Shape.result == InterpCallShape::Buffer0) ? 0
                                                 : (Shape.result == InterpCallShape::Buffer1) ? 1 : -1;

    typedef typename InterpCallResult<Shape.result>::Type Result;
    typedef Result (*Target)(InterpIndexed<I, int64_t>..., InterpIndexed<F, double>..., InterpIndexed<U, double>..., InterpIndexed<S, __m128i>...);
    typedef Result (*TargetOfPairs)(InterpIndexed<I, int64_t>..., InterpIndexed<F, double>..., InterpIndexed<U, double>..., InterpIndexed<S, __m256i>...);

    static FORCEINLINE int64_t LoadInt(const int8_t* stack, const int32_t* operands, int8_t* result, int i)
    {
        if (i == BufferIndex)
        {
            return (int64_t)result;
        }
        return LoadInterpOperand(stack, operands[((BufferIndex >= 0) && (i > BufferIndex)) ? (i - 1) : i]);
    }

    static FORCEINLINE double LoadFloat(const int8_t* stack, int32_t operand)
    {
        if ((operand & InterpCallShape::FourBytes) != 0)
        {
            return _mm_cvtsd_f64(_mm_castps_pd(_mm_load_ss((const float*)(stack + operand - InterpCallShape::FourBytes))));
        }
        return _mm_cvtsd_f64(_mm_load_sd((const double*)(stack + operand)));
    }

    static FORCEINLINE double AnyValue(int)
    {
        double value;
        __asm__ volatile("" : "=x"(value)); // volatile, or the compiler would copy one value to all registers
        return value;
    }

    static FORCEINLINE __m128i LoadUnit(const int8_t* stack, int32_t operand)
    {
        return _mm_loadu_si128((const __m128i*)(stack + operand));
    }

    __attribute__((target("avx"))) static FORCEINLINE __m256i LoadPair(const int8_t* stack, const int32_t* operands)
    {
        // The compiler would replace the intrinsic function for this instruction with two separate writes
        __m256i pair = _mm256_castsi128_si256(LoadUnit(stack, operands[0]));
        __asm__("vinsertf128 $1, %1, %0, %0" : "+x"(pair) : "m"(*(const __m128i_u*)(stack + operands[1])));
        return pair;
    }

    template <typename T> static FORCEINLINE void StoreResult(int8_t* result, T value)
    {
        if constexpr (Shape.result == InterpCallShape::FloatFloat)
        {
            // In one piece, because it is often read in one piece afterwards, see InterpCallShape::FourBytes
            _mm_storeu_pd((double*)result, _mm_setr_pd(value.first, value.second));
        }
        else
        {
            memcpy(result, &value, sizeof(value));
        }
    }

    __attribute__((no_stack_protector)) static void Call(PCODE target, const int32_t* operands, int8_t* stack, int8_t* result)
    {
        const int32_t* floats = operands + Shape.ints;
        const int32_t* units  = floats + Shape.floats;
        if constexpr (Shape.HasBuffer())
        {
            ((Target)target)(LoadInt(stack, operands, result, I)..., LoadFloat(stack, floats[F])..., AnyValue(U)..., LoadUnit(stack, units[S])...);
        }
        else
        {
            StoreResult(result, ((Target)target)(LoadInt(stack, operands, result, I)..., LoadFloat(stack, floats[F])..., AnyValue(U)..., LoadUnit(stack, units[S])...));
        }
    }

    __attribute__((target("avx"), no_stack_protector)) static void CallWithPairs(PCODE target, const int32_t* operands, int8_t* stack, int8_t* result)
    {
        const int32_t* floats = operands + Shape.ints;
        const int32_t* units  = floats + Shape.floats;
        if constexpr (Shape.HasBuffer())
        {
            ((TargetOfPairs)target)(LoadInt(stack, operands, result, I)..., LoadFloat(stack, floats[F])..., AnyValue(U)..., LoadPair(stack, units + 2 * S)...);
        }
        else
        {
            StoreResult(result, ((TargetOfPairs)target)(LoadInt(stack, operands, result, I)..., LoadFloat(stack, floats[F])..., AnyValue(U)..., LoadPair(stack, units + 2 * S)...));
        }
    }
};

template <int index> static constexpr InterpShapeCaller GetShapeCaller()
{
    constexpr InterpCallShape shape = InterpCallShape::Decode(index);
    if constexpr (shape.IsSupported())
    {
        typedef InterpShapeCall<index, std::make_integer_sequence<int, shape.ints + (shape.HasBuffer() ? 1 : 0)>,
                                std::make_integer_sequence<int, shape.floats>,
                                std::make_integer_sequence<int, (shape.stackUnits > 0) ? (8 - shape.floats) : 0>,
                                std::make_integer_sequence<int, shape.inPairs ? (shape.stackUnits / 2) : shape.stackUnits>> ShapeCall;
        if constexpr (shape.inPairs)
        {
            return ShapeCall::CallWithPairs;
        }
        else
        {
            return ShapeCall::Call;
        }
    }
    else
    {
        return nullptr;
    }
}

struct InterpShapeCallers
{
    InterpShapeCaller callers[InterpCallShape::NumShapes];
};

template <int... index> static constexpr InterpShapeCallers MakeShapeCallers(std::integer_sequence<int, index...>)
{
    return {{GetShapeCaller<index>()...}};
}

static constexpr InterpShapeCallers s_shapeCallers = MakeShapeCallers(std::make_integer_sequence<int, InterpCallShape::NumShapes>());

#endif // INTERP_CALL_SHAPES
