// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

// Handlers of the opcodes that only the optimizing compiler emits (see the end of intops.def). Included in the dispatch
// loop of InterpExecMethod. A handler reads all its operands before it writes the result, which may be in the same slot.

                // Zeroes the slots that are reported to the GC
#define J_ENTRY(op, next) \
                INTOP_CASE(op) \
                { \
                    ZeroSlots(LOCAL_VAR_ADDR(ip[1], int8_t), ip[2]); \
                    INTOP_POLL(); \
                    ip += 3; \
                    next; \
                }
                J_ENTRY(INTOP_J_ENTRY, INTOP_NEXT)
#if USE_HANDLER_FUNCTIONS
                J_ENTRY(INTOP_X_J_ENTRY_LDC_I4, INTOP_CONTINUE_WITH(INTOP_LDC_I4))
                J_ENTRY(INTOP_X_J_ENTRY_LDC_I8, INTOP_CONTINUE_WITH(INTOP_LDC_I8))
                J_ENTRY(INTOP_X_J_ENTRY_LDLOCA, INTOP_CONTINUE_WITH(INTOP_LDLOCA))
                J_ENTRY(INTOP_X_J_ENTRY_MOV_8, INTOP_CONTINUE_WITH(INTOP_MOV_8))
                J_ENTRY(INTOP_X_J_ENTRY_LDIND_I4, INTOP_CONTINUE_WITH(INTOP_LDIND_I4))
                J_ENTRY(INTOP_X_J_ENTRY_LDIND_I8, INTOP_CONTINUE_WITH(INTOP_LDIND_I8))
                J_ENTRY(INTOP_X_J_ENTRY_J_BNE_I8_IMM, INTOP_CONTINUE_WITH(INTOP_J_BNE_I8_IMM))
                J_ENTRY(INTOP_X_J_ENTRY_J_NULLCHECK, INTOP_CONTINUE_WITH(INTOP_J_NULLCHECK))
                J_ENTRY(INTOP_X_J_ENTRY_J_HELPER_1, INTOP_CONTINUE_WITH(INTOP_J_HELPER_1))
                J_ENTRY(INTOP_X_J_ENTRY_J_HELPER_2, INTOP_CONTINUE_WITH(INTOP_J_HELPER_2))
                J_ENTRY(INTOP_X_J_ENTRY_J_CALL_4, INTOP_CONTINUE_WITH(INTOP_J_CALL_4))
                J_ENTRY(INTOP_X_J_ENTRY_J_CALL_8, INTOP_CONTINUE_WITH(INTOP_J_CALL_8))
                J_ENTRY(INTOP_X_J_ENTRY_X_MOV_8_CALL, INTOP_CONTINUE_WITH(INTOP_X_MOV_8_CALL))
#endif // USE_HANDLER_FUNCTIONS
#undef J_ENTRY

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
#define J_LDABS_VT(op, next) \
                INTOP_CASE(op) \
                { \
                    const void* src = (const void*)(((uint64_t)(uint32_t)ip[2]) | ((uint64_t)(uint32_t)ip[3] << 32)); \
                    CopyStruct(LOCAL_VAR_ADDR(ip[1], void), src, ip[4]); \
                    ip += 5; \
                    next; \
                }
                J_LDABS_VT(INTOP_J_LDABS_VT, INTOP_NEXT)
#define J_VECTOR(op, next) \
                INTOP_CASE(op) \
                { \
                    g_interpVectorFunctions[ip[5]](LOCAL_VAR_ADDR(ip[1], int8_t), LOCAL_VAR_ADDR(ip[2], int8_t), \
                        LOCAL_VAR_ADDR(ip[3], int8_t), LOCAL_VAR_ADDR(ip[4], int8_t), (uint32_t)ip[6]); \
                    ip += 7; \
                    next; \
                }
                J_VECTOR(INTOP_J_VECTOR, INTOP_NEXT)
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
#define J_HELPER_CASE(op, n, check, types, args, next) \
                INTOP_CASE(op) \
                { \
                    typedef int64_t (*HELPER) types; \
                    check; \
                    HELPER helper = GetPossiblyIndirectHelper<HELPER>(pMethod, ip[2]); \
                    const int32_t* operands = ip; \
                    ip += 3 + (n); \
                    pFrame->ip = ip; \
                    int64_t result = helper args; \
                    LOCAL_VAR(operands[1], int64_t) = result; \
                    next; \
                }
