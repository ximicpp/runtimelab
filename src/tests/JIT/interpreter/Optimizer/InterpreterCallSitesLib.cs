// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;

// The test loads this assembly into collectible contexts. Objects of the types T0, T1, .. compare to their number.
public class Base : IComparer<int>
{
    public virtual int Compare(int x, int y) => -1;
}

public class T0 : Base { public override int Compare(int x, int y) => x * 100 + 0; public int Invoke(int x) => x * 1000 + 0; }
public class T1 : Base { public override int Compare(int x, int y) => x * 100 + 1; public int Invoke(int x) => x * 1000 + 1; }
public class T2 : Base { public override int Compare(int x, int y) => x * 100 + 2; public int Invoke(int x) => x * 1000 + 2; }
public class T3 : Base { public override int Compare(int x, int y) => x * 100 + 3; public int Invoke(int x) => x * 1000 + 3; }
public class T4 : Base { public override int Compare(int x, int y) => x * 100 + 4; public int Invoke(int x) => x * 1000 + 4; }
public class T5 : Base { public override int Compare(int x, int y) => x * 100 + 5; public int Invoke(int x) => x * 1000 + 5; }
public class T6 : Base { public override int Compare(int x, int y) => x * 100 + 6; public int Invoke(int x) => x * 1000 + 6; }

public static class Factory
{
    public static object Create(int number) => number switch
    {
        0 => new T0(),
        1 => new T1(),
        2 => new T2(),
        3 => new T3(),
        4 => new T4(),
        5 => new T5(),
        _ => new T6(),
    };

    public static Func<int, int> CreateDelegate(int number) => number switch
    {
        0 => new T0().Invoke,
        1 => new T1().Invoke,
        2 => new T2().Invoke,
        3 => new T3().Invoke,
        4 => new T4().Invoke,
        5 => new T5().Invoke,
        _ => new T6().Invoke,
    };
}

// Fresh call sites for each T
public static class Caller<T>
{
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int Interface(IComparer<int> comparer, int x) => comparer.Compare(x, 0);

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int Delegate(Func<int, int> function, int x) => function(x);

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int Own(int number, int x)
    {
        Base own = number % 2 == 0 ? new T0() : new T1();
        return own.Compare(x, 0) + new Func<int, int>(new T2().Invoke)(x) + Direct(x);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int Direct(int x) => x + 1;
}
