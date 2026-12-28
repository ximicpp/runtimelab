// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

#ifndef _CODEGENINTERP_H_
#define _CODEGENINTERP_H_

#include "intopsshared.h"

struct InterpByteCodeStart;
struct InterpAsyncSuspendData;

// The conditions of comparisons, in the order of the opcode tables. _UN: unsigned, or for floating point, true if an
// operand is NaN.
enum RelopCond
{
    RC_EQ,
    RC_NE,
    RC_LT,
    RC_LE,
    RC_GT,
    RC_GE,
    RC_LT_UN,
    RC_LE_UN,
    RC_GT_UN,
    RC_GE_UN,
    RC_Count
};

//------------------------------------------------------------------------
// InterpCodeGen: Translates a method's rationalized LIR into interpreter bytecode.
//
// Every value lives in a slot of the interpreter frame. The frame is
//
//   parameters | constants | locals | locals to zero and GC locals | GC temps | other temps | outgoing arguments
//
// GC slots are zeroed on entry and reported as untracked for the whole method. The bytecode is
// generated twice: the first pass finds out how many temporaries are needed and where the locals
// are accessed, the second one uses the final frame layout. There, locals share slots if they are
// not in use at the same time and hold the same kind of GC reference.
//
// Methods that use something unsupported make the JIT return CORJIT_SKIPPED, and the caller
// falls back to the regular interpreter compiler.
//
class InterpCodeGen
{
    enum TempKind
    {
        TK_Ref,
        TK_Byref,
        TK_Other,
        TK_Count
    };

    struct NodeInfo
    {
        GenTree* node;
        int32_t  user;      // index of the user in the block, -1 if there is none
        int32_t  root;      // index of the node that this one is emitted with
        int32_t  treeEnd;   // index of the last node of the tree
        int32_t  loc;       // frame offset of the value
        int16_t  tempKind;  // temp to release once the value is consumed, -1 if there is none
        bool     contained; // emitted as part of its user
        bool     done;      // already emitted together with an operand
    };

    struct BranchReloc
    {
        int32_t     patchIndex; // slot that receives the relative offset
        int32_t     instrIndex; // slot that the offset is relative to
        BasicBlock* target;
    };

    struct AddrMode
    {
        GenTree* base        = nullptr;
        GenTree* index       = nullptr;
        ssize_t  scale       = 0;
        ssize_t  offset      = 0;
        bool     index64     = false;
        bool     isLocal     = false; // the address is the frame offset localOffset
        int32_t  localOffset = 0;
        bool     isAbs       = false; // the address is the constant in offset
    };

    struct ILMapping
    {
        int32_t          slot; // index in m_code
        IPmappingDscKind kind;
        ILLocation       location;
        bool             isLabel; // first mapping of a block
    };

    struct ArgRange
    {
        int32_t start;
        int32_t end;
        int32_t offset;
    };

    // A range of the code in which no reference dies
    struct CodeRange
    {
        int32_t start;
        int32_t end;
    };

    struct StructTemp
    {
        ClassLayout* layout;
        int32_t      offset;
        bool         inUse;
    };

    struct ConstSlot
    {
        int64_t value;
        bool    is8;
    };

    // What the GC has to know about a slot
    enum SlotKind : uint8_t
    {
        SK_Other,
        SK_Ref,
        SK_Byref,
        SK_PinnedRef,
        SK_PinnedByref
    };

    // The part of the method in which a local is in use. Positions number the nodes in the order of the blocks.
    struct LiveRange
    {
        int32_t first     = INT32_MAX;
        int32_t last      = -1;
        bool    exclusive = false; // needs slots of its own
        uint8_t defCount  = 0;     // number of definitions in the final LIR, saturated at two

        void Extend(int32_t from, int32_t to)
        {
            first = min(first, from);
            last  = max(last, to);
        }
    };

    // On 32-bit targets, two pointers fit into a slot. A struct can have a different kind of value in each half.
    static constexpr unsigned PTRS_PER_SLOT = 8 / TARGET_POINTER_SIZE;

    struct FrameSlot
    {
        SlotKind kinds[PTRS_PER_SLOT];
        int32_t  last; // the slot is free behind this position
    };

    // A slot is dead strictly between the last use of a local and the first use of the next one in the same slot.
    struct RefGap
    {
        int32_t last; // -1 before the first local
        int32_t next; // INT32_MAX behind the last one
        int32_t offset;
    };

