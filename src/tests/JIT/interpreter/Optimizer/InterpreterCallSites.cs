// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Collections.Generic;
using System.IO;
using System.Reflection;
using System.Reflection.Emit;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using System.Threading;
using Xunit;

// Each call site in bytecode remembers the bytecode of the first target that it has called.
public class InterpreterCallSites
{
    // Methods are optimized after a few calls (see the project), so the sites also have to replace what they remember.
    private const int Calls = 100;

    private abstract class Shape
    {
        public abstract int Area(int x);
        public virtual int Name => 1;
    }

    private sealed class Square : Shape
    {
        public override int Area(int x) => x * x;
    }

    private class Line : Shape
    {
        public override int Area(int x) => 0;
        public override int Name => 2;
    }

    private sealed class Dot : Line
    {
        public override int Name => 3;
    }

    private sealed class Broken : Shape
    {
        public override int Area(int x) => x == 7 ? throw new InvalidOperationException("7") : x;
        public override int Name => 4;
    }

    private struct Counter : IComparer<int>
    {
        private int _count;
        public int Compare(int x, int y) => x + y + ++_count;
    }

    private sealed class Sum : IComparer<int>
    {
        public int Compare(int x, int y) => x + y;
        public int Add(int x) => x + 1;
    }

    private sealed class Difference : IComparer<int>
    {
        private readonly int _offset;
        public Difference(int offset) => _offset = offset;
        public int Compare(int x, int y) => x - y;
        public int Add(int x) => x + _offset;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int Describe(Shape shape, int x) => shape.Area(x) * 10 + shape.Name;

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int Compare(IComparer<int> comparer, int x, int y) => comparer.Compare(x, y);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int Invoke(Func<int, int> function, int x) => function(x);

    [Fact]
    public static void OtherTypes()
    {
        Shape square = new Square(), line = new Line(), dot = new Dot(), broken = new Broken();
        for (int i = 0; i < Calls; i++)
        {
            Assert.Equal(i * i * 10 + 1, Describe(square, i));
        }
        for (int i = 0; i < Calls; i++)
        {
            Assert.Equal(2, Describe(line, i));
            Assert.Equal(3, Describe(dot, i));
            Assert.Equal(i * i * 10 + 1, Describe(square, i));
            if (i == 7)
            {
                Assert.Equal("7", Assert.Throws<InvalidOperationException>(() => Describe(broken, 7)).Message);
            }
            else
            {
                Assert.Equal(i * 10 + 4, Describe(broken, i));
            }
            Assert.Throws<NullReferenceException>(() => Describe(null, i));
        }
    }

    [Fact]
    public static void Interfaces()
    {
        IComparer<int> sum = new Sum(), difference = new Difference(3), counter = new Counter();
        for (int i = 0; i < Calls; i++)
        {
            Assert.Equal(i + 5, Compare(sum, i, 5));
        }
        for (int i = 0; i < Calls; i++)
        {
            Assert.Equal(i - 5, Compare(difference, i, 5));
            Assert.Equal(i + 5 + i + 1, Compare(counter, i, 5));
            Assert.Equal(i + 5, Compare(sum, i, 5));
            Assert.Equal(i.CompareTo(5), Compare(Comparer<int>.Default, i, 5));
        }
    }

    private static int Triple(int x) => x * 3;

    [Fact]
    public static void Delegates()
    {
        var sum = new Sum();
        var difference = new Difference(3);
        Func<int, int> first = sum.Add;
        for (int i = 0; i < Calls; i++)
        {
            Assert.Equal(i + 1, Invoke(first, i));
        }
        int captured = 11, calls = 0;
        Func<int, int> closed = x => x + captured;
        Func<int, int> isStatic = Triple;
        Func<int, int> multicast = first;
        multicast += x => ++calls;
        multicast += difference.Add;
        // The same method with another object
        Func<int, int> other = new Difference(4).Add;
        Func<int, int> dynamicMethod = CreateDynamicMethod(5);
        Func<int, int> compiled = new Dictionary<int, int> { [1] = 6, [2] = 7 }.GetValueOrDefault;
        for (int i = 0; i < Calls; i++)
        {
            Assert.Equal(i + 1, Invoke(first, i));
            Assert.Equal(i + 11, Invoke(closed, i));
            Assert.Equal(i * 3, Invoke(isStatic, i));
            Assert.Equal(i + 3, Invoke(multicast, i));
            Assert.Equal(i + 1, calls);
            Assert.Equal(i + 4, Invoke(other, i));
            Assert.Equal(i + 5, Invoke(dynamicMethod, i));
            Assert.Equal(i == 1 ? 6 : i == 2 ? 7 : 0, Invoke(compiled, i));
            Assert.Throws<NullReferenceException>(() => Invoke(null, i));
        }
    }

