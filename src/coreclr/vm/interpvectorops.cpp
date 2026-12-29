// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// The operations on vectors for INTOP_J_VECTOR, see interpvectorops.h.
//
// The results are the ones of the precompiled methods, also for NaN, zeros and values that are out of range. The loops
// have a fixed number of iterations, so C++ compilers turn them into vector instructions.

#include "common.h"

#ifdef FEATURE_INTERPRETER

#include "interpvectorops.h"

namespace
{
    using Op = InterpVectorOp;

    template <size_t Size> struct UnsignedOfSize;
    template <> struct UnsignedOfSize<1> { using Type = uint8_t; };
    template <> struct UnsignedOfSize<2> { using Type = uint16_t; };
    template <> struct UnsignedOfSize<4> { using Type = uint32_t; };
    template <> struct UnsignedOfSize<8> { using Type = uint64_t; };

    template <size_t Size> struct SignedOfSize;
    template <> struct SignedOfSize<4> { using Type = int32_t; };
    template <> struct SignedOfSize<8> { using Type = int64_t; };

    template <size_t Size> struct FloatingOfSize;
    template <> struct FloatingOfSize<4> { using Type = float; };
    template <> struct FloatingOfSize<8> { using Type = double; };

    template <typename T> constexpr bool IsFloating = std::is_floating_point<T>::value;

    template <typename T> T Load(const void* address, size_t index)
    {
        T value;
        memcpy(&value, (const uint8_t*)address + index * sizeof(T), sizeof(T));
        return value;
    }

    // Unlike std::sqrt, the builtin never sets errno, so it is always just an instruction
    template <typename T> T SquareRoot(T value)
    {
#if defined(__has_builtin)
#if __has_builtin(__builtin_elementwise_sqrt)
        return __builtin_elementwise_sqrt(value);
#else
        return std::sqrt(value);
#endif
#else
        return std::sqrt(value);
#endif
    }

    // Conversions of floating-point values to integers: NaN is 0, and values out of range become the nearest integer
    template <typename TInt, typename T> TInt ToInteger(T value)
    {
        // The limits are powers of two, so both types can hold them
        const T minValue = (T)std::numeric_limits<TInt>::min();
        const T limit    = (T)((uint64_t)1 << (std::numeric_limits<TInt>::digits - 1)) * 2;
        return (value != value) ? 0
            : (value <= minValue) ? std::numeric_limits<TInt>::min()
            : (value >= limit) ? std::numeric_limits<TInt>::max()
            : (TInt)value;
    }

    // Like Math.Min and Math.Max: the result is NaN if one of the values is NaN, and -0 is less than 0
    template <bool IsMax, typename T> T MinMax(T x, T y)
    {
        if constexpr (IsFloating<T>)
        {
            using U       = typename UnsignedOfSize<sizeof(T)>::Type;
            const U    xBits = Load<U>(&x, 0);
            const U    yBits = Load<U>(&y, 0);
            const U    zeros = IsMax ? (xBits & yBits) : (xBits | yBits); // the right zero if both are zero
            const T    zero  = Load<T>(&zeros, 0);
            const T    other = (IsMax ? (x > y) : (x < y)) ? x : y;
            return (x != x) ? x : (x == y) ? zero : other;
        }
        else
        {
            return (IsMax ? (x > y) : (x < y)) ? x : y;
        }
    }

