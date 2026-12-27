// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Runtime;
using System.Text;

using Xunit;

public class InterpreterTester
{
    [SkipOnCoreClr("Temporarily disabled due to problems generating interpreter bytecode for methods with an existing prestub.", RuntimeTestModes.AnyJitOptimizationStress)]
    [SkipOnCoreClr("Temporarily disabled due to https://github.com/dotnet/runtime/issues/112827.", RuntimeTestModes.AnyGCStress)]
    [Fact]
    public static void RunTests()
    {
        string coreRoot = Environment.GetEnvironmentVariable("CORE_ROOT");
        string interpreterApp = Path.Combine(Path.GetDirectoryName(Assembly.GetExecutingAssembly().Location), "Interpreter.dll");

        ProcessStartInfo startInfo = new ProcessStartInfo(Path.Combine(coreRoot, "corerun"), [interpreterApp]);
        startInfo.InheritedHandles = [];
        startInfo.EnvironmentVariables["DOTNET_Interpreter"] = "RunInterpreterTests";

        ProcessExitStatus status = Process.Run(startInfo);
        Console.WriteLine ("Interpreted App returned {0}", status.ExitCode);
        if (status.ExitCode != 100)
            throw new Exception("Interpreted App failed execution");
    }

    [Fact]
    public static void ReportOnlyInterpretedMethods()
    {
        string root = Environment.GetEnvironmentVariable("CORE_ROOT");
        if (!System.Runtime.CompilerServices.RuntimeFeature.IsDynamicCodeCompiled ||
            Directory.GetFiles(root, "*clrjit_universal_interp_*").Length == 0)
        {
            Console.WriteLine("This test requires a native JIT and the interpreter optimizer.");
            return;
        }

        // BoxedSubtraction has NoOptimization. Only an interpreted call should be reported.
        const string Method = "::BoxedSubtraction(";
        Assert.False(IsReported("UnmatchedClass", null, Method));
        Assert.True(IsReported("InterpreterTest:BoxedSubtraction", null, Method));

        // Without the optimizer, the list must not be empty
        Assert.True(IsReported("InterpreterTest:BoxedSubtraction", "missing", ": all methods"));

        bool IsReported(string interpretedMethods, string optimizer, string name)
        {
            string app = Path.Combine(Path.GetDirectoryName(typeof(InterpreterTester).Assembly.Location), "Interpreter.dll");
            ProcessStartInfo info = new(Path.Combine(root, "corerun"), [app]);
            info.InheritedHandles = [];
            info.RedirectStandardOutput = true;
            info.RedirectStandardError = true;
            info.Environment["DOTNET_TieredCompilation"] = "0";
            info.Environment["DOTNET_InterpMode"] = "0";
            info.Environment["DOTNET_Interpreter"] = interpretedMethods;
            info.Environment["DOTNET_InterpTieredCompilation"] = "2";
            info.Environment["DOTNET_InterpReportFallbacks"] = "1";
            if (optimizer != null)
            {
                info.Environment["DOTNET_InterpOptimizerName"] = optimizer;
            }

            ProcessTextOutput result = Process.RunAndCaptureText(info);
            Assert.Equal(100, result.ExitStatus.ExitCode);
            Assert.Contains("TestBoxing", result.StandardOutput);
            string output = result.StandardOutput + result.StandardError;
            return output.Split('\n').Any(line => line.Contains("Interpreter fallback:") && line.Contains(name));
        }
    }
}