    // A local whose slot can be cleared
    struct RefLocal
    {
        unsigned lclNum;
        int32_t  first;
        int32_t  last;
        int32_t  holeStart; // see FindDeadRefsInRange, -1 if there is none at the end of the last block
    };

    // A call of a method during which a GC can clear dead references. Not in filters and handlers.
    struct CallSite
    {
        int32_t position;
        int32_t start;        // of the code that the node of the call has
        int32_t returnSlot;   // the return address
        int32_t nextPosition; // the last position whose code starts at the return address or before it
        int32_t groupEnd;     // index of the last call before the next filter or handler
        bool    startsGroup;
    };

    // A temp that holds no reference during some calls in a row
    struct DeadTemp
    {
        int32_t firstCall;
        int32_t lastCall;
        int32_t offset;
        bool    atReturn; // also behind the last call
    };

    // For each block in order
    struct LoopStart
    {
        int32_t position; // of the block
        int32_t start;    // index of the first block that can be reached from it, INT32_MAX if there is none before it
    };

    struct RefTemp
    {
        int32_t deadFrom = 0; // the next call when the temp was released, -1 while it is in use
        bool    wasUsed  = false;
    };

    struct PlacedLocal
    {
        unsigned lclNum;
        unsigned slotCount;
        int32_t  first;
        int32_t  last;
        bool     zeroed; // has to be in the part of the frame that is zeroed on entry
    };

    Compiler* m_compiler;
    bool      m_final                   = false; // the last pass, or the only one
    bool      m_tempsFixed              = false; // the number of temps is known
    bool      m_hasCombinedInstructions = false;
#ifdef FEATURE_READYTORUN_AUXILIARY_MODULES
    int32_t m_auxiliaryEntry = -1; // offset of INTOP_SAFEPOINT_AND_SKIP
#endif

    // Frame layout
    int32_t*     m_lclOffset = nullptr;
    bool*        m_lclUsed   = nullptr;
    LiveRange*   m_lclRanges = nullptr; // null if locals do not share slots
    int32_t*     m_blockPos  = nullptr; // position of the start of each block
    int32_t      m_position  = 0;       // end of all blocks in pass one, current node in pass two
    int32_t      m_argsSize  = 0;
    int32_t      m_zeroStart = 0;
    int32_t      m_zeroEnd   = 0;
    int32_t      m_localsEnd = 0;
    int32_t      m_tempBase[TK_Count];
    int32_t      m_tempMax[TK_Count]; // the frame has room for these
    int32_t      m_tempCur[TK_Count];
    int32_t      m_tempUsed[TK_Count]; // by the current pass
    int32_t      m_constBase   = 0;
    int32_t      m_callArgs    = 0; // offset of the outgoing arguments
    int32_t      m_maxCallArgs = 0;
    int32_t      m_retHome     = -1; // struct that is returned
    ClassLayout* m_retLayout   = nullptr;

    jitstd::vector<int32_t>    m_freeTemps[TK_Count];
    jitstd::vector<StructTemp> m_structTemps;
    jitstd::vector<ConstSlot>  m_consts;
    jitstd::vector<FrameSlot>  m_zeroedSlots; // of the locals, from m_zeroStart on
    jitstd::vector<RefGap>     m_refGaps;
    jitstd::vector<RefLocal>   m_refLocals;
    jitstd::vector<CallSite>   m_callSites;
    jitstd::vector<DeadTemp>   m_deadTemps;
    jitstd::vector<uint8_t>    m_deadRefTable;
    int32_t*                   m_firstAccess  = nullptr; // of each local in a block, for FindDeadRefsInRange
    RefTemp*                   m_refTemps     = nullptr; // each TK_Ref. Null if there is no search for dead references.
    LoopStart*                 m_loopStarts   = nullptr;
    bool                       m_hasOpenHoles = false;
    bool                       m_startsGroup  = true;   // of the next CallSite
    bool                       m_isCallStarted = false; // the last CallSite has no return address yet
#ifdef DEBUG
    struct StructResult
    {
        int32_t start; // of the call
        int32_t size;
    };
    jitstd::vector<StructResult> m_structResults; // for CheckDeadRefTable
#endif
    jitstd::vector<int32_t>     m_code;
    jitstd::vector<void*>       m_dataItems;
    jitstd::vector<int32_t>     m_callTargets; // the InterpCallTargets in m_dataItems
    jitstd::vector<NodeInfo>    m_nodes;
    jitstd::vector<BranchReloc> m_relocs;
    jitstd::vector<ArgRange>    m_argRanges;
    jitstd::vector<ILMapping>   m_ilMappings;