    // One element of the operations whose result has elements of the same size. The unsigned types avoid undefined behavior in case of an overflow.
    template <Op op, typename T> auto Element(T x, T y, T z, int32_t shift)
    {
        using U = typename UnsignedOfSize<sizeof(T)>::Type;
        const auto mask = [](bool value) { return (U)(value ? ~(U)0 : (U)0); };

        if constexpr (op == Op::Add)
        {
            if constexpr (IsFloating<T>) return x + y; else return (U)((U)x + (U)y);
        }
        else if constexpr (op == Op::Subtract)
        {
            if constexpr (IsFloating<T>) return x - y; else return (U)((U)x - (U)y);
        }
        else if constexpr (op == Op::Multiply)
        {
            if constexpr (IsFloating<T>) return x * y; else return (U)((uint64_t)x * (uint64_t)y);
        }
        else if constexpr (op == Op::Divide) return x / y;
        else if constexpr (op == Op::Min) return MinMax<false>(x, y);
        else if constexpr (op == Op::Max) return MinMax<true>(x, y);
        else if constexpr (op == Op::And) return (U)(x & y);
        else if constexpr (op == Op::Or) return (U)(x | y);
        else if constexpr (op == Op::Xor) return (U)(x ^ y);
        else if constexpr (op == Op::AndNot) return (U)(x & ~y);
        else if constexpr (op == Op::Equals) return mask(x == y);
        else if constexpr (op == Op::GreaterThan) return mask(x > y);
        else if constexpr (op == Op::GreaterThanOrEqual) return mask(x >= y);
        else if constexpr (op == Op::Select) return (U)((x & y) | (~x & z));
        else if constexpr (op == Op::Clamp) return MinMax<false>(MinMax<true>(x, y), z);
        else if constexpr (op == Op::Not) return (U)~x;
        else if constexpr (op == Op::Negate)
        {
            if constexpr (IsFloating<T>) return -x; else return (U)(0 - (U)x);
        }
        else if constexpr (op == Op::Abs)
        {
            if constexpr (IsFloating<T>) return std::abs(x); else return (x < 0) ? (U)(0 - (U)x) : (U)x;
        }
        else if constexpr (op == Op::Sqrt) return SquareRoot(x);
        else if constexpr (op == Op::Floor) return std::floor(x);
        else if constexpr (op == Op::Ceiling) return std::ceil(x);
        else if constexpr (op == Op::Truncate) return std::trunc(x);
        else if constexpr (op == Op::ToFloating) return (typename FloatingOfSize<sizeof(T)>::Type)x;
        else if constexpr (op == Op::ToSigned) return ToInteger<typename SignedOfSize<sizeof(T)>::Type>(x);
        else if constexpr (op == Op::ToUnsigned) return ToInteger<U>(x);
        else if constexpr (op == Op::ShiftLeft) return (U)((uint64_t)x << shift);
        else
        {
            static_assert(op == Op::ShiftRight);
            return (T)(x >> shift);
        }
    }

    // Writes the elements of a result. The next instruction usually reads all of them at once. It would have to wait if they had
    // been written in several pieces, which compilers like to do for the smaller sizes.
    template <size_t Size, typename T> void StoreElements(uint8_t* result, const T* elements)
    {
#if defined(__GNUC__) && (defined(TARGET_AMD64) || defined(TARGET_ARM64))
#ifdef TARGET_AMD64
#define IN_ONE_REGISTER(value) __asm__("" : "+x"(value))
#else
#define IN_ONE_REGISTER(value) __asm__("" : "+w"(value))
#endif
        if constexpr (Size == 16)
        {
            typedef T Vector __attribute__((vector_size(16)));
            Vector vector;
            memcpy(&vector, elements, Size);
            IN_ONE_REGISTER(vector);
            memcpy(result, &vector, Size);
        }
        else
        {
            typedef T Vector __attribute__((vector_size(8)));
            Vector vector;
            for (size_t i = 0; i < sizeof(vector) / sizeof(T); i++)
            {
                vector[i] = elements[i];
            }
            double low; // the asm statement doesn't take short vectors
            memcpy(&low, &vector, sizeof(low));
            IN_ONE_REGISTER(low);
            memcpy(result, &low, sizeof(low));
            memcpy(result + sizeof(low), (const uint8_t*)elements + sizeof(low), Size - sizeof(low));
        }
#undef IN_ONE_REGISTER
#else
        memcpy(result, elements, Size);
#endif
    }

