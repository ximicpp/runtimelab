// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

#include "common.h"

#if defined(FEATURE_INTERPRETER) && !defined(DACCESS_COMPILE)

#include "interpexec.h"
#include "interptiering.h"
#include "interplookahead.h"
#include <minipal/log.h>

InterpreterTieringManager::Mode InterpreterTieringManager::s_mode = Mode::Disabled;
DWORD InterpreterTieringManager::s_reportFallbacks = 0;
int32_t InterpreterTieringManager::s_osrLimit = 0;
int32_t InterpreterTieringManager::s_osrStress = 0;
AssemblyNamesList* InterpreterTieringManager::s_pExcludedAssemblies = NULL;
CrstStatic InterpreterTieringManager::s_lock;
CLREventStatic InterpreterTieringManager::s_workAvailableEvent;
InterpreterTieringManager::WorkItem* InterpreterTieringManager::s_pFirst = NULL;
InterpreterTieringManager::WorkItem* InterpreterTieringManager::s_pLast = NULL;
bool InterpreterTieringManager::s_isWorkerRunning = false;

// The background worker exits when it has had nothing to do for this long
static const DWORD WorkerTimeoutMs = 4000;

namespace
{
    // Compiles a method that already has bytecode. UnsafeJitFunction replaces the bytecode behind the method's entry
    // point, so there is no native code to set, except if the first compilation has not published its result yet.
    class InterpreterTier1CodeConfig final : public PrepareCodeConfig
    {
    public:
        InterpreterTier1CodeConfig(MethodDesc* pMD)
            : PrepareCodeConfig(NativeCodeVersion(pMD), FALSE, FALSE)
        {
            WRAPPER_NO_CONTRACT;
        }

        virtual bool IsForInterpreterTier1() const override
        {
            LIMITED_METHOD_CONTRACT;
            return true;
        }

        virtual PCODE IsJitCancellationRequested() override
        {
            LIMITED_METHOD_CONTRACT;
            return (PCODE)NULL;
        }

        virtual BOOL SetNativeCode(PCODE pCode, PCODE* ppAlternateCodeToUse) override
        {
            WRAPPER_NO_CONTRACT;
            return (GetMethodDesc()->GetNativeCode() == pCode) || PrepareCodeConfig::SetNativeCode(pCode, ppAlternateCodeToUse);
        }

        virtual CORJIT_FLAGS GetJitCompilationFlags() override
        {
            LIMITED_METHOD_CONTRACT;
            CORJIT_FLAGS flags;
            flags.Set(CORJIT_FLAGS::CORJIT_FLAG_TIER1);
            return flags;
        }
    };

    // Compiles a method for frames that are at a certain loop head. Nothing but the first version of the method refers
    // to the result, see InterpreterTieringManager::AddOsrVersion.
    class InterpreterOsrCodeConfig final : public PrepareCodeConfig
    {
    public:
        InterpreterOsrCodeConfig(MethodDesc* pMD, InterpMethod* pMethod, unsigned ilOffset)
            : PrepareCodeConfig(NativeCodeVersion(pMD), FALSE, FALSE)
            , m_pMethod(pMethod)
            , m_ilOffset(ilOffset)
        {
            WRAPPER_NO_CONTRACT;
        }

        virtual bool IsForInterpreterTier1() const override
        {
            LIMITED_METHOD_CONTRACT;
            return true;
        }

        virtual InterpMethod* GetInterpreterOSRMethod(unsigned* pILOffset) const override
        {
            LIMITED_METHOD_CONTRACT;
            *pILOffset = m_ilOffset;
            return m_pMethod;
        }

        virtual PCODE IsJitCancellationRequested() override
        {
            LIMITED_METHOD_CONTRACT;
            return (PCODE)NULL;
        }

        virtual BOOL SetNativeCode(PCODE pCode, PCODE* ppAlternateCodeToUse) override
        {
            LIMITED_METHOD_CONTRACT;
            return TRUE;
        }

        virtual CORJIT_FLAGS GetJitCompilationFlags() override
        {
            LIMITED_METHOD_CONTRACT;
            CORJIT_FLAGS flags;
            flags.Set(CORJIT_FLAGS::CORJIT_FLAG_TIER1);
            flags.Set(CORJIT_FLAGS::CORJIT_FLAG_OSR);
            return flags;
        }