    // Without optimizations there are no live ranges. A reference is dead behind the last instruction that uses its
    // slot, or behind the loop around it. See FindRefEnds.
    static constexpr int32_t  REF_END_NONE    = INT32_MAX; // the slot is reported for the whole method
    static constexpr unsigned MAX_DYING_REFS  = 16;
    static constexpr int32_t  SPARE_REF_TEMPS = 8;       // see AllocTemp
    int32_t*                  m_refEnd        = nullptr; // for each local
    jitstd::vector<int32_t>   m_refTempEnd;              // for each TK_Ref
    jitstd::vector<unsigned>  m_refUses;                 // locals that the current node uses
    jitstd::vector<CodeRange> m_refRanges;               // loops and combined instructions, in the order of their ends
    int32_t                   m_combinedAt = -1;         // the current node has removed the instruction at this offset
    int32_t                   m_lastStop   = 0;          // start of the last call, with its arguments, or branch back

    int32_t m_debugEnter = -1; // INTOP_DEBUG_METHOD_ENTER that has no offset yet

    // Where a debugger finds the result of a call, right after the call
    struct CallReturn
    {
        int32_t  slot;
        uint32_t ilOffset;
        int32_t  frameOffset;
    };
    jitstd::vector<CallReturn> m_callReturns;
    int32_t                    m_callEnd       = -1;    // the return address of the last call with a result
    bool                       m_hasPatchpoint = false; // whether a loop starts with INTOP_PATCHPOINT

    // Where a debugger finds a local of optimized code
    struct VarLocation
    {
        unsigned lclNum;
        int32_t  start;
        int32_t  end; // -1 as long as the local is live
    };
    struct LocalAccess
    {
        unsigned varIndex;
        int32_t  treeEnd; // the access is over behind this node
        bool     isDef;
    };
    jitstd::vector<VarLocation> m_varLocations;
    jitstd::vector<int32_t>     m_endedLocations;         // the elements of m_varLocations with an end, in this order
    int32_t                     m_finallyReturn = -1;     // the return address of the last call of a finally
    jitstd::vector<LocalAccess> m_localAccesses;          // of the current block, that change what is live
    int32_t*                    m_lastLocation = nullptr; // for each tracked local, its last element of m_varLocations
    bool*                       m_coalesced    = nullptr; // for each local, does its slot hold other locals too?
    bool                        m_trackLocations = false;
    VARSET_TP                   m_locatable;
    VARSET_TP                   m_locatableInTry; // no other local uses their slots
    VARSET_TP                   m_liveLocatable;

    struct AsyncResumeInfo
    {
        int32_t dataItem;
        int32_t slot = -1;
    };
    jitstd::vector<AsyncResumeInfo> m_asyncResumeInfos; // one for each suspension point of a runtime async method

    jitstd::vector<int32_t> m_toRelease; // temps consumed by the node that is being emitted

    int32_t*    m_blockOffset          = nullptr;
    BasicBlock* m_block                = nullptr;
    int32_t     m_lastInstr            = -1; // start of the last instruction in the same block
    int32_t     m_prevInstr            = -1; // start of the one before it
    bool        m_hasCall              = false;
    bool        m_inLoop               = false;
    bool        m_inFilter             = false; // the current block is part of an exception filter
    bool        m_blockHasLabelMapping = false;

    [[noreturn]] void Bailout(const char* reason);

    // Bytecode
    void    Op(InterpOpcode op);
    void    Emit(int32_t value);
    void    Emit(InterpOpcode op, int32_t a);
    void    Emit(InterpOpcode op, int32_t a, int32_t b);
    void    Emit(InterpOpcode op, int32_t a, int32_t b, int32_t c);
    void    Emit(InterpOpcode op, int32_t a, int32_t b, int32_t c, int32_t d);
    void    Emit(InterpOpcode op, int32_t a, int32_t b, int32_t c, int32_t d, int32_t e);
    void    EmitTarget(int32_t instrIndex, BasicBlock* target);
    void    EmitJump(BasicBlock* target);
    bool    IsBackEdge(BasicBlock* target);
    void    EmitTierCount(int32_t weight);
    int32_t DataItem(void* value);
    int32_t NewDataItem(void* value);
    int32_t NewDataItems(void* first, size_t size);
    int32_t NewCallSite(GenTreeCall* call, void* first, size_t size);
    size_t  GuessILOffset(GenTreeCall* call);
    int32_t CallTarget(CORINFO_METHOD_HANDLE method);
    int32_t HelperData(const CORINFO_CONST_LOOKUP& lookup);

