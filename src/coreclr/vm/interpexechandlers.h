// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// Turns the handlers of the interpreter loop into functions that jump to each other. Included by interpexec.cpp.
//
// In one large function, the compiler has to find registers for everything that hundreds of handlers use, and the code of one
// handler has an influence on all others. In small functions with fixed parameters, the state of the interpreter is in the
// same registers all the time. This needs guaranteed tail calls and a calling convention without callee-saved registers.

#ifndef _INTERPEXECHANDLERS_H_
#define _INTERPEXECHANDLERS_H_

#define HANDLER_FUNCTION __attribute__((preserve_none)) void

// loopStart is the last target of a loop, see INTOP_LOOP. words1 and words2 are the first slots of the instruction, or what
// INTOP_GOTO passes to a shared part of several handlers.
#define HANDLER_PARAMETERS \
    const int32_t* currentIp, int8_t* stack, const char* firstHandler, InterpMethodContextFrame* pFrame, InterpMethod* pMethod, \
    InterpThreadContext* pThreadContext, InterpreterFrame* pInterpreterFrame, const int32_t* loopStart, uint64_t words1, uint64_t words2, \
    uint64_t lastInteger, VectorRegister lastFloat
#define HANDLER_ARGUMENTS \
    ip, stack, firstHandler, pFrame, pMethod, pThreadContext, pInterpreterFrame, loopStart, words1, words2, lastInteger, lastFloat

// The result of the instruction before is not only in its slot, but also in lastInteger or lastFloat, for the forms in
// interpregisterforms.def. Both are undefined unless the handler before has passed them with INTOP_NEXT_WITH_RESULT.
typedef float VectorRegister __attribute__((vector_size(8)));
#if defined(HOST_ARM64) && !defined(_DEBUG)
#define UNDEFINED_RESULT(integer, vector) __asm__("" : "=r"(integer), "=w"(vector)) // takes no instruction
#elif defined(HOST_AMD64) && !defined(_DEBUG)
// Takes no instruction, either. Clang has no constraint for a vector of 8 bytes, but a double is in the same registers.
#define UNDEFINED_RESULT(integer, vector) \
    do \
    { \
        double undefined; \
        __asm__("" : "=r"(integer), "=x"(undefined)); \
        (vector) = __builtin_bit_cast(VectorRegister, undefined); \
    } while (0)
#else
#define UNDEFINED_RESULT(integer, vector) do { (integer) = 0xCDCDCDCDCDCDCDCD; (vector) = (VectorRegister)(integer); } while (0)
#endif

typedef HANDLER_FUNCTION Handler(HANDLER_PARAMETERS);

// ip in a handler. Arm64 has the opcode and three operands in words1 and words2 when a handler starts. It loads them with one
// instruction, which takes less time than one load for each of them. On x64, the handler loads its first operand to words2, see
// READ_FIRST_OPERAND, and nothing passes the opcode: the handler knows it, see READ_OPCODE.
class HandlerIP
{
    const int32_t* m_ip;
    const uint64_t m_words1;
    const uint64_t m_words2;
    bool m_moved = false;

public:
    FORCEINLINE HandlerIP(const int32_t* ip, uint64_t words1, uint64_t words2)
        : m_ip(ip), m_words1(words1), m_words2(words2)
    {
    }

    FORCEINLINE operator const int32_t*() const { return m_ip; }

    FORCEINLINE int32_t operator[](int index) const
    {
#ifdef TARGET_ARM64
        if (__builtin_constant_p(index) && (index >= 0) && (index < 4) && !m_moved)
        {
            return (int32_t)(((index < 2) ? m_words1 : m_words2) >> ((index & 1) * 32));
        }
#else
        if (__builtin_constant_p(index) && (index == 1) && !m_moved)
        {
            return (int32_t)m_words2;
        }
#endif
        return m_ip[index];
    }

    FORCEINLINE HandlerIP& operator=(const int32_t* ip)
    {
        m_ip = ip;
        m_moved = true;
        return *this;
    }
    FORCEINLINE HandlerIP& operator+=(int count) { return *this = m_ip + count; }
    FORCEINLINE void operator++(int) { *this = m_ip + 1; }
};

