// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

#nullable enable
using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Threading;
using Xunit;

// The background compiler can publish optimized code while a frame is running.
// Each target below is entered exactly once, on its initial bytecode.
public class InterpreterInitialJoins
{
    private const MethodImplOptions Separate = MethodImplOptions.NoInlining;
    private const MethodImplOptions Inline = MethodImplOptions.AggressiveInlining;

    private sealed class Payload
    {
        internal Watch? Observer;
        internal readonly int Tag;

        [MethodImpl(Separate)]
        internal Payload(int tag) { Tag = tag; }

        ~Payload()
        {
            Watch? observer = Observer;
            if (observer != null)
                Interlocked.Increment(ref observer.Finalized);
        }
    }

    private sealed class Owner
    {
        internal Payload? Value;

        [MethodImpl(Inline)]
        internal Owner(int tag) { Value = new Payload(tag); }
    }

    // The observer only holds a short weak reference back to the payload.
    private sealed class Watch
    {
        internal readonly WeakReference<Payload> Weak;
        internal int Finalized;
        internal Watch(Payload value) { Weak = new WeakReference<Payload>(value); }

        [MethodImpl(Separate)]
        internal bool Alive() => Weak.TryGetTarget(out _);
    }

    [MethodImpl(Separate)]
    private static Watch Detach(Owner owner)
    {
        Payload value = owner.Value ?? throw new InvalidOperationException("Already detached");
        var watch = new Watch(value);
        value.Observer = watch;
        owner.Value = null;
        return watch;
    }

    // Retain scalar evidence only. Report all observations even when the old compiler
    // retains a dead local. Every mismatch still fails this process.
    private static int s_touches, s_observations, s_mismatches;

    [MethodImpl(Separate)]
    private static void Collect()
    {
        GC.Collect(GC.MaxGeneration, GCCollectionMode.Forced, blocking: true, compacting: true);
        GC.WaitForPendingFinalizers();
        GC.Collect();
    }

    [MethodImpl(Separate)]
    private static void Sample(string label, Watch watch, bool expected)
    {
        bool alive = watch.Alive();
        int count = Volatile.Read(ref watch.Finalized);
        Console.Error.WriteLine($"OBS {label} alive={alive} finalized={count} expectAlive={expected}");
        s_observations++;
        if (alive != expected || count != (expected ? 0 : 1))
            s_mismatches++;
    }

    [MethodImpl(Separate)]
    private static Owner NewOwner(int tag) => new Owner(tag);

    [MethodImpl(Separate)]
    private static Payload Read(Owner owner) => owner.Value!;

    [MethodImpl(Separate)]
    private static void Touch(Payload value)
    {
        if (value.Tag != 1 && value.Tag != 2)
            throw new InvalidOperationException("Unexpected touch");
        s_touches = checked(10 * s_touches + value.Tag);
    }

    [MethodImpl(Separate)]
    private static Watch InspectBoth(Owner left, Owner right)
    {
        Watch dead = Detach(left);
        Watch live = Detach(right);
        Collect();
        Sample("dead", dead, false);
        Sample("live", live, true);
        return live;
    }

    [MethodImpl(Separate)]
    private static Watch InspectOne(Owner owner, bool keep)
    {
        Watch watch = Detach(owner);
        Collect();
        Sample(keep ? "live" : "dead", watch, keep);
        return watch;
    }

    [MethodImpl(Separate)]
    private static Payload Replacement() => new Payload(3);

    [MethodImpl(Separate)]
    private static void VerifySecond(Watch watch, Payload value, bool replaced)
    {
        if (replaced)
        {
            if (value.Tag != 3 || value.Observer != null)
                throw new InvalidOperationException("Did not read the replacement");
        }
        else if (value.Tag != 2 || !ReferenceEquals(value.Observer, watch) ||
                 !watch.Weak.TryGetTarget(out Payload? target) || !ReferenceEquals(value, target))
        {
            throw new InvalidOperationException("Did not read the original");
        }
        Console.Error.WriteLine($"SECOND tag={value.Tag} replaced={replaced}");
    }

