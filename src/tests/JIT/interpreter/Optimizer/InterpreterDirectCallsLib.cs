// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// The callees of InterpreterDirectCalls. The JIT compiles this assembly.

using System;
using System.Diagnostics;
using System.Runtime.CompilerServices;
using System.Threading;
using System.Threading.Tasks;

public enum SmallEnum : byte
{
    First,
    Last = 200
}

public struct CompiledCounter
{
    public int Count;
    public object Last;

    [MethodImpl(MethodImplOptions.NoInlining)]
    public int Add(int n, object last)
    {
        Count += n;
        Last = last;
        return Count;
    }
}

public struct One<T>
{
    public T Value;
}

public class CompiledBase
{
    public int Field = 1;

    [MethodImpl(MethodImplOptions.NoInlining)]
    public virtual int Virtual(int x) => x + Field;

    [MethodImpl(MethodImplOptions.NoInlining)]
    public int Instance(int x) => x * 2 + Field;

    // Like Compiled.Large, but it calls a method that an interpreted class can override
    public string CallsOverride(int x, int kind)
    {
        if (kind == 0)
        {
            x = x * 3 + 1;
        }
        else if (kind == 1)
        {
            x = x * 5 + 2;
        }
        else if (kind == 2)
        {
            x = x * 7 + 3;
        }
        string name = Compiled.CallerName();
        Field = OnCall(x);
        return name;
    }

    protected virtual int OnCall(int x) => x;
}

public class CompiledBase<T>
{
    public T Item;
    public int Field;

    // Like CompiledBase.CallsOverride, but in shared generic code
    public string CallsOverride(int x, int kind)
    {
        if (kind == 0)
        {
            x = x * 3 + 1;
        }
        else if (kind == 1)
        {
            x = x * 5 + 2;
        }
        else if (kind == 2)
        {
            x = x * 7 + 3;
        }
        string name = Compiled.CallerName();
        Field = OnCall(x);
        return name;
    }

    protected virtual int OnCall(int x) => x;
}

public class CompiledMiddle : CompiledBase<string>
{
    // The base class declares OnCall
    public string CallsInherited(int x, int kind)
    {
        if (kind == 0)
        {
            x = x * 3 + 1;
        }
        else if (kind == 1)
        {
            x = x * 5 + 2;
        }
        else if (kind == 2)
        {
            x = x * 7 + 3;
        }
        string name = Compiled.CallerName();
        Field = OnCall(x);
        return name;
    }
}

public struct CompiledStruct
{
    public int Field;

    // Small, but the method that it calls is not, and the only machine code of that method is the copy in this one
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public string CallsInlined(int x)
    {
        string name = Compiled.CallerName();
        Field += Inlined(x);
        return name;
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private static int Inlined(int x)
    {
        x = x * 3 + 1;
        x ^= x >> 5;
        x = x * 5 + 2;
        x ^= x >> 7;
        x = x * 7 + 3;
        x ^= x >> 9;
        return x * 11 + 4;
    }

    // Has the same number of instructions
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public string Small(int x)
    {
        string name = Compiled.CallerName();
        Field += (x * 3 + 1) ^ (x * 5 + 2) ^ x;
        return name;
    }
}

public static class Compiled
{
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int NoArguments() => ++s_calls;
    public static int s_calls;
    private static string s_name;

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static long Five(long a, int b, object c, ref int d, nuint e)
    {
        d += b;
        return a * 31 + b * 7 + (int)c + d + (long)e;
    }

    // One more than the instruction can pass
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static long Six(long a, int b, int c, int d, int e, int f) => a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6;

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static double Mixed(int a, double b, float c) => a + b * c;

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static string Small(sbyte a, byte b, short c, ushort d, bool e) => $"{(int)a} {(int)b} {(int)c} {(int)d} {e}";

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static string SmallMore(char a, SmallEnum b, uint c, ulong d) => $"{(int)a} {(int)b} {c} {d}";

    [MethodImpl(MethodImplOptions.NoInlining)] public static sbyte RetSByte(int x) => (sbyte)x;
    [MethodImpl(MethodImplOptions.NoInlining)] public static byte RetByte(int x) => (byte)x;
    [MethodImpl(MethodImplOptions.NoInlining)] public static short RetShort(int x) => (short)x;
    [MethodImpl(MethodImplOptions.NoInlining)] public static ushort RetUShort(int x) => (ushort)x;
    [MethodImpl(MethodImplOptions.NoInlining)] public static char RetChar(int x) => (char)x;
    [MethodImpl(MethodImplOptions.NoInlining)] public static bool RetBool(int x) => (x & 256) != 0;
    [MethodImpl(MethodImplOptions.NoInlining)] public static SmallEnum RetEnum(int x) => (SmallEnum)x;
    [MethodImpl(MethodImplOptions.NoInlining)] public static int RetInt(int x) => x;
    [MethodImpl(MethodImplOptions.NoInlining)] public static uint RetUInt(int x) => (uint)x;
    [MethodImpl(MethodImplOptions.NoInlining)] public static long RetLong(int x) => (long)x << 20;
    [MethodImpl(MethodImplOptions.NoInlining)] public static nint RetNInt(int x) => (nint)x;
    [MethodImpl(MethodImplOptions.NoInlining)] public static int ByteToInt(byte x) => x;
    [MethodImpl(MethodImplOptions.NoInlining)] public static object RetObject(object x) => x;
    [MethodImpl(MethodImplOptions.NoInlining)] public static ref int RetRef(int[] a, int i) => ref a[i];

