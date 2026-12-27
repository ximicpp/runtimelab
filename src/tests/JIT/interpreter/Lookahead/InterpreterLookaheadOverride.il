// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// C# has no syntax for a method that overrides another method of the same type

.assembly extern System.Runtime { .publickeytoken = (B0 3F 5F 7F 11 D5 0A 3A ) }
.assembly InterpreterLookaheadOverride {}
.module InterpreterLookaheadOverride.dll

.class public auto ansi beforefieldinit InterpreterLookaheadOverride extends [System.Runtime]System.Object
{
    .method public hidebysig newslot virtual instance int32 Overridden() cil managed noinlining
    {
        .maxstack 1
        ldc.i4.1
        ret
    }

    .method public hidebysig newslot virtual instance int32 Override() cil managed noinlining
    {
        .override InterpreterLookaheadOverride::Overridden
        .maxstack 1
        ldc.i4.2
        ret
    }

    .method private static int32 Zero() cil managed noinlining
    {
        .maxstack 1
        ldc.i4.0
        ret
    }

    // return run ? o.Overridden() /* not virtual */ + Zero() : 0;
    .method public static int32 CallDirectly(class InterpreterLookaheadOverride o, bool run) cil managed noinlining
    {
        .maxstack 2
        ldarg.1
        brtrue.s Call
        ldc.i4.0
        ret
    Call:
        ldarg.0
        call instance int32 InterpreterLookaheadOverride::Overridden()
        call int32 InterpreterLookaheadOverride::Zero()
        add
        ret
    }

    // return run ? new Func<int>(o.Overridden /* not virtual */)() : 0;
    .method public static int32 CallDelegate(class InterpreterLookaheadOverride o, bool run) cil managed noinlining
    {
        .maxstack 2
        ldarg.1
        brtrue.s Call
        ldc.i4.0
        ret
    Call:
        ldarg.0
        ldftn instance int32 InterpreterLookaheadOverride::Overridden()
        newobj instance void class [System.Runtime]System.Func`1<int32>::.ctor(object, native int)
        callvirt instance !0 class [System.Runtime]System.Func`1<int32>::Invoke()
        ret
    }

    .method public hidebysig specialname rtspecialname instance void .ctor() cil managed
    {
        .maxstack 1
        ldarg.0
        call instance void [System.Runtime]System.Object::.ctor()
        ret
    }
}