    template <Op op, typename T, size_t Size>
    void Elements(uint8_t* result, const uint8_t* a, const uint8_t* b, const uint8_t* c, int32_t shift)
    {
        constexpr size_t Count = Size / sizeof(T);
        T x[Count], y[Count], z[Count];
        memcpy(x, a, Size);
        memcpy(y, b, Size);
        memcpy(z, c, Size);
        decltype(Element<op, T>(T(), T(), T(), 0)) r[Count];
        static_assert(sizeof(r) == Size);
        for (size_t i = 0; i < Count; i++)
        {
            r[i] = Element<op, T>(x[i], y[i], z[i], shift);
        }
        StoreElements<Size>(result, r);
    }

    // Calls action(offset, std::integral_constant<size_t, Size>()) for each part of a vector
    template <typename T, typename TAction> void ForEachPart(uint32_t size, TAction action)
    {
        if (size == 16)
        {
            action(0, std::integral_constant<size_t, 16>());
        }
        else if (size > 16)
        {
            uint32_t offset = 0;
#ifdef __clang__
#pragma clang loop unroll(disable)
#endif
            do
            {
                action(offset, std::integral_constant<size_t, 16>());
                offset += 16;
            }
            while (offset < size);
        }
        else if (size == 8)
        {
            action(0, std::integral_constant<size_t, 8>());
        }
        else if constexpr (sizeof(T) == 4)
        {
            _ASSERTE(size == 12);
            action(0, std::integral_constant<size_t, 12>());
        }
        else
        {
            UNREACHABLE();
        }
    }

    // Results that are integers with less than 32 bits are extended, like the ones of methods
    template <typename T> void StoreScalar(void* result, T value)
    {
        if constexpr (sizeof(T) < sizeof(int32_t))
        {
            *(int32_t*)result = value;
        }
        else
        {
            *(T*)result = value;
        }
    }

    // The order of the additions matters for floating-point numbers
    template <typename T, size_t Count, typename TValues> T SumOfPart(const TValues& x)
    {
        if constexpr (Count == 1)
        {
            return x[0];
        }
        else if constexpr (Count == 2)
        {
            return x[0] + x[1];
        }
        else if constexpr (Count == 3)
        {
            return (x[0] + x[1]) + x[2];
        }
        else if constexpr (IsFloating<T>)
        {
            static_assert(Count == 4);
            return (x[0] + x[1]) + (x[2] + x[3]);
        }
        else
        {
            typename UnsignedOfSize<sizeof(T)>::Type sum = 0;
            for (size_t i = 0; i < Count; i++)
            {
                sum += (typename UnsignedOfSize<sizeof(T)>::Type)x[i];
            }
            return (T)sum;
        }
    }

    // The sum of map(x, y) for all pairs of elements
    template <typename T, size_t Size, typename TMap> T SumOfPairs(const uint8_t* a, const uint8_t* b, TMap map)
    {
        constexpr size_t Count = Size / sizeof(T);
#ifdef __GNUC__
        if constexpr (IsFloating<T> && (Size == 16))
        {
            // With arrays, the compilers load the elements in another order. That takes longer, because the operands were
            // written in one piece.
            typedef T Vector __attribute__((vector_size(16)));
            Vector x, y;
            memcpy(&x, a, Size);
            memcpy(&y, b, Size);
            x = map(x, y);
            return SumOfPart<T, Count>(x);
        }
#endif
        T x[Count], y[Count];
        memcpy(x, a, Size);
        memcpy(y, b, Size);
        for (size_t i = 0; i < Count; i++)
        {
            x[i] = map(x[i], y[i]);
        }
        return SumOfPart<T, Count>(x);
    }