    // Structs with one field can come back in the register of the field
    [MethodImpl(MethodImplOptions.NoInlining)] public static One<int> RetOneInt(int x) => new() { Value = x - 7 };
    [MethodImpl(MethodImplOptions.NoInlining)] public static One<float> RetOneFloat(int x) => new() { Value = x * 1.5f };
    [MethodImpl(MethodImplOptions.NoInlining)] public static One<double> RetOneDouble(int x) => new() { Value = x * 1.5 };
    [MethodImpl(MethodImplOptions.NoInlining)] public static One<object> RetOneObject(object x) => new() { Value = x };
    [MethodImpl(MethodImplOptions.NoInlining)] public static (object, int) RetTwo(object x, int y) => (x, y);
    [MethodImpl(MethodImplOptions.NoInlining)] public static (long, object, int) RetThree(object x, int y) => (y, x, -y);
    [MethodImpl(MethodImplOptions.NoInlining)] public static double RetDouble(int x) => x * 0.25;

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static void Increment(ref int x) => x++;

    // Shows how much of the native stack the callers use
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static unsafe nint StackAddress()
    {
        int local;
        return (nint)(&local);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int Throws(object o, int x)
    {
        if ((x & 3) == 1)
        {
            throw new InvalidOperationException(o.ToString() + x);
        }
        return x;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int DivideByZero(int x, int y) => x / y;

    // Nothing but this method refers to its argument when the GC runs
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int Collects(int[] a)
    {
        GC.Collect(0);
        int[] garbage = new int[a.Length];
        GC.Collect(0);
        return a[0] + a[^1] + garbage[0];
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static object Allocates(int x)
    {
        object result = new int[] { x };
        GC.Collect(0);
        return result;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int CallsBack(Func<int, int> f, int x) => f(x) + 1;

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static string NameOf<T>() => typeof(T).Name;

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static bool IsOf<T>(object o, int x) => (o is T) == ((x & 1) == 0);

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static string CallerName() => new StackTrace().GetFrame(1).GetMethod().Name;

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static void Spins(ref int stop)
    {
        while (Volatile.Read(ref stop) == 0)
        {
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static async Task<int> Async(int x)
    {
        await Task.Yield();
        return x + 1;
    }

    // More than 40 bytes of IL. The constant argument would make it worth inlining, if it had no machine code.
    public static string Large(int x, int kind)
    {
        if (kind == 0)
        {
            x = x * 3 + 1;
        }
        else if (kind == 1)
        {
            x = x * 5 + 2;
        }
        else if (kind == 2)
        {
            x = x * 7 + 3;
        }
        string name = CallerName();
        s_calls += x; // not a tail call
        return name;
    }

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static string LargeAggressive(int x, int kind)
    {
        if (kind == 0)
        {
            x = x * 3 + 1;
        }
        else if (kind == 1)
        {
            x = x * 5 + 2;
        }
        else if (kind == 2)
        {
            x = x * 7 + 3;
        }
        string name = CallerName();
        s_calls += x;
        return name;
    }

    // Large, but only because it checks its argument
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static string ChecksArgument(int x)
    {
        if (x < 0)
        {
            s_calls++;
            throw new ArgumentOutOfRangeException(nameof(x), x, "The number must not be negative");
        }
        string name = CallerName();
        s_name = name; // not a tail call
        return name;
    }

    // The machine code contains the other method, but the optimizer decides about that one again
    public static string ForwardsToChecksArgument(int x) => ChecksArgument(x);

    // The constructor is large, but the interpreter has one instruction for it
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static string ConvertsToSpan(int[] x)
    {
        _ = new Span<int>(x);
        string name = CallerName();
        s_name = name; // not a tail call
        return name;
    }

    // Large, but the checks need no code if T is a value type
    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    public static string ChecksForNull<T>(T x, T y, T z)
    {
        if (x == null)
        {
            x = y;
        }
        if (y == null)
        {
            y = x;
        }
        if (z == null)
        {
            ThrowInvalidArgument(nameof(z));
        }
        string name = CallerName();
        s_name = name;
        return name;
    }

    private static void ThrowInvalidArgument(string name) => throw new ArgumentException(null, name);

    // Like Large, but the delegate can be interpreted
    public static string CallsDelegate(Func<int, int> onCall, int x, int kind)
    {
        if (kind == 0)
        {
            x = x * 3 + 1;
        }
        else if (kind == 1)
        {
            x = x * 5 + 2;
        }
        else if (kind == 2)
        {
            x = x * 7 + 3;
        }
        string name = CallerName();
        s_calls += onCall(x);
        return name;
    }

    // 16 bytes of IL. Without the loop, methods of this size are always inlined.
    public static string Loop(int x)
    {
        string name;
        do
        {
            name = CallerName();
        } while ((x >>= 1) != 0);
        return name;
    }

    [MethodImpl(MethodImplOptions.NoInlining)] public static int Once0(int x) => x + 10;
    [MethodImpl(MethodImplOptions.NoInlining)] public static int Once1(int x) => x + 20;
}

public static class CompiledGeneric<T>
{
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static string Name(int x) => typeof(T).Name + x;
}
