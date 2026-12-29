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
                INTOP_CASE(INTOP_J_LDABS_VT)
                {
                    const void* src = (const void*)(((uint64_t)(uint32_t)ip[2]) | ((uint64_t)(uint32_t)ip[3] << 32));
                    CopyStruct(LOCAL_VAR_ADDR(ip[1], void), src, ip[4]);
                    ip += 5;
                    INTOP_NEXT;
                }
                INTOP_CASE(INTOP_J_VECTOR)
                {
                    g_interpVectorFunctions[ip[5]](LOCAL_VAR_ADDR(ip[1], int8_t), LOCAL_VAR_ADDR(ip[2], int8_t),
                        LOCAL_VAR_ADDR(ip[3], int8_t), LOCAL_VAR_ADDR(ip[4], int8_t), (uint32_t)ip[6]);
                    ip += 7;
                    INTOP_NEXT;
                }
                INTOP_CASE(INTOP_J_LDC_16)
                {
                    CopyBytes<16>(LOCAL_VAR_ADDR(ip[1], void), (const int32_t*)ip + 2);
                    ip += 6;
                    INTOP_NEXT;
                }
                INTOP_CASE(INTOP_J_FILL)
                {
                    const uint64_t value = ((uint64_t)(uint32_t)ip[2]) | ((uint64_t)(uint32_t)ip[3] << 32);
                    FillStruct(LOCAL_VAR_ADDR(ip[1], int8_t), value, ip[4]);
                    ip += 5;
                    INTOP_NEXT;
                }
                // Calls of JIT helpers with integer arguments
#define J_HELPER(n, types, args) \
                INTOP_CASE(INTOP_J_HELPER_ ## n) \
                { \
                    typedef int64_t (*HELPER) types; \
                    HELPER helper = GetPossiblyIndirectHelper<HELPER>(pMethod, ip[2]); \
                    const int32_t* operands = ip; \
                    ip += 3 + (n); \
                    pFrame->ip = ip; \
                    int64_t result = helper args; \
                    LOCAL_VAR(operands[1], int64_t) = result; \
                    INTOP_NEXT; \
                }
#define J_ARG(n) LoadInterpOperand(stack, operands[3 + (n)])
                J_HELPER(0, (), ())
                J_HELPER(1, (int64_t), (J_ARG(0)))
                J_HELPER(2, (int64_t, int64_t), (J_ARG(0), J_ARG(1)))
                J_HELPER(3, (int64_t, int64_t, int64_t), (J_ARG(0), J_ARG(1), J_ARG(2)))
                J_HELPER(4, (int64_t, int64_t, int64_t, int64_t), (J_ARG(0), J_ARG(1), J_ARG(2), J_ARG(3)))
                J_HELPER(5, (int64_t, int64_t, int64_t, int64_t, int64_t), (J_ARG(0), J_ARG(1), J_ARG(2), J_ARG(3), J_ARG(4)))
#undef J_HELPER
#undef J_ARG
                // Calls of managed methods that have machine code, see InterpCallShape
#ifdef INTERP_CALL_SHAPES
#define J_CALL(n) \
                INTOP_CASE(INTOP_J_CALL_ ## n) \
                { \
                    PCODE target = GetPossiblyIndirectHelper<PCODE>(pMethod, ip[2]); \
                    const int32_t* operands = ip; \
                    ip += 4 + (n); \
                    pFrame->ip = ip; \
                    s_shapeCallers.callers[operands[3]](target, operands + 4, stack, LOCAL_VAR_ADDR(operands[1], int8_t)); \
                    INTOP_NEXT; \
                }
#else
#define J_CALL(n) \
                INTOP_CASE(INTOP_J_CALL_ ## n) \
                { \
                    UNREACHABLE(); \
                    INTOP_NEXT; \
                }
#endif // INTERP_CALL_SHAPES
                J_CALL(4)
                J_CALL(8)
                J_CALL(16)
#undef J_CALL
