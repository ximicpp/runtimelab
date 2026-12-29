// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

/*XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX
XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX

                        Conversion of arrays to spans

    The conversion of an array or a string to a span checks for null, because the span is empty then:

        if (array != null) { reference = &array[0]; length = array.Length; } else { reference = null; length = 0; }

    The interpreter runs four instructions and a jump for that. This phase replaces the branch by two values without a
    side effect. The code generator makes one instruction of them, see EmitArrayToSpan.

XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX
XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX
*/

#include "jitpch.h"
#ifdef _MSC_VER
#pragma hdrstop
#endif

#ifdef TARGET_INTERP

class ArrayToSpanConverter
{
    // Memory<T> has three fields, and each of them can go through another local.
    static const int MaxStores = 6;

    // What a store in the block for the array writes, in the order in which the stores come later
    enum Kind
    {
        Zero,
        Array,
        Address, // of the first element
        Length,
        KindCount
    };

    struct Store
    {
        GenTreeLclVar* node;
        Kind           kind;
        ssize_t        offset;
    };

    struct Stores
    {
        Store items[MaxStores];
        int   count = 0;

        bool   Add(GenTree* tree);
        bool   Add(BasicBlock* block);
        Store* Find(unsigned lclNum);
    };

    Compiler*   m_compiler;
    unsigned*   m_lclUses;    // see IsOnlyUsedInArrayBlock
    BasicBlock* m_start;      // has the null check
    BasicBlock* m_nullBlock;  // stores zeros
    BasicBlock* m_arrayBlock; // stores the address and the length
    unsigned    m_array;
    Stores      m_stores;

public:
    ArrayToSpanConverter(Compiler* compiler)
        : m_compiler(compiler)
        , m_lclUses(nullptr)
    {
    }

    bool Run(BasicBlock* start);

private:
    bool     MatchNullCheck();
    bool     IsBranch(BasicBlock* block);
    bool     GetValue(Store* store);
    bool     IsArray(GenTree* node);
    bool     IsOnlyUsedInArrayBlock(unsigned lclNum);
    void     CountUses();
    GenTree* NewValue(const Store& store);
};

// The block ends with a branch that compares a local with null.
bool ArrayToSpanConverter::MatchNullCheck()
{
    Statement* const last = m_start->lastStmt();
    if ((last == nullptr) || !last->GetRootNode()->OperIs(GT_JTRUE))
    {
        return false;
    }
    GenTree* const relop = last->GetRootNode()->gtGetOp1();
    if (!relop->OperIs(GT_EQ, GT_NE) || !relop->gtGetOp1()->OperIs(GT_LCL_VAR) || !relop->gtGetOp1()->TypeIs(TYP_REF) ||
        !relop->gtGetOp2()->IsIntegralConst(0))
    {
        return false;
    }
    m_array             = relop->gtGetOp1()->AsLclVar()->GetLclNum();
    const bool isEquals = relop->OperIs(GT_EQ);
    m_nullBlock         = isEquals ? m_start->GetTrueTarget() : m_start->GetFalseTarget();
    m_arrayBlock        = isEquals ? m_start->GetFalseTarget() : m_start->GetTrueTarget();
    return !m_compiler->lvaGetDesc(m_array)->IsAddressExposed();
}

// Only the null check jumps to the block, and nothing else happens before both ways meet.
bool ArrayToSpanConverter::IsBranch(BasicBlock* block)
{
    return block->KindIs(BBJ_ALWAYS) && (block->GetUniquePred(m_compiler) == m_start) &&
           BasicBlock::sameEHRegion(m_start, block) && !block->HasFlag(BBF_DONT_REMOVE);
}

// Get the stores to locals in a block that has nothing else. No local has two of them.
bool ArrayToSpanConverter::Stores::Add(BasicBlock* block)
{
    for (Statement* const stmt : block->Statements())
    {
        if (!Add(stmt->GetRootNode()))
        {
            return false;
        }
    }
    return true;
}

bool ArrayToSpanConverter::Stores::Add(GenTree* tree)
{
    if (tree->OperIs(GT_COMMA))
    {
        return Add(tree->gtGetOp1()) && Add(tree->gtGetOp2());
    }
    if (tree->IsNothingNode())
    {
        return true;
    }
    if (!tree->OperIs(GT_STORE_LCL_VAR) || (count == MaxStores) || (Find(tree->AsLclVar()->GetLclNum()) != nullptr))
    {
        return false;
    }
    items[count].node = tree->AsLclVar();
    items[count].kind = Zero; // until GetValue finds it out
    count++;
    return true;
}

