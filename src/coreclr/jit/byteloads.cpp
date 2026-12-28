// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

/*XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX
XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX

                            Byte loads

    Code that reads integers from bytes often puts them together itself:

        (b[p] << 24) | (b[p + 1] << 16) | (b[p + 2] << 8) | b[p + 3]

    This phase replaces such a tree by one load, and swaps the bytes if the first byte is the highest one. The
    bytes have to be neighbors in memory. It runs while the range checks are still in the tree:

        COMMA(BOUNDS_CHECK(p), COMMA(BOUNDS_CHECK(p + 3), BSWAP(IND<int>(b + 16 + p))))

    The checks of the first and the last byte imply the others. All checks come before the load now. Nothing
    between them has an effect that other code can see, so the exceptions stay the same.

    Other threads can write to the bytes at the same time. The single load reads them in an order that the
    separate loads can have too, because they are not volatile.

XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX
XXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXXX
*/

#include "jitpch.h"
#ifdef _MSC_VER
#pragma hdrstop
#endif

#ifdef TARGET_INTERP

class ByteLoadCombiner final : public GenTreeVisitor<ByteLoadCombiner>
{
    static const int MaxBytes = 8;

    struct ByteLoad
    {
        GenTree** address; // without ARR_ADDR and the commas in front
        unsigned  shift;   // position of the byte in the result
        ValueNum  baseVN;
        ValueNum  indexVN;     // of the index without the constants in it, NoVN if there is no index
        bool      isInt;       // the index is a 32-bit value
        bool      isUnsigned;  // it is extended with zeros
        bool      isArray;     // the address is known to be in an array
        int       indexOffset; // sum of the constants in a 32-bit index
        ssize_t   offset;      // sum of all constants in the address
    };

    BasicBlock*                m_block    = nullptr;
    bool                       m_modified = false;
    ByteLoad                   m_loads[MaxBytes];
    int                        m_loadCount = 0;
    int                        m_nodeCount = 0;
    ArrayStack<GenTree*>       m_effects; // first operands of commas in the order of their execution
    ArrayStack<GenTreeLclVar*> m_stores;  // stores to locals in them

public:
    enum
    {
        DoPreOrder        = true,
        UseExecutionOrder = true,
    };

    ByteLoadCombiner(Compiler* comp)
        : GenTreeVisitor(comp)
        , m_effects(comp->getAllocator(CMK_Generic))
        , m_stores(comp->getAllocator(CMK_Generic))
    {
    }

    bool Run()
    {
        bool modified = false;
        for (BasicBlock* const block : m_compiler->Blocks())
        {
            m_block = block;
            for (Statement* const stmt : block->Statements())
            {
                m_modified = false;
                WalkTree(stmt->GetRootNodePointer(), nullptr);
                if (m_modified)
                {
                    m_compiler->gtUpdateStmtSideEffects(stmt);
                    m_compiler->gtSetStmtInfo(stmt);
                    m_compiler->fgSetStmtSeq(stmt);
                    modified = true;
                }
            }
        }
        return modified;
    }

    fgWalkResult PreOrderVisit(GenTree** use, GenTree* user)
    {
        if ((*use)->OperIs(GT_OR, GT_XOR, GT_ADD) && TryCombine(use))
        {
            m_modified = true;
            return fgWalkResult::WALK_SKIP_SUBTREES;
        }
        return fgWalkResult::WALK_CONTINUE;
    }

private:
    // The operand behind a chain of commas. Their first operands are added to m_effects.
    bool SkipCommas(GenTree*** use)
    {
        while ((**use)->OperIs(GT_COMMA))
        {
            GenTreeOp* const comma  = (**use)->AsOp();
            GenTree* const   effect = comma->gtGetOp1();
            if (comma->IsReverseOp())
            {
                return false;
            }
            if (!effect->OperIs(GT_NOP))
            {
                // Loads through pointers can throw. The ones from arrays and spans can't, behind their range checks.
                const bool canThrow = (effect->gtFlags & GTF_EXCEPT) != 0;
                if (!IsLocalEffect(effect) || (canThrow && (m_loadCount > 0) &&
                                               (!effect->OperIs(GT_BOUNDS_CHECK) || !varTypeIsGC(*m_loads[0].address))))
                {
                    return false;
                }
                m_effects.Push(effect);
            }
            *use = &comma->gtOp2;
        }
        return true;
    }

