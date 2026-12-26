// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Runtime.CompilerServices;
using System.Threading.Tasks;
using Xunit;

// An awaited call suspends and then fails. The method that awaits it rethrows the exception when it is resumed. The exception is
// caught in this method or in its caller.
public class RethrowAfterResume
{
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static async Task<int> Fail()
    {
        await Task.Yield();
        throw new InvalidOperationException();
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static async Task<int> PassOn() => await Fail() + 1;

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static async Task<string> CatchInSameMethod()
    {
        int result = 1;
        try
        {
            result = await Fail();
        }
        catch (InvalidOperationException e) when (result == 1)
        {
            return e.StackTrace;
        }
        return "";
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static async Task<string> CatchInCaller()
    {
        int result = 1;
        try
        {
            result = await PassOn();
        }
        catch (InvalidOperationException e) when (result == 1)
        {
            return e.StackTrace;
        }
        return "";
    }

    // Not interpreted in the test for the interpreter: it is compiled before the first method that DOTNET_Interpreter selects.
    [Fact]
    public static async Task TestEntryPoint()
    {
        for (int i = 0; i < 2; i++)
        {
            CheckStackTrace(await CatchInSameMethod(), nameof(Fail), nameof(CatchInSameMethod));
            CheckStackTrace(await CatchInCaller(), nameof(Fail), nameof(PassOn), nameof(CatchInCaller));

            string stackTrace = "";
            try
            {
                await PassOn();
            }
            catch (InvalidOperationException e)
            {
                stackTrace = e.StackTrace;
            }
            CheckStackTrace(stackTrace, nameof(Fail), nameof(PassOn), nameof(TestEntryPoint));
        }
    }

    private static void CheckStackTrace(string stackTrace, params string[] expectedMethods)
    {
        const string Prefix = $"{nameof(RethrowAfterResume)}.";
        string[] frames = stackTrace.Split(Prefix);
        Assert.True(frames.Length == expectedMethods.Length + 1, stackTrace);
        for (int i = 0; i < expectedMethods.Length; i++)
        {
            Assert.True(frames[i + 1].StartsWith($"{expectedMethods[i]}(", StringComparison.Ordinal), stackTrace);
        }
    }
}