ArrayToSpanConverter::Store* ArrayToSpanConverter::Stores::Find(unsigned lclNum)
{
    for (int i = 0; i < count; i++)
    {
        if (items[i].node->GetLclNum() == lclNum)
        {
            return &items[i];
        }
    }
    return nullptr;
}

// The node is the local with the array, or a copy that the block has made of it.
bool ArrayToSpanConverter::IsArray(GenTree* node)
{
    if (!node->OperIs(GT_LCL_VAR))
    {
        return false;
    }
    const unsigned lclNum = node->AsLclVar()->GetLclNum();
    Store* const   store  = m_stores.Find(lclNum);
    return (lclNum == m_array) || ((store != nullptr) && (store->kind == Array));
}

// Find out what a store in the block for the array writes. The stores before it are known.
bool ArrayToSpanConverter::GetValue(Store* store)
{
    GenTree* data = store->node->Data();
    if (data->OperIs(GT_ARR_ADDR))
    {
        data = data->AsArrAddr()->Addr();
    }
    store->offset = 0;
    if (data->IsIntegralConst(0))
    {
        store->kind = Zero;
        return true;
    }
    if (IsArray(data))
    {
        store->kind = Array;
        return store->node->TypeIs(TYP_REF);
    }
    if (data->OperIs(GT_LCL_VAR))
    {
        const Store* const source = m_stores.Find(data->AsLclVar()->GetLclNum());
        if ((source == nullptr) || (source >= store))
        {
            return false;
        }
        store->kind   = source->kind;
        store->offset = source->offset;
        return store->node->TypeGet() == source->node->TypeGet();
    }
    if (data->OperIs(GT_ARR_LENGTH))
    {
        store->kind   = Length;
        store->offset = data->AsArrLen()->ArrLenOffset();
        return store->node->TypeIs(TYP_INT) && IsArray(data->AsArrLen()->ArrRef());
    }
    if (data->OperIs(GT_ADD) && data->gtGetOp2()->IsCnsIntOrI() &&
        FitsIn<int32_t>(data->gtGetOp2()->AsIntCon()->IconValue()))
    {
        store->kind   = Address;
        store->offset = data->gtGetOp2()->AsIntCon()->IconValue();
        return store->node->TypeIs(TYP_BYREF) && data->TypeIs(TYP_BYREF) && IsArray(data->gtGetOp1());
    }
    return false;
}

// Count how often each local is used in the method.
void ArrayToSpanConverter::CountUses()
{
    m_lclUses = new (m_compiler, CMK_Unknown) unsigned[m_compiler->lvaCount]();
    for (BasicBlock* const block : m_compiler->Blocks())
    {
        for (Statement* const stmt : block->Statements())
        {
            for (GenTree* const tree : stmt->TreeList())
            {
                if (tree->OperIsAnyLocal())
                {
                    m_lclUses[tree->AsLclVarCommon()->GetLclNum()]++;
                }
            }
        }
    }
}

// The rest of the method doesn't need the value of the local.
bool ArrayToSpanConverter::IsOnlyUsedInArrayBlock(unsigned lclNum)
{
    if (m_lclUses == nullptr)
    {
        CountUses();
    }
    LclVarDsc* const varDsc = m_compiler->lvaGetDesc(lclNum);
    if (varDsc->lvIsParam || varDsc->lvPinned || (varDsc->lvIsStructField && (m_lclUses[varDsc->lvParentLcl] != 0)))
    {
        return false;
    }
    unsigned uses = 0;
    for (Statement* const stmt : m_arrayBlock->Statements())
    {
        for (GenTree* const tree : stmt->TreeList())
        {
            uses += (tree->OperIsAnyLocal() && (tree->AsLclVarCommon()->GetLclNum() == lclNum)) ? 1 : 0;
        }
    }
    return uses == m_lclUses[lclNum];
}

