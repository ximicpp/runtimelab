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
            Directory.GetFiles(root, "*clrjit_universal_interp_*").Length == 0 ||
            Directory.GetFiles(root, "*clrinterpreter*").Length == 0)
        {
            Console.WriteLine("This test requires a native JIT and both compilers of the interpreter.");
            return;
        }

        // BoxedSubtraction has NoOptimization. Only an interpreted call should be reported.
        string app = Path.Combine(Path.GetDirectoryName(typeof(InterpreterTester).Assembly.Location), "Interpreter.dll");
        foreach (bool selected in new[] { false, true })
        {
            ProcessStartInfo info = new(Path.Combine(root, "corerun"), [app]);
            info.InheritedHandles = [];
            info.RedirectStandardOutput = true;
            info.RedirectStandardError = true;
            info.Environment["DOTNET_TieredCompilation"] = "0";
            info.Environment["DOTNET_InterpMode"] = "0";
            info.Environment["DOTNET_Interpreter"] = selected ? "InterpreterTest:BoxedSubtraction" : "UnmatchedClass";
            info.Environment["DOTNET_InterpTieredCompilation"] = "2";
            info.Environment["DOTNET_InterpReportFallbacks"] = "1";
            info.Environment["DOTNET_InterpOneCompiler"] = "0"; // else there is no fallback

            ProcessTextOutput result = Process.RunAndCaptureText(info);
            Assert.Equal(100, result.ExitStatus.ExitCode);
            Assert.Contains("TestBoxing", result.StandardOutput);
            string output = result.StandardOutput + result.StandardError;
            bool reported = output.Split('\n').Any(line => line.Contains("Interpreter fallback:") && line.Contains("::BoxedSubtraction("));
            Assert.Equal(selected, reported);
        }
    }
}
