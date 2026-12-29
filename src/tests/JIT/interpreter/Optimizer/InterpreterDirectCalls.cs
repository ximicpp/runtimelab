// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using System.Threading;
using System.Threading.Tasks;
using Xunit;

// Optimized bytecode calls a method that has machine code directly if up to five integers or references are passed.
public unsafe class InterpreterDirectCalls
{
    // Methods are optimized after a few calls (see the project), and the JIT replaces the code of the callees after 30.
    private const int Calls = 120;

    private static void Repeat(Action<int> action)
    {
        for (int i = 0; i < Calls; i++)
        {
            action(i);
            if (i == 60)
            {
                Thread.Sleep(150);
            }
        }
    }

    // The interpreter is a library that is missing if the runtime doesn't support it, as in most Release builds. If it is
    // there, but the JIT runs the tests in spite of the settings, they would pass without testing anything.
    [Fact]
    public static void InterpreterIsUsed()
    {
        if (!((Environment.GetEnvironmentVariable("DOTNET_InterpMode") is "1" or "3") ||
            !string.IsNullOrEmpty(Environment.GetEnvironmentVariable("DOTNET_Interpreter"))))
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
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static bool IsInterpreted()
    {
        int local;
        return IsBelow(&local);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static bool IsBelow(int* caller)
    {
        int local;
        return caller < &local;
    }

    private static bool HasLibrary(string name)
    {
        name = OperatingSystem.IsWindows() ? name + ".dll" : OperatingSystem.IsMacOS() ? $"lib{name}.dylib" : $"lib{name}.so";
        return File.Exists(Path.Combine(Path.GetDirectoryName(typeof(object).Assembly.Location), name));
    }

    [Fact]
    public static void Arguments() => Repeat(CheckArguments);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void CheckArguments(int i)
    {
        int d = i;
        object boxed = i + 5;
        Assert.Equal(Compiled.s_calls + 1, Compiled.NoArguments());
        Assert.Equal((long)i * 31 + 100 * 7 + (i + 5) + (i + 100) + uint.MaxValue,
            Compiled.Five(i, 100, boxed, ref d, uint.MaxValue));
        Assert.Equal(i + 100, d);
        Assert.Equal(-1L + i * 2 + 6 + 8 + 10 + 12, Compiled.Six(-1, i, 2, 2, 2, 2));
        Assert.Equal(i + 2.5 * 2, Compiled.Mixed(i, 2.5, 2f));
        // An int32 for a parameter of type native int
        Assert.Equal(-7L * 31 + 7 + (i + 5) + d + 1 + i, Compiled.Five(-7, 1, boxed, ref d, (nuint)i));
    }

    [Fact]
    public static void SmallArguments() => Repeat(CheckSmallArguments);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void CheckSmallArguments(int i)
    {
        int x = i * 0x01234567;
        string expected = $"{(int)(sbyte)x} {(int)(byte)x} {(int)(short)x} {(int)(ushort)x} {(x & 4) != 0}";
        Assert.Equal(expected, Compiled.Small((sbyte)x, (byte)x, (short)x, (ushort)x, (x & 4) != 0));
        Assert.Equal("-128 255 -1 65535 True", Compiled.Small(sbyte.MinValue, byte.MaxValue, -1, ushort.MaxValue, true));
        Assert.Equal($"{(int)(char)x} {(int)(byte)x} {(uint)x} {(ulong)x}", Compiled.SmallMore((char)x, (SmallEnum)x, (uint)x, (ulong)x));
    }

    [Fact]
    public static void Results() => Repeat(CheckResults);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void CheckResults(int i)
    {
        int x = i * 0x01234567;
        long sum = 0;
        sum = sum * 3 + Compiled.RetSByte(x);
        sum = sum * 3 + Compiled.RetByte(x);
        sum = sum * 3 + Compiled.RetShort(x);
        sum = sum * 3 + Compiled.RetUShort(x);
        sum = sum * 3 + Compiled.RetChar(x);
        sum = sum * 3 + (Compiled.RetBool(x) ? 1 : 0);
        sum = sum * 3 + (int)Compiled.RetEnum(x);
        sum = sum * 3 + Compiled.RetUInt(x);
        sum = sum * 3 + Compiled.RetLong(x);
        sum = sum * 3 + Compiled.RetNInt(x);
        long expected = 0;
        expected = expected * 3 + (sbyte)x;
        expected = expected * 3 + (byte)x;
        expected = expected * 3 + (short)x;
        expected = expected * 3 + (ushort)x;
        expected = expected * 3 + (char)x;
        expected = expected * 3 + (((x & 256) != 0) ? 1 : 0);
        expected = expected * 3 + (byte)x;
        expected = expected * 3 + (uint)x;
        expected = expected * 3 + ((long)x << 20);
        expected = expected * 3 + x;
        Assert.Equal(expected, sum);

        int[] array = { 1, 2, 3 };
        Assert.Same(array, Compiled.RetObject(array));
        Compiled.RetRef(array, i % 3) += i;
        Assert.Equal(i % 3 + 1 + i, array[i % 3]);
    }

    [Fact]
    public static void StructResults() => Repeat(CheckStructResults);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void CheckStructResults(int i)
    {
        object o = i;
        Assert.Equal(i - 7, Compiled.RetOneInt(i).Value);
        Assert.Equal(i * 1.5f, Compiled.RetOneFloat(i).Value);
        Assert.Equal(i * 1.5, Compiled.RetOneDouble(i).Value);
        Assert.Same(o, Compiled.RetOneObject(o).Value);

        // Nobody uses these results
        Compiled.RetOneInt(i);
        Compiled.RetOneFloat(i);
        Compiled.RetOneDouble(i);
        Compiled.RetOneObject(o);
        Compiled.RetTwo(o, i);
        Compiled.RetThree(o, i);
        Compiled.RetDouble(i);
        Compiled.RetSByte(i);
        Compiled.RetObject(o);
        Assert.Equal(i, (int)o);
        Assert.Equal((o, i), Compiled.RetTwo(o, i));
        Assert.Equal((i, o, -i), Compiled.RetThree(o, i));
    }

    // The runtime generates these methods, or replaces a constructor with another method
    [Fact]
    public static void ArraysAndStrings() => Repeat(CheckArraysAndStrings);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void CheckArraysAndStrings(int i)
    {
        int[,] integers = new int[4, 5];
        integers[i % 4, i % 5] = i;
        Assert.Equal(i, integers[i % 4, i % 5]);
        ref int element = ref integers[1, 2];
        element = -i;
        Assert.Equal(-i, integers[1, 2]);
        object[,,] objects = new object[2, 2, 2];
        objects[1, 0, i % 2] = integers;
        Assert.Same(integers, objects[1, 0, i % 2]);
        byte[,] bytes = new byte[3, 3];
        bytes[1, 1] = (byte)i;
        bytes[1, 2] = 255;
        Assert.Equal(i, bytes[1, 1]);
        Assert.Throws<IndexOutOfRangeException>(() => integers[i % 4, 5 + i] = 1);

        char[] characters = { 'a', 'b', (char)('c' + i % 20) };
        Assert.Equal("ab" + characters[2], new string(characters));
        Assert.Equal("b", new string(characters, 1, 1));
        Assert.Equal(i, new string('x', i).Length);
    }

    [Fact]
    public static void NullReferences() => Repeat(i =>
    {
        for (int k = 0; k < 6; k++)
        {
            Assert.True(ThrowsForNull(k, i));
        }
    });

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static bool ThrowsForNull(int k, int i)
    {
        try
        {
            switch (k)
            {
                case 0: Interlocked.Exchange(ref Unsafe.NullRef<object>(), "a"); break;
                case 1: Interlocked.CompareExchange(ref Unsafe.NullRef<object>(), "a", "b"); break;
                case 2: Interlocked.CompareExchange(ref Unsafe.NullRef<long>(), i, 2); break;
                case 3: Interlocked.Exchange(ref Unsafe.NullRef<byte>(), (byte)i); break;
                case 4: Compiled.Increment(ref Unsafe.NullRef<int>()); break;
                case 5: ((int[,])null)[1, i] = 5; break;
            }
            return false;
        }
        catch (NullReferenceException e)
        {
            return e.StackTrace.Contains(nameof(ThrowsForNull));
        }
    }

    [Fact]
    public static void Exceptions() => Repeat(i => Assert.Equal(ExpectedExceptions(i), CheckExceptions(i, 5)));

    private static int ExpectedExceptions(int i)
    {
        int result = ((i & 3) == 1) ? 100 + i + i.ToString().Length : i;
        result += (i % 5 == 0) ? 1000 : 5 / (i % 5);
        return result + 10000;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int CheckExceptions(int i, int five)
    {
        int result = 0;
        string text = "a";
        try
        {
            result = Compiled.Throws(text, i);
        }
        catch (InvalidOperationException e) when (Compiled.RetObject(e.Message) == (object)e.Message)
        {
            // The locals still have their values
            result = 100 + i + e.Message.Length - text.Length;
        }
        try
        {
            result += Compiled.DivideByZero(five, i % 5);
        }
        catch (DivideByZeroException)
        {
            result += Compiled.RetByte(-24) == 232 ? 1000 : 0;
        }
        finally
        {
            result += Compiled.RetUShort(65536 + 10000);
        }
        return result;
    }

    [Fact]
    public static void NullThis() => Repeat(CheckNullThis);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void CheckNullThis(int i)
    {
        CompiledBase o = ((i & 1) == 0) ? new CompiledBase() : null;
        int result;
        try
        {
            result = o.Instance(i);
        }
        catch (NullReferenceException)
        {
            result = -1;
        }
        Assert.Equal(((i & 1) == 0) ? i * 2 + 1 : -1, result);
    }

    private sealed class Derived : CompiledBase
    {
        public override int Virtual(int x) => base.Virtual(x) * 2; // a direct call of a virtual method
        protected override int OnCall(int x) => x * 2;
    }

    private sealed class DerivedGeneric : CompiledMiddle
    {
        protected override int OnCall(int x) => x * 2;
    }

    [Fact]
    public static void Methods() => Repeat(CheckMethods);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void CheckMethods(int i)
    {
        Assert.Equal((i + 1) * 2, new Derived().Virtual(i));

        // Methods that need a generic context
        Assert.Equal("String", Compiled.NameOf<string>());
        Assert.Equal("Object", Compiled.NameOf<object>());
        Assert.Equal("Int32", Compiled.NameOf<int>());
        Assert.True(Compiled.IsOf<string>("", i * 2));
        Assert.True(Compiled.IsOf<string>(i, i * 2 + 1));
        Assert.Equal("String" + i, CompiledGeneric<string>.Name(i));
        Assert.Equal("List`1" + i, CompiledGeneric<List<string>>.Name(i));

        // Methods of a struct
        CompiledCounter counter = default;
        object last = new object();
        Assert.Equal(i, counter.Add(i, null));
        Assert.Equal(i + 3, counter.Add(3, last));
        Assert.Same(last, counter.Last);

        Assert.Equal(nameof(CheckMethods), Compiled.CallerName());
    }

    // Methods with machine code are only inlined if they are small and have no loop, because the inlined copy is interpreted.
    // The tests for this need the settings of the project: with InterpMode, the callee can be interpreted, too. If the
    // caller is optimized on its first call, the optimizer doesn't know about the machine code yet.
    private static bool KnowsMachineCode =>
        IsInterpreted() &&
        string.IsNullOrEmpty(Environment.GetEnvironmentVariable("DOTNET_InterpMode")) &&
        Environment.GetEnvironmentVariable("DOTNET_InterpTieringThreshold") is not ("1" or "20");

    [Fact]
    public static void LargeCallees()
    {
        if (KnowsMachineCode)
        {
            Repeat(i => Assert.Equal("Large", CallLarge(i)));
            Repeat(i => Assert.Equal("LargeAggressive", CallLargeAggressive(i)));
        }
    }

    // The machine code of a callee contains what the compiler has inlined there. An inlined copy would call or interpret it.
    [Fact]
    public static void CalleesWithInlinedCode()
    {
        if (KnowsMachineCode)
        {
            Repeat(i => Assert.Equal("CallsInlined", CallCallsInlined(i)));
        }
    }

    // Neither code that throws exceptions nor checks that only the compiler needs make a callee large, and the fields of a
    // struct are faster if its methods are inlined
    [Fact]
    public static void SmallCallees()
    {
        int[] integers = new int[3];
        Repeat(i =>
        {
            CallChecksArgument(i);
            CallForwards(i);
            CallConvertsToSpan(integers);
            CallChecksForNull(i);
            CallSmall(i);
        });
        if (KnowsMachineCode && Environment.GetEnvironmentVariable("DOTNET_InterpTieredCompilation") == "2")
        {
            Assert.Equal(nameof(CallChecksArgument), CallChecksArgument(1));
            Assert.Equal(nameof(CallForwards), CallForwards(1));
            Assert.Equal(nameof(CallConvertsToSpan), CallConvertsToSpan(integers));
            Assert.Equal(nameof(CallChecksForNull), CallChecksForNull(1));
            Assert.Equal(nameof(CallSmall), CallSmall(1));
        }
    }

    [Fact]
    public static void CalleesWithLoops()
    {
        if (KnowsMachineCode)
        {
            Repeat(i => Assert.Equal("Loop", CallLoop(i)));
        }
    }

    // There is no limit for the size of methods that call bytecode
    [Fact]
    public static void CalleesThatCallBack()
    {
        var derived = new Derived();
        var generic = new DerivedGeneric();
        Repeat(i =>
        {
            CallCallsOverride(derived, i);
            Assert.Equal(i * 2, derived.Field);
            CallCallsOverrideGeneric(generic, i);
            Assert.Equal(i * 2, generic.Field);
            CallCallsInherited(generic, i + 1);
            Assert.Equal((i + 1) * 2, generic.Field);
            CallCallsDelegate(x => derived.Field = x, i);
            Assert.Equal(i, derived.Field);
        });
        if (KnowsMachineCode && Environment.GetEnvironmentVariable("DOTNET_InterpTieredCompilation") == "2")
        {
            Assert.Equal(nameof(CallCallsOverride), CallCallsOverride(derived, 1));
            Assert.Equal(nameof(CallCallsOverrideGeneric), CallCallsOverrideGeneric(generic, 1));
            Assert.Equal(nameof(CallCallsInherited), CallCallsInherited(generic, 1));
            Assert.Equal(nameof(CallCallsDelegate), CallCallsDelegate(x => x, 1));
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallCallsOverride(Derived derived, int i) => derived.CallsOverride(i, 5);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallCallsOverrideGeneric(DerivedGeneric derived, int i) => derived.CallsOverride(i, 5);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallCallsInherited(DerivedGeneric derived, int i) => derived.CallsInherited(i, 5);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallCallsDelegate(Func<int, int> onCall, int i) => Compiled.CallsDelegate(onCall, i, 5);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallLarge(int i) => Compiled.Large(i, 5);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallLargeAggressive(int i) => Compiled.LargeAggressive(i, 5);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallCallsInlined(int i)
    {
        CompiledStruct s = default;
        string name = s.CallsInlined(i);
        Assert.NotEqual(0, s.Field);
        return name;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallSmall(int i)
    {
        CompiledStruct s = default;
        string name = s.Small(i);
        Assert.Equal((i * 3 + 1) ^ (i * 5 + 2) ^ i, s.Field);
        return name;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallChecksForNull(int i) => Compiled.ChecksForNull(i, i + 1, i + 2);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallChecksArgument(int i) => Compiled.ChecksArgument(i);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallForwards(int i) => Compiled.ForwardsToChecksArgument(i);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallConvertsToSpan(int[] x) => Compiled.ConvertsToSpan(x);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string CallLoop(int i) => Compiled.Loop(i & 3);

    // The limit for the size is just large enough for this method, which does little more than call another one
    [Fact]
    public static void DictionaryLookup()
    {
        var comparer = new CallersComparer();
        var dictionary = new Dictionary<string, object>(comparer) { ["key"] = comparer };
        Repeat(i => Assert.True(LookUp(dictionary, "key")));
        if (KnowsMachineCode && Environment.GetEnvironmentVariable("DOTNET_InterpTieredCompilation") == "2")
        {
            comparer.Callers = "";
            LookUp(dictionary, "key");
            Assert.Contains(nameof(LookUp), comparer.Callers);
            Assert.DoesNotContain("TryGetValue", comparer.Callers);
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static bool LookUp(Dictionary<string, object> dictionary, string key) => dictionary.TryGetValue(key, out _);

    private sealed class CallersComparer : IEqualityComparer<string>
    {
        public string Callers;

        public bool Equals(string x, string y) => x == y;

        public int GetHashCode(string key)
        {
            if (Callers != null)
            {
                Callers = new StackTrace().ToString();
            }
            return key.Length;
        }
    }

    [Fact]
    public static void GarbageCollections() => Repeat(CheckGarbageCollections);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void CheckGarbageCollections(int i)
    {
        int[] kept = { i, i + 1 };
        Assert.Equal(i * 2 + 8, Compiled.Collects(new int[] { i + 3, 0, i + 5 }));
        object first = Compiled.Allocates(i);
        object second = Compiled.Allocates(i + 1);
        Assert.Equal(i, ((int[])first)[0]);
        Assert.Equal(i + 1, ((int[])second)[0]);
        ref int element = ref Compiled.RetRef(kept, 1);
        Compiled.Collects(kept);
        element++;
        Assert.Equal(i + 2, kept[1]);
        Assert.Equal(i, kept[0]);
    }

    [Fact]
    public static void Callbacks() => Repeat(i => Assert.Equal(i % 40 + 40 + (i % 40) * (i % 40 + 1) / 2, Recursive(i % 40) + 40));

    // Interpreted and compiled frames in turns
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int Recursive(int n)
    {
        if (n == 0)
        {
            GC.Collect(0);
            return 0;
        }
        int[] kept = { n };
        return Compiled.CallsBack(Recursive, n - 1) + kept[0];
    }

    // The GC interrupts a callee that doesn't allocate
    [Fact]
    public static void Suspension()
    {
        for (int i = 0; i < 40; i++)
        {
            int stop = 0;
            Thread thread = new Thread(() =>
            {
                Thread.Sleep(1);
                GC.Collect(0);
                GC.Collect(0);
                Volatile.Write(ref stop, 1);
            });
            int[] kept = { i };
            thread.Start();
            Compiled.Spins(ref stop);
            thread.Join();
            Assert.Equal(i, kept[0]);
        }
    }

    [Fact]
    public static async Task AsyncMethods()
    {
        for (int i = 0; i < Calls; i++)
        {
            Assert.Equal(i + 2, await AwaitCompiled(i));
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static async Task<int> AwaitCompiled(int i) => Compiled.RetByte(1) + await Compiled.Async(i);

    // The first calls of the methods come after the caller has been optimized
    [Fact]
    public static void FirstCalls()
    {
        for (int i = 0; i < Calls; i++)
        {
            int expected = (i < 80) ? i : (i < 100) ? i + 10 : i + 20;
            Assert.Equal(expected, CallsLate(i));
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int CallsLate(int i)
    {
        if (i < 80)
        {
            return Compiled.RetInt(i);
        }
        return (i < 100) ? Compiled.Once0(i) : Compiled.Once1(i);
    }

    private static nint s_stack;
    private static int StackDepth() => (int)(s_stack - Compiled.StackAddress());

    [MethodImpl(MethodImplOptions.NoInlining)] private static int Down(int n) => (n == 0) ? StackDepth() : DownAgain(n - 1);
    [MethodImpl(MethodImplOptions.NoInlining)] private static int DownAgain(int n) => (n == 0) ? StackDepth() : Down(n - 1);

    // InterpLookahead compiles DownAgain before its first call, and compiled code calls it first. Down must not take it for
    // machine code then: each call would start the interpreter again, which takes more than 1000 bytes of the native stack.
    [Fact]
    public static void FirstCallByCompiledCode()
    {
        s_stack = Compiled.StackAddress();
        Down(0);
        Thread.Sleep(200);
        Compiled.CallsBack(DownAgain, 0);
        Repeat(i => Down(0));
        Assert.InRange(Down(200), int.MinValue, 60_000);
    }

    private delegate long LongDelegate(long x);

    [Fact]
    public static void DynamicMethods()
    {
        DynamicMethod method = new("InterpreterDirectCallsDynamic", typeof(long), new[] { typeof(long) }, typeof(InterpreterDirectCalls).Module, true);
        ILGenerator il = method.GetILGenerator();
        il.Emit(OpCodes.Ldarg_0);
        il.Emit(OpCodes.Conv_I4);
        il.Emit(OpCodes.Call, typeof(Compiled).GetMethod(nameof(Compiled.RetSByte)));
        // The constant is no byte
        il.Emit(OpCodes.Ldc_I4, 300);
        il.Emit(OpCodes.Call, typeof(Compiled).GetMethod(nameof(Compiled.ByteToInt)));
        il.Emit(OpCodes.Add);
        il.Emit(OpCodes.Conv_I8);
        il.Emit(OpCodes.Ret);
        LongDelegate caller = method.CreateDelegate<LongDelegate>();
        Repeat(i => Assert.Equal((sbyte)(i * 77) + 44, caller(i * 77)));
    }

    // Bytecode with direct calls doesn't keep a context alive, nor does it use a method after it is gone
    [Fact]
    public static void Unload()
    {
        for (int i = 0; i < 3; i++)
        {
            WeakReference context = RunCollectible();
            for (int k = 0; context.IsAlive && (k < 100); k++)
            {
                GC.Collect();
                GC.WaitForPendingFinalizers();
                Thread.Sleep(k / 10);
            }
            Assert.False(context.IsAlive);
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference RunCollectible()
    {
        AssemblyLoadContext context = new("calls", isCollectible: true);
        context.LoadFromAssemblyPath(typeof(Compiled).Assembly.Location);
        Type type = context.LoadFromAssemblyPath(typeof(InterpreterDirectCalls).Assembly.Location).GetType(nameof(InterpreterDirectCalls));
        Action<int> check = type.GetMethod(nameof(CheckResults), BindingFlags.NonPublic | BindingFlags.Static).CreateDelegate<Action<int>>();
        for (int i = 0; i < Calls; i++)
        {
            check(i);
        }
        context.Unload();
        return new WeakReference(context);
    }

    // Precompiled framework methods, some of them called only by inlined ones
    [Fact]
    public static void FrameworkMethods()
    {
        Dictionary<int, int> integers = new();
        Dictionary<string, object> strings = new();
        Repeat(i =>
        {
            integers[i] = i * 3;
            strings["k" + i] = integers;
            CheckFrameworkMethods(integers, strings, i);
        });
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void CheckFrameworkMethods(Dictionary<int, int> integers, Dictionary<string, object> strings, int i)
    {
        Assert.True(integers.TryGetValue(i / 2, out int value));
        Assert.Equal(i / 2 * 3, value);
        Assert.False(integers.ContainsKey(-1 - i));
        Assert.Same(integers, strings["k" + i]);
        Assert.Equal(i + 1, strings.Count);
        Assert.True(string.Equals("k" + i, "K" + i, StringComparison.OrdinalIgnoreCase));
        int[] array = { 3, 1, 2 };
        Array.Sort(array);
        Assert.Equal(1, Array.IndexOf(array, 2));
        try
        {
            value = integers[-1 - i];
            Assert.Fail("no exception");
        }
        catch (KeyNotFoundException)
        {
        }
    }
}
