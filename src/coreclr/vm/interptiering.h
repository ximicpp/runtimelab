// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

#ifndef _INTERPTIERING_H_
#define _INTERPTIERING_H_

#if defined(FEATURE_INTERPRETER) && !defined(DACCESS_COMPILE)

// Two-step compilation of interpreted methods. The interpreter's own compiler compiles a method when it is first
// called; it is fast and supports everything. Its bytecode counts calls and loop iterations. Methods that run often
// are compiled again by the optimizing compiler (see InterpreterJitManager::GetOptimizingCompiler), which also produces
// bytecode. The new bytecode replaces the old one for the calls that start after that. Frames that already run keep
// the old bytecode, which stays allocated as long as the method does.
//
// This has nothing to do with TieredCompilationManager, which needs a JIT and is disabled when methods are interpreted.
class InterpreterTieringManager
{
public:
    enum class Mode
    {
        Disabled = 0,
        Background = 1,  // compile on a background thread
        Synchronous = 2, // compile on the thread that runs the method: for testing, and for runtimes without threads
    };

    static void StaticInitialize();

    static Mode GetMode()
    {
        LIMITED_METHOD_CONTRACT;
        return s_mode;
    }

    // Called before the first method is compiled if there is no optimizing compiler
    static void Disable()
    {
        LIMITED_METHOD_CONTRACT;
        s_mode = Mode::Disabled;
        s_oneCompiler = 0;
    }

    // Whether the optimizing compiler also does the first compilation of each method (DOTNET_InterpOneCompiler)
    static bool IsOneCompiler()
    {
        LIMITED_METHOD_CONTRACT;
        return IsStrict() || (s_oneCompiler == 1);
    }

    // A build without the original compiler is always strict.
    static bool IsStrict()
    {
        LIMITED_METHOD_CONTRACT;
#ifdef FEATURE_JIT_AS_INTERP_BACKEND
        return true;
#else
        return s_oneCompiler > 1;
#endif
    }

    static bool IsOptimizerNeeded()
    {
        LIMITED_METHOD_CONTRACT;
        return IsOneCompiler() || (s_mode != Mode::Disabled);
    }

    // Excluded methods keep their initial bytecode and are not inlined into optimized methods.
    static bool IsExcluded(MethodDesc* pMD)
    {
        WRAPPER_NO_CONTRACT;
        return (s_pExcludedAssemblies != NULL) && s_pExcludedAssemblies->IsInList(pMD->GetModule()->GetAssembly()->GetSimpleName());
    }

    // Whether the first compilation of the code version should count calls and loop iterations
    static bool IsEligible(NativeCodeVersion codeVersion)
    {
        WRAPPER_NO_CONTRACT;
        return (s_mode != Mode::Disabled) && (GetIneligibleReason(codeVersion) == NULL);
    }

    // Why the method keeps the bytecode of the interpreter's own compiler, or NULL if it can be optimized
    static const char* GetIneligibleReason(NativeCodeVersion codeVersion);

    // Prints a method that the optimizing compiler does not compile, or only without optimizations
    // (DOTNET_InterpReportFallbacks). A method without any bytecode is fatal in strict mode, even when reporting is off.
    static void ReportFallback(MethodDesc* pMD, const char* reason, bool isFatal = IsStrict())
    {
        WRAPPER_NO_CONTRACT;
        if (isFatal || ((s_reportFallbacks != 0) && IsOptimizerNeeded()))
        {
            ReportFallbackWorker(pMD, reason, isFatal);
        }
    }

    // Called by the bytecode of a method when its count is reached. Returns true if the method has new bytecode already.
    static bool OnMethodHot(InterpMethod* pMethod);

private:
    struct WorkItem
    {
        WorkItem* pNext;
        MethodDesc* pMD;
        OBJECTHANDLE hOwner; // weak handle for dynamic methods and collectible assemblies, otherwise NULL
    };

    static void Enqueue(MethodDesc* pMD);
    static void CreateBackgroundWorker();
    static DWORD WINAPI BackgroundWorkerStart(LPVOID args);
    static void BackgroundWorkerMain(LPVOID args);
    static WorkItem* TakeWork();
    static void ProcessWorkItem(WorkItem* pItem);
    static void Optimize(MethodDesc* pMD);
    static void ReportFallbackWorker(MethodDesc* pMD, const char* reason, bool isFatal);

    static Mode s_mode;
    static DWORD s_oneCompiler;
    static DWORD s_reportFallbacks;
    static AssemblyNamesList* s_pExcludedAssemblies; // NULL if there are none
    static CrstStatic s_lock; // protects the fields below
    static CLREventStatic s_workAvailableEvent;
    static WorkItem* s_pFirst;
    static WorkItem* s_pLast;
    static bool s_isWorkerRunning;
};

#endif // FEATURE_INTERPRETER && !DACCESS_COMPILE

#endif // _INTERPTIERING_H_
