// Licensed to the .NET Foundation under one or more agreements.
// The .NET Foundation licenses this file to you under the MIT license.

#ifndef _CODEGENINTERPVECTOR_H_
#define _CODEGENINTERPVECTOR_H_

#include "interpvectorops.h"

//------------------------------------------------------------------------
// InterpVectorCall: How to do a call of a method of Vector128<T>, Vector4 or a similar type without the call. The
// importer recognizes these calls, see Compiler::impGetInterpVectorCall. They stay calls until
// InterpCodeGen::TryEmitVectorCall.
//
struct InterpVectorCall
{
    enum Kind : uint8_t
    {
        Operation, // INTOP_J_VECTOR
        Fill,      // a constant value for all elements
        Unit,      // a constant that has a single element that is not zero
        Copy,      // the arguments are the parts of the result, which are next to each other
        Extract,   // a part of the vector
        Load,
        Store
    };

    Kind             kind;
    InterpVectorOp   op;
    InterpVectorType type;
    bool             swap;          // the first two operands
    bool             hasIndex;      // Load and Store: the last argument is a number of elements
    int8_t           scalarOperand; // the operand that is the value for all elements, -1 if there is none
    uint8_t          size;          // of the vector in the first operand
    uint8_t          offset;        // of the part for Extract and of the element for Unit
    int64_t          value;         // for Fill and Unit

    // The argument that is the address of a vector, or nullptr
    GenTree* GetAddress(GenTreeCall* call) const
    {
        if (call->gtArgs.HasThisPointer())
        {
            return call->gtArgs.GetThisArg()->GetNode();
        }
        if ((kind != Load) && (kind != Store))
        {
            return nullptr;
        }
        return call->gtArgs.GetUserArgByIndex((kind == Load) ? 0 : 1)->GetNode();
    }

    // The argument that is a number of elements to add to the address, or nullptr
    GenTree* GetIndex(GenTreeCall* call) const
    {
        return hasIndex ? call->gtArgs.GetUserArgByIndex((kind == Load) ? 1 : 2)->GetNode() : nullptr;
    }

    // Whether this writes to anything but the result
    bool WritesMemory(GenTreeCall* call) const
    {
        return (kind == Store) || call->gtArgs.HasThisPointer() || call->gtArgs.HasRetBuffer();
    }
};

#endif // _CODEGENINTERPVECTOR_H_