    private:
        InterpMethod* m_pMethod;
        unsigned m_ilOffset;
    };
}

void InterpreterTieringManager::StaticInitialize()
{
    STANDARD_VM_CONTRACT;

    if (!g_pConfig->EnableInterpreter())
    {
        return;
    }

    switch (CLRConfig::GetConfigValue(CLRConfig::EXTERNAL_InterpTieredCompilation))
    {
        case 0:
            return;
        case 2:
            s_mode = Mode::Synchronous;
            break;
        default:
#ifdef FEATURE_MULTITHREADING
            s_mode = Mode::Background;
#else
            s_mode = Mode::Synchronous;
#endif
            break;
    }

    s_reportFallbacks = CLRConfig::GetConfigValue(CLRConfig::UNSUPPORTED_InterpReportFallbacks);

    if (CLRConfig::GetConfigValue(CLRConfig::EXTERNAL_InterpOSR) != 0)
    {
        s_osrStress = (int32_t)CLRConfig::GetConfigValue(CLRConfig::UNSUPPORTED_InterpOSRStress);
        s_osrLimit = (s_osrStress != 0) ? s_osrStress : (int32_t)CLRConfig::GetConfigValue(CLRConfig::UNSUPPORTED_InterpOSRLimit);
    }

    NewArrayHolder<WCHAR> wszExcludedAssemblies;
    IfFailThrow(CLRConfig::GetConfigValue(CLRConfig::EXTERNAL_InterpTieringExcludeAssemblies, &wszExcludedAssemblies));
    if ((wszExcludedAssemblies != NULL) && (wszExcludedAssemblies[0] != W('\0')))
    {
        s_pExcludedAssemblies = new AssemblyNamesList(wszExcludedAssemblies);
    }

    s_lock.Init(CrstLeafLock);
    s_workAvailableEvent.CreateAutoEvent(false);
}

const char* InterpreterTieringManager::GetIneligibleReason(NativeCodeVersion codeVersion)
{
    STANDARD_VM_CONTRACT;

    MethodDesc* pMD = codeVersion.GetMethodDesc();
    if (pMD->IsILStub())
    {
        return "IL stub"; // the IL is freed when the stub is compiled
    }
    if (!pMD->IsIL() && !pMD->IsLCGMethod() && !pMD->IsPInvoke())
    {
        return "no IL";
    }
    if (!codeVersion.IsDefaultVersion())
    {
        return "rewritten by a profiler";
    }
    if (pMD->IsJitOptimizationDisabled())
    {
        return "optimization disabled";
    }
    if (IsExcluded(pMD))
    {
        return "excluded assembly";
    }
#ifdef FEATURE_METADATA_UPDATER
    if (pMD->GetModule()->IsEditAndContinueEnabled())
    {
        return "Edit and Continue";
    }
#endif
    if (CORProfilerDisableTieredCompilation())
    {
        return "tiering disabled by a profiler";
    }
    return NULL;
}

void InterpreterTieringManager::ReportFallbackWorker(MethodDesc* pMD, const char* reason)
{
    STANDARD_VM_CONTRACT;

    SString name(SString::Utf8, "all methods");
    if (pMD != NULL)
    {
        name.Clear();
        pMD->GetFullMethodInfo(name);
    }
    minipal_log_print_info("Interpreter fallback: %s: %s\n", reason, name.GetUTF8());
    if (s_reportFallbacks == 2)
    {
        minipal_log_flush_info();
        EEPOLICY_HANDLE_FATAL_ERROR_WITH_MESSAGE(COR_E_EXECUTIONENGINE, W("The optimizing compiler of the interpreter does not compile a method"));
    }
}

// The number of calls and iterations until the bytecode of the method, which runs often, tells the tiering manager again
// that it is still used: a frame can be in a loop, or a debugger was attached when the method should have been optimized.
int32_t InterpreterTieringManager::GetNextCount(InterpMethod* pMethod)
{
    LIMITED_METHOD_CONTRACT;
    return ((pMethod->pPatchpointInfo != NULL) && (s_osrLimit > 0)) ? s_osrLimit : NextCallCount;
}

