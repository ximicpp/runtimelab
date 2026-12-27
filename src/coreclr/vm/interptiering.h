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
// A frame that runs a loop for a long time can switch, too (on-stack replacement, OSR). Loops start with a patchpoint. If
// the iterations go on after the method has been optimized, it is compiled again for an entry at this patchpoint. No
// call uses this bytecode. The frame stays where it is: the arguments and IL locals of the old bytecode have fixed
// offsets, and the new one takes over the values at its start.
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
    // (DOTNET_InterpReportFallbacks). isError means that the method has no bytecode at all.
    static void ReportFallback(MethodDesc* pMD, const char* reason, bool isError = false)
    {
        WRAPPER_NO_CONTRACT;
        if ((s_reportFallbacks != 0) && IsOptimizerNeeded())
        {
            ReportFallbackWorker(pMD, reason, isError);
        }
    }

    // Called by the bytecode of a method when its count is reached. Returns true if the method has new bytecode already.
    // isResumed: the frame has to keep its bytecode until a patchpoint.
    static bool OnMethodHot(InterpMethod* pMethod, bool isResumed);

    // Called by a patchpoint when the count is reached. Returns the bytecode that the frame continues with, or NULL.
    static InterpByteCodeStart* OnLoopHot(InterpMethod* pMethod, int32_t ilOffset);

    // Called when the first version of a method has been compiled
    static void InitializeFirstVersion(InterpMethod* pMethod)
    {
        LIMITED_METHOD_CONTRACT;
        if (s_osrStress != 0)
        {
            pMethod->tierCounter = 1; // the first call sets it
        }
    }

    // Adds bytecode for the frames of another one, see InterpMethod::pOsrCode
    static void AddOsrVersion(InterpMethod* pMethod, InterpByteCodeStart* pNewCode, int32_t ilOffset);

private:
    struct WorkItem
    {
        WorkItem* pNext;
        MethodDesc* pMD;
        InterpMethod* pOsrMethod; // for on-stack replacement, otherwise NULL
        int32_t osrILOffset;
        OBJECTHANDLE hOwner; // weak handle for dynamic methods and collectible assemblies, otherwise NULL
    };

    static const int MaxOsrVersions = 4;

    static int32_t GetNextCount(InterpMethod* pMethod);
    static InterpByteCodeStart* FindOsrVersion(InterpMethod* pMethod, int32_t ilOffset);
    static void Enqueue(MethodDesc* pMD, InterpMethod* pOsrMethod = NULL, int32_t osrILOffset = 0);
    static void CreateBackgroundWorker();
    static DWORD WINAPI BackgroundWorkerStart(LPVOID args);
    static void BackgroundWorkerMain(LPVOID args);
    static WorkItem* TakeWork();
    static void ProcessWorkItem(WorkItem* pItem);
    static void Optimize(MethodDesc* pMD, InterpMethod* pOsrMethod = NULL, int32_t osrILOffset = 0);
    static void ReportFallbackWorker(MethodDesc* pMD, const char* reason, bool isError);

    static Mode s_mode;
    static DWORD s_oneCompiler;
    static DWORD s_reportFallbacks;
    static int32_t s_osrLimit;  // 0: no on-stack replacement
    static int32_t s_osrStress; // see InterpOSRStress
    static AssemblyNamesList* s_pExcludedAssemblies; // NULL if there are none
    static CrstStatic s_lock; // protects the fields below
    static CLREventStatic s_workAvailableEvent;
    static WorkItem* s_pFirst;
    static WorkItem* s_pLast;
    static bool s_isWorkerRunning;
};

#endif // FEATURE_INTERPRETER && !DACCESS_COMPILE

#endif // _INTERPTIERING_H_