#define J_ARG(n) LoadInterpOperand(stack, operands[3 + (n)])
#define J_HELPER_THEN(op, n, types, args, next) J_HELPER_CASE(op, n, , types, args, next)
#define J_HELPER(n, types, args) \
                J_HELPER_THEN(INTOP_J_HELPER_ ## n, n, types, args, INTOP_NEXT) \
                J_HELPER_CASE(INTOP_J_THIS_HELPER_ ## n, n, NULL_CHECK_SMALL(LOCAL_VAR(ip[3], void*)), types, args, INTOP_NEXT)
                J_HELPER_THEN(INTOP_J_HELPER_0, 0, (), (), INTOP_NEXT)
                J_HELPER(1, (int64_t), (J_ARG(0)))
                J_HELPER(2, (int64_t, int64_t), (J_ARG(0), J_ARG(1)))
                J_HELPER(3, (int64_t, int64_t, int64_t), (J_ARG(0), J_ARG(1), J_ARG(2)))
                J_HELPER(4, (int64_t, int64_t, int64_t, int64_t), (J_ARG(0), J_ARG(1), J_ARG(2), J_ARG(3)))
                J_HELPER(5, (int64_t, int64_t, int64_t, int64_t, int64_t), (J_ARG(0), J_ARG(1), J_ARG(2), J_ARG(3), J_ARG(4)))
#if USE_HANDLER_FUNCTIONS
                // The next instruction is a return
#define RETURN_NEXT(type) \
                do \
                { \
                    MEMORY(int64_t, pFrame->pRetVal) = LOCAL_VAR(ip[1], type); \
                    INTOP_EXIT_FRAME_NO_LOCALLOC; \
                } while (0)
#define RETURN_NEXT_U1() \
                do \
                { \
                    MEMORY(int64_t, pFrame->pRetVal) = LOCAL_VAR(ip[1], uint8_t); \
                    INTOP_EXIT_FRAME; /* methods with localloc use it too */ \
                } while (0)
#define RETURN_NEXT_VT() \
                do \
                { \
                    CopyStruct(pFrame->pRetVal, LOCAL_VAR_ADDR(ip[1], void), ip[2]); \
                    INTOP_EXIT_FRAME_NO_LOCALLOC; \
                } while (0)
                J_HELPER_THEN(INTOP_X_J_HELPER_1_RET, 1, (int64_t), (J_ARG(0)), RETURN_NEXT(int64_t))
                J_HELPER_THEN(INTOP_X_J_HELPER_1_RET_U1, 1, (int64_t), (J_ARG(0)), RETURN_NEXT_U1())
                J_HELPER_THEN(INTOP_X_J_HELPER_2_RET, 2, (int64_t, int64_t), (J_ARG(0), J_ARG(1)), RETURN_NEXT(int64_t))
                J_HELPER_THEN(INTOP_X_J_HELPER_2_RET_U1, 2, (int64_t, int64_t), (J_ARG(0), J_ARG(1)), RETURN_NEXT_U1())
                J_HELPER_THEN(INTOP_X_J_HELPER_3_RET, 3, (int64_t, int64_t, int64_t), (J_ARG(0), J_ARG(1), J_ARG(2)), RETURN_NEXT(int64_t))
                J_LDABS_VT(INTOP_X_J_LDABS_VT_J_CALL_4, INTOP_CONTINUE_WITH(INTOP_J_CALL_4))
                J_LDABS_VT(INTOP_X_J_LDABS_VT_X_J_CALL_4_RET_U1, INTOP_CONTINUE_WITH(INTOP_X_J_CALL_4_RET_U1))
                J_LDABS_VT(INTOP_X_J_LDABS_VT_X_J_CALL_4_RET_VT, INTOP_CONTINUE_WITH(INTOP_X_J_CALL_4_RET_VT))
                J_LDABS_VT(INTOP_X_J_LDABS_VT_X_J_LDABS_VT_J_CALL_4, INTOP_CONTINUE_WITH(INTOP_X_J_LDABS_VT_J_CALL_4))
                J_LDABS_VT(INTOP_X_J_LDABS_VT_X_J_LDABS_VT_X_J_CALL_4_RET_U1, INTOP_CONTINUE_WITH(INTOP_X_J_LDABS_VT_X_J_CALL_4_RET_U1))
                J_LDABS_VT(INTOP_X_J_LDABS_VT_X_J_LDABS_VT_X_J_CALL_4_RET_VT, INTOP_CONTINUE_WITH(INTOP_X_J_LDABS_VT_X_J_CALL_4_RET_VT))
                J_LDABS_VT(INTOP_X_J_LDABS_VT_J_VECTOR, INTOP_CONTINUE_WITH(INTOP_J_VECTOR))
                J_LDABS_VT(INTOP_X_J_LDABS_VT_X_J_VECTOR_RET_VT, INTOP_CONTINUE_WITH(INTOP_X_J_VECTOR_RET_VT))
                J_LDABS_VT(INTOP_X_J_LDABS_VT_X_J_LDABS_VT_X_J_VECTOR_RET_VT, INTOP_CONTINUE_WITH(INTOP_X_J_LDABS_VT_X_J_VECTOR_RET_VT))
                J_VECTOR(INTOP_X_J_VECTOR_RET_VT, RETURN_NEXT_VT())
#endif // USE_HANDLER_FUNCTIONS
#undef J_VECTOR
#undef J_LDABS_VT
#undef J_HELPER_THEN
#undef J_HELPER_CASE
#undef J_HELPER
#undef J_ARG
                // Calls of managed methods that have machine code, see InterpCallShape
#ifdef INTERP_CALL_SHAPES
#define J_CALL(op, n, next) \
                INTOP_CASE(op) \
                { \
                    PCODE target = GetPossiblyIndirectHelper<PCODE>(pMethod, ip[2]); \
                    const int32_t* operands = ip; \
                    ip += 4 + (n); \
                    pFrame->ip = ip; \
                    s_shapeCallers.callers[operands[3]](target, operands + 4, stack, LOCAL_VAR_ADDR(operands[1], int8_t)); \
                    next; \
                }
#else
#define J_CALL(op, n, next) \
                INTOP_CASE(op) \
                { \
                    UNREACHABLE(); \
                    next; \
                }
#endif // INTERP_CALL_SHAPES
                J_CALL(INTOP_J_CALL_4, 4, INTOP_NEXT)
                J_CALL(INTOP_J_CALL_8, 8, INTOP_NEXT)
                J_CALL(INTOP_J_CALL_16, 16, INTOP_NEXT)
#if USE_HANDLER_FUNCTIONS
                J_CALL(INTOP_X_J_CALL_4_RET, 4, RETURN_NEXT(int64_t))
                J_CALL(INTOP_X_J_CALL_4_RET_U1, 4, RETURN_NEXT_U1())
                J_CALL(INTOP_X_J_CALL_4_RET_VT, 4, RETURN_NEXT_VT())
                J_CALL(INTOP_X_J_CALL_4_J_RET_4, 4, RETURN_NEXT(uint32_t))
                J_CALL(INTOP_X_J_CALL_8_RET, 8, RETURN_NEXT(int64_t))
                J_CALL(INTOP_X_J_CALL_8_RET_U1, 8, RETURN_NEXT_U1())
                J_CALL(INTOP_X_J_CALL_8_RET_VT, 8, RETURN_NEXT_VT())
#undef RETURN_NEXT
#undef RETURN_NEXT_U1
#undef RETURN_NEXT_VT
#endif // USE_HANDLER_FUNCTIONS
#undef J_CALL