bool InterpreterTieringManager::OnMethodHot(InterpMethod* pMethod, bool isResumed)
{
    CONTRACTL
    {
        NOTHROW;
        GC_TRIGGERS;
        MODE_COOPERATIVE;
    }
    CONTRACTL_END;

    // This can run between a P/Invoke and the code that reads its error
    PreserveLastErrorHolder preserveLastError;

    pMethod->tierCounter = GetNextCount(pMethod);
    if (isResumed && (pMethod->pPatchpointInfo != NULL) && (s_osrLimit > 0))
    {
        pMethod->tierCounter = 1; // for the next patchpoint, a loop that often suspends would never get to zero there
    }
#ifdef DEBUGGING_SUPPORTED
    if (CORDebuggerAttached())
    {
        return false; // breakpoints are in the bytecode that the method has, it asks again
    }
#endif
    if ((s_osrStress != 0) || (InterlockedExchange((LONG*)&pMethod->isTierCountReported, 1) != 0))
    {
        return false; // several threads can reach the count, and patchpoints count on
    }

    MethodDesc* pMD = pMethod->methodHnd;
    if (pMD->GetInterpreterCode() == NULL)
    {
        // It was compiled before its first call, and only machine code has called it. OnLoopHot looks for the new version there.
        InterpreterLookahead::PublishCode(pMD);
    }
    if (s_mode == Mode::Synchronous)
    {
        GCX_PREEMP();
        Optimize(pMethod);
        return true;
    }

    EX_TRY
    {
        Enqueue(pMethod);
    }
    EX_CATCH
    {
        // Out of memory. The method keeps the bytecode that it has.
    }
    EX_END_CATCH
    return false;
}

InterpByteCodeStart* InterpreterTieringManager::FindOsrVersion(InterpMethod* pMethod, int32_t ilOffset)
{
    LIMITED_METHOD_CONTRACT;
    for (InterpByteCodeStart* pCode = VolatileLoad(&pMethod->pOsrCode); pCode != NULL; pCode = pCode->Method->pOsrCode)
    {
        if (pCode->Method->osrILOffset == ilOffset)
        {
            return pCode;
        }
    }
    return NULL;
}

InterpByteCodeStart* InterpreterTieringManager::OnLoopHot(InterpMethod* pMethod, int32_t ilOffset)
{
    CONTRACTL
    {
        NOTHROW;
        GC_TRIGGERS;
        MODE_COOPERATIVE;
    }
    CONTRACTL_END;

    // This can run between a P/Invoke and the code that reads its error
    PreserveLastErrorHolder preserveLastError;

    MethodDesc* pMD = pMethod->methodHnd;
    pMethod->tierCounter = GetNextCount(pMethod);
    if (s_osrStress == 0)
    {
        if (pMethod->isTierCountReported == 0)
        {
            OnMethodHot(pMethod, false);
            return NULL;
        }
        InterpByteCodeStart* pCurrentCode = pMD->GetInterpreterCode();
        if ((pCurrentCode == NULL) || (pCurrentCode->Method == pMethod))
        {
            return NULL; // The optimized version is not ready, or the compiler does not support the method
        }
    }
    if ((pMethod->pPatchpointInfo == NULL) || (s_osrLimit <= 0))
    {
        return NULL;
    }
#ifdef DEBUGGING_SUPPORTED
    if (CORDebuggerAttached())
    {
        return NULL; // the debugger may be stepping in the bytecode that the frame has
    }
#endif
#ifdef PROFILING_SUPPORTED
    if (CORProfilerPresent())
    {
        return NULL; // the profiler may have changed the IL of the method since the first compilation
    }
#endif

    InterpByteCodeStart* pCode = FindOsrVersion(pMethod, ilOffset);
    if (pCode == NULL)
    {
        int versionCount = 0;
        for (InterpByteCodeStart* pOther = pMethod->pOsrCode; pOther != NULL; pOther = pOther->Method->pOsrCode)
        {
            versionCount++;
        }
        if (((versionCount >= MaxOsrVersions) && (s_osrStress == 0)) ||
            (InterlockedExchange((LONG*)&pMethod->isOsrRequested, 1) != 0))
        {
            return NULL;
        }

        if ((s_mode != Mode::Synchronous) && (s_osrStress == 0))
        {
            EX_TRY
            {
                Enqueue(pMethod, ilOffset);
            }
            EX_CATCH
            {
                // Out of memory. The frame keeps the bytecode that it has.
            }
            EX_END_CATCH
            return NULL;
        }

        {
            GCX_PREEMP();
            Optimize(pMethod, ilOffset);
        }
        pCode = FindOsrVersion(pMethod, ilOffset);
    }
    return pCode;
}

