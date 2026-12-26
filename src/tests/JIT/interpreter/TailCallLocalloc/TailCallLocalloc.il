// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// The memory of localloc is freed when a method ends with an explicit tail call. The interpreter kept it until the caller of
// the method returned, so that a loop used more and more memory.

.assembly extern System.Runtime { .publickeytoken = (B0 3F 5F 7F 11 D5 0A 3A ) }
.assembly extern xunit.core {}
.assembly TailCallLocalloc {}
.module TailCallLocalloc.dll

.class public auto ansi beforefieldinit TailCallLocalloc extends [System.Runtime]System.Object
{
    .field private static native uint s_lowest
    .field private static native uint s_highest
    .field private static class [System.Runtime]System.Func`2<int32, int32> s_addOne

    .method private static int32 AddOne(int32 x) cil managed noinlining
    {
        .maxstack 2
        ldarg.0
        ldc.i4.1
        add
        ret
    }

    .method private static void Record(native uint address) cil managed noinlining
    {
        .maxstack 2
        ldarg.0
        ldsfld native uint TailCallLocalloc::s_lowest
        bge.un.s NotLower
        ldarg.0
        stsfld native uint TailCallLocalloc::s_lowest
    NotLower:
        ldarg.0
        ldsfld native uint TailCallLocalloc::s_highest
        ble.un.s NotHigher
        ldarg.0
        stsfld native uint TailCallLocalloc::s_highest
    NotHigher:
        ret
    }

    .method private static int32 Allocate(int32 x) cil managed noinlining
    {
        .maxstack 2
        ldc.i4 0x10000
        conv.u
        localloc
        call void TailCallLocalloc::Record(native uint)
        ldarg.0
        tail. call int32 TailCallLocalloc::AddOne(int32)
        ret
    }

    .method private static int32 AllocateAndCallDelegate(int32 x) cil managed noinlining
    {
        .maxstack 2
        ldc.i4 0x10000
        conv.u
        localloc
        call void TailCallLocalloc::Record(native uint)
        ldsfld class [System.Runtime]System.Func`2<int32, int32> TailCallLocalloc::s_addOne
        ldarg.0
        tail. callvirt instance !1 class [System.Runtime]System.Func`2<int32, int32>::Invoke(!0)
        ret
    }

    // 2,000 blocks of 64 KB, 125 MB in total
    .method private static void CallMethods() cil managed noinlining
    {
        .maxstack 2
        .locals init (int32 i)
        ldc.i4.m1
        conv.i
        stsfld native uint TailCallLocalloc::s_lowest
        ldc.i4.0
        conv.i
        stsfld native uint TailCallLocalloc::s_highest
    Loop:
        ldloc.0
        call int32 TailCallLocalloc::Allocate(int32)
        stloc.0
        ldloc.0
        ldc.i4 2000
        blt.s Loop
        ret
    }

    // 2,000 blocks of 64 KB, 125 MB in total
    .method private static void CallDelegates() cil managed noinlining
    {
        .maxstack 2
        .locals init (int32 i)
        ldc.i4.m1
        conv.i
        stsfld native uint TailCallLocalloc::s_lowest
        ldc.i4.0
        conv.i
        stsfld native uint TailCallLocalloc::s_highest
    Loop:
        ldloc.0
        call int32 TailCallLocalloc::AllocateAndCallDelegate(int32)
        stloc.0
        ldloc.0
        ldc.i4 2000
        blt.s Loop
        ret
    }

    // The blocks use the same memory again, or at least memory nearby
    .method private static bool IsMemoryReused() cil managed noinlining
    {
        .maxstack 2
        ldsfld native uint TailCallLocalloc::s_highest
        ldsfld native uint TailCallLocalloc::s_lowest
        sub
        ldc.i4 0x2000000
        conv.u
        clt.un
        ret
    }

    .method public hidebysig static int32 Main() cil managed
    {
        .custom instance void [xunit.core]Xunit.FactAttribute::.ctor() = (
            01 00 00 00
        )
        .entrypoint
        .maxstack 2
        call void TailCallLocalloc::CallMethods()
        call bool TailCallLocalloc::IsMemoryReused()
        brtrue.s Delegates
        ldc.i4.1
        ret

    Delegates:
        ldnull
        ldftn int32 TailCallLocalloc::AddOne(int32)
        newobj instance void class [System.Runtime]System.Func`2<int32, int32>::.ctor(object, native int)
        stsfld class [System.Runtime]System.Func`2<int32, int32> TailCallLocalloc::s_addOne
        call void TailCallLocalloc::CallDelegates()
        call bool TailCallLocalloc::IsMemoryReused()
        brtrue.s Pass
        ldc.i4.2
        ret

    Pass:
        ldc.i4.s 100
        ret
    }
}
