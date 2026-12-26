// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Runtime.CompilerServices;
using System.Runtime.Loader;
using System.Threading;

// Load the same image more than once. Matching by assembly name would also select the control copies.
public static class ModuleProbe
{
    public static int PickA() => 1;
    public static int PickB() => 2;
    public static int OtherA() => 3;
    public static int OtherB() => 4;
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int Unmatched() => 5;
    public static int Reloaded() => 6;
}

public static class ModuleSelectionChild
{
    private static Type Load(AssemblyLoadContext context) =>
        context.LoadFromAssemblyPath(typeof(ModuleProbe).Assembly.Location).GetType(nameof(ModuleProbe), throwOnError: true);

    private static int Invoke(Type type, string name) => (int)type.GetMethod(name).Invoke(null, null);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static (WeakReference, WeakReference) Run(string order)
    {
        var first = new AssemblyLoadContext("A", isCollectible: true);
        var second = new AssemblyLoadContext("B", isCollectible: true);
        Type a = Load(first);
        Type b = Load(second);
        int x = 0, y = 0;
        void PickA() => x = Invoke(a, nameof(ModuleProbe.PickA));
        void PickB() => y = Invoke(b, nameof(ModuleProbe.PickB));

        if (order == "parallel")
        {
            using var start = new Barrier(2);
            var thread = new Thread(() => { start.SignalAndWait(); PickB(); });
            thread.Start();
            start.SignalAndWait();
            PickA();
            thread.Join();
        }
        else if (order == "AB")
        {
            PickA();
            PickB();
        }
        else
        {
            PickB();
            PickA();
        }

        if (x != 1 || y != 2 || Invoke(a, nameof(ModuleProbe.OtherA)) != 3 ||
            Invoke(b, nameof(ModuleProbe.OtherB)) != 4 || ModuleProbe.Unmatched() != 5)
        {
            throw new Exception("Unexpected probe result");
        }

        var references = (new WeakReference(first), new WeakReference(second));
        first.Unload();
        second.Unload();
        return references;
    }

    public static int Main(string[] args)
    {
        var (a, b) = Run(args[0]);
        for (int i = 0; i < 10 && (a.IsAlive || b.IsAlive); i++)
        {
            GC.Collect();
            GC.WaitForPendingFinalizers();
        }
        if (a.IsAlive || b.IsAlive)
        {
            Console.WriteLine("A selected module is still alive");
            return 101;
        }

        var fresh = new AssemblyLoadContext("Reload", isCollectible: true);
        int result = Invoke(Load(fresh), nameof(ModuleProbe.Reloaded));
        fresh.Unload();
        return result == 6 ? 100 : 101;
    }
}
