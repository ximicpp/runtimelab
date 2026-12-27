// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

#nullable enable
using System;
using System.IO;
using System.Runtime.CompilerServices;
using Xunit;

// The first version of an interpreted method is compiled without optimizations. It must
// not keep an object alive after the last use, whether a local or only a temp refers to it.
public class FirstVersionLifetime
{
    private const MethodImplOptions Separate = MethodImplOptions.NoInlining;

    private sealed class Leaf
    {
        internal int Value = 7;
    }

    private sealed class Node
    {
        internal readonly Leaf Leaf = new Leaf();
    }

    private sealed class Root
    {
        internal readonly Node Node = new Node();

        [MethodImpl(Separate)]
        internal int Read() => Node.Leaf.Value;
    }

    private static readonly WeakReference?[] s_leaves = new WeakReference?[4];

    [MethodImpl(Separate)]
    private static Root Make(int index)
    {
        var root = new Root();
        s_leaves[index] = new WeakReference(root.Node.Leaf);
        return root;
    }

    // Overwrites the part of the interpreter stack that earlier calls have used.
    [MethodImpl(Separate)]
    private static void Clear(int depth)
    {
        if (depth > 0)
            Clear(depth - 1);
    }

    [MethodImpl(Separate)]
    private static int CountAlive()
    {
        Clear(20);
        GC.Collect();
        GC.WaitForPendingFinalizers();
        GC.Collect();

        int alive = 0;
        foreach (WeakReference? leaf in s_leaves)
        {
            if (leaf is { IsAlive: true })
                alive++;
        }
        Array.Clear(s_leaves);
        return alive;
    }

    [MethodImpl(Separate)]
    private static (int Alive, int Sum) Local()
    {
        Root root = Make(0);
        int sum = root.Read();
        sum += root.Read();
        int alive = CountAlive();
        return (alive, sum);
    }

    [MethodImpl(Separate)]
    private static (int Alive, int Sum) Receiver()
    {
        int sum = Make(0).Read();
        int alive = CountAlive();
        return (alive, sum);
    }

    // The second object must not reuse a temp that still holds the first one during the call.
    [MethodImpl(Separate)]
    private static (int Alive, int Sum) ReusedTemp()
    {
        int sum = Make(0).Node.Leaf.Value;
        int alive = CountAlive();
        sum += Make(1).Node.Leaf.Value;
        return (alive, sum);
    }

    [MethodImpl(Separate)]
    private static (int Alive, int Sum) SameStatement()
    {
        int sum = Make(0).Node.Leaf.Value + Make(1).Node.Leaf.Value;
        int alive = CountAlive();
        sum += Make(2).Node.Leaf.Value;
        return (alive, sum);
    }

    [MethodImpl(Separate)]
    private static (int Alive, int Sum) Branches(bool first)
    {
        int sum = first ? Make(0).Read() : Make(1).Node.Leaf.Value;
        int alive = CountAlive();
        return (alive, sum);
    }

    // The next use of the object is only reached through the branch back.
    [MethodImpl(Separate)]
    private static (int Alive, int Sum) Loop(int count)
    {
        Root root = Make(0);
        int alive = 1;
        int sum = 0;
        while (true)
        {
            sum += root.Read();
            if (--count == 0)
                return (alive, sum);
            alive = CountAlive();
        }
    }

    // The interpreter's own compiler keeps some of these objects alive.
    public static bool OptimizerInstalled =>
        Directory.GetFiles(Environment.GetEnvironmentVariable("CORE_ROOT")!, "*clrjit_universal_interp_*").Length != 0;

    [ConditionalFact(nameof(OptimizerInstalled))]
    public static void TestEntryPoint()
    {
        Assert.Equal((0, 14), Local());
        Assert.Equal((0, 7), Receiver());
        Assert.Equal((0, 14), ReusedTemp());
        Assert.Equal((0, 21), SameStatement());
        Assert.Equal((0, 7), Branches(true));
        Assert.Equal((0, 7), Branches(false));
        Assert.Equal((1, 14), Loop(2));
    }
}
