// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Diagnostics;
using System.IO;
using System.Runtime.CompilerServices;
using Xunit;

public class ModuleSelection
{
    [Fact]
    public static void SelectLoadedModulesIndependently()
    {
        string root = Environment.GetEnvironmentVariable("CORE_ROOT");
        if (!RuntimeFeature.IsDynamicCodeCompiled || Directory.GetFiles(root, "*clrjit_universal_interp_*").Length == 0)
        {
            Console.WriteLine("The test requires a native JIT and the interpreter optimizer.");
            return;
        }

        const string first = "ModuleProbe:PickA";
        const string second = "ModuleProbe:PickB";
        const string both = first + " " + second;
        Check("AB", both, true, true);
        Check("BA", both, true, true);
        Check("parallel", both, true, true);
        Check("AB", first, true, false);
        Check("BA", second, false, true);
        Check("AB", "NoSuchModuleProbe:*", false, false);
        Check("AB", null, false, false);

        void Check(string order, string selector, bool a, bool b)
        {
            string app = Path.Combine(Path.GetDirectoryName(typeof(ModuleSelection).Assembly.Location), "ModuleSelectionChild.dll");
            ProcessStartInfo info = new(Path.Combine(root, "corerun"), [app, order]);
            info.InheritedHandles = [];
            info.RedirectStandardOutput = true;
            info.RedirectStandardError = true;
            info.Environment["DOTNET_InterpMode"] = "0";
            info.Environment.Remove("DOTNET_Interpreter");
            if (selector != null)
                info.Environment["DOTNET_Interpreter"] = selector;

            // Only interpreted methods can reach Tier1 with native tiering disabled.
            info.Environment["DOTNET_TieredCompilation"] = "0";
            info.Environment["DOTNET_InterpTieredCompilation"] = "2";
            info.Environment["DOTNET_InterpTieringThreshold"] = "1";
            info.Environment["DOTNET_JitDisasmSummary"] = "1";
            info.Environment.Remove("DOTNET_JitStdOutFile");
            ProcessTextOutput result = Process.RunAndCaptureText(info);
            string output = result.StandardOutput + result.StandardError;
            Console.WriteLine($"Order={order} Selector={selector ?? "<unset>"} Exit={result.ExitStatus.ExitCode}");
            string[] lines = output.Split('\n');
            foreach (string line in lines)
            {
                if (result.ExitStatus.ExitCode != 100 || line.Contains("JIT compiled ModuleProbe:"))
                    Console.WriteLine(line);
            }
            Assert.Equal(100, result.ExitStatus.ExitCode);
            Verify("PickA", a);
            Verify("PickB", b);
            Verify("OtherA", a);
            Verify("OtherB", b);
            Verify("Unmatched", false);
            Verify("Reloaded", false);

            void Verify(string method, bool interpreted)
            {
                string prefix = $"JIT compiled ModuleProbe:{method}()";
                string line = Assert.Single(lines, l => l.Contains(prefix));
                // Release omits the return type from JitDisasmSummary.
                string tier = interpreted ? "Tier1" : "FullOpts";
                Assert.True(line.Contains($"{prefix} [{tier},") || line.Contains($"{prefix}:int [{tier},"), line);
            }
        }
    }
}
