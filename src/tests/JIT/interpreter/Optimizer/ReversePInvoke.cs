// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.CompilerServices;
using Xunit;

public class ReversePInvoke
{
    [Theory]
    [InlineData("100")] // optimizes Throw after a few calls, while its caller is still in tier 0
    [InlineData("1")]   // optimizes each method at its first call
    public static void ExceptionStopsAtUnmanagedCaller(string threshold)
    {
        string root = Environment.GetEnvironmentVariable("CORE_ROOT");
        if (RuntimeFeature.IsDynamicCodeCompiled && Directory.GetFiles(root, "*clrjit_universal_interp_*").Length == 0)
        {
            Console.WriteLine("The interpreter optimizer was not built.");
            return;
        }

        string app = Path.Combine(Path.GetDirectoryName(typeof(ReversePInvoke).Assembly.Location), "ReversePInvokeChild.dll");
        ProcessStartInfo info = new(Path.Combine(root, "corerun"), [app]);
        info.InheritedHandles = [];
        info.RedirectStandardOutput = true;
        info.RedirectStandardError = true;
        info.Environment["DOTNET_DbgEnableMiniDump"] = "0";
        info.Environment["DOTNET_EnableCrashReport"] = "0";
        info.Environment["DOTNET_InterpMode"] = "0";
        info.Environment["DOTNET_Interpreter"] = "ReversePInvokeChild:*";
        info.Environment["DOTNET_InterpTieredCompilation"] = "2";
        info.Environment["DOTNET_InterpTieringThreshold"] = threshold;

        ProcessTextOutput result = Process.RunAndCaptureText(info);
        Console.WriteLine($"Child exit code: 0x{result.ExitStatus.ExitCode:X8}");
        Console.WriteLine(result.StandardOutput);
        Console.WriteLine(result.StandardError);
        Assert.Contains("sum 115", result.StandardOutput);
        Assert.Contains("handlers 9", result.StandardOutput);
        Assert.DoesNotContain("CAUGHT", result.StandardOutput);
        Assert.Contains("Unhandled exception. System.InvalidOperationException: from UCO", result.StandardError);
        Assert.Equal(OperatingSystem.IsWindows() ? unchecked((int)0xE0434352) : 128 + 6, result.ExitStatus.ExitCode);
    }
}