    // Can the loads move behind the effect? Only if it writes nothing but locals.
    bool IsLocalEffect(GenTree* tree)
    {
        if ((tree->gtFlags & (GTF_CALL | GTF_ASG)) == 0)
        {
            return true;
        }
        if (tree->OperIs(GT_STORE_LCL_VAR))
        {
            GenTreeLclVar* const store = tree->AsLclVar();
            LclVarDsc* const     lcl   = m_compiler->lvaGetDesc(store);
            if (!store->HasSsaName())
            {
                return false;
            }
            // A handler can see the store if one of the loads throws. Common subexpressions are never used in handlers,
            // and they are not tracked yet.
            if (m_block->HasPotentialEHSuccs(m_compiler) && !lcl->lvIsCSE &&
                (!lcl->lvTracked || lcl->IsLiveInOutOfHandler()))
            {
                return false;
            }
            m_stores.Push(store);
        }
        else if (tree->OperRequiresAsgFlag() || tree->OperRequiresCallFlag(m_compiler))
        {
            return false;
        }
        for (GenTree* const op : tree->Operands())
        {
            if (!IsLocalEffect(op))
            {
                return false;
            }
        }
        return true;
    }

    // Collects the loads of a tree. `shift` is the position of its lowest bit in the result. Bits from `top` on are
    // lost.
    bool AddTree(GenTree** use, unsigned shift, unsigned top)
    {
        if (!SkipCommas(&use))
        {
            return false;
        }
        GenTree* const node = *use;
        switch (node->OperGet())
        {
            case GT_OR:
            case GT_XOR:
            case GT_ADD:
                // They all do the same, because each bit comes from one operand only.
                if (node->gtOverflowEx() || (++m_nodeCount >= MaxBytes))
                {
                    return false;
                }
                if (node->IsReverseOp())
                {
                    return AddTree(&node->AsOp()->gtOp2, shift, top) && AddTree(&node->AsOp()->gtOp1, shift, top);
                }
                return AddTree(&node->AsOp()->gtOp1, shift, top) && AddTree(&node->AsOp()->gtOp2, shift, top);

            case GT_LSH:
                if (!node->gtGetOp2()->IsCnsIntOrI() || node->IsReverseOp())
                {
                    return false;
                }
                shift += (unsigned)node->gtGetOp2()->AsIntCon()->IconValue() & (genTypeSize(node) * 8 - 1);
                return AddTree(&node->AsOp()->gtOp1, shift, top);

            case GT_CAST:
            {
                GenTreeCast* const cast = node->AsCast();
                GenTree** const    op   = &cast->CastOp();
                if (cast->gtOverflow() || !varTypeIsIntegral(*op))
                {
                    return false;
                }
                if (cast->CastToType() == TYP_UBYTE)
                {
                    return AddLoad(op, shift, top, /* anySign */ true);
                }
                if ((genTypeSize(cast->CastToType()) == 8) && (genActualType(*op) == TYP_INT))
                {
                    // If the sign bit is copied to the upper bits of the result, no load can cover it.
                    const bool isSignCopied = !cast->IsUnsigned() && (shift + 32 < top);
                    return AddTree(op, shift, min(top, shift + (isSignCopied ? 31 : 32)));
                }
                return false;
            }

            default:
                return AddLoad(use, shift, top, /* anySign */ false);
        }
    }

    bool AddLoad(GenTree** use, unsigned shift, unsigned top, bool anySign)
    {
        if (!SkipCommas(&use))
        {
            return false;
        }
        GenTree* const node = *use;
        if (!node->OperIs(GT_IND) || !(node->TypeIs(TYP_UBYTE) || (anySign && node->TypeIs(TYP_BYTE))) ||
            node->AsIndir()->IsVolatile() || ((shift % 8) != 0) || (shift + 8 > top) || (m_loadCount == MaxBytes))
        {
            return false;
        }

        ByteLoad& load   = m_loads[m_loadCount];
        load.shift       = shift;
        load.address     = &node->AsIndir()->Addr();
        load.indexVN     = ValueNumStore::NoVN;
        load.isInt       = false;
        load.isArray     = false;
        load.isUnsigned  = false;
        load.indexOffset = 0;
        load.offset      = 0;
        if (!ParseAddress(&load))
        {
            return false;
        }
        m_loadCount++;
        return true;
    }

