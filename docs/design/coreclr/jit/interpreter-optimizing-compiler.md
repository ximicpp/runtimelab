# An optimizing compiler for the CoreCLR interpreter

Status: prototype, off by default. It builds on [dotnet/runtime#135775](https://github.com/dotnet/runtime/pull/135775) and
[dotnet/runtime#132139](https://github.com/dotnet/runtime/pull/132139).

Most of this document describes the build with two compilers. RyuJIT can also be the only compiler of the interpreter, see
[Direction: one compiler](#direction-one-compiler).

## Overview

CoreCLR's interpreter (`src/coreclr/interpreter` and `vm/interpexec.cpp`) compiles IL to bytecode and runs it. Its compiler is
simple and fast: apart from a few peephole optimizations, one IL instruction becomes one bytecode instruction, and only a small
set of intrinsics is expanded. That is the right trade-off for code that runs a few times. On platforms that do not allow new
machine code at run time, however, the same bytecode is all that a hot method ever gets.

This document describes a compiler for hot methods that can also handle the initial compilation. It is RyuJIT with a new
target, `TARGET_INTERP`, that generates bytecode for the existing interpreter. Everything up to rationalized LIR is
shared with the other targets, so the bytecode
benefits from inlining, devirtualization, constant propagation, common subexpression elimination, loop optimizations, range check
elimination, escape analysis and struct promotion. The output is data. No machine code is generated, and no memory has to become
executable.

### Goals

- Higher throughput of interpreted code that runs often, without a change in behavior.
- Little cost when it is not enabled, see [When the feature is off](#when-the-feature-is-off).
- One interpreter: one bytecode format, one execution loop, one frame layout, one model for GC and exception handling.
- Nothing to maintain twice. The optimizer has no IL importer and no optimizations of its own.

### Not goals

- Replacing the JIT where the JIT can be used.
- Extending the interpreter to support `varargs`. [Strict mode](#strict-mode) diagnoses unsupported methods.

## Components

| Part | Location | Role |
| --- | --- | --- |
| Interpreter compiler (tier 0) | `interpreter/compiler.cpp` | By default, compiles the first version and emits counters when tiering is on. Omitted in the single-compiler build. |
| Optimizer (tier 1 and optional tier 0) | `jit/*interp.cpp`, `jit/targetinterp.h` | RyuJIT with `TARGET_INTERP`, built as `clrjit_universal_interp_<arch>`. |
| Execution loop | `vm/interpexec*` | Existing. Has additional opcodes for the optimizer, see [Execution](#execution). |
| Tiering | `vm/interptiering.cpp` | New. Decides which methods are compiled again. |
| Lookahead | `vm/interplookahead.cpp` | New. Compiles methods before their first call. |

### Configuration

| Setting | Default | Meaning |
| --- | --- | --- |
| `DOTNET_InterpTieredCompilation` | 0, or 1 without the original compiler | 0: off. 1: compile hot methods again on a background thread. 2: compile them on the thread that runs them, for tests and for runtimes without threads. |
| `DOTNET_InterpTieringThreshold` | 1000 (`3E8`) | How hot a method has to be. A call counts 32, a loop iteration counts 1. |
| `DOTNET_InterpTieringExcludeAssemblies` | none | Simple names of assemblies, separated by semicolons or white space. Case does not matter. Their methods are not optimized. |
| `DOTNET_InterpOSR` | 1 | 0: a loop that already runs keeps its bytecode, see [On-stack replacement](#on-stack-replacement). |
| `DOTNET_InterpGuessTargets` | 1 | 0: the optimizer does not inline the targets of virtual calls and delegate calls that tier 0 has seen, see [Guessed targets](#guessed-targets). |
| `DOTNET_InterpRememberTargets` | 1 | 0: calls look up the bytecode of their target each time, see [Call sites](#call-sites). Also turns `DOTNET_InterpGuessTargets` off. |
| `DOTNET_InterpLookahead` | 0 | 0: off. Otherwise the maximum number of background threads that compile methods before their first call, see [Lookahead](#lookahead). It does not depend on the other settings. |
| `DOTNET_InterpLookaheadMaxCost` | 24 (`18`) | How unlikely the call of such a method may be, at most 30 (`1E`). |
| `DOTNET_InterpLookaheadLog` | 0 | 1: print the number of methods that lookahead has compiled to stderr at exit. |
| `DOTNET_InterpOptimizerName` | `clrjit_universal_interp_<arch>` | File name of the optimizer. It is loaded from the directory of the runtime. |
| `DOTNET_InterpOneCompiler` | 0 | 0: the interpreter's own compiler makes the first version of a method. 1: RyuJIT does that too, and the other compiler gets the methods that it does not support. 2: the other compiler is never used, see [Strict mode](#strict-mode). |
| `DOTNET_InterpReportFallbacks` | 0 | 1: print each method that the optimizer does not compile. 2: also stop the process, see [Fallback](#fallback). |

As for all `DOTNET_` settings, numbers are hexadecimal.

The subset `clr` contains the optimizer if the runtime contains the interpreter, `clr.interpjit` builds only the optimizer. When
fallback is allowed and the optimizer cannot be loaded, the runtime logs a message and continues with the original compiler. Only
x64, arm64, arm32, riscv64 and loongarch64 support the optimizer.

A Release build for a platform with a JIT contains no interpreter by default, so it also needs `-clrinterpreter`. This builds
everything: `./build.sh clr+libs -c Release -clrinterpreter` (`build.cmd` on Windows). With `-rc Release` instead of `-c Release`, all
libraries except `System.Private.CoreLib` are Debug builds, and their methods are not optimized. Delete `artifacts` before adding the
switch to an existing Release build. Otherwise the trimmer removes a method that interpreted runtime async methods need from
`System.Private.CoreLib`.

`artifacts/bin/testhost/net12.0-<os>-Release-<arch>/dotnet app.dll` runs an application with this build. Set
`DOTNET_JitDisasmSummary=1` and `DOTNET_JitStdOutFile` to list the methods that were optimized, see [Testing](#testing).

The runtime and the optimizer must have the same configuration. A Checked optimizer in a Release runtime ends in a crash or an
endless loop without a message, because `InterpMethod` and the numbers of the opcodes differ.

### When the feature is off

With the original compiler and interpreter tiering and lookahead disabled, the optimizer is not loaded, no counters
are emitted and no thread is created. Some changes to the interpreter apply in any case.

- Loads and stores through a pointer with an address below 64 KB throw `NullReferenceException`, see [Null checks](#null-checks).
  Before, only address zero did, and other small addresses ended the process.
- Indirect calls and delegate calls remember the methods of the entry points that they have called.
- Calls between interpreted methods, and between interpreted and compiled methods, take fewer steps. Most virtual methods of boxed
  structs are called without the unboxing stub.
- The interpreter's own compiler is faster.
- Calls remember the bytecode of their target, see [Call sites](#call-sites).
- On 64-bit platforms, the interpreter stack of a thread can grow to 8 MB, see [Frame](#frame).
- Each instruction has its own function on arm64 and linux-x64 if the C++ compiler supports it (on linux-x64, clang 22 or newer), see
  [Execution](#execution).

On osx-arm64, these changes make most interpreted code faster. The main loop of an application took 2 to 14 % less time, with up to
4 MB more memory. Of the 17 micro benchmarks in `src/tests/JIT/interpreter/Benchmarks`, 15 took less time than before and two took
more: `Strings` 18 % and `Collections` 5 %.

The effect depends on the form of the loop. On windows-x64, where MSVC compiles a plain `switch`, the same 17 micro benchmarks took
1 % more time than before with MSVC 19.44 and 9 % less with MSVC 19.52 (geometric means, on virtual machines with an EPYC 9V74 and
an EPYC 9V45). On linux-x64, where clang 18 compiles a loop with computed goto, they took 6 % less time, and `FixedPoint` took 2 %
more (on a virtual machine with a Xeon).

With clang 22 or newer, linux-x64 uses functions instead of that loop. They take less time, also when the optimizer is off: about 6 %
less than the loop in the 17 micro benchmarks and in 25 small programs (clang 23, on a virtual machine with a Xeon). With optimized
bytecode, it is about 23 % and 22 % less, mostly because of the pairs of instructions.

## Two-step compilation

These steps describe the default. With `DOTNET_InterpOneCompiler=1` or `2`, RyuJIT makes the first version, with the same counters and
with minimal optimizations. If interpreter tiering is off, it fully optimizes every method before its first call instead, which is
slow, so `DOTNET_InterpTieredCompilation=1` should be set as well.

1. `UnsafeJitFunction` compiles an interpreted method with the interpreter's compiler. If
   `InterpreterTieringManager::IsEligible` agrees, it passes `CORJIT_FLAG_TIER0`, and the compiler emits `INTOP_TIER_COUNT` at the
   entry of the method, and `INTOP_PATCHPOINT` or `INTOP_TIER_COUNT` in its loops. These instructions decrement
   `InterpMethod::tierCounter`.
2. When the counter reaches zero, the execution loop calls `InterpreterTieringManager::OnMethodHot`, once per method. It appends
   the method to a list and makes sure that a background worker runs.
3. The worker calls `MethodDesc::JitCompileCode` with a `PrepareCodeConfig` for tier 1. This is the path that all compilations
   take: it acquires the lock of the method, raises the events for profilers, EventPipe and perf map, and ends in
   `UnsafeJitFunction`, now with `CORJIT_FLAG_TIER1`. `invokeCompileMethod` tries the optimizer first. If that returns
   `CORJIT_SKIPPED`, the interpreter's compiler produces bytecode without counters.
4. The new bytecode replaces the old one behind the existing entry point, see [Publishing](#publishing).

The counter is not atomic. Threads that run a method at the same time may lose decrements, which delays the second compilation a
little. An interlocked operation in every call would cost more.

`TieredCompilationManager` is not involved, and stays disabled when methods are interpreted. Its background worker cannot be shared
as it is, for these reasons:

- It does not exist in runtimes without `FEATURE_TIERED_COMPILATION`, which requires `FEATURE_DYNAMIC_CODE_COMPILED`. These are the
  runtimes that need the interpreter most.
- It works on native code versions. It activates a new version by changing the entry point of the method, for which it needs call
  counting stubs and entry points that can be backpatched. Here, the entry point and the code version stay the same.
- Its timer delays the second compilation until no new methods have been called for a while, so that it does not compete with
  startup. The first compilation of the interpreter is cheap, and its bytecode is slow, so waiting costs more here.

If tiering for interpreted methods becomes permanent, the two workers could share the thread and the queue.

### Methods that are not compiled again

- IL stubs. Their IL is freed when they are compiled. Only the stub of a multicast delegate is compiled by the optimizer, right
  away, because it contains a loop. The marshalling code of a P/Invoke method is not such a stub: its IL is generated again for the
  second compilation.
- Code versions other than the default one, that is, methods that a profiler has rewritten (ReJIT).
- Methods of modules with Edit and Continue enabled, and methods with optimizations disabled.
- Methods of the assemblies that `DOTNET_InterpTieringExcludeAssemblies` lists, for example because the optimizer has a problem
  with one of them. They are not inlined into optimized methods either. What counts is the assembly that contains the IL: generic
  methods of other assemblies are optimized, even if they are instantiated over types of a listed one.
- All methods, if a profiler has disabled tiered compilation.
- Methods that become hot while a debugger is attached. Breakpoints are patched into the bytecode.

### On-stack replacement

Calls that start after the replacement run the optimized version. A frame that already runs keeps its bytecode, except in a loop:

1. In the first version, `INTOP_PATCHPOINT` is the first instruction of a loop, and counts its iterations. When the method has
   become hot, the counter starts again with 10,000 (`DOTNET_InterpOSRLimit`).
2. If it reaches zero again and the method has been optimized, the background worker compiles it once more, with `CORJIT_FLAG_OSR`
   and the IL offset of this loop. No call uses this bytecode. It is added to the list `InterpMethod::pOsrCode` of the first
   version, for at most four loops.
3. The worker sets the counter to 1. The next patchpoint of this loop finds the new bytecode, and the frame continues with it. It
   starts with instructions that take over the locals.

The frame stays where it is. The arguments and IL locals of the first version have fixed places, which `PatchpointInfo` describes.
The slots of the new version come after them.

- An IL local that is still needed is copied to a slot of the new version. From then on, it can share its slot or have several, like
  in any other method.
- Locals that other code may have the address of, and pinned locals, keep their old places.
- No GC can happen between the switch and the last copy.

A loop has no patchpoint if the IL stack is not empty at its start, or if it is in a catch, filter or finally handler, which runs in
a frame of its own. Synchronized and vararg methods have none either. In a method that changes `this` or uses `unbox` with a nullable
type, whose result is the address of a copy in the frame, patchpoints only count the iterations. Frames don't switch while a debugger
is attached or a profiler is present. In these cases, the loop runs the first version until the method returns.

## Publishing

There are two ways to the bytecode of a method: its entry point (an `InterpreterPrecode` or a portable entry point), and
`MethodDesc::m_interpreterCode`, which the execution loop uses for direct calls.

- The entry point never changes. Its pointer to the bytecode is replaced with a store-release, so that a thread that reads the new
  pointer also sees the contents of the new bytecode.
- `m_interpreterCode` is then replaced with a compare-exchange against the old bytecode.
- Between the two stores, some calls run the old bytecode and others the new one. Both are correct, and nothing requires that all
  threads switch at the same moment.
- `MethodDesc::JitCompileCode` serializes compilations of a method, so the second one normally starts after the first one has
  published its entry point. The lock is skipped when it would cause a deadlock between class constructors, so two threads can do
  the first compilation. The first entry point to be published wins, and the other thread then sets `m_interpreterCode` to the
  bytecode that this entry point has by now (`SetInterpreterCodeFromEntryPoint` in `prestub.cpp`).

## Lookahead

An interpreted method is compiled when it is called for the first time. Where an application calls many new methods at once, as
during startup, this takes a large part of the time. `DOTNET_InterpLookahead` moves some of this work to background threads:

1. While the interpreter's compiler compiles a method, `CInterpreterJitInfo` collects the methods that it calls directly, the class
   constructors that can run, and the virtual methods of the types that it creates objects of.
2. `CalleeList::ComputeCosts` reads the IL once and gives each of them a cost, which is low if the call is likely:

   | Place of the call | Cost |
   | --- | --- |
   | Always runs | 1 |
   | In a loop, or after an early return | 6 |
   | Conditional, or the address of the method is taken | 14 |
   | In a catch handler or filter, or right before a `throw` | not compiled ahead |

   A virtual method of a created object costs 13 more than the call of the constructor. Callees that are not always called also cost
   1 for each 128 bytes of their IL.
3. If the application called the method, these callees are queued. A background thread compiles them, and then their callees. The costs
   are added along the chain of calls, the lowest sum comes first, and methods above `DOTNET_InterpLookaheadMaxCost` are left out.
4. The first call of a method still goes through `MethodDesc::DoPrestub`, which finds the bytecode. It then queues the callees whose
   cost is lower now.

The effect on a method is that of `RuntimeHelpers.PrepareMethod`. The application must not be able to notice the difference in any
other way, so the background threads run no managed code:

- They load no assemblies. Loading can raise events and run module initializers, and the binder remembers failures.
- They don't wait for a type that another thread loads, because that thread can wait for managed code.
- They run no class constructors.
- Their stack can be smaller than that of the main thread. They give up on structs larger than 16 KB, for which the interpreter's
  compiler needs much stack space, and on chains of base classes or nested structs that are too long for the type loader.

If a compilation can't go on for one of these reasons, or if there is an error, it ends with `E_ABORT` and the application compiles the
method when it calls it. No exception object is created. The type loader retries when it sees this error, so other threads are not
affected.

Methods in modules with Edit and Continue enabled, methods with IL that the runtime generates, and methods with ReadyToRun code are not
compiled ahead. A method that another method of the same class replaces with `.override` is left out as well: calls go to the other
method, so it is never compiled. Methods in collectible assemblies are not even queued, because the queue doesn't keep the assembly
alive. A generic method can call itself with a new type each time, so callees with type arguments that are nested more than four
levels deep are left out. With a profiler, the lookahead is off. A thread exits when it has had nothing to do for four seconds.

Not every method that is compiled ahead is called later, so the total work and the memory for bytecode increase.

## Memory and lifetime

Both versions of the bytecode, with their GC, exception and debug information, are allocated from the code heap of the method's
`LoaderAllocator` and are freed with it. The old version is not freed earlier, because frames may still run it. The tier-0 code of
the JIT is treated in the same way.

Waiting for the second compilation does not keep a collectible assembly alive. The list holds a short weak handle to the managed
object of the `LoaderAllocator`. The worker turns it into a strong reference while it compiles, and drops the method if the object
is gone. An unload can therefore finish later, by up to the time that the methods of the assembly in the list take to compile. On
Windows, the file of the assembly stays open that long. Tests that expect an assembly to be gone after a fixed number of
collections can fail for this reason with `interpmode1_tiering`.

Dynamic methods work in the same way: the list refers to their managed resolver, and their two versions are freed when the resolver
is gone.

The worker thread exits when it has had nothing to do for four seconds. If the thread cannot be created or if memory runs out,
the affected method keeps its bytecode, and the program does not notice.

## The optimizer

### Compilation phases

The phases up to rationalization are those of the other targets. Lowering, register allocation and the native emitter do not run.
Shared code that runs later, such as the last liveness pass and the flow graph update after it, must not rely on lowering. For
example, the operand of a switch can still have side effects.

`InterpCodeGen` in `codegeninterp.cpp` generates bytecode from LIR.

`TARGET_INTERP` has 64-bit little-endian target properties. All parameters are passed on the interpreter stack, in IL order.

### Inlining

Inlining is the most important optimization here. RyuJIT weighs the size of the callee against the size of the call, multiplied by
the expected benefit. For compiled code a call without arguments counts as 5.5 bytes. For the interpreter, a call costs about as
much as ten simple instructions, so 40 bytes are added (`DefaultPolicy::DetermineCallsiteNativeSizeEstimate`). The limits for the
IL size and the number of basic blocks of a callee are twice as high as for compiled code. Higher limits make the bytecode larger
and the compilation slower without further benefit.

None of this applies to a callee that has machine code, because the inlined copy is interpreted. The runtime reports these methods
to the optimizer with `CORINFO_FLG_COMPILED` (`MethodDesc::IsExpectedToRunMachineCode`). It knows the answer when interpreted code
has called the method before. Otherwise it looks for the method in the ReadyToRun images. Such code can still be rejected later,
for example because the processor lacks an instruction set. Then the callee is interpreted and only not inlined as often.

A callee with machine code is only inlined up to 40 bytes of IL (`Compiler::impIsCompiledCalleeTooLarge`). A [direct call](#calls)
takes about as long as three simple statements, whether the code was used recently or not. Calls that need a call stub are slower,
so the limit is 64 bytes for them. Instance methods of structs don't have this limit: if they are inlined, the fields of the
struct can be independent locals. Without this exception, loops over a `List<T>` took 20 % longer. A callee that calls a delegate
or a virtual method of its own class or base classes doesn't have it either (`Compiler::impMayCallBytecode`): the target is often
in the interpreted code, for example the override of a precompiled base class, and a call from machine code into bytecode takes
about 20 ns. A callee with a loop is never inlined, because the call is faster even if the loop runs only once. None of this applies to
methods with `AggressiveInlining`.

A callee with machine code is not inlined if it calls one of the [hardware-dependent members](#hardware-dependent-members). The
machine code contains the instructions of the hardware, but the inlined copy would call each of these members. Rotating a vector by
a quaternion took more than ten times as long with inlining.

Inlining also stops when the method has about 200 locals, instead of about 900. Callees of up to 32 bytes of IL are still inlined
until it has about 500, because the call is the largest part of their cost. The memory that the largest compilation needs
often stays with the process, and a few methods needed five times as much as all others. The limit did not make a simulated
application slower. A very large method with hundreds of small calls can take two to three times as long as without it. That is
still only a quarter of the time with the interpreter's compiler.

### Guessed targets

Most virtual calls and delegate calls have the same target each time. The optimizer inlines this target behind a check of the
object's type or the delegate's method. If the check fails, the ordinary call follows. This is the guarded devirtualization of the
JIT, with different data. Tier 0 does not collect class profiles, because its calls already remember their first target
([Call sites](#call-sites)). They only have to note when there was another one: `guessILOffset` in the data of the call contains the
IL offset of the call until then, and `INTERP_NO_GUESS` afterwards. A call with the first target does not write anything.

`InterpGetGuesses` reads the bytecode of tier 0 and collects these offsets with their targets.
`CInterpreterJitInfo::getPgoInstrumentationResults` passes them to the optimizer in the form of a class or method profile. So this
also works in builds without `FEATURE_PGO`, such as those for iOS. The optimizer only uses a guess if it can inline the target. A
check and a call that is not inlined are not faster than a call that remembers its target.

There are no guesses for tail calls, for methods that the optimizer compiles without a run in tier 0, and for all methods once a
profiler has replaced the IL of one.

### Frame

Every value has a slot in the interpreter frame:

```text
parameters | constants | locals | locals to zero | GC locals | GC temporaries | other temporaries | outgoing arguments
```

Slots have eight bytes, and structs take as many as they need. Fields of promoted structs have their own slots, or stay in the
parent if the promotion is dependent. Temporaries are assigned while code is generated, but the layout needs to know their number.
The code is therefore generated twice: the first pass counts, and the second pass uses the final offsets. With MinOpts the numbers are
guessed first (`InterpCodeGen::GuessTemps`), and about 98% of the methods need only one pass.

Locals share a slot if they are not live at the same time and are of the same kind for the GC (`InterpCodeGen::ComputeLiveRanges`).
Frames can still be larger than in tier 0, because they contain the locals of inlined methods. A recursion that fits into the
interpreter stack should not overflow it when the method becomes hot. On 64-bit platforms, a thread therefore reserves 8 MB instead
of 1 MB. On Windows, it commits 1 MB at first and more when a frame does not fit. Each interpreted call also takes 48 bytes of the
native stack, which can now be used up first. The interpreter checks both. These 48 bytes are only given back when
`InterpExecMethod` returns, so when they add up to 64 KB, the next call starts another one, except on wasm and arm32.

Inlining a method with large structs could still make a recursion overflow, even if the inlined method is never called. A method
therefore stays in tier 0 if its frame would be more than eight times as large as its own locals and evaluation stack, or larger
than 1 MB. Frames up to 2 KB are always allowed; about 4,000 nested calls of that size fit.

The estimate counts 8 bytes for each entry of the evaluation stack and no temporaries of the JIT. Methods that pass structs of more
than 2 KB by value, and large methods with more than about 1,000 temporaries, can therefore stay in tier 0 as well, even if their
frame is just as large there.

Without optimizations, nothing is inlined, and in [strict mode](#strict-mode) there is no other compiler. These limits don't apply
then. The method can have any frame up to 128 MB. As with the original compiler, a call throws if the frame doesn't fit on the stack.
A method that needs more than 128 MB is rejected with an `InvalidProgramException`.

Memory for `localloc` comes from the allocator that the interpreter's compiler uses as well, and is freed when the method returns.
There is no GS cookie, as in tier 0. Return addresses are not stored in the interpreter frame, so an overflow cannot change them.

### Instruction selection

Dispatch is the main cost of an interpreter, so the number of executed instructions matters more than what each of them does. A
node is *contained* in its user when there is an opcode for the combination. Each block is analyzed for this before its code is
generated. The `INTOP_J_*` opcodes cover

- compare and branch, also with an immediate operand,
- arithmetic with an immediate operand, or with a field as the second operand, and common pairs of operations,
- loads and stores with an offset or a scaled index, and of array elements with a range check,
- the addition of a value to a field,
- the load of a field through another field,
- the increment, compare and branch at the end of counted loops,
- copies of neighbouring fields, blocks and structs, and calls whose result goes directly to a local.

A node is contained only if nothing between it and its user can change its value or observe that its side effects have moved.
Some pairs, such as the load of an operand from a field, are only visible while the code is generated. An instruction is then
combined with the previous one, unless a branch can go in between.

An opcode has to earn its place. Each group of opcodes was left out in turn, and the groups with little effect were removed again,
for example branches on a field, divisions by a constant, comparisons whose result is a value, conditional selection and the
address of an array element.

### Calls

The optimizer uses the call opcodes of the interpreter's compiler, and its conventions. Arguments are written to the outgoing
area, which becomes the parameter area of the callee. The runtime writes a result from the start of its slot, and at most up to its
size rounded up to a multiple of eight bytes. A struct result therefore goes directly to its destination only if it fills complete
slots, and through a temporary otherwise (`InterpCodeGen::FillsSlots`).

Native functions can write a struct result while they still read the memory that their arguments point to, for example in
`x = Native(&x)`. These results always go through a temporary (`InterpCodeGen::IsNativeStructCall`).

Structs that need more than eight bytes of alignment, such as `Vector128<T>`, start at a multiple of 16 bytes in the argument area
(`InterpClassifier::PlaceArg`). Delegate calls remove the first argument, so they need to know where the first of these structs is.

Explicit tail calls and `jmp` use the tail call instructions of the interpreter. These copy the arguments to the parameter area of the
caller after all of them have been computed, so the order of the copies does not matter. If the target turns out to be compiled code,
it is called in the normal way. Other calls before a `ret` stay normal calls.

Helpers of the runtime are called through a function pointer that takes up to five slots and returns one. Some helpers have a struct
as a parameter or as the result. These are managed methods, and are called like any other method.

The same instructions call other methods that have machine code (`InterpCodeGen::TryEmitDirectCall`), because this saves the call
stub and the copy of the arguments. The conditions are:

- At most five arguments, all integers or references. The result is an integer, a reference or nothing.
- The target is known. Virtual calls, delegate calls, P/Invoke methods and async methods use the ordinary instructions.
- The method has been called before and has no bytecode (`MethodDesc::IsKnownToRunMachineCode`), so its precompiled code has not
  been rejected.

The address comes from `getFunctionEntryPoint`, as for calls between native methods. Usually it is a cell that always contains the
current entry point, so the call follows tiering of the callee. A debugger steps over such a call instead of into it, as with an
inlined method.

P/Invoke methods without marshalling are called with `INTOP_CALL_PINVOKE`, and all others through their IL stub. The two compilers
have to make the same choice, because the call stub of a method remembers its target.

### Null checks

RyuJIT folds field offsets into addresses, so an access through a null reference has a small address that is not always zero. The
load and store opcodes treat every address in the null area as a null reference. The limit is 64 KB (1 KB on wasm), as for access
violations in compiled code. RyuJIT emits explicit null checks for larger offsets.

### Integers from bytes

Code that decodes messages reads integers in the byte order of the network, with `BinaryPrimitives` or with shifts of single
bytes. `GT_BSWAP` and `GT_BSWAP16` have opcodes. A phase of this target, `optCombineByteLoads` in `byteloads.cpp`, replaces a tree
such as `(b[p] << 24) | (b[p + 1] << 16) | (b[p + 2] << 8) | b[p + 3]` by one load of 2, 4 or 8 bytes and a swap if it is needed.

- The range checks of the first and the last byte stay and run before the load, so the exceptions are the same.
- The bytes have to be neighbors even if the computation of an index overflows. The compiler knows this for elements of arrays, for
  indices that are checked in the same tree, and for constant offsets of an address.
- Volatile loads are not combined, and nothing that other code can see may happen between the loads.
- All loads have to be in one expression. A reader that moves its position after each byte is not improved.

### Small integers

The slot of a local has room for all 32 bits of a small integer. When RyuJIT splits a struct into separate locals, it treats their
small fields like registers: a stored value can have any upper bits, and the reads that need an extended value have a cast. So a
field with a slot of its own is stored and read as an `int32`. Fields that stay inside of the struct are stored with the size of
the field.

RyuJIT leaves some casts of small loads in the code, for example if a range check is between the cast and the load, because native
targets load and extend with one instruction. `Rationalizer::IsRedundantSmallCast` finds them, and they are removed for this target.

### Hardware-dependent members

A result must not change when a method is optimized. Tier 0 calls members such as `Vector128.IsHardwareAccelerated`,
`double.MaxNative` and `Vector128.Sum`, whose precompiled versions use the instructions of the hardware. The optimizer calls them
too. It neither knows their value nor inlines their IL, which can have other results. Therefore it cannot remove the code for
hardware that does not support an instruction. Only the payload and the sign of a NaN can change.

For `float` and `double`, the precompiled `MaxNative` and `MinNative` can choose a different operand for signed zeros or NaNs
than `Math.Max` and `Math.Min`. When compiling the native variants themselves, both interpreter compilers replace their recursive
calls with a strict comparison that selects the second operand on equality or an unordered comparison.

### Memory model

A barrier follows volatile loads and precedes volatile stores. `Interlocked` methods use the existing opcodes.

### GC information

The information uses the existing encoder and decoder, with offsets relative to the frame.

- Locals and temporaries with references are *untracked*: they are zeroed on entry and reported for the whole method. References,
  byrefs and other values use different temporaries, so that a slot never changes its kind.
- In the first version of a method, there are no live ranges. A reference local or temporary is reported up to the last instruction
  that uses it, or up to the end of the loop around that instruction. No branch leads back from there to a use of the slot, so a
  slot that the GC does not update any more is never reported again. This matters for a method that keeps running in its first
  version, because nothing replaces its frame. Methods with exception handlers, async methods and debuggable code report all locals
  for the whole method, as do parameters, byrefs, structs and address-exposed locals. So does a method in which more than 16
  references die early, because each of them makes the GC information larger and slower to encode.
- Outgoing arguments are reported as pinned interior pointers during the call instruction, also while the runtime looks up the
  target, because the callee can report them as well.

An object can stay alive until the method that used it returns. That is allowed, and the JIT does the same without optimizations.
Inlining makes it more visible, because the references of the inlined method then belong to its caller. Some tests expect that an
object is collected earlier. The optimizer therefore gives the GC a table of the slots whose reference is dead during a call
(`InterpCodeGen::BuildDeadRefTable`, `InterpDeadSlots`). In its marking phase, the GC writes null into the slots that are dead at the
address of a frame before it reports them, so the method itself has no instructions for it, and a slot always holds null or an object
that is alive:

- The slot of a local is dead between its last use and the start of the next local in this slot. In a loop, it is also dead between
  two parts of the live range of the same local.
- The slot of a temporary is dead while it is on the free list.
- Only calls of methods are in the table. A reference can stay alive while a method allocates or waits at a GC poll in a loop.
- An entry never includes a filter or a handler, because other code of the method can be waiting for the same slot.

A frame that waits for a callee has the same address as the instruction after the call. The destination of the call has no valid value
at the first time and can hold a live reference at the second. The table therefore counts in halves of a bytecode slot. While an
interpreted callee is active, the frame counts as half a slot before the return address. Without an interpreted callee, the frame can
be at either of the two, so the return address of a call only belongs to an entry if the slot is dead at the next instruction as well.

When a catch block has returned, the frame still has the address of the call that has thrown, until the thread continues behind the
catch block. A local that the catch block has stored can be dead at this call. Therefore, the GC writes nothing into the frames above
an exception that is being handled.

Pinned and address-exposed locals, byrefs, structs, filters and handlers are left alone, so some objects still live until the method
returns. The first version of a method has no table. The test `InterpreterGcLifetime` checks that dead objects are collected and that
live ones survive. In Checked builds of the optimizer, `CheckDeadRefTable` proves for each method from the final bytecode that no
slot in the table is read before it is written again.

### Exceptions

For a reverse P/Invoke, both bytecode compilers mark slot zero as the reverse P/Invoke frame slot in the GC information.
The exception stack walk uses this marker to stop at the unmanaged boundary. A managed caller outside that boundary
cannot catch an exception that escapes the callback.

Clauses are reported in bytecode offsets. As in tier 0, handlers run in the frame of their method and are not separate funclets.
Values that are live into handlers need no special treatment, because every value is in memory.

The optimizer leaves out branches to the next instruction, so a call can be the last instruction of a try region. While a call is in
progress, the IP of the frame is the return address, which is then outside the region. The runtime therefore has to attribute
exceptions from preparing the target to the call, as it does for exceptions from the called method.

A filter runs while the frames of the methods that the try region called are still there. It has its own frame of the same size at
the end of the stack. The temporaries of the filter are in that frame, and it accesses the locals through the address of the frame
of its method. Values are not contained there, because the instructions with local operands would use the wrong frame.

### Runtime async

The optimizer uses the transformation of the JIT (`jit/async.cpp`). The code that saves the live locals in a continuation and restores
them is ordinary LIR, and becomes bytecode like everything else. Only the entry and the exit are special: `INTOP_GET_CONTINUATION` and
`INTOP_SET_CONTINUATION` access the field of the interpreter frame that takes the place of the continuation register.

The resume info of a suspension point is a part of the method's bytecode. It leads to the version of the method that has suspended,
so a method that is optimized in the meantime is still resumed in the version that knows the layout of the continuation.
For the same reason, `OnMethodHot` does not move a call that resumes a method to the optimized version.

A resumed frame can still switch in a loop, see [On-stack replacement](#on-stack-replacement). `OnMethodHot` sets its counter to 1,
because a loop that often suspends would never get to zero at a patchpoint. The new version then has a continuation argument that
belongs to the first version. The data of a continuation starts with a field that tells the two apart: it is 0 in the first version
and 1 in a version for on-stack replacement, where compiled code has the address to continue at. The new version ignores a
continuation with 0. It takes the contexts that it restores at the end from the locals of the first version.

An interpreted method that suspends clears the memory for its result on the interpreter stack, but not the return buffer of a
compiled caller (`INTOP_J_RET_SUSPEND` in optimized methods). If the call is in a `try` region, its result goes to a temporary
first. Otherwise the handler would see the cleared local when the call fails after its resumption.

### Debugging and profiling

- IL offsets follow the rules of the native targets. Code of an inlined method belongs to the call. Stack traces show line numbers.
- Breakpoints and steps work as in the bytecode of tier 0. The debugger has to know the branches in order to step over them, see
  `InterpOpIsCondBranch` in `intops.h`. Step-in and step-over both install patches through the native managed patch helper.
  Its lookup of JIT information can throw, so the interpreter step setup and patch helpers propagate that contract.
- If a debugger attaches later, a method can have two versions, and frames from before the replacement still run the old one.
  `InterpMethod::pReplacedCode` leads to it, so that breakpoints are set in both versions, and addresses in the old one belong to
  the right debug information. The same applies to the versions for on-stack replacement, `InterpMethod::pOsrCode`.
- In debuggable code, the return address of a call with a result belongs to the statement of the call. If the next statement begins
  there, `InterpCodeGen::EnsureStatementHasCode` adds an instruction, so that a step out of a method ends in its caller.
- For unoptimized code with scope information, `InterpCodeGen::BuildVarInfo` reports frame-relative locations for
  arguments and locals that have a home. It also reports call results at their return offsets. Bytecode for debuggable methods
  includes sequence points for stepping and breakpoints.
  See [Debugger results on Linux x64](#debugger-results-on-linux-x64) for tests with an attached debugger.
- In optimized code, a debugger shows arguments that the method doesn't change in the whole method, and other locals while they
  are live (`InterpCodeGen::UpdateVarLocations`). It doesn't show locals that were merged with others or replaced by their value, or
  structs with fields that have locals of their own. Inside a `try` block and at the return address of a `finally`, it doesn't
  show locals that share their slot either: the debugger also looks there for the locals while a handler runs, and the handler
  can use the slot for another local.
- Crash reports tell for each interpreted method whether the initial or the optimized bytecode ran.
- Profilers and event listeners get the compilation events for every version of a method, as with the JIT.
- Where each instruction has its own function, most of these functions save no frame pointer. Tools that follow the frame pointers
  don't see `InterpExecMethod` then, but the rest of the stack is right.

## Execution

### One function per instruction

A compiler sees the execution loop as one function with hundreds of cases. It has to keep `ip`, the stack and the frame in the same
registers in all of them, and saves registers that only a few cases need. On arm64 and linux-x64, if the C++ compiler supports the
attributes `preserve_none` and `musttail`, each instruction is a function instead, and ends with a jump to the function of the next
one. The state of the interpreter is in the argument registers. On arm64, the next 16 bytes of bytecode are in registers too, so
most operands need no load. On x64, where instructions can use operands in memory, it is only the opcode. A function that makes a
rare call, for example to throw an exception, jumps to another function for it and needs no frame of its own.

On x64, the time also depends on the positions of the functions in memory: the same machine code took up to twice as long in some
small loops when only the order of the functions was different. So each function starts at a multiple of 64 bytes, and with the load
of its first operand, see `READ_FIRST_OPERAND`.

The opcodes in published bytecode contain the distance of the function from the first one, so that a dispatch does not read a
table: `InterpEncodeOpcodes` adds it, and `InterpGetOpcode` removes it.

The source of the instructions is the same for both forms. Macros such as `INTOP_CASE` and `INTOP_NEXT` make it a case of the loop
or a function, see `interpexechandlers.h`. All other platforms use the loop, and so do Debug builds: without optimizations, the
functions are too large for the distances in the opcodes. The same is true with the undefined behavior sanitizer. On x64, builds with
the address sanitizer use the loop too, because the functions don't compile there.

### Call sites

`INTOP_CALL`, `INTOP_CALLVIRT` and `INTOP_CALLDELEGATE` remember the bytecode of the first target that is interpreted, together with
the object's type or the delegate's entry point (see `InterpCallTarget` in `interpmethod.h`). The next call with this target reads
neither the `MethodDesc` nor the `InterpMethod` of the callee. Without this, a call waits for four loads that depend on each other.

A call site must not start bytecode that has been replaced, for example by the optimizer, a profiler or a debugger. The number of
call sites that remember it is not known, so the bytecode itself says that it is out of date. The size of its frame is stored in
front of it, and each call compares the size with the rest of the stack anyway. `StopCallsToInterpreterCode` sets it to a value that
never fits (`INTERP_ASK_METHOD_FOR_CODE`). The call then takes the long way through the `MethodDesc` and remembers the new bytecode.

What a call site remembers lives as long as the bytecode of the caller. Therefore it never remembers a dynamic method, nor a type or
method of a collectible assembly, unless the caller belongs to the same `LoaderAllocator`. A thread can see the fields of a call
site in any order: the bytecode is empty or belongs to the target in the fields before it, and these do not change once they are set.

### Resuming after a catch

When a catch handler has run, the native frames of the code that has thrown the exception are still on the stack, and the runtime
has to get back to the interpreted frame with the handler. The loop uses a C++ exception for this. It cannot pass managed frames, so
it is caught and thrown again at each boundary, and every throw takes much longer than the rest of the exception handling.

With one function per instruction, the runtime leaves the native frames as it does for compiled code. `InterpResumeAfterCatch` sets
the stack pointer to a position below the interpreted frame and calls `InterpExecLoop` again. The registers of the native caller
are restored in the end by the assembly helper `CallInterpExecLoop`, which has made the first call.

### Two instructions with one dispatch

`interpcombinations.def` lists pairs of instructions that often follow each other. Each of them has an opcode that runs both
instructions. If only the second instruction uses the result of the first one, it gets it in a register and the result is not
stored.

After the bytecode of a method is complete, the optimizer replaces the opcodes of such pairs (`InterpCodeGen::CombineInstructions`).
Nothing else changes: the operands stay where they are, and the second instruction keeps its opcode. This has several advantages:

- A branch can go to the second instruction.
- An exception has the address of the instruction that causes it, so the EH and debug information stay correct.
- The debugger can put the original opcodes back before it sets the first breakpoint in a method (`InterpSeparateInstructions`),
  while other threads run it.
- Any pair can be added to the list or removed from it without other changes.

A pair does not poll for a suspension between its instructions. If the second one is the branch of a loop, the poll comes first.

The pairs only exist where each instruction runs in a function of its own (`INTERP_USE_HANDLER_FUNCTIONS`). Otherwise, one function has
all handlers, and each of them ends with a jump to any other. With 800 more handlers, that function would take far too long to compile,
for example with clang 18.

### The last result in a register

An instruction often uses the result of the one before. The value has just been written to its slot, and the processor needs a few
cycles until it can be read again, which is longer than the work of most instructions. So a handler passes its result to the next
one in a register too: `x1` for integers and pointers, `d0` for floating-point numbers.

`interpregisterforms.def` lists the instructions that leave their result there, and second opcodes for instructions that can take an
operand from there. `CombineInstructions` uses such an opcode if the instruction before has written the operand and nothing can jump
in between. As for the pairs, only the opcode changes. The result is always in its slot as well, so the ordinary opcode does the same
work, and the debugger can put it back at any time.

The registers are undefined after all other handlers, for example calls, and after a poll. A Checked build fills them with a pattern
then, and compares the register with the slot at each use.

Instructions that only access locals and memory are defined once, in `interpinstructionbodies.inl`. `interpexecinstructions.h` makes a
class of each of them, and their own handlers and those of the pairs are generated from these classes. The compiler checks that the
types of a result and of its use fit together.

MSVC takes far too long to inline hundreds of such classes in one function. It has no pairs, so the cases of the loop contain the code
of the instructions there, without the classes (`USE_INSTRUCTION_CLASSES`).

The pairs were chosen from the executed instructions of about 120 programs. The number of times that a pair is executed in one
program counts only up to a limit, so a pair has to be useful in several programs. Sequences of three or four instructions saved
more in the programs that they were chosen from, but less than pairs in all other programs.

## Fallback

The optimizer finds out whether it supports a method before it allocates memory for the result. It returns `CORJIT_SKIPPED` for

- `varargs` methods,
- LIR nodes without an implementation.

`varargs` calls and methods are not supported by the interpreter at all, so in practice only a few rare constructs remain.

When fallback is allowed, the caller then uses the interpreter's compiler.

With `DOTNET_InterpReportFallbacks=1`, the runtime prints each method that keeps the bytecode of the interpreter's compiler, and the
reason. This includes interpreted methods that it never gives to the optimizer, such as IL stubs. Methods that the interpreter
skips and the native JIT compiles are not reported. With 2, a reported fallback also stops the process.

The JIT does not optimize methods over certain limits, for example 60,000 bytes of IL or 2,000 blocks. Here, methods up to five times
as large are optimized without the phases that need SSA and the ones for loops, whose time and memory grow faster than the method
(`Compiler::compUseLargeMethodPhases`). Even larger methods are compiled with minimal optimizations.

### Strict mode

With `DOTNET_InterpOneCompiler=2` both the initial compilation and any later optimization use RyuJIT. The build option
`FEATURE_JIT_AS_INTERP_BACKEND` leaves out the original compiler and makes this policy unconditional. The runtime stops
if the interpreter is enabled and the required optimizer cannot be loaded. If the optimizer cannot handle a selected method
with MinOpts, a call of this method throws an `InvalidProgramException`. This includes `varargs`, methods with enter/leave
hooks of a profiler, and methods excluded by a checked JIT filter. `DOTNET_InterpReportFallbacks=1` prints the method and the
reason, and `2` also terminates the process. If the framework is interpreted as well, a profiler can't use such hooks at all,
with either compiler: the constructor of the exception is refused too, and the runtime ends at the first call.

A method can be too complex for the optimized compilation only, for example because inlining and struct promotion need more
local variables. This is not an error. A method that already has bytecode keeps it, and a method that is compiled for the first
time is compiled again with MinOpts. `DOTNET_InterpReportFallbacks=1` reports both cases and `2` terminates the process.

When RyuJIT does the first compilation, it uses MinOpts for methods in assemblies listed in
`DOTNET_InterpTieringExcludeAssemblies`, even when interpreter tiering is off. These methods are never inlined.

`DOTNET_InterpPGO=1` collects a profile for tools such as `dotnet-pgo` with either compiler. RyuJIT adds edge counts and the
classes and methods that virtual calls reach. The counts of a method stop when it gets optimized bytecode, so exact counts need
`DOTNET_InterpTieredCompilation=0`.

On a runtime with native JIT compilation, a method outside the interpreter selection may still use the native JIT.
The optimizer explicitly reports this case to the VM. A runtime without native JIT compilation interprets all methods
that need compilation. The interpreter settings only govern methods for which the runtime requests code.

## Relation to the interpreter's compiler

The build controls which compilers are present. Runtime settings select which of them compiles a method.

1. **Original compiler only.** Omit the interpreter optimizer. Leave `DOTNET_InterpOneCompiler` at zero.
   Interpreted methods keep the original bytecode.
2. **Both compilers.** Build `clr.interpjit` alongside the original compiler. The default first compilation still uses
   the original compiler. Setting `DOTNET_InterpOneCompiler=2` exercises the strict path with this same build.
3. **RyuJIT only.** Enable `FEATURE_INTERPRETER` and `FEATURE_JIT_AS_INTERP_BACKEND` and build the optimizer. The original
   compiler's sources remain in the repository but its objects and library are omitted. A dynamically loaded optimizer
   must be deployed with the runtime. The VM enforces strict mode regardless of `DOTNET_InterpOneCompiler`.

The compilers use the same `ICorJitCompiler` interface. Compiling every selected method with RyuJIT removes one IL
importer from the runtime. The trade-off is the cost of compiling cold methods and the need to support the full set
of methods that the interpreter can execute.

## Direction: one compiler

The experiment aims at the third way, to find out how good it can get. `FEATURE_JIT_AS_INTERP_BACKEND` builds a runtime that has
nothing to fall back on. It is implemented for x64, arm64, arm32, riscv64 and loongarch64 and off by default. Nothing is removed from the repository until the
results have been discussed, see [Decision](#decision).

This command builds such a runtime, a Checked one with the interpreter:

```
./build.sh clr+libs -rc Checked -cmakeargs "-DFEATURE_JIT_AS_INTERP_BACKEND=1"
```

Use a new `artifacts` folder. An older build of the interpreter's own compiler would stay there. A Release build also needs
`-clrinterpreter`.

### The feature flag

| Part | With the flag |
| --- | --- |
| `interpreter/*.cpp` (IL importer, code generation, GC information, intrinsics, `ICorJitCompiler` implementation) | Not compiled. There is no `clrinterpreter` library. |
| `interpreter/inc`, `interpreter/intops.h` | Kept. The JIT, the execution loop and the debugger share the bytecode format. |
| RyuJIT with `TARGET_INTERP` | The compiler of the interpreter. It is loaded, or linked statically, in place of `clrinterpreter`. |
| `vm/interpexec.cpp`, call stubs, code manager, stack walk, debugger support | Kept. About 100 opcodes are only emitted by the existing compiler and can be removed together with it. |
| `vm/interptiering.cpp` | Kept. Both tiers come from the same compiler. |

### No fallback

[Strict mode](#strict-mode) is unconditional in this build: a call of a method that the optimizer cannot compile throws an
`InvalidProgramException`. The method does not fall back to the native JIT either, because that would hide the gap on platforms that
have one. In a build with both compilers, `DOTNET_InterpOneCompiler=2` does the same, so gaps can be found without a second build.

RyuJIT rejects some IL that the original compiler accepts, for example a small integer that is passed as a `native int` without a
conversion. Such a method fails with the native JIT as well.

Interpreter tiering is on by default in this build, because it needs no second compiler and optimizing every method before its
first call would be slow.

The static build gives [other names](#static-linking) to parts of the optimizer. This is only necessary with two compilers, but
both kinds of builds use the same names. `FEATURE_INTERPRETER_DIRECT_CALLS` stays off until the JIT can use it.

### What is missing

| Previously compiled only by the existing compiler | State |
| --- | --- |
| Methods without optimizations, for example for debugging or Edit and Continue | Done, with minimal optimizations and the locations of variables. |
| Dynamic methods, IL stubs and methods that a profiler has rewritten | Done. IL stubs and rewritten methods are compiled once, without tiering. |
| Runtime async methods | Done. |
| Explicit tail calls that need a helper, and `jmp` | Done, with the tail call opcodes of the interpreter. |
| Methods with `UnmanagedCallersOnlyAttribute` | Done. |
| Collecting a profile (`DOTNET_InterpPGO`) | Done. The profile contains classes and methods of virtual calls as well. |
| `varargs` methods | Neither compiler supports them. |
| LIR nodes and intrinsics without an implementation | None is known. All methods of the framework compile, see [Testing](#testing). |
| 32-bit targets and wasm | Done for arm32 and browser-wasm. Opcodes and immediates are chosen by the size of a pointer. Slots keep their eight bytes. |

### Tiers

1. **First version.** Minimal optimizations, with the counters that the existing compiler emits. Lowering, register allocation and
   the native emitter do not run. The size of the frame is guessed, so that most methods need only one pass of the code generator,
   see [Frame](#frame). The rest of the compile time is spread over the importer, morph, the code generator and the GC information.
2. **Optimized version.** The same as with two compilers.
3. **On-stack replacement.** The first version starts its loops with `INTOP_PATCHPOINT` and has a `PatchpointInfo`, like the
   first version of the existing compiler, see [On-stack replacement](#on-stack-replacement). Methods that change `this` have no
   patchpoint. This first version stops reporting a reference to the GC after its last use, so the slot of a dead reference can
   hold an old address. The optimized version copies only references that are live. If it doesn't track one, it gives up, and the
   loop stays in the first version.
   Two rare kinds of methods have no patchpoint, because the optimized version couldn't continue their frames: a method that takes
   the address of an unboxed nullable, which is in a temporary that only the first version knows, and a method with
   `RuntimeHelpers.IsKnownConstant`, which can become true in the optimized version and then use references that are dead in the
   first one.

Without tiering (`DOTNET_InterpTieredCompilation=0`), every method is compiled with full optimizations when it is first called. This
takes about 15 times as long as the first version.

Precompiled bytecode in ReadyToRun images could avoid the first compilation completely. It is a separate step, and only worth it
if startup is still slower after the others.

### Next steps

- A CI leg that builds with the flag, so that new gaps are noticed.
- Measure on devices, and decide.

### Measurements

Release builds for Linux x64, compiled with Clang 18, on a virtual machine with four cores. The configurations alternate in every
round, and each value is the median of at least five rounds.

| | Existing compiler | RyuJIT, first version | RyuJIT, optimized |
| --- | ---: | ---: | ---: |
| CPU time to compile the 16,313 methods of `System.Private.Xml` | 322 ms | 546 ms (1.7x) | 8.2 s (25x) |
| Time of `src/tests/JIT/interpreter/Benchmarks`, geometric mean | 1.00 | 0.64 | 0.35 |

The first version needs 1.5 times the time of the existing compiler if RyuJIT itself is built with a profile of this work. The runtime
does about 40% of the work in a first compilation, for example resolving tokens, and both compilers need that.

A runtime without a JIT, as on iOS, with precompiled libraries:

| | Existing compiler | RyuJIT | RyuJIT, `-Os` |
| --- | ---: | ---: | ---: |
| `coreclr` for x64 without symbols | 5,368 KB | +1,737 KB | +1,265 KB |
| The same, compressed with zlib | 2,291 KB | +831 KB | +650 KB |
| `coreclr` for arm64, compressed with zlib | | +798 KB | +657 KB |
| A program with an empty `Main` | 29 ms | 30 ms | 31 ms |
| First calls of 4,096 methods | 71 ms | 145 ms | 151 ms |
| Peak memory of that program | 32 MB | 32 MB | 31 MB |

Not measured yet:

- Applications on devices: the time to the first screen, and the size of the whole application at the same speed, because faster
  interpreted code allows for less precompiled code.
- Speed and compile time on arm64.

### Decision

With the numbers from devices as well, the advantages and disadvantages can be weighed. The options are

1. **One compiler.** The flag becomes the default and is then removed, together with the existing compiler. This fits if the
   optimizer supports every method, and if its size and startup time are acceptable on all platforms.
2. **Both compilers.** Each platform or configuration selects one, or uses both as in the prototype. Two IL importers have to be
   maintained in this case, so it needs a clear benefit that one compiler cannot offer.
3. **The existing compiler only.** The experiment ends, and the results that do not depend on RyuJIT move to the existing
   compiler, for example the additional opcodes.

The results can differ between platforms. On iOS, there is no other way to run code that was not compiled ahead of time. Wasm is
more sensitive to size, and may be able to tier up to compiled code instead.

## Static linking

For a statically linked runtime without `FEATURE_DYNAMIC_CODE_COMPILED`, the original interpreter compiler is
included by default. On x64 and arm64, `/p:FeatureStaticInterpreterOptimizer=true`
(`FEATURE_STATIC_INTERPRETER_OPTIMIZER` in CMake) also links the optimizer. In a single-compiler build without
dynamic code, CMake defaults this option to on. It must remain enabled because the optimizer is the only backend.
Every method that needs compilation is selected for interpretation. For Apple mobile platforms, such a build compiles the
optimizer for size by default (`FEATURE_SMALL_STATIC_INTERPRETER_OPTIMIZER`).

- The optimizer is built for another target than the parts it is linked with. Functions and classes that
  exist twice, such as `getJit` and the encoder of the GC information, have other names in the optimizer
  (`jit/static/CMakeLists.txt`).
- `FEATURE_INTERPRETER_DIRECT_CALLS` is off in these builds. It removes the virtual functions of `ICorJitInfo`, and the optimizer
  calls the runtime through them.
- The optimizer needs no executable memory, and no code is loaded or generated at run time.
- The library `coreclr` grows by 1.9 MB on arm64 (0.8 MB with gzip, 0.6 MB with xz).

This was tested on macOS arm64 with `FEATURE_DYNAMIC_CODE_COMPILED=0`, which is the configuration of iOS, also with
`DOTNET_ReadyToRun=0` in a process that could not get any executable memory.

## Testing

- `src/tests/JIT/interpreter/StrictInterpreter` uses child processes to check normal execution, excluded methods,
  unsupported methods with reporting on and off, methods that cannot be optimized, and a missing optimizer. Checked builds use
  `DOTNET_JitInterpSkipOptimized` to make the optimization of a method fail. This test requires the dynamic optimizer.
  Count it as unexecuted if the library is absent. For a static build verify the linked objects separately and
  exercise the runtime without precompiled code.
- `src/tests/JIT/interpreter/Optimizer` contains a test for each problem that was found so far. It runs in both modes. Some tests
  also check that methods are really optimized. They skip that if the build does not contain both the interpreter and the optimizer,
  and in the stress modes of the JIT.
- With `DOTNET_InterpMode=1`, `DOTNET_InterpTieredCompilation=2` and `DOTNET_InterpTieringThreshold=1`, every eligible method is
  compiled by the optimizer when it is first called, including those of the libraries. The test scenario `interpmode1_optimized`
  runs the existing tests with these settings. Methods that are built without optimization are not eligible, so tests that are built
  this way only test optimized library methods. The IL tests under `src/tests/JIT` are especially useful, because the optimizer has
  to handle IL that no C# compiler generates.
- `DOTNET_InterpTieredCompilation=1` tests the replacement of bytecode while methods run, and methods that are called by both kinds
  of bytecode. The test scenario is `interpmode1_tiering`.
- Checked builds validate the IR after each phase, as for other targets. `DOTNET_JitDump` works and ends with the bytecode.
  In these builds, `DOTNET_JitDisasm` prints the bytecode of a method, and the dump of a method that was skipped contains the reason.
  `DOTNET_JitDisasmSummary` lists the methods that the optimizer has compiled. It works in release builds too.
- The optimizer generates code without optimization for methods that are more than five times as large as the limits of the JIT
  (`LARGE_METHOD_LIMIT_FACTOR`), and in the second attempt after an internal error. `DOTNET_JITMinOptsName=*` tests this for all
  methods in checked builds. `DOTNET_JITMinOpts=1` does not, because the runtime then uses only tier 0.

### Results on Linux x64

Checked builds, RyuJIT alone, `DOTNET_InterpMode=1`. All tests ran twice: with the optimization of hot methods, and with
debuggable code.

| Tests | Number | Fail with the native JIT as well | Need optimized code |
| --- | ---: | ---: | ---: |
| IL tests in `src/tests/JIT` | 2,469 | 45 | 3 |
| C# tests in `src/tests/JIT`, `GC` and `async` | 1,786 | 1 | 2 |

The tests in the last column expect, for example, that a method is inlined. They fail with the native JIT without optimizations, too.
Five of the 45 IL tests pass with the interpreter's own compiler. Their IL is invalid, RyuJIT rejects it, and they are disabled in the
repository.

The rest of `src/tests` found no fault in this build either: 4,350 tests in the merged groups and 1,450 tests that run on their own,
among them those for `Loader`, `baseservices`, `Interop` and profilers. In the merged groups, 22 tests fail: 20 look for machine code,
one fails with the interpreter's own compiler as well, and one was an older version of a test that passes now.

The IL tests and the C# tests in the table also ran with `DOTNET_GCStress=3`, without new failures. 53 of the GC tests allocate too
much for that. They ran with a collection after every 64 KB instead.

### Results on Windows x64

Only earlier versions have been tested on Windows x64. The final version still has to be tested there.

- Release builds without dynamic code compilation could be linked with the original compiler, with both compilers, and with RyuJIT
  alone. Without precompiled code, all three needed more than the 1.5 MB stack of the host before they reached `Main`. With a
  larger stack, all three ran the same test program. `RuntimeFeature.IsDynamicCodeCompiled` was false.
- With a debugger, breakpoints, reading and writing arguments and locals, stepping out of a method and stopping at a first-chance
  exception worked in both strict configurations. Stepping into and over a call failed, also with the original compiler, because
  the runtime violated a contract when it set a patch. This has been fixed since then.

### Debugger results on Linux x64

netcoredbg 3.2.0 ran programs in a Checked build with RyuJIT alone, and the same programs with the native JIT. Every program was
compiled with and without C# optimizations. A script set breakpoints on random lines, chose random steps (into, over, out) and
compared the places of all stops. The programs without C# optimizations were also debugged after they had run once.

- Seven small programs for exceptions, filters, volatile fields, delegates, properties and calls: all 63 runs stopped at the same
  places. With the interpreter's own compiler, 9 of 10 runs differed. Its code has positions only where the IL stack is empty, reports
  another line for a `catch`, and does not stop at a statement that begins with a volatile field.
- 20 random programs: 165 of 180 runs stopped at the same places. In 10 of the others, a step that left the constructor of a struct,
  or a method that returns one, ended in another statement. All of these were compiled with C# optimizations. The remaining 5 are
  faults of the debugger with all interpreted code. They happen with the interpreter's own compiler as well:
  - After a `finally` block in a `catch` block, the next step stops in the next method that is called.
  - A step out of an async method at a `throw` is refused.
- A third fault of this kind was seen with other steps: a step out of a method can stop in an exception filter of the same method.
- The values of all arguments and locals at 30 lines were the same, also after the debugger had changed them.

With C# optimizations, netcoredbg does not stop in methods that ran before it was attached, whichever compiler they have.

This does not cover Arm64 and Windows.

## Open points

These apply to the prototype. [What is missing](#what-is-missing) lists what a build with one compiler needs in addition.

- **Profile data.** Tier 0 could collect block counts for the optimizer. Of the targets of a call, it only knows the first one.
- **Debugger behavior.** Stepping into and over calls works on Linux x64 now. It has to be checked again on
  Windows x64, see [Results on Windows x64](#results-on-windows-x64).