// Create the node without a branch for a value.
GenTree* ArrayToSpanConverter::NewValue(const Store& store)
{
    if (store.kind == Zero)
    {
        // A store to a struct has an integer constant
        return store.node->TypeIs(TYP_STRUCT) ? m_compiler->gtNewIconNode(0)
                                              : m_compiler->gtNewZeroConNode(genActualType(store.node));
    }
    GenTree* const array = m_compiler->gtNewLclVarNode(m_array);
    if (store.kind == Array)
    {
        return array;
    }
    return new (m_compiler, GT_INTRINSIC)
        GenTreeIntrinsic(store.node->TypeGet(), array, m_compiler->gtNewIconNode(store.offset),
                         (store.kind == Length) ? NI_INTERP_ArrayLengthOrZero : NI_INTERP_ArrayDataOrNull,
                         nullptr R2RARG(CORINFO_CONST_LOOKUP{IAT_VALUE}));
}

//------------------------------------------------------------------------
// Run: Remove the branch at the end of a block, if it belongs to such a conversion.
//
bool ArrayToSpanConverter::Run(BasicBlock* start)
{
    m_start = start;
    if (!m_start->KindIs(BBJ_COND) || m_start->TrueTargetIs(m_start->GetFalseTarget()) || !MatchNullCheck() ||
        !IsBranch(m_nullBlock) || !IsBranch(m_arrayBlock) || !m_nullBlock->TargetIs(m_arrayBlock->GetTarget()))
    {
        return false;
    }

    Stores zeros;
    m_stores.count = 0;
    if (!zeros.Add(m_nullBlock) || !m_stores.Add(m_arrayBlock) || (zeros.count == 0))
    {
        return false;
    }
    int found = 0;
    for (int i = 0; i < m_stores.count; i++)
    {
        Store&         store  = m_stores.items[i];
        const unsigned lclNum = store.node->GetLclNum();
        if ((lclNum == m_array) || m_compiler->lvaGetDesc(lclNum)->IsAddressExposed() || !GetValue(&store))
        {
            return false;
        }
        const Store* const zero = zeros.Find(lclNum);
        if (zero != nullptr)
        {
            if (!zero->node->Data()->IsIntegralConst(0))
            {
                return false;
            }
            found++;
        }
        else if (!IsOnlyUsedInArrayBlock(lclNum))
        {
            return false;
        }
    }
    if (found != zeros.count)
    {
        return false;
    }

    JITDUMP("Conversion of V%02u to a span in " FMT_BB "\n", m_array, m_start->bbNum);
    Statement* const last = m_start->lastStmt();
    for (int kind = 0; kind < KindCount; kind++)
    {
        for (int i = 0; i < m_stores.count; i++)
        {
            const Store&   store  = m_stores.items[i];
            const unsigned lclNum = store.node->GetLclNum();
            if ((store.kind == kind) && (zeros.Find(lclNum) != nullptr))
            {
                Statement* const stmt = m_compiler->gtNewStmt(m_compiler->gtNewStoreLclVarNode(lclNum, NewValue(store)),
                                                              last->GetDebugInfo());
                m_compiler->gtSetStmtInfo(stmt);
                m_compiler->fgSetStmtSeq(stmt);
                m_compiler->fgInsertStmtBefore(m_start, last, stmt);
            }
        }
    }
    m_compiler->fgRemoveStmt(m_start, last);

    BasicBlock* const join = m_nullBlock->GetTarget();
    m_start->SetKindAndTargetEdge(BBJ_ALWAYS, m_compiler->fgAddRefPred(join, m_start));
    for (BasicBlock* const block : {m_nullBlock, m_arrayBlock})
    {
        block->bbWeight = BB_ZERO_WEIGHT;
        m_compiler->fgRemoveAllRefPreds(block, m_start);
        m_compiler->fgRemoveBlock(block, /* unreachable */ true);
    }
    return true;
}

//------------------------------------------------------------------------
// optConvertArraysToSpans: Remove the branches from conversions of arrays and strings to spans.
//
// Returns:
//    Suitable phase status
//
// Notes:
//    This phase does not respect SSA.
//
PhaseStatus Compiler::optConvertArraysToSpans()
{
    assert(!fgSsaValid);
#ifdef DEBUG
    if (JitConfig.JitInterpArrayToSpan() == 0)
    {
        return PhaseStatus::MODIFIED_NOTHING;
    }
#endif
    ArrayToSpanConverter converter(this);
    bool                 madeChanges = false;
    // Backwards, because the next block of a converted one is gone
    for (BasicBlock* block = fgLastBB; block != nullptr; block = block->Prev())
    {
        madeChanges |= converter.Run(block);
    }
    return madeChanges ? PhaseStatus::MODIFIED_EVERYTHING : PhaseStatus::MODIFIED_NOTHING;
}

#endif // TARGET_INTERP
