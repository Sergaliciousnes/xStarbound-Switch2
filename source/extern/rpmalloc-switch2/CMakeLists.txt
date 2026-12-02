add_library(rpmalloc_switch2_candidate STATIC rpmalloc.c)
target_include_directories(rpmalloc_switch2_candidate PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_compile_definitions(rpmalloc_switch2_candidate PRIVATE ENABLE_OVERRIDE=0 ENABLE_PRELOAD=0 RPMALLOC_CONFIGURABLE=1 ENABLE_VALIDATE_ARGS=1 ENABLE_ASSERTS=1)
if(STAR_SWITCH2_REUSABLE_SPANS)
    # Backing comes from whole SDK allocations; partial unmap cannot decommit.
    # Keep overflow spans available for reuse. Huge whole mappings still unmap.
    target_compile_definitions(rpmalloc_switch2_candidate PRIVATE ENABLE_UNLIMITED_CACHE=1)
endif()
