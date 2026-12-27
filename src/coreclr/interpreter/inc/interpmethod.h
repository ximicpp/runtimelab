// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// This header contains the interpreter method / bytecode runtime representation.
// It is shared by the interpreter compiler library, the interpreter executor in
// the main coreclr library, and the JIT's interpreter-IR backend, so the layout
// is defined in exactly one place.

#ifndef _INTERPMETHOD_H_
#define _INTERPMETHOD_H_

#include "intopsshared.h"

#define INTERP_STACK_SLOT_SIZE 8u    // Alignment of each var offset on the interpreter stack
#define INTERP_STACK_ALIGNMENT 16u   // Alignment of interpreter stack at the start of a frame

#ifdef INTERPRETER_COMPILER_INTERNAL
#define COMPILER_SHARED_TYPE(compilerType, vmType, fieldName) compilerType fieldName
#else
#define COMPILER_SHARED_TYPE(compilerType, vmType, fieldName) vmType fieldName
class MethodDesc;
class MethodTable;
#endif

struct CallStubHeader;
struct InterpByteCodeStart;
struct PatchpointInfo;

// What INTOP_TIER_COUNT and INTOP_PATCHPOINT (a loop iteration) subtract from InterpMethod::tierCounter
#define INTERP_TIER_COUNT_CALL 32
#define INTERP_TIER_COUNT_LOOP 1

struct InterpMethod
{
#if DEBUG
    InterpMethod *self;
#endif
    COMPILER_SHARED_TYPE(CORINFO_METHOD_HANDLE, DPTR(MethodDesc), methodHnd);
    int32_t argsSize;
    int32_t allocaSize;
    void** pDataItems;
    // This stub is used for calling the interpreted method from JITted/AOTed code
    CallStubHeader *pCallStub;
    bool initLocals;
    bool unmanagedCallersOnly;
    bool publishSecretStubParam;
    bool isOptimized; // Made by the JIT, not by the interpreter's own compiler
    bool hasCombinedInstructions; // See interpcombinations.def and interpregisterforms.def. Breakpoints need separate instructions.
    int32_t codeSize; // size in int32_t slots
    // Counts down with calls and loop iterations; at zero the runtime is told that the method runs often. Several
    // threads update it without synchronization, so that some counts can get lost.
    int32_t tierCounter;
    int32_t isTierCountReported;
    // The bytecode that this one has replaced, or NULL. Frames from before that still run it.
    InterpByteCodeStart* pReplacedCode;
    // On-stack replacement. pPatchpointInfo tells where the IL locals are in the frame, or is NULL if a frame of this
    // bytecode can't switch to another one. pOsrCode is a list of optimized versions that such a frame can continue with.
    // Each of them starts at one loop head (osrILOffset), and its pOsrCode is the next one of the list.
    PatchpointInfo* pPatchpointInfo;
    InterpByteCodeStart* pOsrCode;
    int32_t osrILOffset;
    int32_t isOsrRequested;
#ifdef FEATURE_READYTORUN_AUXILIARY_MODULES
    int32_t auxiliaryEntryOpcodeIndex;
#endif // FEATURE_READYTORUN_AUXILIARY_MODULES

    // Maps Continuation.State (suspension-point index) to the byte offset of the matching
    // INTOP_HANDLE_CONTINUATION_RESUME opcode from InterpByteCodeStart.
    int32_t numSuspensionPoints;
    int32_t* suspensionPointIPOffsets;

#ifdef INTERPRETER_COMPILER_INTERNAL
    InterpMethod(
        CORINFO_METHOD_HANDLE methodHnd, int32_t argsSize, int32_t allocaSize,
        void** pDataItems, bool initLocals, bool unmanagedCallersOnly,
        bool publishSecretStubParam, bool isOptimized, int32_t codeSize, int32_t tierCounter
    )
    {
#if DEBUG
        this->self = this;
#endif
        this->methodHnd = methodHnd;
        this->argsSize = argsSize;
        this->allocaSize = allocaSize;
        this->pDataItems = pDataItems;
        this->initLocals = initLocals;
        this->unmanagedCallersOnly = unmanagedCallersOnly;
        this->publishSecretStubParam = publishSecretStubParam;
        this->isOptimized = isOptimized;
        this->hasCombinedInstructions = false;
        this->codeSize = codeSize;
        this->tierCounter = tierCounter;
        this->isTierCountReported = 0;
        this->pReplacedCode = NULL;
        this->pPatchpointInfo = NULL;
        this->pOsrCode = NULL;
        this->osrILOffset = -1;
        this->isOsrRequested = 0;
#ifdef FEATURE_READYTORUN_AUXILIARY_MODULES
        this->auxiliaryEntryOpcodeIndex = -1;
#endif // FEATURE_READYTORUN_AUXILIARY_MODULES
        this->numSuspensionPoints = 0;
        this->suspensionPointIPOffsets = NULL;
        pCallStub = NULL;
    }
#endif

    bool CheckIntegrity()
    {
#if DEBUG
        return this->self == this;
#else
        return true;
#endif
    }
};

// InterpByteCodeStart::callFrameSize if call sites must not remember the bytecode. No frame of this size fits on the stack.
#define INTERP_ASK_METHOD_FOR_CODE INT32_MAX