    bool ParseAddress(ByteLoad* load)
    {
        GenTree** use = load->address;
        if (!SkipCommas(&use))
        {
            return false;
        }
        if ((*use)->OperIs(GT_ARR_ADDR))
        {
            load->isArray = true;
            use           = &(*use)->AsArrAddr()->Addr();
            if (!SkipCommas(&use))
            {
                return false;
            }
        }
        load->address = use;

        GenTree** index = nullptr;
        if (!SkipConstants(&use, &load->offset))
        {
            return false;
        }
        if ((*use)->OperIs(GT_ADD))
        {
            GenTreeOp* const add = (*use)->AsOp();
            if (add->IsReverseOp())
            {
                return false;
            }
            const bool isBaseSecond = varTypeIsGC(add->gtOp2) && !varTypeIsGC(add->gtOp1);
            GenTree**  op1          = &add->gtOp1;
            GenTree**  op2          = &add->gtOp2;
            if (!SkipConstants(&op1, &load->offset) || !SkipConstants(&op2, &load->offset))
            {
                return false;
            }
            use   = isBaseSecond ? op2 : op1;
            index = isBaseSecond ? op1 : op2;
        }
        load->baseVN = ValueOf(*use);
        if ((load->baseVN == ValueNumStore::NoVN) || (((*use)->gtFlags & GTF_SIDE_EFFECT) != 0))
        {
            return false;
        }
        if (index != nullptr)
        {
            if ((*index)->OperIs(GT_CAST))
            {
                GenTreeCast* const cast = (*index)->AsCast();
                index                   = &cast->CastOp();
                if (cast->gtOverflow() || (genTypeSize(cast->CastToType()) != 8) || !(*index)->TypeIs(TYP_INT) ||
                    !SkipCommas(&index))
                {
                    return false;
                }
                load->isUnsigned = cast->IsUnsigned();
                load->isInt      = true;
                load->indexVN    = ValueOfIndex(*index, &load->indexOffset);
                load->offset += load->indexOffset;
            }
            else
            {
                load->indexVN = ValueOf(*index);
            }
            if ((load->indexVN == ValueNumStore::NoVN) || (((*index)->gtFlags & GTF_SIDE_EFFECT) != 0))
            {
                return false;
            }
        }
        return true;
    }

    bool SkipConstants(GenTree*** use, ssize_t* offset)
    {
        while (SkipCommas(use))
        {
            GenTree* const node = **use;
            if (!node->OperIs(GT_ADD) || node->gtOverflow() || (genTypeSize(node) != TARGET_POINTER_SIZE) ||
                !node->gtGetOp2()->IsCnsIntOrI() || node->gtGetOp2()->IsIconHandle())
            {
                return true;
            }
            *offset += node->gtGetOp2()->AsIntCon()->IconValue();
            *use = &node->AsOp()->gtOp1;
        }
        return false;
    }

    // The source of a copy: follows the definitions of locals.
    GenTree* SourceOf(GenTree* node)
    {
        while (node->OperIs(GT_LCL_VAR) && node->AsLclVar()->HasSsaName())
        {
            LclVarDsc* const           lcl = m_compiler->lvaGetDesc(node->AsLclVar());
            GenTreeLclVarCommon* const def = lcl->GetPerSsaData(node->AsLclVar()->GetSsaNum())->GetDefNode();
            if ((def == nullptr) || !def->OperIs(GT_STORE_LCL_VAR) || !def->TypeIs(node->TypeGet()))
            {
                break;
            }
            GenTree* const data = def->Data()->gtEffectiveVal();
            if (!data->TypeIs(node->TypeGet()) ||
                !(data->OperIs(GT_ADD) || (data->OperIs(GT_LCL_VAR) && data->AsLclVar()->HasSsaName())))
            {
                break;
            }
            node = data;
        }
        return node;
    }

    // The value number of a node. The value numbers of two copies can be different: common subexpressions are found
    // after the value numbering. So this takes the value number of the source.
    ValueNum ValueOf(GenTree* node)
    {
        return m_compiler->vnStore->VNConservativeNormalValue(SourceOf(node)->gtVNPair);
    }

    // The value number of an index without the constants in it, and the sum of the constants.
    ValueNum ValueOfIndex(GenTree* index, int* offset)
    {
        assert(index->TypeIs(TYP_INT));
        *offset = 0;
        while (true)
        {
            index = SourceOf(index);
            if (!index->OperIs(GT_ADD) || index->gtOverflow() || !index->gtGetOp2()->IsCnsIntOrI())
            {
                break;
            }
            *offset = (int)((unsigned)*offset + (unsigned)index->gtGetOp2()->AsIntCon()->IconValue());
            index   = index->gtGetOp1()->gtEffectiveVal();
        }
        if (index->IsCnsIntOrI())
        {
            *offset = (int)((unsigned)*offset + (unsigned)index->AsIntCon()->IconValue());
            return m_compiler->vnStore->VNZeroForType(TYP_INT);
        }
        return m_compiler->vnStore->VNConservativeNormalValue(index->gtVNPair);
    }