    // Combined instructions
    bool IsInstr(int32_t instr, int32_t end, InterpOpcode op, int32_t length);
    bool IsLastInstr(InterpOpcode op, int32_t length);
    void RemoveLastInstr();
    void JoinLastInstrs();
    void KeepStoreApart(const AddrMode& am);
    bool IsTempSlot(int32_t offset);
    bool TryFoldLoad(InterpOpcode load, int32_t operand, int32_t* base, int32_t* offset);
    bool TryFoldConstant(int32_t operand, int32_t* bits);
    bool TryFoldBoundsCheck(int32_t array, int32_t index);
    bool TryEmitAddToField(int32_t base, int32_t offset, int32_t src);
    bool TryEmitBinaryFolded(genTreeOps oper, var_types type, int32_t dst, int32_t a, int32_t b);

    // Temps
    int32_t  AllocTemp(TempKind kind);
    int32_t  AllocReleased(TempKind kind);
    int32_t  AllocReturnHome();
    TempKind KindOf(var_types type);
    int32_t  AllocStructTemp(ClassLayout* layout);
    void     ReleaseConsumed(size_t mark = 0);
    int32_t& RefTempEnd(int32_t offset);
    void     InitRefEnds();
    void     EndRefUses(size_t mark = 0);
    void     FindRefEnds();
    void     SetTemp(NodeInfo& info, var_types type);

    // Operands
    NodeInfo& Info(GenTree* node);
    int32_t   Use(GenTree* node);
    int32_t   UseAs(var_types type, GenTree* node);
    int32_t   Constant(int64_t value, bool is8);
    void      EmitConstant(int32_t dst, int64_t value, bool is8);
    int32_t   LocalOffset(GenTreeLclVarCommon* node);
    bool      IsSmallInPlace(LclVarDsc* varDsc);
    bool      IsSmallRegister(LclVarDsc* varDsc);
    bool      IsExtendedOnLoad(LclVarDsc* varDsc);
    bool      IsInParent(LclVarDsc* varDsc);
    int32_t   OsrSlot(unsigned lclNum);
    bool      StaysInOsrSlot(unsigned lclNum);
    bool      IsLiveAtOsrEntry(unsigned lclNum);
    bool      HasPatchpoint(BasicBlock* block);
    int32_t   PatchpointFrameSize();
    void      BuildPatchpointInfo(PatchpointInfo* patchpointInfo);
    bool      HasLocallocMemory();
    bool      IsImm(GenTree* node, int32_t* value);
    AddrMode  GetAddr(GenTree* addr);
    bool      MatchAddr(GenTree* addr, AddrMode* am, bool mark, int32_t root);
    bool      TryDecomposeScaled(GenTree* node, AddrMode* am);

    // Containment
    void AnalyzeBlock(BasicBlock* block);
    bool IsExposed(LclVarDsc* varDsc);
    bool CanMoveLocalRead(int32_t from, int32_t to, GenTreeLclVarCommon* lcl);
    bool NoEffectsBetween(int32_t from, int32_t to);
    bool MayThrowBetween(int32_t from, int32_t to);
    void Contain(NodeInfo& info, int32_t root);
    void ContainAddr(GenTree* addr, GenTree* user, int32_t root);