    // Independent adjacent candidates. Only the first local dies at its join.
    [MethodImpl(Separate)]
    private static Watch Twin(bool first, bool second, bool replace)
    {
        Owner left = NewOwner(1);
        Owner right = NewOwner(2);
        Payload dead = Read(left);
        Payload live = Read(right);
        if (first)
            Touch(dead);
        if (second)
            Touch(live);
        Watch watch = InspectBoth(left, right);
        if (replace)
            live = Replacement();
        VerifySecond(watch, live, replace);
        GC.KeepAlive(left);
        GC.KeepAlive(right);
        return watch;
    }

    // The second Touch must cancel the first pending clear, then arm a later one.
    [MethodImpl(Separate)]
    private static void Rearm(bool first, bool bypass, bool last)
    {
        Owner owner = NewOwner(1);
        Payload alias = Read(owner);
        if (first)
            Touch(alias);
        if (!bypass && last)
            Touch(alias);
        InspectOne(owner, false);
        GC.KeepAlive(owner);
    }

    // The only use of alias after collection is the return value.
    [MethodImpl(Separate)]
    private static Payload ReturnAlias(bool take)
    {
        Owner owner = NewOwner(2);
        Payload alias = Read(owner);
        if (take)
            Touch(alias);
        InspectOne(owner, true);
        GC.KeepAlive(owner);
        return alias;
    }

    [MethodImpl(Separate)]
    private static Watch Receive(bool take)
    {
        Payload value = ReturnAlias(take);
        Watch watch = value.Observer ?? throw new InvalidOperationException("No observer");
        VerifySecond(watch, value, false);
        return watch;
    }

    [MethodImpl(Separate)]
    private static ref Payload Borrow(ref Payload value) => ref value;

    // The address is taken before the first candidate. Only the byref is read afterwards.
    [MethodImpl(Separate)]
    private static Watch EarlyRef(bool take)
    {
        Owner owner = NewOwner(2);
        Payload alias = Read(owner);
        ref Payload borrowed = ref Borrow(ref alias);
        if (take)
            Touch(alias);
        Watch watch = InspectOne(owner, true);
        VerifySecond(watch, borrowed, false);
        GC.KeepAlive(owner);
        return watch;
    }

    public static bool OptimizerInstalled
    {
        get
        {
            string arch = RuntimeInformation.ProcessArchitecture.ToString().ToLowerInvariant();
            string name = "clrjit_universal_interp_" + arch;
            name = OperatingSystem.IsWindows() ? name + ".dll" :
                OperatingSystem.IsMacOS() ? $"lib{name}.dylib" : $"lib{name}.so";
            return File.Exists(Path.Combine(Path.GetDirectoryName(typeof(object).Assembly.Location)!, name));
        }
    }

    [MethodImpl(Separate)]
    private static string Caller() => new StackFrame(1).GetMethod()!.Name;

    [MethodImpl(Inline)]
    private static string InlineWitness() => Caller() + "!";

    [MethodImpl(Separate)]
    private static string InitialFrame() => InlineWitness() + "!";

    [MethodImpl(Separate)]
    private static void Finish(Watch? watch, int touches, int samples)
    {
        if (watch != null)
        {
            Collect();
            Sample("post", watch, false);
        }
        Assert.Equal(touches, s_touches);
        Assert.Equal(samples, s_observations);
        Assert.Equal(0, s_mismatches);
        s_touches = s_observations = s_mismatches = 0;
    }

    [ConditionalFact(nameof(OptimizerInstalled))]
    public static void CheckInitialJoins()
    {
        Assert.Equal("1", Environment.GetEnvironmentVariable("DOTNET_InterpMode"));
        Assert.Equal("1", Environment.GetEnvironmentVariable("DOTNET_InterpTieredCompilation"));
        Assert.Equal("1", Environment.GetEnvironmentVariable("DOTNET_InterpTieringThreshold"));
        Assert.Equal(nameof(InlineWitness) + "!!", InitialFrame());

        Finish(Twin(true, true, false), 12, 3);
        Rearm(true, false, true);
        Finish(null, 11, 1);
        Finish(Receive(false), 0, 2);
        Finish(EarlyRef(true), 2, 2);
    }
}