    // Are the bytes neighbors if the sums of the constants are? Not if the 32-bit computation of an index overflows.
    // The index of an element of an array or a span is less than the length, so there the difference is right.
    bool CheckIndices()
    {
        bool isSameIndex = true;
        bool isInRange   = true;
        for (int i = 0; i < m_loadCount; i++)
        {
            const ByteLoad& load = m_loads[i];
            isSameIndex &= load.indexOffset == m_loads[0].indexOffset;
            isInRange &= (load.isArray || IsChecked(load.indexVN, load.indexOffset)) &&
                         ((load.offset - load.indexOffset) == (m_loads[0].offset - m_loads[0].indexOffset));
        }
        return isSameIndex || isInRange;
    }

    // Is the index less than some length?
    bool IsChecked(ValueNum indexVN, int offset)
    {
        for (int i = 0; i < m_effects.Height(); i++)
        {
            ValueNum checkIndexVN;
            ValueNum lengthVN;
            int      checkOffset;
            if (ParseCheck(m_effects.Bottom(i), &checkIndexVN, &checkOffset, &lengthVN) && (checkIndexVN == indexVN) &&
                (checkOffset == offset))
            {
                return true;
            }
        }
        return false;
    }

    // Do the effects change a local that the tree reads? The stores before the tree have the SSA numbers of its reads.
    bool IsChanged(GenTree* tree)
    {
        if (tree->OperIsLocalRead())
        {
            for (int i = 0; i < m_stores.Height(); i++)
            {
                if ((m_stores.Bottom(i)->GetLclNum() == tree->AsLclVarCommon()->GetLclNum()) &&
                    (m_stores.Bottom(i)->GetSsaNum() != tree->AsLclVarCommon()->GetSsaNum()))
                {
                    return true;
                }
            }
        }
        for (GenTree* const op : tree->Operands())
        {
            if (IsChanged(op))
            {
                return true;
            }
        }
        return false;
    }

    bool TryCombine(GenTree** use)
    {
        GenTree* const root = *use;
        m_loadCount         = 0;
        m_nodeCount         = 0;
        m_effects.Reset();
        m_stores.Reset();
        if (!root->TypeIs(TYP_INT, TYP_LONG) || !AddTree(use, 0, genTypeSize(root) * 8) ||
            ((m_loadCount != 2) && (m_loadCount != 4) && (m_loadCount != 8)))
        {
            return false;
        }

        // Every byte of the result comes from one load. The addresses go up or down with the shifts.
        const ByteLoad* bytes[MaxBytes] = {};
        for (int i = 0; i < m_loadCount; i++)
        {
            const unsigned position = m_loads[i].shift / 8;
            if ((position >= (unsigned)m_loadCount) || (bytes[position] != nullptr))
            {
                return false;
            }
            bytes[position] = &m_loads[i];
        }
        const ssize_t step = bytes[1]->offset - bytes[0]->offset;
        if ((step != 1) && (step != -1))
        {
            return false;
        }
        for (int i = 1; i < m_loadCount; i++)
        {
            if ((bytes[i]->offset != bytes[0]->offset + i * step) || (bytes[i]->baseVN != bytes[0]->baseVN) ||
                (bytes[i]->indexVN != bytes[0]->indexVN) || (bytes[i]->isInt != bytes[0]->isInt) ||
                (bytes[i]->isUnsigned != bytes[0]->isUnsigned) || (bytes[i]->isArray != bytes[0]->isArray))
            {
                return false;
            }
        }
        const ByteLoad& first = (step > 0) ? *bytes[0] : *bytes[m_loadCount - 1];
        if (!CheckIndices() || IsChanged(*first.address))
        {
            return false;
        }

        JITDUMP("\nCombining %d byte loads in " FMT_BB ":\n", m_loadCount, m_block->bbNum);
        DISPTREE(root);

        GenTree* value = Combine(root, first, step < 0);
        RemoveChecks();
        for (int i = m_effects.Height() - 1; i >= 0; i--)
        {
            if (m_effects.Bottom(i) == nullptr)
            {
                continue;
            }
            value           = m_compiler->gtNewOperNode(GT_COMMA, value->TypeGet(), m_effects.Bottom(i), value);
            value->gtVNPair = root->gtVNPair;
        }
        *use = value;

        JITDUMP("Combined:\n");
        DISPTREE(value);
        return true;
    }