    template <typename T, typename TMap> T SumOf(const uint8_t* a, const uint8_t* b, uint32_t size, TMap map)
    {
        const auto add = [](T x, T y) {
            if constexpr (IsFloating<T>) return x + y; else return (T)((uint64_t)x + (uint64_t)y);
        };
        const auto sumFrom = [&](uint32_t offset) {
            return SumOfPairs<T, 16>(a + offset, b + offset, map);
        };

        if (size == 16)
        {
            return sumFrom(0);
        }
        if (size > 16)
        {
            const T sum = add(sumFrom(0), sumFrom(16));
            return (size == 32) ? sum : add(sum, add(sumFrom(32), sumFrom(48)));
        }
        if constexpr (sizeof(T) == 4)
        {
            if (size == 12)
            {
                return SumOfPairs<T, 12>(a, b, map);
            }
        }
        return SumOfPairs<T, 8>(a, b, map);
    }

    // Whether predicate(x, y) is true for all (or any) pairs of elements
    template <bool IsAll, typename T, typename TPredicate>
    bool Reduce(const uint8_t* a, const uint8_t* b, uint32_t size, TPredicate predicate)
    {
        bool result = IsAll;
        ForEachPart<T>(size, [&](uint32_t offset, auto partSize) {
            constexpr size_t Size  = decltype(partSize)::value;
            constexpr size_t Count = Size / sizeof(T);
            using U = typename UnsignedOfSize<sizeof(T)>::Type;
            T x[Count], y[Count];
            memcpy(x, a + offset, Size);
            memcpy(y, b + offset, Size);
            U masks[Count];
            for (size_t i = 0; i < Count; i++)
            {
                masks[i] = (predicate(x[i], y[i]) == IsAll) ? 0 : ~(U)0;
            }
            uint32_t words[Size / 4];
            memcpy(words, masks, Size);
            uint32_t different = 0;
            for (uint32_t word : words)
            {
                different |= word;
            }
            result = (different != 0) ? !IsAll : result;
        });
        return result;
    }