#ifdef TARGET_ARM64
FORCEINLINE uint64_t ReadBytecodeWords(const int32_t* ip)
{
    uint64_t words;
    memcpy(&words, ip, sizeof(words));
    return words;
}
#define READ_WORDS words1 = ReadBytecodeWords(ip); words2 = ReadBytecodeWords(ip + 2)
#define READ_OPCODE
#define READ_FIRST_OPERAND(op)
#define KEEP_JUMPS_APART(handler)
// The position of the handler is in the bits above the opcode. It takes one instruction to add it.
#define HANDLER_POSITION_BIT INTERP_OPCODE_BITS
#define HANDLER_POSITION_UNIT 1
#define NEXT_HANDLER GetHandler(firstHandler, words1)
#else
FORCEINLINE uint64_t ReadBytecodeWords(const int32_t* ip)
{
    return (uint32_t)*ip;
}
#define READ_WORDS __asm__("" : "=r"(words1), "=r"(words2)) // not used, so any value will do
#define READ_OPCODE words1 = (uint32_t)s_opcodeSlots[ownOpcode]

// The position of the handler is in the upper half of the slot of the opcode. One instruction loads it, and one multiplies it by 8
// and adds the address of the first handler. Without optimizations, the handlers are too large for this.
#define HANDLER_POSITION_BIT 16
#ifdef __OPTIMIZE__
#define HANDLER_POSITION_UNIT 8
#else
#define HANDLER_POSITION_UNIT 64
#endif
#define NEXT_HANDLER ((Handler*)(firstHandler + (size_t)((const uint16_t*)(const int32_t*)ip)[1] * HANDLER_POSITION_UNIT))

// The first instruction of a handler loads the first operand, which is the position of the result in most instructions. Intel
// processors use the lowest bits of the address of a load instruction to remember whether it has to wait for the addresses of all
// earlier stores. Loads of local variables often have to. If the one of this operand had the same bits as one of them, it would
// wait too, and each result for the one before. But such loads are rarely at a multiple of 64 bytes, where the handlers start, see
// HANDLER_ALIGNMENT. The asm keeps the compiler from moving other loads up.
#define READ_FIRST_OPERAND(op) \
        if constexpr (s_instructionLengths[op] != 1) \
        { \
            words2 = (uint64_t)(int64_t)currentIp[1]; \
            __asm__ volatile("" : : "r"(words2) : "memory"); \
        }
// Without the asm, clang can use one jump for both ways of a conditional branch. The processor predicts two of them better.
#define KEEP_JUMPS_APART(handler) __asm__("" : "+r"(handler))
#endif

// slot is the slot of an opcode, see InterpEncodeOpcode
FORCEINLINE Handler* GetHandler(const char* firstHandler, uint64_t slot)
{
    return (Handler*)(firstHandler + (size_t)((uint32_t)slot >> HANDLER_POSITION_BIT) * HANDLER_POSITION_UNIT);
}

#define HANDLER_LOCALS \
    [[maybe_unused]] HandlerIP ip(currentIp, words1, words2); \
    [[maybe_unused]] int32_t returnOffset, callArgsOffset, methodSlot; \
    [[maybe_unused]] bool frameNeedsTailcallUpdate, isGenericContinuation; \
    [[maybe_unused]] MethodDesc* targetMethod; \
    [[maybe_unused]] const size_t* pShape; \
    [[maybe_unused]] ExceptionClauseArgs* const pExceptionClauseArgs = pInterpreterFrame->GetExceptionClauseArgs(); \
    [[maybe_unused]] const TADDR frameListEnd = (TADDR)pInterpreterFrame - INTERP_FRAME_LIST_SIZE;

#define JUMP_TO_HANDLER_WITH_RESULT(handler) [[clang::musttail]] return (handler)(HANDLER_ARGUMENTS)
#define JUMP_TO_HANDLER(handler) \
    do \
    { \
        UNDEFINED_RESULT(lastInteger, lastFloat); \
        JUMP_TO_HANDLER_WITH_RESULT(handler); \
    } while (0)