    // Adds number to its argument, with bytecode whose size depends on the length
    private static Func<int, int> CreateDynamicMethod(int number, int length = 0)
    {
        var method = new DynamicMethod("Dynamic", typeof(int), new[] { typeof(object), typeof(int) }, typeof(InterpreterCallSites));
        ILGenerator il = method.GetILGenerator();
        il.Emit(OpCodes.Ldarg_1);
        for (int i = 0; i < length; i++)
        {
            il.Emit(OpCodes.Ldarg_1);
            il.Emit(OpCodes.Xor);
            il.Emit(OpCodes.Ldarg_1);
            il.Emit(OpCodes.Xor);
        }
        il.Emit(OpCodes.Ldc_I4, number);
        il.Emit(OpCodes.Add);
        il.Emit(OpCodes.Ret);
        return method.CreateDelegate<Func<int, int>>(new object());
    }

    // Fresh call sites for each T
    private static class Caller<T>
    {
        [MethodImpl(MethodImplOptions.NoInlining)]
        public static int Interface(IComparer<int> comparer, int x) => comparer.Compare(x, 0);

        [MethodImpl(MethodImplOptions.NoInlining)]
        public static int Delegate(Func<int, int> function, int x) => function(x);
    }

    private struct Digit0<T> { }
    private struct Digit1<T> { }

    // A different struct type for each number
    private static Type GetTypeForNumber(int number)
    {
        Type type = typeof(int);
        for (number++; number > 1; number /= 2)
        {
            type = (number % 2 == 0 ? typeof(Digit0<>) : typeof(Digit1<>)).MakeGenericType(type);
        }
        return type;
    }

    private static T GetCaller<T>(Type caller, string name, int number) where T : Delegate =>
        caller.MakeGenericType(GetTypeForNumber(number)).GetMethod(name).CreateDelegate<T>();

