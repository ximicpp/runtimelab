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

bool InterpreterTieringManager::OnMethodHot(InterpMethod* pMethod)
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

    pMethod->tierCounter = INT32_MAX;
    if (InterlockedExchange((LONG*)&pMethod->isTierCountReported, 1) != 0)
    {
        return false; // several threads can reach the count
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
        Optimize(pMD);
        return true;
    }

    EX_TRY
    {
        Enqueue(pMD);
    }
    EX_CATCH
    {
        // Out of memory. The method keeps the bytecode that it has.
    }
    EX_END_CATCH
    return false;
}

void InterpreterTieringManager::Enqueue(MethodDesc* pMD)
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
    pItem->pMD = pMD;
    pItem->hOwner = NULL;

    // Waiting for its optimization does not keep a dynamic method or a collectible assembly alive. The resolver of a dynamic
    // method keeps the assembly alive.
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
        Optimize(pItem->pMD);
        return;
    }

    // The MethodDesc is valid while this object is alive
    GCX_COOP();
    OBJECTREF owner = ObjectFromHandle(pItem->hOwner);
    DestroyShortWeakHandle(pItem->hOwner);
    if (owner != NULL)
    {
        GCPROTECT_BEGIN(owner);
        {
            GCX_PREEMP();
            Optimize(pItem->pMD);
        }
        GCPROTECT_END();
    }
}

void InterpreterTieringManager::Optimize(MethodDesc* pMD)
{
    CONTRACTL
    {
        NOTHROW;
        GC_TRIGGERS;
        MODE_PREEMPTIVE;
    }
    CONTRACTL_END;

#ifdef DEBUGGING_SUPPORTED
    if (CORDebuggerAttached())
    {
        return; // breakpoints are in the bytecode that the method has
    }
#endif

    HRESULT hr = S_OK;
    EX_TRY
    {
        InterpreterTier1CodeConfig config(pMD);
        pMD->JitCompileCode(&config);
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
