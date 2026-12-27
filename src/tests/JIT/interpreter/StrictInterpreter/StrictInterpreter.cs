// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Threading.Tasks;
using Xunit;

public static class StrictInterpreterTarget
{
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int Supported() => 42;

    public interface IAdder<T>
    {
        int Add(T left);
    }

    public class Adder<T> : IAdder<T>
    {
        public int Add(T left) => 42;
    }

    // Shared generic code looks up the target of this call at run time, like the target of a generic virtual method.
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int SharedInterfaceCall<T>(IAdder<T> adder, T value) => adder.Add(value);

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static int Loop(int count)
    {
        int sum = 0;
        for (int i = 0; i < count; i++)
        {
            sum += i;
        }
        return sum;
    }

    [StructLayout(LayoutKind.Explicit, Size = 2_000_000)]
    private struct LargeStruct
    {
        [FieldOffset(0)]
        public long First;
        [FieldOffset(1_999_992)]
        public long Last;
    }

    [StructLayout(LayoutKind.Explicit, Size = 60_000_000)]
    public struct HugeStruct
    {
        [FieldOffset(0)]
        public long Value;
    }

    [StructLayout(LayoutKind.Explicit, Size = 60_000_000)]
    private struct HugeStructWithReference
    {
        [FieldOffset(0)]
        public object Reference;
        [FieldOffset(8)]
        public long Value;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static void Swap(ref LargeStruct s) => (s.First, s.Last) = (s.Last, s.First);

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static long LargeFrame(long value)
    {
        LargeStruct s = default;
        s.First = value;
        s.Last = 1;
        Swap(ref s);
        return s.First * 100 + s.Last;
    }

    // The arguments, the plain locals and the locals with references take 120 MB each
    [SkipLocalsInit]
    [MethodImpl(MethodImplOptions.NoInlining)]
    public static long HugeFrame(HugeStruct arg1, HugeStruct arg2, long value, long[] array)
    {
        HugeStruct a = default, b = default;
        HugeStructWithReference c = default, d = default;
        a.Value = value * 3;
        b.Value = value + array[1];
        c.Value = array[(int)(a.Value + value * 2)] * 5;
        d.Value = c.Value * a.Value;
        for (int i = 0; i < 3; i++)
        {
            a.Value += b.Value * (c.Value + array[(int)(i + a.Value)]) - (d.Value ^ (value * i));
        }
        return a.Value * 7 + (b.Value - c.Value * (d.Value + 1)) + arg1.Value * arg2.Value;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    public static void Unsupported(__arglist) => Console.WriteLine("unexpected execution");
}

public class StrictInterpreter
{
    private const string Child = "STRICT_INTERPRETER_CHILD";