void InterpreterTieringManager::AddOsrVersion(InterpMethod* pMethod, InterpByteCodeStart* pNewCode, int32_t ilOffset)
{
    LIMITED_METHOD_CONTRACT;

    // Only one thread at a time compiles for the method, see isOsrRequested
    pNewCode->Method->osrILOffset = ilOffset;
    pNewCode->Method->pOsrCode = pMethod->pOsrCode;
    VolatileStore(&pMethod->pOsrCode, pNewCode);
}

void InterpreterTieringManager::Enqueue(InterpMethod* pMethod, int32_t osrILOffset)
{
    CONTRACTL
    {
        THROWS;
        GC_TRIGGERS;
        MODE_COOPERATIVE;
    }
    CONTRACTL_END;

    NewHolder<WorkItem> pItem(new WorkItem());
    pItem->pNext = NULL;
    pItem->pMethod = pMethod;
    pItem->osrILOffset = osrILOffset;
    pItem->hOwner = NULL;

    // Waiting for its optimization does not keep a dynamic method or a collectible assembly alive. The resolver of a dynamic
    // method keeps the assembly alive.
    MethodDesc* pMD = pMethod->methodHnd;
    LoaderAllocator* pLoaderAllocator = pMD->GetLoaderAllocator();
    if (pMD->IsLCGMethod())
    {
        OBJECTREF resolver = pMD->AsDynamicMethodDesc()->GetLCGMethodResolver()->GetManagedResolver();
        _ASSERTE(resolver != NULL); // the caller runs the method
        pItem->hOwner = CreateShortWeakHandle(GetAppDomain()->GetHandleStore(), resolver);
    }
    else if (pLoaderAllocator->IsCollectible())
    {
        pItem->hOwner = CreateShortWeakHandle(GetAppDomain()->GetHandleStore(), pLoaderAllocator->GetExposedObject());
    }

    GCX_PREEMP();

    bool createWorker = false;
    {
        CrstHolder lock(&s_lock);
        if (s_pLast == NULL)
        {
            s_pFirst = pItem;
        }
        else
        {
            s_pLast->pNext = pItem;
        }
        s_pLast = pItem.Detach();

        if (!s_isWorkerRunning)
        {
            s_isWorkerRunning = true;
            createWorker = true;
        }
    }

    if (createWorker)
    {
        CreateBackgroundWorker();
    }
    else
    {
        s_workAvailableEvent.Set();
    }
}

void InterpreterTieringManager::CreateBackgroundWorker()
{
    STANDARD_VM_CONTRACT;

#ifdef FEATURE_MULTITHREADING
    EX_TRY
    {
        Thread* pThread = SetupUnstartedThread();
#ifdef FEATURE_COMINTEROP
        pThread->SetApartmentOfUnstartedThread(Thread::AS_InMTA);
#endif
        pThread->SetBackground(true);
        if (!pThread->CreateNewThread(0, BackgroundWorkerStart, pThread, W(".NET Interpreter Tiering")))
        {
            pThread->DecExternalCount(false);
            ThrowOutOfMemory();
        }
        pThread->StartThread();
    }
    EX_CATCH
    {
        // The methods keep the bytecode that they have. The next one that is queued tries again.
        CrstHolder lock(&s_lock);
        s_isWorkerRunning = false;
    }
    EX_END_CATCH
#else
    UNREACHABLE(); // Without threads, the mode is never Background
#endif // FEATURE_MULTITHREADING
}

