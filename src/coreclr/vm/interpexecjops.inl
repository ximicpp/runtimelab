// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// Handlers of the opcodes that only the optimizing compiler emits (see the end of intops.def). Included in the dispatch
// loop of InterpExecMethod. A handler reads all its operands before it writes the result, which may be in the same slot.

                INTOP_CASE(INTOP_J_ENTRY) // zeroes the slots that are reported to the GC
                {
                    ZeroSlots(LOCAL_VAR_ADDR(ip[1], int8_t), ip[2]);
                    INTOP_POLL();
                    ip += 3;
                    INTOP_NEXT;
                }

                INTOP_CASE(INTOP_J_RET_SUSPEND)
                {
                    ClearResultOnSuspension(pThreadContext, pFrame, ip[1]);
                    INTOP_EXIT_FRAME;
                }

                INTOP_CASE(INTOP_J_THROW_EXACT) // the exception of an async call after its resumption
                {
                    pFrame->ip = ip;
                    OBJECTREF throwable = LOCAL_VAR_OBJREF(ip[1]);
                    _ASSERTE(throwable != NULL);
                    pInterpreterFrame->SetIsFaulting(true);
                    DispatchManagedException(throwable, ExKind::RethrowFlag);
                    UNREACHABLE();
                    INTOP_NEXT;
                }

                INTOP_CASE(INTOP_J_CPOBJ)
                {
                    char* dst = LOCAL_VAR(ip[1], char*);
                    char* src = LOCAL_VAR(ip[2], char*);
                    NULL_CHECK_SMALL(dst);
                    NULL_CHECK_SMALL(src);
                    CopyValueClassUnchecked(dst + ip[3], src + ip[4], (MethodTable*)pMethod->pDataItems[ip[5]]);
                    ip += 6;
                    INTOP_NEXT;
                }
                INTOP_CASE(INTOP_J_CPBLK_IMM)
                {
                    char* dst = LOCAL_VAR(ip[1], char*);
                    char* src = LOCAL_VAR(ip[2], char*);
                    NULL_CHECK_SMALL(dst);
                    NULL_CHECK_SMALL(src);
                    memmove(dst + ip[3], src + ip[4], (size_t)ip[5]);
                    ip += 6;
                    INTOP_NEXT;
                }
                // Calls of JIT helpers with arguments of the size of a pointer
#ifdef TARGET_WASMARCH
                // WebAssembly checks the signature of a call, so the bytecode tells whether the helper returns a value:
                // the destination is negative if it doesn't. Some helpers are managed methods.
#define J_HELPER(n, types, args) \
                INTOP_CASE(INTOP_J_HELPER_ ## n) \
                { \
                    MethodDesc* pILTargetMethod = NULL; \
                    void* helper = GetPossiblyIndirectHelper<void*>(pMethod, ip[2], &pILTargetMethod); \
                    const int32_t* operands = ip; \
                    ip += 3 + (n); \
                    if (pILTargetMethod != NULL) \
                    { \
                        returnOffset = (operands[1] >= 0) ? operands[1] : 0; \
                        callArgsOffset = pMethod->allocaSize; \
                        for (int i = 0; i < (n); i++) \
                        { \
                            LOCAL_VAR(callArgsOffset + i * INTERP_STACK_SLOT_SIZE, intptr_t) = J_ARG(i); \
                        } \
                        targetMethod = pILTargetMethod; \
                        INTOP_GOTO(CALL_INTERP_METHOD); \
                    } \
                    pFrame->ip = ip; \
                    if (operands[1] >= 0) \
                    { \
                        intptr_t result = JitHelperCall<intptr_t>{helper} args; \
                        LOCAL_VAR(operands[1], intptr_t) = result; \
                    } \
                    else \
                    { \
                        JitHelperCall<void>{helper} args; \
                    } \
                    INTOP_NEXT; \
                }
#else // TARGET_WASMARCH
#define J_HELPER(n, types, args) \
                INTOP_CASE(INTOP_J_HELPER_ ## n) \
                { \
                    typedef intptr_t (*HELPER) types; \
                    HELPER helper = GetPossiblyIndirectHelper<HELPER>(pMethod, ip[2]); \
                    const int32_t* operands = ip; \
                    ip += 3 + (n); \
                    pFrame->ip = ip; \
                    intptr_t result = helper args; \
                    LOCAL_VAR(operands[1], intptr_t) = result; \
                    INTOP_NEXT; \
                }
#endif // TARGET_WASMARCH
#define J_ARG(n) LOCAL_VAR(operands[3 + (n)], intptr_t)
                J_HELPER(0, (), ())
                J_HELPER(1, (intptr_t), (J_ARG(0)))
                J_HELPER(2, (intptr_t, intptr_t), (J_ARG(0), J_ARG(1)))
                J_HELPER(3, (intptr_t, intptr_t, intptr_t), (J_ARG(0), J_ARG(1), J_ARG(2)))
                J_HELPER(4, (intptr_t, intptr_t, intptr_t, intptr_t), (J_ARG(0), J_ARG(1), J_ARG(2), J_ARG(3)))
                J_HELPER(5, (intptr_t, intptr_t, intptr_t, intptr_t, intptr_t), (J_ARG(0), J_ARG(1), J_ARG(2), J_ARG(3), J_ARG(4)))
#undef J_HELPER
#undef J_ARG