#define INTOP_CASE(op) \
    } \
    static HANDLER_FUNCTION Handler_ ## op(HANDLER_PARAMETERS) \
    { \
        READ_FIRST_OPERAND(op) \
        [[maybe_unused]] constexpr InterpOpcode ownOpcode = op; \
        HANDLER_LOCALS

#define INTOP_NEXT_USING(jump) \
    do \
    { \
        READ_WORDS; \
        Handler* nextHandler = NEXT_HANDLER; \
        KEEP_JUMPS_APART(nextHandler); \
        jump(nextHandler); \
    } while (0)
#define INTOP_NEXT INTOP_NEXT_USING(JUMP_TO_HANDLER)

// The next instruction can take the result from a register, see LastResult
#define INTOP_NEXT_WITH_RESULT(result) \
    do \
    { \
        lastInteger = (result).integer; \
        lastFloat = (result).vector; \
        INTOP_NEXT_USING(JUMP_TO_HANDLER_WITH_RESULT); \
    } while (0)

// Runs the instruction at ip with a different opcode
#define INTOP_DISPATCH(op) \
    do \
    { \
        uint32_t opcode = (uint32_t)(op); \
        READ_WORDS; \
        words1 = (words1 >> 32 << 32) | opcode; \
        JUMP_TO_HANDLER(GetHandler(firstHandler, opcode)); \
    } while (0)

// The method of the first frame returns, so InterpExecMethod does too
#define INTOP_RETURN do { pThreadContext->pStackPointer = pFrame->pStack; return; } while (0)

// Few methods use localloc. Without the call that frees its memory, a return needs no native frame.
#undef INTOP_EXIT_FRAME
#define INTOP_EXIT_FRAME \
    do \
    { \
        if (UNLIKELY(pThreadContext->frameDataAllocator.HasInfos())) \
        { \
            JUMP_TO_HANDLER(ExitFrameWithLocalloc); \
        } \
        INTOP_EXIT_FRAME_NO_LOCALLOC; \
    } while (0)

// Rare calls are in functions of their own, so the handlers don't need a native frame for them
#undef INTERP_THROW
#define INTERP_THROW(exType) do { words1 = (uint64_t)(exType); JUMP_TO_HANDLER(ThrowException); } while (0)

// PollThread calls the handler of the same instruction again. loopStart tells it that this has been done, because
// g_TrapReturningThreads can still be set.
#define POLLED ((const int32_t*)1)
#define INTOP_POLL() \
    do \
    { \
        if (UNLIKELY(g_TrapReturningThreads)) \
        { \
            if (loopStart != POLLED) \
            { \
                READ_OPCODE; \
                JUMP_TO_HANDLER(PollThread); \
            } \
            loopStart = NULL; \
        } \
    } while (0)

// The same for a method that has just been called, see InterpMethod::pollOnEntry
#define INTOP_POLL_CALLEE() \
    do \
    { \
        if (UNLIKELY(g_TrapReturningThreads)) \
        { \
            READ_WORDS; \
            words1 = ReadBytecodeWords(ip); \
            JUMP_TO_HANDLER(PollCallee); \
        } \
    } while (0)

// Continues with the instruction at ip, whose handler is known
#define INTOP_CONTINUE_WITH(op) \
    do \
    { \
        READ_WORDS; \
        JUMP_TO_HANDLER(Handler_ ## op); \
    } while (0)

// Jumps to ip + offset. There is no conditional move in a conditional branch, so ip doesn't depend on the operands of the comparison.
#define INTOP_JUMP(offset) \
    do \
    { \
        const int32_t* target = ip + (offset); \
        __asm__ volatile(""); \
        ip = target; \
        INTOP_NEXT; \
    } while (0)

// The same for the branch at the end of a loop. The processor can't run the next iteration before it has the new ip, and that
// depends on ip and on the offset in the bytecode. With this comparison, which it predicts, the start of the loop comes from a
// register instead. The asm is volatile, so that the compiler does not merge both ways into a conditional select.
#define INTOP_LOOP(offset) \
    do \
    { \
        const int32_t* target = ip + (offset); \
        if (LIKELY(target == loopStart)) \
        { \
            __asm__ volatile("" : "=r"(target) : "0"(loopStart)); \
        } \
        else \
        { \
            loopStart = target; \
        } \
        ip = target; \
        INTOP_NEXT; \
    } while (0)

// Shared parts of several handlers are functions too. INTOP_GOTO passes the variables that they use.
#define INTOP_GOTO(label) INTOP_GOTO_ ## label
#define INTOP_LABEL(label) INTOP_LABEL_ ## label

// The parts that call targetMethod
#define INTOP_GOTO_CALL(function, isTailCall) \
    do \
    { \
        words1 = (uint64_t)targetMethod | ((isTailCall) ? 1 : 0); \
        words2 = (uint32_t)returnOffset | ((uint64_t)(uint32_t)callArgsOffset << 32); \
        JUMP_TO_HANDLER(function); \
    } while (0)
#define INTOP_GOTO_CALL_OR_TAILCALL_INTERP_METHOD INTOP_GOTO_CALL(CallMethod, frameNeedsTailcallUpdate)
#define INTOP_GOTO_CALL_INTERP_METHOD INTOP_GOTO_CALL(CallMethod, false)
#define INTOP_GOTO_CALL_INTERP_SLOT do { targetMethod = (MethodDesc*)pMethod->pDataItems[methodSlot]; INTOP_GOTO_CALL_INTERP_METHOD; } while (0)
#define INTOP_GOTO_PREPARE_AND_CALL_OR_TAILCALL_METHOD INTOP_GOTO_CALL(PrepareAndCallMethod, frameNeedsTailcallUpdate)
#define INTOP_GOTO_PREPARE_AND_CALL_METHOD INTOP_GOTO_CALL(PrepareAndCallMethod, false)
#define INTOP_GOTO_CALL_COMPILED_METHOD INTOP_GOTO_CALL(CallCompiledMethod, false)

#define INTOP_LABEL_CALL(function) \
    } \
    static NOINLINE HANDLER_FUNCTION function(HANDLER_PARAMETERS) \
    { \
        HANDLER_LOCALS \
        targetMethod = (MethodDesc*)(words1 & ~(uint64_t)1); \
        frameNeedsTailcallUpdate = (words1 & 1) != 0; \
        returnOffset = (int32_t)words2; \
        callArgsOffset = (int32_t)(words2 >> 32);
#define INTOP_LABEL_CALL_OR_TAILCALL_INTERP_METHOD INTOP_LABEL_CALL(CallMethod)
#define INTOP_LABEL_PREPARE_AND_CALL_OR_TAILCALL_METHOD INTOP_LABEL_CALL(PrepareAndCallMethod)
#define INTOP_LABEL_CALL_COMPILED_METHOD INTOP_LABEL_CALL(CallCompiledMethod)

#define INTOP_GOTO_CALL_SHAPE \
    do \
    { \
        words1 = (uint64_t)pShape; \
        words2 = (uint32_t)returnOffset | ((uint64_t)(uint32_t)callArgsOffset << 32); \
        JUMP_TO_HANDLER(CallShape); \
    } while (0)
#define INTOP_LABEL_CALL_SHAPE \
    } \
    static NOINLINE HANDLER_FUNCTION CallShape(HANDLER_PARAMETERS) \
    { \
        HANDLER_LOCALS \
        pShape = (const size_t*)words1; \
        returnOffset = (int32_t)words2; \
        callArgsOffset = (int32_t)(words2 >> 32);

// These start with the first slots of the instruction like a handler. All but the first need to know which opcode it was.
#define INTOP_GOTO_CALL_WITHOUT_CODE JUMP_TO_HANDLER(CallWithoutCode)
#define INTOP_LABEL_CALL_WITHOUT_CODE \
    } \
    static NOINLINE HANDLER_FUNCTION CallWithoutCode(HANDLER_PARAMETERS) \
    { \
        HANDLER_LOCALS
#define INTOP_GOTO_CALLVIRT_OR_TAIL do { READ_OPCODE; JUMP_TO_HANDLER(CallVirt); } while (0)
#define INTOP_GOTO_CALLI_OR_TAIL do { READ_OPCODE; JUMP_TO_HANDLER(CallI); } while (0)
#define INTOP_GOTO_CALLDELEGATE_OR_TAIL do { READ_OPCODE; JUMP_TO_HANDLER(CallDelegate); } while (0)
#define INTOP_GOTO_HANDLE_CONTINUATION do { READ_OPCODE; JUMP_TO_HANDLER(HandleContinuation); } while (0)
#define INTOP_LABEL_OF_TWO(function, variable, op) \
    } \
    static NOINLINE HANDLER_FUNCTION function(HANDLER_PARAMETERS) \
    { \
        HANDLER_LOCALS \
        variable = (InterpGetOpcode((uint32_t)words1) == (op));
#define INTOP_LABEL_CALLVIRT_OR_TAIL INTOP_LABEL_OF_TWO(CallVirt, frameNeedsTailcallUpdate, INTOP_CALLVIRT_TAIL)
#define INTOP_LABEL_CALLI_OR_TAIL INTOP_LABEL_OF_TWO(CallI, frameNeedsTailcallUpdate, INTOP_CALLI_TAIL)
#define INTOP_LABEL_CALLDELEGATE_OR_TAIL INTOP_LABEL_OF_TWO(CallDelegate, frameNeedsTailcallUpdate, INTOP_CALLDELEGATE_TAIL)
#define INTOP_LABEL_HANDLE_CONTINUATION INTOP_LABEL_OF_TWO(HandleContinuation, isGenericContinuation, INTOP_HANDLE_CONTINUATION_GENERIC)

// The handlers have to be close to each other, see InitializeOpcodeSlots. With profile data, the compiler and the linker would
// otherwise move the frequent and the rare ones to different parts of the library.
#ifdef __APPLE__
#define HANDLER_SECTION __attribute__((section("__TEXT,__interp,regular,pure_instructions")))
#else
#define HANDLER_SECTION __attribute__((section(".text.interp")))
#endif
// On x64, most handlers fit into one cache line. This keeps them in one, see also READ_FIRST_OPERAND.
#ifdef TARGET_AMD64
#define HANDLER_ALIGNMENT __attribute__((aligned(64)))
#else
#define HANDLER_ALIGNMENT
#endif
#define OPDEF(a,b,c,d,e,f) HANDLER_SECTION HANDLER_ALIGNMENT static Handler Handler_ ## a;
#include "intops.def"
#undef OPDEF
HANDLER_ALIGNMENT static Handler ExitFrameWithLocalloc, CallMethod, PrepareAndCallMethod, CallCompiledMethod, CallWithoutCode, CallVirt, CallI, CallDelegate, HandleContinuation;
#ifdef INTERP_CALL_SHAPES
HANDLER_ALIGNMENT static Handler CallShape;
#endif // INTERP_CALL_SHAPES

// A handler that needs another InterpMethodContextFrame returns to InterpExecMethod, which adds one and calls the handler again
#define INTOP_ENSURE_CHILD_FRAME(handler) \
    if (UNLIKELY(pFrame->pNext == NULL)) \
    { \
        pThreadContext->interruptedHandler = { (void*)&handler, currentIp, pFrame, words1, words2 }; \
        return; \
    }

static NOINLINE HANDLER_FUNCTION ThrowException(HANDLER_PARAMETERS)
{
    pFrame->ip = currentIp;
    pInterpreterFrame->SetIsFaulting(true);
    DispatchManagedException((RuntimeExceptionKind)words1);
}

static NOINLINE HANDLER_FUNCTION PollThread(HANDLER_PARAMETERS)
{
    pFrame->ip = currentIp;
    InterpHandleThreadTrap();

    const int32_t* ip = currentIp;
    loopStart = POLLED;
    // Not the opcode at ip, which can be a breakpoint
    JUMP_TO_HANDLER(GetHandler(firstHandler, words1));
}

static NOINLINE HANDLER_FUNCTION PollCallee(HANDLER_PARAMETERS)
{
    const int32_t* ip = currentIp;
    if (pMethod->pollOnEntry)
    {
        pFrame->ip = ip;
        InterpHandleThreadTrap();
    }
    JUMP_TO_HANDLER(GetHandler(firstHandler, words1));
}

static NOINLINE HANDLER_FUNCTION ExitFrameWithLocalloc(HANDLER_PARAMETERS)
{
    pThreadContext->frameDataAllocator.PopInfo(pFrame);
    const int32_t* ip;
    INTOP_EXIT_FRAME_NO_LOCALLOC;
}

#endif // _INTERPEXECHANDLERS_H_