    GenTree* Combine(GenTree* root, const ByteLoad& first, bool swap)
    {
        static_assert(MaxBytes == 8);
        const var_types type = (m_loadCount == 2) ? TYP_USHORT : (m_loadCount == 4) ? TYP_INT : TYP_LONG;
        RemoveCommas(first.address);
        GenTree* value  = m_compiler->gtNewIndir(type, *first.address, GTF_IND_UNALIGNED);
        value->gtVNPair = m_compiler->vnStore->VNPairForExpr(m_block, genActualType(type));
        if (swap)
        {
            value = m_compiler->gtNewOperNode((m_loadCount == 2) ? GT_BSWAP16 : GT_BSWAP, genActualType(type), value);
            value->gtVNPair = m_compiler->vnStore->VNPairForExpr(m_block, genActualType(type));
        }
        if (genActualType(type) != root->TypeGet())
        {
            value = m_compiler->gtNewCastNode(TYP_LONG, value, /* fromUnsigned */ true, TYP_LONG);
        }
        value->gtVNPair = root->gtVNPair;
        return value;
    }

    // The effects are in m_effects already.
    void RemoveCommas(GenTree** use)
    {
        while ((*use)->OperIs(GT_COMMA))
        {
            *use = (*use)->gtGetOp2();
        }
        for (GenTree** op : (*use)->UseEdges())
        {
            RemoveCommas(op);
        }
    }

    // If the checks of the first and the last byte succeed, the others do too: either the last index doesn't overflow
    // and the others are between the two, or it is negative.
    void RemoveChecks()
    {
        for (int i = 0; i < m_effects.Height(); i++)
        {
            ValueNum indexVN;
            ValueNum lengthVN;
            int      offset;
            if (!ParseCheck(m_effects.Bottom(i), &indexVN, &offset, &lengthVN))
            {
                continue;
            }
            bool lower  = false;
            bool higher = false;
            for (int j = 0; j < m_effects.Height(); j++)
            {
                ValueNum otherIndexVN;
                ValueNum otherLengthVN;
                int      otherOffset;
                if ((i != j) && ParseCheck(m_effects.Bottom(j), &otherIndexVN, &otherOffset, &otherLengthVN) &&
                    (indexVN == otherIndexVN) && (lengthVN == otherLengthVN))
                {
                    lower |= (otherOffset < offset) && ((int64_t)offset - otherOffset < MaxBytes);
                    higher |= (otherOffset > offset) && ((int64_t)otherOffset - offset < MaxBytes);
                }
            }
            if (lower && higher)
            {
                GenTree* effects = nullptr;
                m_compiler->gtExtractSideEffList(m_effects.Bottom(i), &effects, GTF_PERSISTENT_SIDE_EFFECTS,
                                                 /* ignoreRoot */ true);
                m_effects.BottomRef(i) = effects;
            }
        }
    }

    bool ParseCheck(GenTree* effect, ValueNum* indexVN, int* offset, ValueNum* lengthVN)
    {
        if ((effect == nullptr) || !effect->OperIs(GT_BOUNDS_CHECK) ||
            (effect->AsBoundsChk()->gtThrowKind != SCK_RNGCHK_FAIL))
        {
            return false;
        }
        GenTree* const index = effect->AsBoundsChk()->GetIndex()->gtEffectiveVal();
        *lengthVN            = ValueOf(effect->AsBoundsChk()->GetArrayLength()->gtEffectiveVal());
        if (!index->TypeIs(TYP_INT) || (*lengthVN == ValueNumStore::NoVN))
        {
            return false;
        }
        *indexVN = ValueOfIndex(index, offset);
        if (*indexVN == ValueNumStore::NoVN)
        {
            return false;
        }
        return true;
    }
};

//------------------------------------------------------------------------
// optCombineByteLoads: Replace neighboring byte loads that shifts and ORs put together by one load.
//
// Returns:
//    Suitable phase status
//
PhaseStatus Compiler::optCombineByteLoads()
{
#if defined(HOST_AMD64) || defined(HOST_ARM64) // little endian, fast unaligned loads
#ifdef DEBUG
    if (JitConfig.JitInterpByteOrder() == 0)
    {
        return PhaseStatus::MODIFIED_NOTHING;
    }
#endif
    ByteLoadCombiner combiner(this);
    return combiner.Run() ? PhaseStatus::MODIFIED_EVERYTHING : PhaseStatus::MODIFIED_NOTHING;
#else
    return PhaseStatus::MODIFIED_NOTHING;
#endif
}

#endif // TARGET_INTERP
