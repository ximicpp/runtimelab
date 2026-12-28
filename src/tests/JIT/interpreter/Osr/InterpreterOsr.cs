// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// Methods that are called once and switch to optimized bytecode in the middle of a loop (on-stack replacement).

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Runtime.Intrinsics;
using System.Runtime.Loader;
using System.Threading;
using System.Threading.Tasks;
using Xunit;
using static System.Runtime.CompilerServices.MethodImplOptions;

public unsafe class InterpreterOsr
{
    // More than InterpTieringThreshold and InterpOSRLimit together
    private const int Count = 1000;

    // Each test ends with this: is the caller optimized, so that Switched has no frame of its own?
    [MethodImpl(AggressiveInlining)]
    private static bool Switched() => !HasFrame();

    [MethodImpl(NoInlining)]
    private static bool HasFrame() => new StackFrame(1).GetMethod().Name == nameof(Switched);

    // 2: a switch happens at a certain iteration, 1: when a background thread has compiled the new version. The loops are too
    // short for the default of InterpOSRLimit.
    private static readonly string s_mode = HasOptimizer() && Environment.GetEnvironmentVariable("DOTNET_InterpOSRLimit") == "100" ?
        Environment.GetEnvironmentVariable("DOTNET_InterpTieredCompilation") : null;

    private static bool HasOptimizer()
    {
        return !TestLibrary.CoreClrConfigurationDetection.IsAnyJitStress &&
            Environment.GetEnvironmentVariable("DOTNET_InterpOSR") != "0" &&
            HasLibrary("clrinterpreter") &&
            HasLibrary("clrjit_universal_interp_" + RuntimeInformation.ProcessArchitecture.ToString().ToLowerInvariant());
    }

    private static bool HasLibrary(string name)
    {
        name = OperatingSystem.IsWindows() ? name + ".dll" : OperatingSystem.IsMacOS() ? $"lib{name}.dylib" : $"lib{name}.so";
        return File.Exists(Path.Combine(Path.GetDirectoryName(typeof(object).Assembly.Location), name));
    }

    // The interpreter is a library that is missing if the runtime doesn't support it, as in most Release builds. If it is
    // there, but the JIT runs the tests in spite of the settings, they would pass without testing anything.
    [Fact]
    public static void InterpreterIsUsed()
    {
        if (!(Environment.GetEnvironmentVariable("DOTNET_InterpMode") is "1" or "3"))
        {
            return;
        }
        if (HasLibrary("clrinterpreter"))
        {
            Assert.True(IsInterpreted(), "The runtime ignores the settings for the interpreter");
        }
        else
        {
            Console.WriteLine("The runtime has no interpreter. The JIT runs these tests.");
        }
    }

    // The stack of the interpreter grows upwards, the native stack grows downwards
    [MethodImpl(NoInlining)]
    private static bool IsInterpreted()
    {
        int local;
        return IsBelow(&local);
    }

    [MethodImpl(NoInlining)]
    private static bool IsBelow(int* caller)
    {
        int local;
        return caller < &local;
    }

    private static void AssertSwitched(bool switched)
    {
        if (s_mode == "2")
        {
            Assert.True(switched, "The method did not switch to optimized bytecode");
        }
    }

    private static int s_int;
    private static object s_object;

    [MethodImpl(NoInlining)]
    private static void Use<T>(ref T value) { }

    [MethodImpl(NoInlining)]
    private static T Get<T>(T value) => value;

    [MethodImpl(NoInlining)]
    private static void Collect(int i)
    {
        if (i % 100 == 0)
        {
            // Moves objects
            s_object = new byte[100];
            GC.Collect();
        }
    }

    // ------------------------------------------------------------------------------------------------------------
    // Only precompiled code calls this method. With InterpLookahead, it is compiled before that.

    private static void LoopOfThread()
    {
        bool switched = false;
        for (int i = 0; i < Count; i++)
        {
            s_int += i;
            if (i == Count - 1)
            {
                switched = Switched();
            }
        }
        s_object = switched;
    }

    [Fact]
    public static void CalledByCompiledCode()
    {
        s_int = 0;
        Thread thread = new Thread(LoopOfThread);
        thread.Start();
        thread.Join();
        Assert.Equal(Count * (Count - 1) / 2, s_int);
        AssertSwitched((bool)s_object);
    }

    // ------------------------------------------------------------------------------------------------------------
    // Values of all types in locals and arguments

    [MethodImpl(NoInlining)]
    private static string AllTypes(sbyte a, ushort b, long c, double d, ref int e, string f, Vector128<int> g, (int, long, byte) h)
    {
        bool x0 = a < 0;
        byte x1 = (byte)b;
        short x2 = (short)b;
        char x3 = (char)(b + 1);
        int x4 = a;
        uint x5 = (uint)a;
        long x6 = c;
        float x7 = (float)d;
        double x8 = d;
        nint x9 = (nint)c;
        string x10 = f;
        Vector128<int> x11 = g;
        (int, long, byte) x12 = h;
        decimal x13 = 1.5m;
        int? x14 = null;
        bool switched = false;
        for (int i = 0; i < Count; i++)
        {
            x0 = !x0;
            x1 += 3;
            x2 -= 77;
            x3++;
            x4 = x4 * 3 + 1;
            x5 ^= (uint)x4;
            x6 += x5;
            x7 += 0.5f;
            x8 -= x7;
            x9 += (nint)x6;
            x11 += g;
            x12.Item2 += x12.Item3;
            x12.Item3 += 5;
            x13 += 0.25m;
            x14 = (x14 ?? 1) + 1;
            e += x1;
            a--;
            b += 9;
            if (i == Count - 1)
            {
                switched = Switched();
            }
        }
        AssertSwitched(switched);
        return FormattableString.Invariant($"{x0} {x1} {x2} {(int)x3} {x4} {x5} {x6} {x7} {x8} {x9} {x10} {x11} {x12} {x13} {x14} {a} {b} {c} {d} {e} {f} {g} {h}");
    }

