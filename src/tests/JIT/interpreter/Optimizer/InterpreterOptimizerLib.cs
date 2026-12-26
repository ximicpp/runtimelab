// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;

// The methods of this assembly are compiled by the JIT while the test is interpreted, so they provide the expected
// results and calls between interpreted and compiled code.
public struct ThreeInts
{
    public int A, B, C;
    public ThreeInts(int a, int b, int c) { A = a; B = b; C = c; }
}

public struct ThreeBytes
{
    public byte A, B, C;
    public ThreeBytes(byte a, byte b, byte c) { A = a; B = b; C = c; }
}

// Interpreted because of its name
public static class InterpreterOptimizerInlinee
{
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string NameOfCaller() => new StackFrame(1).GetMethod().Name;

    // Returns the name of its caller if it is inlined, otherwise its own name
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static string Inlinee() => NameOfCaller() + "!";
}

public static class Compiled
{
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static ThreeInts GetThreeInts() => new ThreeInts(1, 2, 3);

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static ThreeBytes GetThreeBytes() => new ThreeBytes(1, 2, 3);

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int Call(Func<int, int> f, int x) => f(x);

    // Many values are alive during the calls, so that some of them are in registers that the callee has to preserve
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static double KeepValues(Func<int, int> f, int x, double d)
    {
        long a = x + 1, b = x * 3L, c = x ^ 5, e = x - 7, g = x | 9, h = x & 11;
        double i = d + 1, j = d * 3, k = d - 5, l = d / 4, m = d * d, n = -d;
        for (int count = 0; count < 3; count++)
        {
            int result = f(x);
            a += b ^ result; b += c; c += e; e += g; g += h; h += a;
            i += j * result; j += k; k += l; l += m; m += n; n += 0.5;
        }
        return a + b + c + e + g + h + i + j + k + l + m + n;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int SumOfCasts(double d) =>
        unchecked((sbyte)d * 16777213 + (byte)d * 65521 + (short)d * 251 + (ushort)d);

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int SumOfCasts(float f) =>
        unchecked((sbyte)f * 16777213 + (byte)f * 65521 + (short)f * 251 + (ushort)f);

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int SumOfAllCasts(float f, double d) =>
        unchecked((sbyte)f + (byte)f + (short)f + (ushort)f + (sbyte)d + (byte)d + (short)d + (ushort)d);

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static long SumOfWideCasts(double d) =>
        unchecked((int)d * 31L + (uint)d * 17L + (long)d * 13L + (long)(ulong)d);
}