struct InterpByteCodeStart
{
#ifndef DPTR
    InterpMethod* const Method; // Pointer to the InterpMethod structure
#else
    DPTR(InterpMethod) const Method; // Pointer to the InterpMethod structure
#endif
    // For call sites that remember this bytecode: Method->allocaSize, or INTERP_ASK_METHOD_FOR_CODE once it is not the
    // current bytecode of its method any more. A call has to compare the size with the rest of the stack anyway, so it doesn't
    // need another check to find out that it must get the bytecode from the MethodDesc. Set by InterpEncodeOpcodes.
    int32_t callFrameSize;
    const int32_t* GetByteCodes() const
    {
        return reinterpret_cast<const int32_t*>(this + 1);
    }

#ifdef FEATURE_READYTORUN_AUXILIARY_MODULES
    void InitializeAuxiliaryEntry(uint32_t* activationFlag)
    {
        static_assert(sizeof(uintptr_t) == sizeof(int32_t));
        int32_t index = Method->auxiliaryEntryOpcodeIndex;
        assert(index >= 0 && index < Method->codeSize - 1);
        int32_t* entry = const_cast<int32_t*>(GetByteCodes()) + index;
        assert(InterpGetOpcode(entry[0]) == INTOP_SAFEPOINT_AND_SKIP);
        entry[1] = static_cast<int32_t>(reinterpret_cast<uintptr_t>(activationFlag));
        if (activationFlag != nullptr)
            entry[0] = INTOP_SAFEPOINT_TRY_ACTIVATE;
    }
#endif // FEATURE_READYTORUN_AUXILIARY_MODULES
};

// The data items of calls. A call site remembers the bytecode of its target, so that the next call reads neither the
// MethodDesc nor the InterpMethod of the callee. What it remembers is freed together with the bytecode of the caller.
// pCode is NULL or belongs to the target that the fields before it name, and these don't change once they are set. So a
// thread can read the fields in any order.
struct InterpCallTarget // INTOP_CALL, INTOP_CALL_NULLCHECK. The call sites of a method share it if they call the same method.
{
    COMPILER_SHARED_TYPE(CORINFO_METHOD_HANDLE, DPTR(MethodDesc), methodHnd);
    InterpByteCodeStart* pCode;
};

struct InterpVirtualCallSite // INTOP_CALLVIRT, INTOP_CALLVIRT_TAIL
{
    size_t dispatchToken;
    size_t dispatchTokenHash;
    // The type of the object in the first call. It stays NULL if the type could be unloaded before the caller.
    COMPILER_SHARED_TYPE(CORINFO_CLASS_HANDLE, DPTR(MethodTable), firstType);
    InterpByteCodeStart* pCode;
    size_t guessILOffset;
};

struct InterpDelegateCallSite // INTOP_CALLDELEGATE, INTOP_CALLDELEGATE_TAIL
{
    COMPILER_SHARED_TYPE(CORINFO_METHOD_HANDLE, DPTR(MethodDesc), invokeMethodHnd);
    // The entry point in the first delegate with a target object, or INTERP_UNKNOWN_ENTRY_POINT if it could be freed before
    // the caller. NULL if there was no such delegate yet.
    size_t firstEntryPoint;
    InterpByteCodeStart* pCode;
    size_t guessILOffset;
};
#define INTERP_UNKNOWN_ENTRY_POINT ((size_t)1)

struct InterpVirtualCalliSite // INTOP_CALLI with CalliFlags::Virtual, for example a call of IEnumerable<T>.GetEnumerator in shared code
{
    void* cookie;
    COMPILER_SHARED_TYPE(CORINFO_CLASS_HANDLE, DPTR(MethodTable), firstType);
    size_t guessILOffset;
};

// guessILOffset is the IL offset of the call in the first version of a method, as long as all calls have had the first target.
// The optimizer inlines such a target behind a check, see InterpGetGuesses. Otherwise it is INTERP_NO_GUESS.
#define INTERP_NO_GUESS SIZE_MAX

struct InterpIntervalMapEntry
{
    uint32_t startOffset = 0;
    uint32_t countBytes = 0; // If count is 0 then this is the end marker.
};

struct InterpAsyncSuspendData
{
    CORINFO_AsyncResumeInfo resumeInfo;

    COMPILER_SHARED_TYPE(CORINFO_CLASS_HANDLE, DPTR(MethodTable), continuationTypeHnd);

    InterpIntervalMapEntry* zeroedLocalsIntervals; // This will be used for the locals we need to keep live.
    InterpIntervalMapEntry* liveLocalsIntervals; // Following the end of this struct is the array of InterpIntervalMapEntry for live locals
    CorInfoContinuationFlags flags;
    int32_t keepAliveOffset; // Only needed if we have a generic context to keep alive
    InterpByteCodeStart* methodStartIP;
    COMPILER_SHARED_TYPE(CORINFO_CLASS_HANDLE, DPTR(MethodTable), asyncMethodReturnType);
    int32_t asyncMethodReturnTypePrimitiveSize; // 0 if not primitive, otherwise size in bytes
    int32_t continuationArgOffset;
    int32_t returnValueContinuationDataSize; // Aligned size of the return value in continuation data (0 if void). Live locals start after this offset.
    int32_t returnValueVarStackOffset; // Interpreter stack offset of the return value var (valid only when returnValueContinuationDataSize > 0)

    COMPILER_SHARED_TYPE(CORINFO_METHOD_HANDLE, DPTR(MethodDesc), captureSyncContextMethod);
    COMPILER_SHARED_TYPE(CORINFO_METHOD_HANDLE, DPTR(MethodDesc), restoreContextsOnSuspensionMethod);

    // Written into Continuation.State at suspend; matches the JIT encoding.
    int32_t suspensionPointIndex;
};

#endif // _INTERPMETHOD_H_
