// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Runtime.CompilerServices;

public static class InterpreterLookaheadPlugin
{
    // The library can only be loaded after prepare has run
    public static int Run(Action prepare)
    {
        prepare();
        return ImplementsInterface() ? UseLib(41) : 0;
    }

    private class Box<T> { }
    private interface IBase<T> { }
    private interface IDerived<T> : IBase<Box<T>> { }
    private interface IOther<T> { }

    // The type loader needs a second attempt for the first interface, and the library for the second one
    private struct StructWithInterfaces : IDerived<StructWithInterfaces>, IOther<LibStruct> { }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static bool ImplementsInterface() => (object)default(StructWithInterfaces) is IDerived<StructWithInterfaces>;

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int UseLib(int value)
    {
        LibStruct s = default;
        s.Value = InterpreterLookaheadLib.GetValue(value);
        return GetValue(s);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static int GetValue(LibStruct s) => s.Value;
}
