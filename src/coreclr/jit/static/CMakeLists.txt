project(ClrJit)

set_source_files_properties(${JIT_EXPORTS_FILE} PROPERTIES GENERATED TRUE)

if (NOT CLR_CMAKE_HOST_ARCH_WASMARCH)
    add_library_clr(clrjit_static
        OBJECT
        ${JIT_SOURCES}
        ${JIT_ARCH_SOURCES}
        ${JITSHARED_SOURCES}
    )
    set_target_properties(clrjit_static PROPERTIES IGNORE_FEATURE_INTERPRETER_DIRECT_CALLS TRUE)

    if(CLR_CMAKE_HOST_UNIX)
        add_dependencies(clrjit_static gcinfo)
    endif(CLR_CMAKE_HOST_UNIX)

    target_include_directories(clrjit_static PRIVATE ${JIT_SOURCE_DIR})
    target_precompile_headers(clrjit_static PRIVATE [["jitpch.h"]])
endif()

if (FEATURE_STATIC_INTERPRETER_OPTIMIZER)
    # The optimizing compiler for interpreted code. It is linked together with the interpreter's own compiler and its
    # GC info encoder, which contain functions and classes of the same names for another target.
    set(GCINFO_ENCODER_SOURCE ${JIT_SOURCE_DIR}/../gcinfo/gcinfoencoder.cpp)
    set_source_files_properties(${GCINFO_ENCODER_SOURCE} PROPERTIES SKIP_PRECOMPILE_HEADERS TRUE)
    if(CLR_CMAKE_HOST_UNIX)
        # The JIT is compiled with this warning, the encoder isn't
        set_source_files_properties(${GCINFO_ENCODER_SOURCE} PROPERTIES COMPILE_OPTIONS "-Wno-tautological-compare")
    endif(CLR_CMAKE_HOST_UNIX)

    add_library_clr(clrjit_interp_static
        OBJECT
        ${JIT_SOURCES}
        ${JIT_INTERP_SOURCES}
        ${GCINFO_ENCODER_SOURCE}
    )
    set_target_definitions_to_custom_os_and_arch(TARGET clrjit_interp_static OS universal ARCH interp)
    set_target_properties(clrjit_interp_static PROPERTIES IGNORE_FEATURE_STATICALLY_LINKED TRUE)
    target_compile_definitions(clrjit_interp_static PRIVATE
        jitStartup=interpOptimizerStartup
        getJit=getInterpOptimizer
        NOMEM=InterpOptimizerNOMEM
        TGcInfoEncoder=TInterpOptimizerGcInfoEncoder
        BitStreamWriter=InterpOptimizerBitStreamWriter
        GcInfoSize=InterpOptimizerGcInfoSize
        g_FiGcInfoSize=g_interpOptimizerFiGcInfoSize
        g_PiGcInfoSize=g_interpOptimizerPiGcInfoSize
        g_NumSlimHeaders=g_interpOptimizerNumSlimHeaders
        g_NumFatHeaders=g_interpOptimizerNumFatHeaders
        MethodSet=InterpOptimizerMethodSet
        EnsureInstructionSetFlagsAreValid=InterpOptimizerEnsureInstructionSetFlagsAreValid
        Set64BitInstructionSetVariants=InterpOptimizerSet64BitInstructionSetVariants
    )
    if (FEATURE_PERFTRACING AND FEATURE_PERFTRACING_DISABLE_THREADS)
        # This adds instructions to intops.def, on browsers more than elsewhere
        target_compile_definitions(clrjit_interp_static PRIVATE PERFTRACING_DISABLE_THREADS $<$<BOOL:${CLR_CMAKE_TARGET_BROWSER}>:TARGET_BROWSER>)
    endif()
    if (FEATURE_JIT_AS_INTERP_BACKEND AND NOT FEATURE_DYNAMIC_CODE_COMPILED)
        # There is no other compiler. The GC info library calls the optimizer's assertAbort.
        target_sources(clrjit_interp_static PRIVATE ${JITSHARED_SOURCES})
    else()
        target_compile_definitions(clrjit_interp_static PRIVATE assertAbort=interpOptimizerAssertAbort)
    endif()
    if (FEATURE_SMALL_STATIC_INTERPRETER_OPTIMIZER)
        if (MSVC)
            message(FATAL_ERROR "FEATURE_SMALL_STATIC_INTERPRETER_OPTIMIZER is not supported with MSVC.")
        endif()
        target_compile_options(clrjit_interp_static PRIVATE $<$<CONFIG:Release>:-Os>)
    endif()
    target_include_directories(clrjit_interp_static PRIVATE ${JIT_SOURCE_DIR} ${JIT_SOURCE_DIR}/../interpreter/inc)
    target_precompile_headers(clrjit_interp_static PRIVATE [["jitpch.h"]])
endif()
