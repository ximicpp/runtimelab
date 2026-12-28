// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Text.Json;
using Xunit;

// Check the bytecode of the frames that execute after an explicit tail call, including a method
// that cannot be promoted even when the interpreter optimizer is available.
public class InterpreterCrashReport
{
    [Fact]
    public static void BytecodeOfMethods()
    {
        string coreRoot = Environment.GetEnvironmentVariable("CORE_ROOT")!;
        // The interpreter is a library, or the JIT makes the interpreted code too
        if (Directory.GetFiles(coreRoot, "*clrinterpreter*").Length == 0 && !IsInterpreted())
        {
            Console.WriteLine("This runtime has no interpreter.");
            return;
        }

        string directory = Directory.CreateTempSubdirectory("InterpreterCrashReport").FullName;
        try
        {
            using Process process = new();
            process.StartInfo.FileName = Path.Combine(coreRoot, "corerun");
            string assemblyDirectory = Path.GetDirectoryName(typeof(InterpreterCrashReport).Assembly.Location)!;
            process.StartInfo.ArgumentList.Add(Path.Combine(assemblyDirectory, "InterpreterCrash.dll"));
            process.StartInfo.UseShellExecute = false;
            IDictionary<string, string?> environment = process.StartInfo.Environment;
            environment.Remove("DOTNET_DbgEnableMiniDump");
            environment.Remove("DOTNET_EnableCrashReport");
            environment["DOTNET_EnableCrashReportOnly"] = "1";
            environment["DOTNET_CrashReportRootPath"] = directory;
            environment["DOTNET_InterpMode"] = "0";
            environment["DOTNET_Interpreter"] = "InterpreterCrash:*";
            environment["DOTNET_InterpTieredCompilation"] = "2";
            environment["DOTNET_InterpTieringThreshold"] = "1";
            process.Start();
            if (!process.WaitForExit(TimeSpan.FromMinutes(5)))
            {
                process.Kill();
                Assert.Fail("The process did not end.");
            }

            Assert.NotEqual(0, process.ExitCode);
            string report = File.ReadAllText(Directory.GetFiles(directory, "*.crashreport.json", SearchOption.AllDirectories).Single());
            bool hasOptimizer = Directory.GetFiles(coreRoot, "*clrjit_universal_interp_*").Length != 0;
            VerifyReport(report, hasOptimizer);
        }
        finally
        {
            Directory.Delete(directory, recursive: true);
        }
    }

    // The stack of the interpreter grows upwards, the native stack grows downwards
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static unsafe bool IsInterpreted()
    {
        int local;
        return IsBelow(&local);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static unsafe bool IsBelow(int* caller)
    {
        int local;
        return caller < &local;
    }

    private static void VerifyReport(string report, bool hasOptimizer)
    {
        using JsonDocument document = JsonDocument.Parse(report);
        JsonElement crashed = document.RootElement.GetProperty("payload").GetProperty("threads").EnumerateArray()
            .Single(thread => thread.GetProperty("crashed").GetString() == "true");
        JsonElement frames = crashed.GetProperty("stack_frames");
        string eligible = hasOptimizer ? "optimized" : "initial";
        VerifyFrame("InterpreterCrash.Main", eligible);
        VerifyFrame("InterpreterCrash.Optimized", eligible);
        VerifyFrame("InterpreterCrash.ExplicitTailCall", eligible);
        VerifyFrame("InterpreterCrash.NotOptimized", "initial");

        void VerifyFrame(string method, string expected)
        {
            JsonElement frame = frames.EnumerateArray().Single(frame =>
                frame.TryGetProperty("method_name", out JsonElement name) && name.GetString() == method);
            string? bytecode = frame.GetProperty("bytecode").GetString();
            Console.WriteLine($"{method} bytecode={bytecode}");
            Assert.Equal(expected, bytecode);
        }
    }
}