    // The bytecode of a dynamic method is freed with it. The next one gets the same MethodDesc, but other bytecode.
    [Fact]
    public static void FreedDynamicMethods()
    {
        for (int round = 0; round < 40; round++)
        {
            CallDynamicMethods(round);
            GC.Collect();
            GC.WaitForPendingFinalizers();
        }
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void CallDynamicMethods(int round)
    {
        // The sites of the last rounds have remembered methods that are freed now
        Func<int, int> target = CreateDynamicMethod(round, round);
        for (int site = Math.Max(round - 3, 0); site <= round; site++)
        {
            var call = GetCaller<Func<Func<int, int>, int, int>>(typeof(Caller<>), "Delegate", site);
            for (int i = 0; i < 20; i++)
            {
                Assert.Equal(i + round, call(target, i));
            }
        }
    }

    private sealed class CollectibleContext : AssemblyLoadContext
    {
        public CollectibleContext() : base(isCollectible: true) { }
        protected override Assembly Load(AssemblyName name) => null;
        public Assembly LoadLibrary() =>
            LoadFromAssemblyPath(Path.Combine(Path.GetDirectoryName(typeof(InterpreterCallSites).Assembly.Location), "InterpreterCallSitesLib.dll"));
    }

    // Types and methods of an unloaded assembly can have the same addresses as those of the next one
    [Fact]
    public static void UnloadedTargets()
    {
        CallInterface[] callers = CreateCollectibleCallers(out CallDelegate[] delegateCallers, out AssemblyLoadContext callersContext);
        for (int round = 0; round < callers.Length; round++)
        {
            WeakReference context = CallCollectibleTargets(round, callers, delegateCallers);
            for (int i = 0; i < 10 && context.IsAlive; i++)
            {
                GC.Collect();
                GC.WaitForPendingFinalizers();
            }
        }
        GC.KeepAlive(callersContext);
    }

    private delegate int CallInterface(IComparer<int> comparer, int x);
    private delegate int CallDelegate(Func<int, int> function, int x);

    // The callers are in one collectible assembly that stays, the targets in others
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static CallInterface[] CreateCollectibleCallers(out CallDelegate[] delegateCallers, out AssemblyLoadContext context)
    {
        var collectibleContext = new CollectibleContext();
        context = collectibleContext;
        Type caller = collectibleContext.LoadLibrary().GetType("Caller`1");
        var callers = new CallInterface[30];
        delegateCallers = new CallDelegate[callers.Length];
        for (int i = 0; i < callers.Length; i++)
        {
            callers[i] = GetCaller<CallInterface>(caller, "Interface", i);
            delegateCallers[i] = GetCaller<CallDelegate>(caller, "Delegate", i);
        }
        return callers;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static WeakReference CallCollectibleTargets(int round, CallInterface[] callers, CallDelegate[] delegateCallers)
    {
        var context = new CollectibleContext();
        Assembly library = context.LoadLibrary();
        int number = round % 7;
        // This is the first type that is loaded, so it can have the address of another type of the round before
        Type type = library.GetType("T" + number);
        object instance = Activator.CreateInstance(type);
        var target = (IComparer<int>)instance;
        var function = type.GetMethod("Invoke").CreateDelegate<Func<int, int>>(instance);
        var own = GetCaller<Func<int, int, int>>(library.GetType("Caller`1"), "Own", 0);
        var call = GetCaller<CallInterface>(typeof(Caller<>), "Interface", round + 100);
        var callDelegate = GetCaller<CallDelegate>(typeof(Caller<>), "Delegate", round + 100);

        for (int i = 0; i < 20; i++)
        {
            int expected = i * 100 + number, expectedDelegate = i * 1000 + number;
            Assert.Equal(expected, call(target, i));
            Assert.Equal(expectedDelegate, callDelegate(function, i));
            for (int caller = Math.Max(round - 3, 0); caller <= round; caller++)
            {
                Assert.Equal(expected, callers[caller](target, i));
                Assert.Equal(expectedDelegate, delegateCallers[caller](function, i));
            }
            Assert.Equal(i * 100 + (i % 2) + i * 1000 + 2 + i + 1, own(i, i));
        }
        context.Unload();
        return new WeakReference(context);
    }

    // Several threads make the first calls of a site with different targets
    [Fact]
    public static void FirstCallsOnSeveralThreads()
    {
        const int ThreadCount = 4, SiteCount = 60;
        var sum = new Sum();
        var targets = new IComparer<int>[] { sum, new Difference(3), new Counter(), Comparer<int>.Default };
        var functions = new Func<int, int>[] { sum.Add, new Difference(3).Add, Triple, x => -x };
        var interfaceSites = new CallInterface[SiteCount];
        var delegateSites = new CallDelegate[SiteCount];
        for (int i = 0; i < SiteCount; i++)
        {
            interfaceSites[i] = GetCaller<CallInterface>(typeof(Caller<>), "Interface", i + 1000);
            delegateSites[i] = GetCaller<CallDelegate>(typeof(Caller<>), "Delegate", i + 1000);
        }

        int failures = 0;
        using var barrier = new Barrier(ThreadCount);
        var threads = new Thread[ThreadCount];
        for (int t = 0; t < ThreadCount; t++)
        {
            int thread = t;
            threads[t] = new Thread(() =>
            {
                for (int site = 0; site < SiteCount; site++)
                {
                    barrier.SignalAndWait();
                    for (int i = 0; i < 300; i++)
                    {
                        // At first each thread has its own target, then all use all
                        int kind = (thread + i / 100 * i) % ThreadCount;
                        int result = interfaceSites[site](targets[kind], i);
                        bool right = kind switch
                        {
                            0 or 1 => result == i,
                            2 => result > i,
                            _ => result == i.CompareTo(0),
                        };
                        int expected = kind switch { 0 => i + 1, 1 => i + 3, 2 => i * 3, _ => -i };
                        if (!right || delegateSites[site](functions[kind], i) != expected)
                        {
                            Interlocked.Increment(ref failures);
                        }
                    }
                }
            });
            threads[t].Start();
        }
        foreach (Thread thread in threads)
        {
            thread.Join();
        }
        Assert.Equal(0, failures);
    }

    // A remembered call must notice the end of the stack too
    [Fact]
    public static void DeepRecursion()
    {
        for (int i = 0; i < Calls; i++)
        {
            Assert.Equal(10, Depth(new Node(), 10));
        }
        // The interpreter's own stack has 1 MB on 32-bit platforms, and 8 MB on the others
        int depth = IntPtr.Size == 4 ? 10_000 : 20_000;
        var thread = new Thread(() => Assert.Equal(depth, Depth(new Node(), depth)), 256 * 1024 * 1024);
        thread.Start();
        thread.Join();
    }

    private class Node
    {
        public virtual int Visit(int depth) => depth == 0 ? 0 : 1 + Depth(this, depth - 1);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int Depth(Node node, int depth) => node.Visit(depth);
}
