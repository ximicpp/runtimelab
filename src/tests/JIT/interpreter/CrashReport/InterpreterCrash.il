// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// Crashes on purpose, see InterpreterCrashReport.cs

.assembly extern System.Runtime { .publickeytoken = (B0 3F 5F 7F 11 D5 0A 3A ) }
.assembly InterpreterCrash {}
.module InterpreterCrash.dll

.class public abstract auto ansi sealed beforefieldinit InterpreterCrash extends [System.Runtime]System.Object
{
    .method public hidebysig static void Main() cil managed
    {
        .entrypoint
        .maxstack 1
        ldc.i4.1
        call int32 InterpreterCrash::ExplicitTailCall(int32)
        pop
        ret
    }

    .method private hidebysig static int32 Optimized(int32 x) cil managed noinlining
    {
        .maxstack 2
        ldarg.0
        ldc.i4.1
        add
        call int32 InterpreterCrash::ExplicitTailCall(int32)
        ldc.i4.1
        add
        ret
    }

    // The first invocation tail-calls Optimized. Only the second invocation stays on the stack.
    .method private hidebysig static int32 ExplicitTailCall(int32 x) cil managed noinlining
    {
        .maxstack 2
        ldarg.0
        ldc.i4.1
        beq.s TailCall
        ldarg.0
        call int32 InterpreterCrash::NotOptimized(int32)
        ldc.i4.1
        add
        ret
    TailCall:
        ldarg.0
        tail. call int32 InterpreterCrash::Optimized(int32)
        ret
    }

    // NoOptimization makes this method ineligible for interpreter tiering.
    .method private hidebysig static int32 NotOptimized(int32 x) cil managed noinlining nooptimization
    {
        .maxstack 2
        ldarg.0
        ldc.i4.2
        bne.un.s WrongArgument
        ldstr "The test crashes on purpose"
        call void [System.Runtime]System.Environment::FailFast(string)
    WrongArgument:
        ldc.i4.0
        ret
    }
}