    [Fact]
    public static void TypesOfLocals()
    {
        int e = 7;
        Assert.Equal(
            "True 54 -6730 5735 1857231917 2235891245 2341396945164 502.5 -252747.5 1198466933476890 text <1001, 2002, 3003, 4004> (4, 126033, 142) 251.50 1001 21 13734 70000000000 2.5 128371 text <1, 2, 3, 4> (4, 5, 6)",
            AllTypes(-3, 4734, 70000000000, 2.5, ref e, "text", Vector128.Create(1, 2, 3, 4), (4, 5, 6)));
    }

    // Unverified IL can store an int in a local of a small type. The first version of the bytecode doesn't truncate it.
    [Theory]
    [InlineData(typeof(bool), 0x12345601, 1)]
    [InlineData(typeof(byte), 0x123456ff, 0xff)]
    [InlineData(typeof(sbyte), 0x123456ff, -1)]
    [InlineData(typeof(short), 0x1234fffe, -2)]
    [InlineData(typeof(ushort), 0x1234fffe, 0xfffe)]
    [InlineData(typeof(char), 0x1234fffe, 0xfffe)]
    public static void SmallLocals(Type type, int stored, int expected)
    {
        DynamicMethod method = new("Small", typeof(int), new[] { typeof(int), typeof(int) }, typeof(InterpreterOsr));
        ILGenerator il = method.GetILGenerator();
        il.DeclareLocal(type);
        Label head = il.DefineLabel();
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Stloc_0);
        il.MarkLabel(head);
        il.Emit(OpCodes.Ldarg_1);
        il.Emit(OpCodes.Ldc_I4_1);
        il.Emit(OpCodes.Sub);
        il.Emit(OpCodes.Dup);
        il.Emit(OpCodes.Starg_S, (byte)1);
        il.Emit(OpCodes.Brtrue, head);
        il.Emit(OpCodes.Ldloc_0);
        il.Emit(OpCodes.Ret);
        Assert.Equal(expected, method.CreateDelegate<Func<int, int, int>>()(stored, Count));
    }

    // The loop starts at IL offset 0
    [Fact]
    public static void LoopAtStart()
    {
        DynamicMethod method = new("Start", typeof(int), new[] { typeof(int) }, typeof(InterpreterOsr));
        ILGenerator il = method.GetILGenerator();
        il.DeclareLocal(typeof(int));
        Label head = il.DefineLabel();
        il.MarkLabel(head);
        il.Emit(OpCodes.Ldloc_0);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Add);
        il.Emit(OpCodes.Stloc_0);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Ldc_I4_1);
        il.Emit(OpCodes.Sub);
        il.Emit(OpCodes.Starg_S, (byte)0);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Brtrue, head);
        il.Emit(OpCodes.Ldloc_0);
        il.Emit(OpCodes.Ret);
        Assert.Equal(Count * (Count + 1) / 2, method.CreateDelegate<Func<int, int>>()(Count));
    }

    private struct Large
    {
        public long A, B, C, D, E;
        public string F;
    }

    [MethodImpl(NoInlining)]
    private static Large ReturnBuffer(Large start, string text)
    {
        Large result = start;
        bool switched = false;
        for (int i = 0; i < Count; i++)
        {
            result.A += i;
            result.E = result.A - result.E;
            result.F = text;
            Collect(i);
            switched = Switched();
        }
        AssertSwitched(switched);
        return result;
    }

    [Fact]
    public static void StructResult()
    {
        Large result = ReturnBuffer(new Large { A = 1, B = 2, C = 3, D = 4, E = 5 }, Get("text"));
        Assert.Equal((499501, 2, 3, 4, 250005, "text"), (result.A, result.B, result.C, result.D, result.E, result.F));
    }

    private struct Sums
    {
        public long A, B, C, D, E, F;
    }

    [MethodImpl(NoInlining)]
    private static long Alternating(Sums s) => s.A - s.B + s.C - s.D + s.E - s.F;

    [MethodImpl(NoInlining)]
    private static Sums Next(Sums s, int i) => s with { A = s.B + i, B = s.C, C = s.A, F = s.F + 1 };

    // In the loop, a local gets the value of one that doesn't exist before the loop
    [Fact]
    public static void CopiesInLoop()
    {
        Sums current = new() { A = 1, B = 2, C = 3, D = 4, E = 5, F = 6 };
        bool switched = false;
        long sum = 0;
        for (int i = 0; i < Count; i++)
        {
            Sums next = Next(current, i);
            sum += next.A;
            current = next;
            switched = Switched();
        }
        AssertSwitched(switched);
        Assert.Equal((166835, 166170, 166501, 4, 5, 1006), (current.A, current.B, current.C, current.D, current.E, current.F));
        Assert.Equal(55724222, sum);
    }

    // Locals whose last use is the initialization of a struct
    [Fact]
    public static void LocalsBecomeFields()
    {
        long a = Get(1L), b = Get(2L), c = Get(3L);
        bool switched = false;
        for (int i = 0; i < Count; i++)
        {
            a += i;
            b ^= a;
            switched = Switched();
        }
        AssertSwitched(switched);
        Sums sums;
        sums.A = a;
        sums.B = b;
        sums.C = c;
        sums.D = Count;
        sums.E = 5;
        sums.F = 6;
        long expected = 2;
        for (int i = 0; i < Count; i++)
        {
            expected ^= 1 + i * (i + 1) / 2;
        }
        Assert.Equal(499501 - expected + 3 - Count + 5 - 6, Alternating(sums));
    }

    // ------------------------------------------------------------------------------------------------------------
    // References. Garbage collections before and after the switch move the objects.

    private struct WithReference
    {
        public int Before;
        public object Object;
        public string Text;
    }

    [Fact]
    public static void References()
    {
        int[] array = new int[3];
        ref int element = ref array[1];
        Span<int> span = array.AsSpan(1, 2);
        WithReference both = new() { Before = 5, Object = new object[] { "inner" }, Text = 12.ToString() };
        object dead = new int[10];
        s_int = dead.GetHashCode();
        object boxed = 0;
        bool switched = false;
        for (int i = 1; i <= Count; i++)
        {
            Collect(i);
            element += i;
            span[1] += i * 2;
            both.Before++;
            boxed = (int)boxed + 1;
            switched = Switched();
        }
        AssertSwitched(switched);
        Assert.Equal(new[] { 0, 500500, 1001000 }, array);
        Assert.Equal((1005, "inner", "12", 1000), (both.Before, ((object[])both.Object)[0], both.Text, (int)boxed));
    }

    [Fact]
    public static void DeadReferenceIsCollected()
    {
        object dead = Get(new object());
        WeakReference weak = new(dead);
        GC.KeepAlive(dead);
        bool switched = false;
        for (int i = 0; i < Count; i++)
        {
            switched = Switched();
        }
        AssertSwitched(switched);
        if (s_mode == "2")
        {
            GC.Collect();
            Assert.False(weak.IsAlive);
        }
    }

    private static object s_strong;

    [MethodImpl(NoInlining)]
    private static void CollectStrong(int i)
    {
        if (i >= Count)
        {
            s_strong = null;
            GC.Collect();
        }
    }

    // Two references of the last iteration are dead at the start of the loop. So they don't keep the object alive.
    [Fact]
    public static void ReferenceOfLastIterationIsCollected()
    {
        s_strong = new object();
        GCHandle weak = GCHandle.Alloc(s_strong, GCHandleType.Weak);
        int i = 0;
        for (;;)
        {
            CollectStrong(i);
            i++;
            object first = weak.Target;
            object second = weak.Target;
            if (first == null || second == null)
            {
                break;
            }
            if (i >= Count + 5)
            {
                break;
            }
            if (first != second)
            {
                i = 0;
            }
        }
        AssertSwitched(Switched());
        weak.Free();
        if (s_mode == "2")
        {
            Assert.Equal(Count + 1, i);
        }
    }

    // ------------------------------------------------------------------------------------------------------------
    // Locals that other code has the address of stay where they are

    private ref struct RefHolder
    {
        public ref int Value;
        public ref string Text;
    }

    [MethodImpl(NoInlining)]
    private static void Store(ref int value, ref string text, ref RefHolder holder)
    {
        holder.Value = ref Unsafe.AsRef<int>(Unsafe.AsPointer(ref value)); // both are locals of the caller
        holder.Text = ref Unsafe.AsRef<string>(Unsafe.AsPointer(ref text));
    }

    [MethodImpl(NoInlining)]
    private static void Change(RefHolder holder, int i)
    {
        holder.Value += i;
        holder.Text = i.ToString();
    }

    [Fact]
    public static void AddressTakenBeforeLoop()
    {
        int value = 1;
        string text = "";
        RefHolder holder = default;
        Store(ref value, ref text, ref holder);
        bool switched = false;
        for (int i = 0; i < Count; i++)
        {
            Change(holder, i);
            Collect(i);
            Assert.Equal(1 + i * (i + 1) / 2, value);
            Assert.Equal(i.ToString(), text);
            value = 1 + i * (i + 1) / 2;
            switched = Switched();
        }
        AssertSwitched(switched);
        Assert.Equal(499501, holder.Value);
        value = 3;
        Assert.Equal(3, holder.Value);
    }

    private static int* s_pointer;

    [MethodImpl(NoInlining)]
    private static void StoreThrough(int value) => *s_pointer = value;

    // A local that is only written after its address has been given away in front of the loop
    [Fact]
    public static void AddressInStatic()
    {
        int value = 0;
        s_pointer = &value;
        bool switched = false;
        int sum = 0;
        for (int i = 0; i < Count; i++)
        {
            StoreThrough(i);
            sum += value;
            value = -1;
            sum += *s_pointer;
            switched = Switched();
        }
        AssertSwitched(switched);
        Assert.Equal(499500 - Count, sum);
    }

    [MethodImpl(NoInlining)]
    private static int LoadThrough() => *s_pointer;

    // The write is the only thing in the loop that names the local
    [Fact]
    public static void WrittenForOthers()
    {
        int value = 0;
        s_pointer = &value;
        bool switched = false;
        int sum = 0;
        for (int i = 0; i < Count; i++)
        {
            value = i;
            sum += LoadThrough();
            switched = Switched();
        }
        AssertSwitched(switched);
        Assert.Equal(499500, sum);
    }

    // Nothing but the pointer refers to the local, and only the local refers to the object
    [Fact]
    public static void ReferenceThroughPointer()
    {
        string text = Get(1234).ToString();
        s_pointer = (int*)Unsafe.AsPointer(ref text);
        bool switched = false;
        int sum = 0;
        for (int i = 0; i < Count; i++)
        {
            Collect(i);
            sum += Unsafe.AsRef<string>(s_pointer).Length;
            switched = Switched();
        }
        AssertSwitched(switched);
        Assert.Equal(4 * Count, sum);
        Assert.Equal("1234", Unsafe.AsRef<string>(s_pointer));
    }

    [Fact]
    public static void PinnedLocals()
    {
        byte[] array = new byte[1000];
        int sum = 0;
        bool switched = false;
        fixed (byte* p = array)
        {
            nint address = (nint)p;
            for (int i = 0; i < Count; i++)
            {
                p[i]++;
                Collect(i);
                sum += p[i];
                switched = Switched() && address == (nint)Unsafe.AsPointer(ref array[0]);
            }
        }
        AssertSwitched(switched);
        Assert.Equal(Count, sum);
        Assert.True(IsPinnedUntilReturn(new byte[1000]));
    }

    // Nothing after the start of the loop refers to the pinned local
    [MethodImpl(NoInlining)]
    private static bool IsPinnedUntilReturn(byte[] array)
    {
        fixed (byte* p = array)
        {
            for (int i = 0; ; i++)
            {
                Collect(i);
                if (p != Unsafe.AsPointer(ref array[0]))
                {
                    return false;
                }
                if (i == Count)
                {
                    return true;
                }
            }
        }
    }

    // ------------------------------------------------------------------------------------------------------------
    // Exceptions

    [MethodImpl(NoInlining)]
    private static void ThrowIf(bool condition)
    {
        if (condition)
        {
            throw new InvalidOperationException();
        }
    }

    [Fact]
    public static void LoopInTry()
    {
        int sum = 0;
        int finallys = 0;
        bool switched = false;
        try
        {
            sum = 1;
            try
            {
                try
                {
                    for (int i = 0; ; i++)
                    {
                        sum += i;
                        switched = Switched();
                        ThrowIf(i == Count);
                    }
                }
                finally
                {
                    finallys += 1;
                    sum *= 2;
                }
            }
            catch (InvalidOperationException) when (sum == 500501) // runs before the finally
            {
                finallys += 10;
                sum += 3;
            }
            sum += 5;
        }
        finally
        {
            finallys += 100;
        }
        AssertSwitched(switched);
        Assert.Equal((1001010, 111), (sum, finallys));
    }

    [Fact]
    public static void RetryLoop()
    {
        int retries = 0;
        int finallys = 0;
        bool switched = false;
        while (true)
        {
            try
            {
                switched = Switched();
                ThrowIf(retries < Count);
                break;
            }
            catch (InvalidOperationException)
            {
                retries++;
                continue;
            }
            finally
            {
                finallys++;
            }
        }
        AssertSwitched(switched);
        Assert.Equal((Count, Count + 1), (retries, finallys));
    }

    [MethodImpl(NoInlining)]
    private static int LoopInHandlers(ref int finallys)
    {
        int sum = 0;
        try
        {
            ThrowIf(true);
        }
        catch (InvalidOperationException)
        {
            for (int i = 0; i < Count; i++)
            {
                sum += i;
            }
        }
        finally
        {
            for (int i = 0; i < Count; i++)
            {
                finallys++;
            }
        }
        for (int i = 0; i < Count; i++)
        {
            sum--;
        }
        AssertSwitched(Switched());
        return sum;
    }

    [Fact]
    public static void LoopsInHandlers()
    {
        int finallys = 0;
        Assert.Equal(498500, LoopInHandlers(ref finallys));
        Assert.Equal(Count, finallys);
    }

    // ------------------------------------------------------------------------------------------------------------
    // Shapes of loops

    [Fact]
    public static void NestedLoops()
    {
        long sum = 0;
        int calls = 0;
        bool switched = false;
        for (int i = 0; i < 30; i++)
        {
            int start = i;
            for (int j = 0; j < 40; j++)
            {
                for (int k = j; k < 40; k++)
                {
                    sum += start * k - j;
                    calls++;
                }
            }
            switched = Switched();
        }
        AssertSwitched(switched);
        Assert.Equal((8954400L, 24600), (sum, calls));
    }

    [Fact]
    public static void ConsecutiveLoops()
    {
        int a = 0, b = 0;
        for (int i = 0; i < Count; i++)
        {
            a += i;
        }
        bool first = Switched();
        for (int i = 0; i < Count; i++)
        {
            b += a - i;
        }
        AssertSwitched(first && Switched());
        Assert.Equal((499500, 499000500), (a, b));
    }

    [MethodImpl(NoInlining)]
    private static int Recursive(int depth, object o)
    {
        int sum = 0;
        for (int i = 0; i < 300; i++)
        {
            if ((i == 150) && (depth > 0))
            {
                sum += Recursive(depth - 1, new object());
            }
            sum += (o is not null) ? 1 : 0;
        }
        return sum;
    }

    // The first loops of the outer frames run in the first version, and their last ones in another one
    [Fact]
    public static void RecursiveFrames() => Assert.Equal(300 * 41, Recursive(40, new object()));

    [Fact]
    public static void BranchesIntoLoop()
    {
        DynamicMethod method = new("Two", typeof(int), new[] { typeof(int) }, typeof(InterpreterOsr));
        ILGenerator il = method.GetILGenerator();
        il.DeclareLocal(typeof(int));
        Label first = il.DefineLabel(), second = il.DefineLabel(), end = il.DefineLabel();
        // Two loop heads, and a branch from in front of the loops to the second
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Ldc_I4, 5000);
        il.Emit(OpCodes.Bgt, second);
        il.MarkLabel(first);
        il.Emit(OpCodes.Ldloc_0);
        il.Emit(OpCodes.Ldc_I4_1);
        il.Emit(OpCodes.Add);
        il.Emit(OpCodes.Stloc_0);
        il.MarkLabel(second);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Ldc_I4_1);
        il.Emit(OpCodes.Sub);
        il.Emit(OpCodes.Starg_S, (byte)0);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Brfalse, end);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Ldc_I4_3);
        il.Emit(OpCodes.Rem);
        il.Emit(OpCodes.Switch, new[] { first, second });
        il.Emit(OpCodes.Br, second);
        il.MarkLabel(end);
        il.Emit(OpCodes.Ldloc_0);
        il.Emit(OpCodes.Ret);
        Func<int, int> run = method.CreateDelegate<Func<int, int>>();
        Assert.Equal(1666, run(5001));
        Assert.Equal(1000, run(3000));
    }

    // ------------------------------------------------------------------------------------------------------------
    // Generic methods, "this", constructors

    private class Generic<T>
    {
        public int Total;

        [MethodImpl(NoInlining)]
        public string Instance<U>(T value, U other)
        {
            object last = null;
            bool switched = false;
            for (int i = 0; i < Count; i++)
            {
                last = (i % 2 == 0) ? new T[1] : new U[1];
                Total += ((Array)last).Length;
                Collect(i);
                switched = Switched();
            }
            AssertSwitched(switched);
            return $"{typeof(T).Name} {typeof(U).Name} {last.GetType().Name} {Total} {value} {other}";
        }

        [MethodImpl(NoInlining)]
        public string FromThis(T value)
        {
            T[] last = null;
            bool switched = false;
            for (int i = 0; i < Count; i++)
            {
                last = new T[i % 5];
                Total++;
                Collect(i);
                switched = Switched();
            }
            AssertSwitched(switched);
            return $"{last.GetType().Name} {Total} {value}";
        }

        [MethodImpl(NoInlining)]
        public static string Static(T value)
        {
            T[] last = null;
            bool switched = false;
            for (int i = 0; i < Count; i++)
            {
                last = new T[i % 5];
                Collect(i);
                switched = Switched();
            }
            AssertSwitched(switched);
            return $"{last.GetType().Name} {value}";
        }
    }

    [Fact]
    public static void GenericMethods()
    {
        Assert.Equal("String Object Object[] 1000 text 2", new Generic<string>().Instance("text", (object)2));
        Assert.Equal("Int32 String String[] 1000 1 text", new Generic<int>().Instance(1, "text"));
        Assert.Equal("Uri[] 1000 ", new Generic<Uri>().FromThis(null));
        Assert.Equal("Double[] 1000 1", new Generic<double>().FromThis(1));
        Assert.Equal("Version[] 1.2", Generic<Version>.Static(new Version(1, 2)));
        Assert.Equal("Byte[] 3", Generic<byte>.Static(3));
    }

    private struct Counter
    {
        public int Value;

        [MethodImpl(NoInlining)]
        public int Run()
        {
            bool switched = false;
            for (int i = 0; i < Count; i++)
            {
                Value += i;
                switched = Switched();
            }
            AssertSwitched(switched);
            return Value;
        }

        // Changes "this". There is no switch then, but the result must be right.
        [MethodImpl(NoInlining)]
        public int Replace()
        {
            for (int i = 0; i < Count; i++)
            {
                this = new Counter { Value = Value + 1 };
            }
            return Value;
        }
    }

    [Fact]
    public static void StructMethods()
    {
        Counter counter = new() { Value = 1 };
        Assert.Equal(499501, counter.Run());
        Assert.Equal(500501, counter.Replace());
        Assert.Equal(500501, counter.Value);
    }

    private static class Constructed
    {
        public static readonly int[] Squares = new int[Count];
        public static readonly int Last;
        public static readonly bool WasSwitched;
        public static int Sum;

        static Constructed()
        {
            for (int i = 0; i < Squares.Length; i++)
            {
                Squares[i] = i * i;
                Last = i;
                Sum += Last;
                WasSwitched = Switched();
            }
        }
    }

    // Static readonly fields are no constants while the class constructor runs
    [Fact]
    public static void ClassConstructor()
    {
        Assert.Equal(499500, Constructed.Sum);
        Assert.Equal((999, 998001), (Constructed.Last, Constructed.Squares[^1]));
        AssertSwitched(Constructed.WasSwitched);
    }

    // ------------------------------------------------------------------------------------------------------------
    // The memory of a localloc stays valid until the method returns, and is freed then

    [MethodImpl(NoInlining)]
    private static int LocallocInt(int size, ref bool switched)
    {
        int* p = stackalloc int[size];
        int sum = 0;
        for (int i = 0; i < Count; i++)
        {
            p[i % size] += i;
            if (i == Count - 1 && !Unsafe.IsNullRef(ref switched))
            {
                switched = Switched();
            }
        }
        for (int i = 0; i < size; i++)
        {
            sum += p[i];
        }
        return sum;
    }

    [MethodImpl(NoInlining)]
    private static string LocallocReference(int size)
    {
        Span<char> text = stackalloc char[size];
        for (int i = 0; i < Count; i++)
        {
            text[i % size] = (char)('a' + i % 26);
        }
        return text.ToString();
    }

    [MethodImpl(NoInlining)]
    private static (long, long, object) LocallocStruct(int size)
    {
        long* p = stackalloc long[size];
        for (int i = 0; i < Count; i++)
        {
            p[i % size] = i;
        }
        return (p[0], p[size - 1], "text");
    }

    [MethodImpl(NoInlining)]
    private static short LocallocShort(int size)
    {
        short* p = stackalloc short[size];
        for (int i = 0; i < Count; i++)
        {
            p[i % size]--;
        }
        return p[size - 1];
    }

    // The optimizer makes a local of such a small localloc, but the first version has allocated memory
    [MethodImpl(NoInlining)]
    private static long LocallocConstant()
    {
        long* p = stackalloc long[4];
        for (int i = 0; i < Count; i++)
        {
            p[i % 4] += i;
        }
        return p[0] - p[3];
    }

    // Each iteration gets memory of its own
    [MethodImpl(NoInlining)]
    private static void LocallocInLoop(int size, int[] result)
    {
        int* previous = null;
        for (int i = 0; i < Count; i++)
        {
            int* p = stackalloc int[size];
            p[0] = i;
            p[size - 1] = (previous == null) ? 0 : previous[0] + previous[size - 1];
            previous = p;
        }
        result[0] = previous[size - 1];
    }

    // The last iteration that uses this index
    private static int Last(int index, int size) => (index < Count) ? (Count - 1 - index) / size * size + index : 0;

    private static void AllLocallocs()
    {
        for (int size = 30; size <= 30000; size *= 10)
        {
            bool switched = false;
            Assert.Equal(499500, LocallocInt(size, ref switched));
            AssertSwitched(switched);
            Assert.Equal('a' + Last(7, size) % 26, LocallocReference(size)[7]);
            Assert.Equal((Last(0, size), Last(size - 1, size), "text"), LocallocStruct(size));
            Assert.Equal(-(Count / size), LocallocShort(size));
        }
        Assert.Equal(-750, LocallocConstant());
        int[] result = new int[1];
        LocallocInLoop(100, result);
        Assert.Equal(498501, result[0]);
    }

    // A Checked runtime checks at the end of a thread that all of the memory has been freed. So each of these methods is
    // the last one that its thread runs. This has to be its first call, because later ones don't need a switch.
    [Fact]
    public static void Localloc()
    {
        RunThread(() => LocallocInt(100, ref Unsafe.NullRef<bool>()));
        RunThread(() => LocallocReference(100));
        RunThread(() => LocallocStruct(100));
        RunThread(() => LocallocShort(100));
        RunThread(() => LocallocConstant());
        RunThread(() => LocallocInLoop(100, new int[1]));
        AllLocallocs();

        static void RunThread(ThreadStart start)
        {
            Thread thread = new(start);
            thread.Start();
            thread.Join();
        }
    }

    // ------------------------------------------------------------------------------------------------------------
    // Runtime async methods. The frame of the first version can be a resumed one, and the new version suspends and resumes
    // on its own. Only the first call of a method switches, so the methods are called with different types T.

    private static readonly AsyncLocal<int> s_asyncLocal = new AsyncLocal<int>();

    // Suspends in every `interval`-th iteration
    private static async Task<string> AwaitInLoop<T>(int count, long start, string text, int interval)
    {
        long sum = start;
        double half = 0.5;
        short small = -1;
        (int Number, string Text) pair = (1, "p");
        for (int i = 0; i < count; i++)
        {
            sum += i;
            half += 0.5;
            small = (short)(small * 3 + i);
            pair.Number++;
            if (i % interval == interval - 1)
            {
                await Task.Yield();
                pair.Text = text;
                text = "t" + pair.Number;
                count--;
            }
        }
        AssertSwitched(Switched());
        return $"{sum} {half} {small} {pair.Number} {pair.Text} {text} {count}";
    }

    // The first version has been resumed before the loop, the second one suspends after it
    private static async Task<string> AwaitAroundLoop(int count, string text)
    {
        await Task.Yield();
        object number = Get(count);
        int sum = 0;
        for (int i = 0; i < (int)number; i++)
        {
            sum += i ^ text.Length;
            Collect(i);
        }
        AssertSwitched(Switched());
        await Task.Yield();
        Collect(0);
        text += sum;
        AssertSwitched(Switched());
        for (int i = 0; i < (int)number; i++)
        {
            sum += await Later(i);
        }
        return text + " " + sum;
    }

    [MethodImpl(NoInlining)]
    private static async Task<int> Later(int i)
    {
        if (i % 200 == 0)
        {
            await Task.Yield();
        }
        return i;
    }

    private static async Task<int> AwaitInHandlers(int count, List<string> messages)
    {
        int sum = 0;
        for (int i = 0; i < count; i++)
        {
            try
            {
                sum += i;
                if (i % 300 == 299)
                {
                    await Task.Yield();
                    throw new InvalidOperationException("e" + i);
                }
            }
            catch (InvalidOperationException e)
            {
                await Task.Yield();
                messages.Add(e.Message);
            }
            finally
            {
                if (i % 400 == 0)
                {
                    await Task.Yield();
                }
                sum++;
            }
        }
        AssertSwitched(Switched());
        return sum;
    }

    // The new version starts in two protected regions
    private static async Task<string> AwaitInTry<T>(int count, bool fails)
    {
        int sum = 0, finallys = 0;
        string message = "none";
        try
        {
            try
            {
                for (int i = 0; i < count; i++)
                {
                    sum += i;
                    if (i % 300 == 0)
                    {
                        await Task.Yield();
                    }
                }
                AssertSwitched(Switched());
                if (fails)
                {
                    throw new InvalidOperationException("after the loop");
                }
            }
            finally
            {
                await Task.Yield();
                finallys++;
            }
        }
        catch (InvalidOperationException e) when (sum > 0)
        {
            message = e.Message;
        }
        return $"{message} {sum} {finallys}";
    }

    // The caller gets its own value back, but a resumed method has no caller. The method suspends once, at most.
    private static async Task<int> ChangesContext<T>(int count, int suspendAt, bool fails)
    {
        int wrong = 0;
        for (int i = 0; i < count; i++)
        {
            s_asyncLocal.Value = i;
            if (i == suspendAt)
            {
                await Task.Yield();
            }
            wrong += s_asyncLocal.Value == i ? 0 : 1;
        }
        AssertSwitched(Switched());
        return fails ? throw new InvalidOperationException("wrong: " + wrong) : wrong;
    }

    private struct AsyncStruct<T>
    {
        public T Value;
        public int Calls;

        public async Task<T> Swap(T other, int count)
        {
            T value = Value;
            for (int i = 0; i < count; i++)
            {
                (value, other) = (other, value);
                Calls++;
                if (i % 250 == 0)
                {
                    await Task.Yield();
                }
            }
            AssertSwitched(Switched());
            return Calls == count ? value : default;
        }
    }

    private static void CheckAwaitInLoop<T>(int interval)
    {
        // The same without a switch
        long sum = 5;
        double half = 0.5;
        short small = -1;
        int number = 1, count = 2 * Count;
        string first = "p", second = "s";
        for (int i = 0; i < count; i++)
        {
            (sum, half, small, number) = Next(i, sum, half, small, number);
            if (i % interval == interval - 1)
            {
                (first, second) = (second, "t" + number);
                count--;
            }
        }
        Assert.Equal($"{sum} {half} {small} {number} {first} {second} {count}", AwaitInLoop<T>(2 * Count, 5, "s", interval).Result);
    }

    private static void CheckChangesContext<T>(int suspendAt, bool fails)
    {
        s_asyncLocal.Value = 42;
        Task<int> task = ChangesContext<T>(Count, suspendAt, fails);
        Assert.Equal(42, s_asyncLocal.Value);
        if (fails)
        {
            Assert.Equal("wrong: 0", Assert.Throws<InvalidOperationException>(() => task.GetAwaiter().GetResult()).Message);
        }
        else
        {
            Assert.Equal(0, task.Result);
        }
        Assert.Equal(42, s_asyncLocal.Value);
    }

    [Fact]
    public static void AsyncMethods()
    {
        CheckAwaitInLoop<sbyte>(1);
        CheckAwaitInLoop<short>(7);
        CheckAwaitInLoop<int>(Count / 2);
        CheckAwaitInLoop<long>(4 * Count);

        Assert.Equal("abc499500 999000", AwaitAroundLoop(Count, "abc").Result);

        List<string> messages = new List<string>();
        Assert.Equal(499500 + Count, AwaitInHandlers(Count, messages).Result);
        Assert.Equal(new[] { "e299", "e599", "e899" }, messages);

        Assert.Equal("none 499500 1", AwaitInTry<int>(Count, false).Result);
        Assert.Equal("after the loop 499500 1", AwaitInTry<long>(Count, true).Result);

        // The first version suspends, the new version suspends, no version does
        CheckChangesContext<sbyte>(10, false);
        CheckChangesContext<byte>(10, true);
        CheckChangesContext<short>(Count - 10, false);
        CheckChangesContext<ushort>(Count - 10, true);
        CheckChangesContext<int>(-1, false);
        CheckChangesContext<uint>(-1, true);

        Assert.Equal("b", new AsyncStruct<string> { Value = "a" }.Swap("b", Count + 1).Result);
        Assert.Equal((2, 1.5, "a"), new AsyncStruct<(int, double, string)> { Value = (2, 1.5, "a") }.Swap((3, 2.5, "b"), Count).Result);
    }

    [MethodImpl(NoInlining)]
    private static (long, double, short, int) Next(int i, long sum, double half, short small, int number)
    {
        return (sum + i, half + 0.5, (short)(small * 3 + i), number + 1);
    }

    // ------------------------------------------------------------------------------------------------------------
    // Methods that don't switch, but have loops

    [MethodImpl(Synchronized | NoInlining)]
    private static int Locked()
    {
        int sum = 0;
        for (int i = 0; i < Count; i++)
        {
            sum += Monitor.IsEntered(typeof(InterpreterOsr)) ? i : -1;
        }
        return sum;
    }

    public class Node
    {
        public int Value;
    }

    // int Sum(Node other, int count)
    // {
    //     this = other;
    //     int sum = 0;
    //     do { sum += this.Value; } while (--count != 0);
    //     return sum;
    // }
    private static Func<Node, int, int> ChangesThis()
    {
        AssemblyBuilder assembly = AssemblyBuilder.DefineDynamicAssembly(new AssemblyName("ChangesThis"), AssemblyBuilderAccess.Run);
        TypeBuilder type = assembly.DefineDynamicModule("ChangesThis").DefineType("ChangesThis", TypeAttributes.Public, typeof(Node));
        MethodBuilder method = type.DefineMethod("Sum", MethodAttributes.Public, typeof(int), new[] { typeof(Node), typeof(int) });
        ILGenerator il = method.GetILGenerator();
        il.DeclareLocal(typeof(int));
        Label loop = il.DefineLabel();
        il.Emit(OpCodes.Ldarg_1);
        il.Emit(OpCodes.Starg_S, (byte)0);
        il.MarkLabel(loop);
        il.Emit(OpCodes.Ldloc_0);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Ldfld, typeof(Node).GetField("Value"));
        il.Emit(OpCodes.Add);
        il.Emit(OpCodes.Stloc_0);
        il.Emit(OpCodes.Ldarg_2);
        il.Emit(OpCodes.Ldc_I4_1);
        il.Emit(OpCodes.Sub);
        il.Emit(OpCodes.Starg_S, (byte)2);
        il.Emit(OpCodes.Ldarg_2);
        il.Emit(OpCodes.Brtrue, loop);
        il.Emit(OpCodes.Ldloc_0);
        il.Emit(OpCodes.Ret);
        object instance = Activator.CreateInstance(type.CreateType());
        ((Node)instance).Value = 1000000;
        return instance.GetType().GetMethod("Sum").CreateDelegate<Func<Node, int, int>>(instance);
    }

    // The sum stays on the IL stack
    private static Func<int, int> LoopWithStack()
    {
        DynamicMethod method = new("Stack", typeof(int), new[] { typeof(int) }, typeof(InterpreterOsr));
        ILGenerator il = method.GetILGenerator();
        Label loop = il.DefineLabel();
        il.Emit(OpCodes.Ldc_I4_7);
        il.MarkLabel(loop);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Add);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Ldc_I4_1);
        il.Emit(OpCodes.Sub);
        il.Emit(OpCodes.Starg_S, (byte)0);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Brtrue, loop);
        il.Emit(OpCodes.Ret);
        return method.CreateDelegate<Func<int, int>>();
    }

    // `unbox` of a nullable type returns the address of a temporary in the frame. A local keeps it in the loop.
    private static Func<object, int, int> LoopWithUnboxedNullable()
    {
        DynamicMethod method = new("Nullable", typeof(int), new[] { typeof(object), typeof(int) }, typeof(InterpreterOsr));
        ILGenerator il = method.GetILGenerator();
        Label loop = il.DefineLabel();
        il.DeclareLocal(typeof(KeyValuePair<string, int>?).MakeByRefType());
        il.DeclareLocal(typeof(KeyValuePair<string, int>));
        il.DeclareLocal(typeof(int));
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Unbox, typeof(KeyValuePair<string, int>?));
        il.Emit(OpCodes.Stloc_0);
        il.MarkLabel(loop);
        il.Emit(OpCodes.Ldloc_0);
        il.Emit(OpCodes.Call, typeof(KeyValuePair<string, int>?).GetMethod("GetValueOrDefault", Type.EmptyTypes));
        il.Emit(OpCodes.Stloc_1);
        il.Emit(OpCodes.Ldloca_S, (byte)1);
        il.Emit(OpCodes.Ldloc_2);
        il.Emit(OpCodes.Call, typeof(InterpreterOsr).GetMethod(nameof(AddPair), BindingFlags.NonPublic | BindingFlags.Static));
        il.Emit(OpCodes.Stloc_2);
        il.Emit(OpCodes.Ldarg_1);
        il.Emit(OpCodes.Ldc_I4_1);
        il.Emit(OpCodes.Sub);
        il.Emit(OpCodes.Starg_S, (byte)1);
        il.Emit(OpCodes.Ldarg_1);
        il.Emit(OpCodes.Brtrue, loop);
        il.Emit(OpCodes.Ldloc_2);
        il.Emit(OpCodes.Ret);
        return method.CreateDelegate<Func<object, int, int>>();
    }

    [MethodImpl(NoInlining)]
    private static int AddPair(ref KeyValuePair<string, int> pair, int sum)
    {
        if (sum % 700 == 0)
        {
            GC.Collect();
        }
        return sum + pair.Key.Length + pair.Value;
    }

    // IsKnownConstant is false in the first version and true in the optimized one. Only the branch for `true` uses the
    // string after the start of the loop, so it is dead there in the first version.
    private static Func<int, int> LoopWithKnownConstant()
    {
        DynamicMethod method = new("KnownConstant", typeof(int), new[] { typeof(int) }, typeof(InterpreterOsr).Module, skipVisibility: true);
        MethodInfo isKnownConstant = typeof(RuntimeHelpers).GetMethods(BindingFlags.NonPublic | BindingFlags.Static)
            .Single(m => m.Name == "IsKnownConstant" && m.IsGenericMethodDefinition).MakeGenericMethod(typeof(int));
        MethodInfo lengthAfterGC = typeof(InterpreterOsr).GetMethod(nameof(LengthAfterGC), BindingFlags.NonPublic | BindingFlags.Static);
        ILGenerator il = method.GetILGenerator();
        Label loop = il.DefineLabel();
        Label skip = il.DefineLabel();
        il.DeclareLocal(typeof(string));
        il.DeclareLocal(typeof(int));
        il.DeclareLocal(typeof(int));
        il.Emit(OpCodes.Ldc_I4_S, (byte)'a');
        il.Emit(OpCodes.Ldc_I4_3);
        il.Emit(OpCodes.Newobj, typeof(string).GetConstructor(new[] { typeof(char), typeof(int) }));
        il.Emit(OpCodes.Stloc_0);
        il.Emit(OpCodes.Ldloc_0);
        il.Emit(OpCodes.Ldc_I4_0);
        il.Emit(OpCodes.Call, lengthAfterGC);
        il.Emit(OpCodes.Stloc_1);
        il.MarkLabel(loop);
        il.Emit(OpCodes.Ldstr, "");
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Call, lengthAfterGC);
        il.Emit(OpCodes.Pop);
        il.Emit(OpCodes.Ldc_I4_5);
        il.Emit(OpCodes.Stloc_2);
        il.Emit(OpCodes.Ldloc_2);
        il.Emit(OpCodes.Call, isKnownConstant);
        il.Emit(OpCodes.Brfalse, skip);
        il.Emit(OpCodes.Ldloc_0);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Call, lengthAfterGC);
        il.Emit(OpCodes.Stloc_1);
        il.MarkLabel(skip);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Ldc_I4_1);
        il.Emit(OpCodes.Sub);
        il.Emit(OpCodes.Starg_S, (byte)0);
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Brtrue, loop);
        il.Emit(OpCodes.Ldloc_1);
        il.Emit(OpCodes.Ret);
        return method.CreateDelegate<Func<int, int>>();
    }

    [MethodImpl(NoInlining)]
    private static int LengthAfterGC(string s, int i)
    {
        if (i % 100 == 50)
        {
            GC.Collect();
        }
        return s.Length;
    }

    [Fact]
    public static void MethodsWithoutSwitch()
    {
        Assert.Equal(499500, Locked());
        Assert.False(Monitor.IsEntered(typeof(InterpreterOsr)));
        Assert.Equal(3 * Count, ChangesThis()(new Node { Value = 3 }, Count));
        Assert.Equal(500507, LoopWithStack()(Count));
        Assert.Equal(3, LoopWithKnownConstant()(Count));
        Assert.Equal(7 * Count, LoopWithUnboxedNullable()(new KeyValuePair<string, int>(new string('a', 3), 4), Count));
    }

    // ------------------------------------------------------------------------------------------------------------
    // Several threads in the loop of one method, collectible assemblies

    [MethodImpl(NoInlining)]
    private static long Shared(int id, int[] ready)
    {
        long sum = id;
        object o = new int[1] { id };
        for (int i = 0; i < 20 * Count; i++)
        {
            sum += i ^ ((int[])o)[0];
            if (i == 10)
            {
                Interlocked.Increment(ref ready[0]);
                SpinWait.SpinUntil(() => ready[0] == ready.Length);
            }
        }
        return sum;
    }

    [Fact]
    public static void SeveralThreads()
    {
        int[] ready = new int[4];
        long[] results = new long[4];
        Thread[] threads = new Thread[4];
        for (int t = 0; t < threads.Length; t++)
        {
            int id = t;
            threads[t] = new Thread(() => results[id] = Shared(id, ready));
            threads[t].Start();
        }
        for (int t = 0; t < threads.Length; t++)
        {
            threads[t].Join();
        }
        for (int t = 0; t < threads.Length; t++)
        {
            long expected = t;
            for (int i = 0; i < 20 * Count; i++)
            {
                expected += i ^ t;
            }
            Assert.Equal(expected, results[t]);
        }
    }

    // Also with a background thread, a loop gets optimized at some time
    [Fact]
    public static void SwitchesSometime()
    {
        if (s_mode != null)
        {
            Stopwatch stopwatch = Stopwatch.StartNew();
            while (!Switched())
            {
                Assert.True(stopwatch.Elapsed.TotalMinutes < 2);
            }
        }
    }

    [MethodImpl(NoInlining)]
    private static WeakReference RunCollectible()
    {
        AssemblyLoadContext context = new("osr", isCollectible: true);
        Assembly assembly = context.LoadFromAssemblyPath(typeof(InterpreterOsr).Assembly.Location);
        MethodInfo method = assembly.GetType(nameof(InterpreterOsr)).GetMethod(nameof(Recursive), BindingFlags.NonPublic | BindingFlags.Static);
        Assert.Equal(300 * 11, method.Invoke(null, new object[] { 10, new object() }));
        context.Unload();
        return new WeakReference(context);
    }

    [Fact]
    public static void Unload()
    {
        WeakReference context = RunCollectible();
        for (int i = 0; context.IsAlive && (i < 100); i++)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
        }
        Assert.False(context.IsAlive);
    }
}
