// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// Shapes of the calls that INTOP_J_CALL_<n> makes, shared by the optimizing compiler and the executor.
//
// These instructions call a managed method that has machine code without a call stub. The shape says how many integer
// registers, floating-point registers and stack slots of the native calling convention the arguments take, and where
// the result is. The executor has a function for each shape. It is an ordinary C++ function that calls the method through
// a function pointer whose type has these parameters, so no code has to be generated.
//
// The calling convention for Unix x64 assigns the two kinds of registers independently of each other. The order of the
// integer and the floating-point arguments doesn't matter, and a callee ignores the registers that it doesn't expect.
// So a shape can also pass more registers than the method has.
#ifndef _INTERPCALLSHAPES_H_
#define _INTERPCALLSHAPES_H_

#include <stdint.h>

#if defined(HOST_AMD64) && defined(HOST_UNIX)
#define INTERP_CALL_SHAPES 1

struct InterpCallShape
{
    enum Result
    {
        Int,        // rax, or no result
        Float,      // xmm0
        IntInt,     // rax, rdx
        FloatFloat, // xmm0, xmm1
        IntFloat,   // rax, xmm0
        FloatInt,   // xmm0, rax
        Buffer0,    // The address of the result is the first argument
        Buffer1,    // It is the second one, after the this pointer
        Void,       // Leaves the slot for the result as it is. Only call stubs need this.
        NumResults
    };

    // The size of a unit of arguments on the stack
    static const int StackUnit = 16;

    // Set in the operand for a register if the value has only 4 bytes. To load 8 bytes that were just written as 4 takes
    // a processor many times as long, and what is behind the third number of a Vector3 is undefined.
    static const int FourBytes = 1;

    static const int NumIntLevels   = 6;
    static const int NumFloatLevels = 5;
    static const int NumStackLevels = 8;
    static const int NumShapes      = NumIntLevels * NumFloatLevels * NumStackLevels * NumResults;

    static constexpr int IntsOf(int level) { return (level < 4) ? level : level + 1; }     // 0, 1, 2, 3, 5, 6
    static constexpr int FloatsOf(int level) { return (level == 0) ? 0 : 1 << (level - 1); } // 0, 1, 2, 4, 8
    static constexpr int StacksOf(int level) // 0, 1, 2, and in pairs 2, 4, 6, 8, 12
    {
        return (level < 3) ? level : ((level == 7) ? 12 : 2 * (level - 2));
    }

    int  ints;       // integer registers, without the one for the buffer
    int  floats;     // floating-point registers
    int  stackUnits; // units of 16 bytes on the stack
    // Two units each are written at once with AVX. A callee that loads 32 bytes would have to wait for two separate writes.
    bool inPairs;
    Result result;

    constexpr bool HasBuffer() const { return (result == Buffer0) || (result == Buffer1); }
    constexpr int  NumOperands() const { return ints + floats + stackUnits; }

    // Rare combinations use the call stub
    constexpr bool IsSupported() const
    {
        return ((ints + (HasBuffer() ? 1 : 0)) <= 6) && ((result != Buffer1) || (ints > 0)) &&
               ((stackUnits == 0) ||
                ((floats <= 1) && (ints <= 3) && ((result == Int) || (result == Float) || HasBuffer())));
    }

    static constexpr InterpCallShape Decode(int index)
    {
        InterpCallShape shape = {IntsOf(index / (NumResults * NumStackLevels * NumFloatLevels)),
                                 FloatsOf(index / (NumResults * NumStackLevels) % NumFloatLevels),
                                 StacksOf(index / NumResults % NumStackLevels),
                                 (index / NumResults % NumStackLevels) > 2, (Result)(index % NumResults)};
        return shape;
    }

    // Round the numbers up to a shape that exists, and get its index. Returns -1 if there is none.
    int Encode()
    {
        int intLevel = 0, floatLevel = 0, stackLevel = 0;
        while ((intLevel < NumIntLevels) && (IntsOf(intLevel) < ints))
        {
            intLevel++;
        }
        while ((floatLevel < NumFloatLevels) && (FloatsOf(floatLevel) < floats))
        {
            floatLevel++;
        }
        if (inPairs)
        {
            stackLevel = 3;
        }
        while ((stackLevel < NumStackLevels) && (StacksOf(stackLevel) < stackUnits))
        {
            stackLevel++;
        }
        if ((intLevel == NumIntLevels) || (floatLevel == NumFloatLevels) || (stackLevel == NumStackLevels))
        {
            return -1;
        }
        ints       = IntsOf(intLevel);
        floats     = FloatsOf(floatLevel);
        stackUnits = StacksOf(stackLevel);
        inPairs    = stackLevel > 2;
        if (!IsSupported())
        {
            return -1;
        }
        return ((intLevel * NumFloatLevels + floatLevel) * NumStackLevels + stackLevel) * NumResults + result;
    }
};
#endif // HOST_AMD64 && HOST_UNIX

#endif // _INTERPCALLSHAPES_H_