    template <Op op, typename T>
    void Execute(void* result, const void* operand1, const void* operand2, const void* operand3, uint32_t size)
    {
        using U = typename UnsignedOfSize<sizeof(T)>::Type;
        uint8_t* const       r = (uint8_t*)result;
        const uint8_t* const a = (const uint8_t*)operand1;
        const uint8_t* const b = (const uint8_t*)operand2;
        const uint8_t* const c = (const uint8_t*)operand3;

        const auto multiply = [](auto x, auto y) {
            if constexpr (IsFloating<T>) return x * y; else return (T)((uint64_t)x * (uint64_t)y);
        };
        const auto equals          = [](T x, T y) { return x == y; };
        const auto greaterThan     = [](T x, T y) { return x > y; };
        const auto greaterOrEquals = [](T x, T y) { return x >= y; };

        if constexpr (op == Op::Create)
        {
            const T value = *(const T*)a;
            ForEachPart<T>(size, [&](uint32_t offset, auto partSize) {
                T values[decltype(partSize)::value / sizeof(T)];
                for (T& element : values)
                {
                    element = value;
                }
                StoreElements<sizeof(values)>(r + offset, values);
            });
        }
        else if constexpr (op == Op::Normalize)
        {
            const T length = SquareRoot(SumOf<T>(a, a, size, multiply));
            ForEachPart<T>(size, [&](uint32_t offset, auto partSize) {
                T values[decltype(partSize)::value / sizeof(T)];
                memcpy(values, a + offset, sizeof(values));
                for (T& element : values)
                {
                    element /= length;
                }
                StoreElements<sizeof(values)>(r + offset, values);
            });
        }
        else if constexpr (op == Op::Sum)
        {
            StoreScalar<T>(r, SumOf<T>(a, a, size, [](auto x, auto) { return x; }));
        }
        else if constexpr (op == Op::Dot)
        {
            StoreScalar<T>(r, SumOf<T>(a, b, size, multiply));
        }
        else if constexpr (op == Op::Length)
        {
            StoreScalar<T>(r, SquareRoot(SumOf<T>(a, a, size, multiply)));
        }
        else if constexpr ((op == Op::DistanceSquared) || (op == Op::Distance))
        {
            const T sum = SumOf<T>(a, b, size, [](auto x, auto y) { return (x - y) * (x - y); });
            StoreScalar<T>(r, (op == Op::Distance) ? SquareRoot(sum) : sum);
        }
        else if constexpr (op == Op::EqualsAll)
        {
            *(int32_t*)r = Reduce<true, T>(a, b, size, equals);
        }
        else if constexpr (op == Op::EqualsAllOrNaN)
        {
            *(int32_t*)r = Reduce<true, T>(a, b, size, [](T x, T y) { return (x == y) | ((x != x) & (y != y)); });
        }
        else if constexpr (op == Op::NotEqualsAll)
        {
            *(int32_t*)r = !Reduce<true, T>(a, b, size, equals);
        }
        else if constexpr (op == Op::EqualsAny)
        {
            *(int32_t*)r = Reduce<false, T>(a, b, size, equals);
        }
        else if constexpr (op == Op::GreaterThanAll)
        {
            *(int32_t*)r = Reduce<true, T>(a, b, size, greaterThan);
        }
        else if constexpr (op == Op::GreaterThanAny)
        {
            *(int32_t*)r = Reduce<false, T>(a, b, size, greaterThan);
        }
        else if constexpr (op == Op::GreaterThanOrEqualAll)
        {
            *(int32_t*)r = Reduce<true, T>(a, b, size, greaterOrEquals);
        }
        else if constexpr (op == Op::GreaterThanOrEqualAny)
        {
            *(int32_t*)r = Reduce<false, T>(a, b, size, greaterOrEquals);
        }
        else if constexpr (op == Op::ExtractMostSignificantBits)
        {
            uint64_t bits = 0;
            ForEachPart<T>(size, [&](uint32_t offset, auto partSize) {
                constexpr size_t Count = decltype(partSize)::value / sizeof(T);
                U                values[Count];
                memcpy(values, a + offset, sizeof(values));
                for (size_t i = 0; i < Count; i++)
                {
                    bits |= (uint64_t)(values[i] >> (sizeof(T) * 8 - 1)) << (offset / sizeof(T) + i);
                }
            });
            if (size == 64)
            {
                // The method of Vector512<T> returns a ulong
                *(uint64_t*)r = bits;
            }
            else
            {
                *(uint32_t*)r = (uint32_t)bits;
            }
        }
        else
        {
            int32_t shift = 0;
            if constexpr ((op == Op::ShiftLeft) || (op == Op::ShiftRight))
            {
                shift = *(const int32_t*)b & (sizeof(T) * 8 - 1);
            }
            ForEachPart<T>(size, [&](uint32_t offset, auto partSize) {
                Elements<op, T, decltype(partSize)::value>(r + offset, a + offset, b + offset, c + offset, shift);
            });
        }
    }

    template <Op op, InterpVectorType type, typename T> constexpr InterpVectorFunction GetFunction()
    {
        if constexpr (InterpVectorTypes::IsSupported(op, type))
        {
            return &Execute<op, T>;
        }
        else
        {
            return nullptr;
        }
    }
}

const InterpVectorFunction g_interpVectorFunctions[] = {
#define INTERP_VECTOR_OP(name, types) \
    GetFunction<Op::name, InterpVectorType::I1, int8_t>(), \
    GetFunction<Op::name, InterpVectorType::U1, uint8_t>(), \
    GetFunction<Op::name, InterpVectorType::I2, int16_t>(), \
    GetFunction<Op::name, InterpVectorType::U2, uint16_t>(), \
    GetFunction<Op::name, InterpVectorType::I4, int32_t>(), \
    GetFunction<Op::name, InterpVectorType::U4, uint32_t>(), \
    GetFunction<Op::name, InterpVectorType::I8, int64_t>(), \
    GetFunction<Op::name, InterpVectorType::U8, uint64_t>(), \
    GetFunction<Op::name, InterpVectorType::R4, float>(), \
    GetFunction<Op::name, InterpVectorType::R8, double>(),
    INTERP_VECTOR_OPS
#undef INTERP_VECTOR_OP
};

#endif // FEATURE_INTERPRETER