    private static int RunChild(string scenario)
    {
        if (scenario == "profile" && StrictInterpreterTarget.SharedInterfaceCall(new StrictInterpreterTarget.Adder<string>(), "") != 42)
        {
            return 103;
        }

        if (scenario == "supported" || scenario == "excluded" || scenario == "profile")
        {
            Console.WriteLine($"result {StrictInterpreterTarget.Supported()}");
            return 100;
        }

        if (scenario == "tier1" || scenario == "once")
        {
            for (int i = 0; i < 20; i++)
            {
                if (StrictInterpreterTarget.Loop(100) != 4950)
                {
                    return 102;
                }
            }
            Console.WriteLine("result 4950");
            return 100;
        }

        if (scenario == "largeframe")
        {
            Console.WriteLine($"result {StrictInterpreterTarget.LargeFrame(5)}");
            return 100;
        }

        if (scenario == "hugeframe")
        {
            // Such a frame never fits on the stack. The method must not end the process if it isn't called.
            try
            {
                RuntimeHelpers.PrepareMethod(typeof(StrictInterpreterTarget).GetMethod(nameof(StrictInterpreterTarget.HugeFrame)).MethodHandle);
                return 101;
            }
            catch (InvalidProgramException)
            {
                Console.WriteLine("result invalid program");
                return 100;
            }
        }

        string method = scenario == "varargs" ? nameof(StrictInterpreterTarget.Unsupported) : nameof(StrictInterpreterTarget.Supported);
        Console.WriteLine($"preparing {method}");
        try
        {
            RuntimeHelpers.PrepareMethod(typeof(StrictInterpreterTarget).GetMethod(method).MethodHandle);
            Console.WriteLine("unexpected success");
            return 101;
        }
        catch (InvalidProgramException)
        {
            Console.WriteLine("result invalid program");
            return 100;
        }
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
        if (scenario == "tier1" || scenario == "once")
        {
            // "tier1" already has bytecode when the optimized version fails. "once" compiles the method only once, with optimizations.
            start.Environment["DOTNET_InterpTieredCompilation"] = scenario == "tier1" ? "2" : "0";
            start.Environment["DOTNET_InterpTieringThreshold"] = "5";
            start.Environment["DOTNET_JitInterpSkipOptimized"] = "StrictInterpreterTarget:Loop";
            start.Environment["DOTNET_JitDisasmSummary"] = "1";
            start.Environment["DOTNET_JitDebuggable"] = "0";
            start.Environment.Remove("DOTNET_JitStdOutFile");
            start.Environment.Remove("COMPlus_JitStdOutFile");
        }
        string profile = null;
        if (scenario == "profile")
        {
            profile = Path.GetTempFileName();
            start.Environment["DOTNET_InterpPGO"] = "1";
            start.Environment["DOTNET_WritePGOData"] = "1";
            start.Environment["DOTNET_PGODataPath"] = profile;
        }
        if (scenario == "filtered")
        {
            start.Environment["DOTNET_JitExclude"] = "StrictInterpreterTarget:Supported";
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
        bool unsupported = scenario is "varargs" or "filtered";
        if (unsupported)
        {
            string method = scenario == "varargs" ? "Unsupported" : "Supported";
            Assert.Contains($"preparing {method}", output);
            Assert.Equal(report != "0", output.Contains($"StrictInterpreterTarget::{method}("));
        }
        if (scenario != "missing" && report != "2")
        {
            Assert.Equal(100, process.ExitCode);
            if (!unsupported)
            {
                Assert.DoesNotContain("Interpreter error", output);
            }
            if (scenario == "excluded")
            {
                CheckExcludedMethod(output);
            }
            else if (scenario == "profile")
            {
                // The method has a single block and runs once
                string text = File.ReadAllText(profile);
                File.Delete(profile);
                Assert.Matches(@"MethodName: StrictInterpreterTarget\.Supported\s+Signature: int32 +\(\)\s+Schema InstrumentationKind \d+ ILOffset 0 Count 1 Other 0\s+1\s", text);
            }
            else if (scenario == "tier1" || scenario == "once")
            {
                string tier = scenario == "tier1" ? "Tier0" : "MinOpts";
                Assert.Matches($@"(?m)^ *[0-9]+: JIT compiled StrictInterpreterTarget:Loop\(int\):int \[{tier},", output);
                Assert.DoesNotMatch(@"StrictInterpreterTarget:Loop\(int\):int \[(Tier1|FullOpts),", output);
            }
        }
        else
        {
            // COR_E_EXECUTIONENGINE on Windows and SIGABRT on Unix.
            Assert.Equal(OperatingSystem.IsWindows() ? unchecked((int)0x80131506) : 134, process.ExitCode);
            Assert.DoesNotContain("unexpected", output);
            Assert.DoesNotContain("result", output);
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
        Check(root, "profile", "1", "result 42");
        // The limits for the frame of an optimized method don't apply if there is no other compiler
        Check(root, "largeframe", "1", "result 105");
        Check(root, "largeframe", "1", "Interpreter fallback: frame size: int64 [StrictInterpreter] StrictInterpreterTarget::LargeFrame");
        Check(root, "hugeframe", "1", "result invalid program");
        if (TestLibrary.CoreClrConfigurationDetection.IsCheckedRuntime || TestLibrary.CoreClrConfigurationDetection.IsDebugRuntime)
        {
            // Failing to optimize a method is no error if it has bytecode or can be compiled with MinOpts
            Check(root, "tier1", "1", "Interpreter fallback: JitInterpSkipOptimized: int32 [StrictInterpreter] StrictInterpreterTarget::Loop");
            // A method without any bytecode throws an exception
            Check(root, "filtered", "0", "result invalid program");
            Check(root, "filtered", "1", "Interpreter error: excluded by the JIT method filter");
            Check(root, "filtered", "2", ": excluded by the JIT method filter");
            Check(root, "once", "1", "Interpreter fallback: JitInterpSkipOptimized: int32 [StrictInterpreter] StrictInterpreterTarget::Loop");
        }
        if (OperatingSystem.IsWindows())
        {
            // Other platforms do not support varargs at all
            Check(root, "varargs", "0", "result invalid program");
            Check(root, "varargs", "1", "Interpreter error: varargs");
            Check(root, "varargs", "2", ": varargs");
        }
        Check(root, "missing", "1", "Failed to load the required interpreter optimizer");
        return 100;
    }
}
