// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.CompilerServices;
using System.Threading.Tasks;
using Xunit;

public static class StrictInterpreterTarget
{
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int Supported() => 42;

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static void Unsupported(__arglist) => Console.WriteLine("unexpected execution");
}

public class StrictInterpreter
{
    private const string Child = "STRICT_INTERPRETER_CHILD";

    private static int RunChild(string scenario)
    {
        if (scenario == "supported" || scenario == "excluded")
        {
            Console.WriteLine($"result {StrictInterpreterTarget.Supported()}");
            return 100;
        }

        Console.WriteLine("preparing varargs");
        try
        {
            RuntimeHelpers.PrepareMethod(typeof(StrictInterpreterTarget).GetMethod(nameof(StrictInterpreterTarget.Unsupported)).MethodHandle);
            Console.WriteLine("unexpected success");
        }
        catch (InvalidProgramException)
        {
            Console.WriteLine("caught invalid program");
        }
        return 101;
    }

    private static void CheckExcludedMethod(string output)
    {
        // Checked includes the return type in the JIT summary. Release omits it.
        Assert.Matches(@"(?m)^ *[0-9]+: JIT compiled StrictInterpreterTarget:Supported\(\)(?::int)? \[MinOpts,", output);
    }

    // Run the wrapper again. Only the target method is selected for interpretation.
    private static void Check(string root, string scenario, string report, string expected)
    {
        var start = new ProcessStartInfo(Path.Combine(root, "corerun"))
        {
            UseShellExecute = false,
            RedirectStandardOutput = true,
            RedirectStandardError = true
        };
        start.ArgumentList.Add(typeof(StrictInterpreter).Assembly.Location);
        start.Environment[Child] = scenario;
        start.Environment["DOTNET_Interpreter"] = "StrictInterpreterTarget:*";
        start.Environment["DOTNET_InterpMode"] = "0";
        start.Environment["DOTNET_InterpOneCompiler"] = "2";
        start.Environment["DOTNET_InterpTieredCompilation"] = "0";
        start.Environment["DOTNET_InterpReportFallbacks"] = report;
        start.Environment["DOTNET_DbgEnableMiniDump"] = "0";
        if (scenario == "excluded")
        {
            // With tiering off there is only one compilation. Check the tier even when the result is correct.
            start.Environment["DOTNET_InterpTieringExcludeAssemblies"] = typeof(StrictInterpreterTarget).Assembly.GetName().Name;
            start.Environment["DOTNET_JitDisasmSummary"] = "1";
            start.Environment["DOTNET_JitDebuggable"] = "0";
            start.Environment.Remove("DOTNET_JitStdOutFile");
            start.Environment.Remove("COMPlus_JitStdOutFile");
        }
        if (scenario == "missing")
        {
            start.Environment["DOTNET_InterpOptimizerName"] = "missing_interpreter_optimizer_test";
        }

        using Process process = Process.Start(start);
        Task<string> stdout = process.StandardOutput.ReadToEndAsync();
        Task<string> stderr = process.StandardError.ReadToEndAsync();
        if (!process.WaitForExit(TimeSpan.FromMinutes(2)))
        {
            process.Kill();
            Assert.Fail("Child timed out");
        }
        string output = stdout.GetAwaiter().GetResult() + stderr.GetAwaiter().GetResult();
        Console.WriteLine($"{scenario} report={report} exit={process.ExitCode}\n{output}");
        Assert.DoesNotContain("Assert failure", output);
        Assert.DoesNotContain("Assertion failed", output);
        Assert.Contains(expected, output);
        if (scenario == "supported" || scenario == "excluded")
        {
            Assert.Equal(100, process.ExitCode);
            if (scenario == "excluded")
            {
                CheckExcludedMethod(output);
            }
        }
        else
        {
            // COR_E_EXECUTIONENGINE on Windows and SIGABRT on Unix.
            Assert.Equal(OperatingSystem.IsWindows() ? unchecked((int)0x80131506) : 134, process.ExitCode);
            Assert.DoesNotContain("unexpected", output);
            Assert.DoesNotContain("caught invalid program", output);
            if (scenario == "varargs")
            {
                Assert.Contains("preparing varargs", output);
                Assert.Contains("Unsupported", output);
            }
        }
    }

    [Fact]
    public static int TestEntryPoint()
    {
        if (Environment.GetEnvironmentVariable(Child) is string scenario)
        {
            return RunChild(scenario);
        }

        string root = Environment.GetEnvironmentVariable("CORE_ROOT");
        if (Directory.GetFiles(root, "*clrjit_universal_interp_*").Length == 0)
        {
            Console.WriteLine("StrictInterpreter requires a dynamically loaded interpreter optimizer.");
            return 100;
        }

        Check(root, "supported", "1", "result 42");
        Check(root, "excluded", "1", "result 42");
        Check(root, "varargs", "0", "Interpreter error: varargs");
        Check(root, "varargs", "1", "Interpreter error: varargs");
        Check(root, "missing", "1", "Failed to load the required interpreter optimizer");
        return 100;
    }
}