    // Nodes
    void    StartRefTemp(int32_t offset);
    void    EndCallSite();
    void    ExtendReturn(int32_t position);
    void    FindDeadRefsInRange(BasicBlock* block);
    int32_t FindLoopStart(int32_t position);
    void    BuildDeadRefTable();
#ifdef DEBUG
    void CheckDeadRefTable();
#endif
    void    EmitBlock(BasicBlock* block);
    void    EmitNode(int32_t index);
    int32_t DestFor(int32_t index);
    void    EmitValue(GenTree* node, int32_t dst);
    void    EmitMove(var_types type, int32_t dst, int32_t src);
    void    EmitStructMove(int32_t dst, int32_t src, unsigned size);
    void    EmitLoad(var_types type, int32_t dst, const AddrMode& am, bool singleUse = false);
    void    EmitStore(var_types type, const AddrMode& am, int32_t src, bool barrier);
    int32_t EmitBase(const AddrMode& am, int32_t* offset);
    bool    IsScaledIndex(const AddrMode& am, var_types type);
    bool    FillsSlots(GenTree* addr, unsigned size);
    void    EmitLocalStore(var_types type, int32_t dst, int32_t src);
    void    EmitLea(int32_t dst, const AddrMode& am);
    void    EmitBoundsCheck64(int32_t index, int32_t length, bool isLength64);
    void    EmitIndexAddr(GenTreeIndexAddr* node, int32_t dst);
    void    EmitInitBlock(int32_t addr, GenTree* data, unsigned size);
    void    EmitStructTo(int32_t dst, GenTree* data, ClassLayout* layout);
    void    EmitBlockStore(GenTreeBlk* store);
    void    EmitBinary(GenTree* node, int32_t dst);
    void    EmitCompareValue(GenTree* node, int32_t dst);
    void    EmitCast(GenTreeCast* cast, int32_t dst);
    void    EmitIntrinsic(GenTreeIntrinsic* node, int32_t dst);
    void    EmitJTrue(GenTree* node);
    void    EmitSwitch(GenTree* node);
    void    EmitReturn(GenTree* node);
    void    EmitCallPInvoke(int32_t dst, CORINFO_METHOD_HANDLE method, bool suppressGCTransition);
    void    EmitJmp(GenTreeVal* jmp);
    void    EmitReturnFrom(int32_t src);
    void    EmitReturnSuspend(GenTree* continuation);
    int32_t AsyncResumeInfoItem(size_t state);
    void    EmitReturnStruct(int32_t src, unsigned size);
    int32_t ParentFrame();
    void    EmitParentLoad(var_types type, int32_t dst, GenTreeLclVarCommon* lcl, unsigned size);
    void    EmitParentStore(GenTreeLclVarCommon* store);
    void    EmitParentStore(var_types type, int32_t offset, int32_t src);
    void    EmitFilterEntry(BasicBlock* block);
    bool    IsMarshaledPInvoke(CORINFO_METHOD_HANDLE method);
    bool    IsNativeStructCall(GenTreeCall* call);
    void    EmitCall(GenTreeCall* call, int32_t dst);
    bool    TryEmitHelper(GenTreeCall* call, int32_t dst);
    bool    TryEmitDirectCall(GenTreeCall* call, int32_t dst);
    void    EmitHelperCall(int32_t dst, const CORINFO_CONST_LOOKUP& target, const int32_t* args, int count);
    void    EmitArg(int32_t dst, CallArg& arg);
    void    CheckFrameSize(int32_t size);
    void    CheckFrameGrowth();
    int32_t PlaceArg(int32_t* next, ClassLayout* structLayout);
    int32_t ArgumentSlot(int32_t index);

    void     FindUsedLocals();
    void     GuessTemps();
    bool     CanRefsDie();
    void     GuessOperand(GenTree* user, GenTree* op, var_types argType, int32_t* live, int32_t* shortLived);
    void     GuessOperands(GenTree* node, int32_t* live, int32_t* shortLived);
    void     RecordAccess(const NodeInfo& info, int32_t index);
    void     ComputeLiveRanges();
    SlotKind SlotKindOf(LclVarDsc* varDsc, unsigned index);
    bool     HasSlotKinds(const FrameSlot& slot, LclVarDsc* varDsc, unsigned index);
    unsigned PlaceLocal(const PlacedLocal& local, jitstd::vector<FrameSlot>& slots, bool canGrow);
    void     Layout();
    void     EmitOsrEntry();
#ifdef DEBUG
    void PoisonOsrSlots();
#endif
    void         EmitAll();
    void         PatchBranches();
    void         CombineInstructions();
    void         BuildOutput(void** methodCodePtr, uint32_t* methodCodeSize);
    void         BuildEHInfo();
    InterpOpcode SelectRegisterForm(int32_t previous, int32_t start);
    void BuildAsyncInfo(InterpByteCodeStart* start, InterpAsyncSuspendData* data, uint8_t* dataExec, void** dataItems);
    void AddILMapping(IPmappingDscKind kind, const DebugInfo& di);
    void EnsureStatementHasCode();
    void RecordCallReturn(GenTreeCall* call, int32_t dst);
    void BuildVarInfo();
    bool HasFixedLocation(unsigned lclNum);
    void InitVarLocations();
    void StartVarLocation(unsigned varIndex);
    void EndVarLocation(unsigned varIndex);
    void UpdateVarLocations(BasicBlock* block, BasicBlock* calledFinally);
    void UpdateVarLocations(int32_t index);
    void BuildILMappings();
    void BuildGCInfo(uint32_t codeSizeBytes);

public:
    static const int MaxHelperArgs = 5; // see INTOP_J_HELPER_5

    InterpCodeGen(Compiler* compiler);
    void CompileMethod(void** methodCodePtr, uint32_t* methodCodeSize);
};

#endif // _CODEGENINTERP_H_