#ifdef FEATURE_MULTITHREADING
DWORD WINAPI InterpreterTieringManager::BackgroundWorkerStart(LPVOID args)
{
    STANDARD_VM_CONTRACT;

    Thread* pThread = (Thread*)args;
    if (!pThread->HasStarted())
    {
        CrstHolder lock(&s_lock);
        s_isWorkerRunning = false;
        return 0;
    }

    ManagedThreadBase::KickOff(BackgroundWorkerMain, nullptr);

    GCX_PREEMP_NO_DTOR();
    DestroyThread(pThread);
    return 0;
}
#endif // FEATURE_MULTITHREADING

void InterpreterTieringManager::BackgroundWorkerMain(LPVOID)
{
    CONTRACTL
    {
        THROWS;
        GC_TRIGGERS;
        MODE_COOPERATIVE;
    }
    CONTRACTL_END;

    GCX_PREEMP();
    while (true)
    {
        WorkItem* pItem = TakeWork();
        if (pItem == NULL)
        {
            return;
        }
        ProcessWorkItem(pItem);
        delete pItem;
    }
}

// Waits for work. Returns NULL when the worker should exit.
InterpreterTieringManager::WorkItem* InterpreterTieringManager::TakeWork()
{
    STANDARD_VM_CONTRACT;

    bool timedOut = false;
    while (true)
    {
        {
            CrstHolder lock(&s_lock);
            WorkItem* pItem = s_pFirst;
            if (pItem != NULL)
            {
                s_pFirst = pItem->pNext;
                if (s_pFirst == NULL)
                {
                    s_pLast = NULL;
                }
                return pItem;
            }
            if (timedOut)
            {
                s_isWorkerRunning = false;
                return NULL;
            }
        }
        timedOut = (s_workAvailableEvent.Wait(WorkerTimeoutMs, FALSE) != WAIT_OBJECT_0);
    }
}

void InterpreterTieringManager::ProcessWorkItem(WorkItem* pItem)
{
    STANDARD_VM_CONTRACT;

    if (pItem->hOwner == NULL)
    {
        Optimize(pItem->pMethod, pItem->osrILOffset);
        return;
    }

    // The method is valid while this object is alive
    GCX_COOP();
    OBJECTREF owner = ObjectFromHandle(pItem->hOwner);
    DestroyShortWeakHandle(pItem->hOwner);
    if (owner != NULL)
    {
        GCPROTECT_BEGIN(owner);
        {
            GCX_PREEMP();
            Optimize(pItem->pMethod, pItem->osrILOffset);
        }
        GCPROTECT_END();
    }
}

void InterpreterTieringManager::Optimize(InterpMethod* pMethod, int32_t osrILOffset)
{
    CONTRACTL
    {
        NOTHROW;
        GC_TRIGGERS;
        MODE_PREEMPTIVE;
    }
    CONTRACTL_END;

    MethodDesc* pMD = pMethod->methodHnd;
    const bool isOsr = osrILOffset != NoOsr;

#ifdef DEBUGGING_SUPPORTED
    if (CORDebuggerAttached())
    {
        // It has attached while the method was in the queue. Let the method ask again.
        VolatileStore(isOsr ? &pMethod->isOsrRequested : &pMethod->isTierCountReported, 0);
        return;
    }
#endif

    HRESULT hr = S_OK;
    EX_TRY
    {
        if (isOsr)
        {
            InterpreterOsrCodeConfig config(pMD, pMethod, osrILOffset);
            pMD->JitCompileCode(&config);
            VolatileStore(&pMethod->isOsrRequested, 0); // if it fails, there are no more attempts
            pMethod->tierCounter = 1;                   // let the frame look for the new version soon
        }
        else
        {
            InterpreterTier1CodeConfig config(pMD);
            pMD->JitCompileCode(&config);
        }
    }
    EX_CATCH
    {
        // The method keeps the bytecode that it has
        hr = GET_EXCEPTION()->GetHR();
        STRESS_LOG2(LF_TIEREDCOMPILATION, LL_WARNING, "InterpreterTieringManager: optimizing %pM failed, hr=0x%x\n", pMD, hr);
    }
    EX_END_CATCH

    if (FAILED(hr))
    {
        EX_TRY
        {
            ReportFallback(pMD, "exception");
        }
        EX_CATCH
        {
            // Out of memory
        }
        EX_END_CATCH
    }
}

#endif // FEATURE_INTERPRETER && !DACCESS_COMPILE
