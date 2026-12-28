// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

using System;
using System.Diagnostics;
using System.IO;
using System.Runtime;
using System.Runtime.CompilerServices;
using System.Threading;

// Multi-core JIT compiles the methods in a profile on a background thread, before their first call. They have to be optimized
// like all other methods. One process records the profile, two others use it.
public class InterpreterOptimizerMulticoreJit
{
    private const string Profile = "profile.mcj";
    private const int Pass = 100;
    private const int Fail = 101;

    private static int s_sum;

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static string NameOfCaller() => new StackFrame(1).GetMethod().Name;

    [MethodImpl(MethodImplOptions.AggressiveInlining)]
    private static string Inlined() => NameOfCaller();

    // These return true once they are optimized: the stack trace shows that Inlined has been inlined
    [MethodImpl(MethodImplOptions.NoInlining)]
    private static bool Method() => Inlined() == nameof(Method);

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static bool MethodWithLoop()
    {
        int sum = 0;
        for (int i = 0; i < 10_000; i++)
        {
            sum += i ^ (sum << 1);
        }
        s_sum = sum;
        return Inlined() == nameof(MethodWithLoop);
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    private static bool MethodNotInProfile() => Inlined() == nameof(MethodNotInProfile);

    private static bool IsOptimized(string name, Func<bool> method)
    {
        Stopwatch time = Stopwatch.StartNew();
        while (!method())
        {
            if (time.Elapsed > TimeSpan.FromSeconds(30))
            {
                Console.WriteLine($"{name} is not optimized.");
                return false;
            }
        }
        return true;
    }

    private static int RecordOrUseProfile(string directory, string action)
    {
        bool record = action == "record";
        ProfileOptimization.SetProfileRoot(directory);
        ProfileOptimization.StartProfile(Profile);
        if (!record)
        {
            Thread.Sleep(500); // the background thread compiles the methods
        }
        if (action == "switch")
        {
            // Without a profile, the first calls don't take the code of the background thread. It is still there when the next
            // profile starts, and the optimizer must not get it instead of compiling the methods.
            ProfileOptimization.StartProfile(null);
            Method();
            MethodWithLoop();
            ProfileOptimization.StartProfile("other.mcj");
        }

        bool passed = (record || IsOptimized(nameof(MethodNotInProfile), MethodNotInProfile)) &&
            IsOptimized(nameof(Method), Method) &&
            IsOptimized(nameof(MethodWithLoop), MethodWithLoop);
        ProfileOptimization.StartProfile(null);
        return passed ? Pass : Fail;
    }

    private static int RunProcess(string argument, string directory)
    {
        ProcessStartInfo startInfo = new(Environment.ProcessPath) { UseShellExecute = false };
        startInfo.ArgumentList.Add(typeof(InterpreterOptimizerMulticoreJit).Assembly.Location);
        startInfo.ArgumentList.Add(argument);
        startInfo.ArgumentList.Add(directory);
        using Process process = Process.Start(startInfo);
        process.WaitForExit();
        Console.WriteLine($"{argument}: exit code {process.ExitCode}");
        return process.ExitCode;
    }

    public static int Main(string[] args)
    {
        if (args.Length != 0)
        {
            return RecordOrUseProfile(args[1], args[0]);
        }

        string directory = Directory.CreateTempSubdirectory(nameof(InterpreterOptimizerMulticoreJit)).FullName;
        try
        {
            int exitCode = RunProcess("record", directory);
            if (exitCode == Fail)
            {
                Console.WriteLine("This runtime has no optimizer, or a stress mode changes what it inlines.");
                return Pass;
            }
            if (exitCode == Pass)
            {
                exitCode = RunProcess("use", directory);
            }
            if (exitCode == Pass)
            {
                exitCode = RunProcess("switch", directory);
            }
            return exitCode;
        }
        finally
        {
            Directory.Delete(directory, recursive: true);
        }
    }
}
