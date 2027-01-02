cmake_minimum_required(VERSION 3.16)
project(nz-compiler VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)

# ---------------------------------------------------------------------------
# LLVM 18 (Linux, macOS, Windows)
#   Linux   : sudo apt install llvm-18-dev clang-18   (found automatically)
#   Windows : cmake -DLLVM_DIR=C:/LLVM/lib/cmake/llvm ...
# ---------------------------------------------------------------------------
if(NOT LLVM_DIR AND NOT DEFINED ENV{LLVM_DIR} AND EXISTS "/usr/lib/llvm-18/lib/cmake/llvm")
    set(LLVM_DIR "/usr/lib/llvm-18/lib/cmake/llvm")
endif()

find_package(LLVM 18.1 REQUIRED CONFIG)
message(STATUS "LLVM ${LLVM_PACKAGE_VERSION} found at ${LLVM_DIR}")

# The prebuilt Windows LLVM archive hard-codes the DIA SDK path of the machine that
# built it (VS2019). Re-point it to the local Visual Studio, or drop it: nzc never uses
# the PDB/DIA reader, so the library is not needed for linking.
if(WIN32 AND TARGET LLVMDebugInfoPDB)
    get_target_property(_pdb_libs LLVMDebugInfoPDB INTERFACE_LINK_LIBRARIES)
    set(_pdb_fixed "")
    foreach(_l IN LISTS _pdb_libs)
        if(_l MATCHES "diaguids\\.lib$" AND NOT EXISTS "${_l}")
            file(TO_CMAKE_PATH "$ENV{VSINSTALLDIR}" _vs)
            if(_vs AND EXISTS "${_vs}/DIA SDK/lib/amd64/diaguids.lib")
                list(APPEND _pdb_fixed "${_vs}/DIA SDK/lib/amd64/diaguids.lib")
            else()
                message(STATUS "diaguids.lib not found: linking LLVMDebugInfoPDB without it")
            endif()
        else()
            list(APPEND _pdb_fixed "${_l}")
        endif()
    endforeach()
    set_property(TARGET LLVMDebugInfoPDB PROPERTY INTERFACE_LINK_LIBRARIES "${_pdb_fixed}")
endif()

# macOS: link zstd statically so nzc does not depend on Homebrew on the user's machine.
if(APPLE AND TARGET LLVMSupport AND TARGET zstd::libzstd_static)
    get_target_property(_support_libs LLVMSupport INTERFACE_LINK_LIBRARIES)
    string(REPLACE "zstd::libzstd_shared" "zstd::libzstd_static" _support_libs "${_support_libs}")
    set_property(TARGET LLVMSupport PROPERTY INTERFACE_LINK_LIBRARIES "${_support_libs}")
endif()

include_directories(${LLVM_INCLUDE_DIRS})
separate_arguments(LLVM_DEFS_LIST NATIVE_COMMAND "${LLVM_DEFINITIONS}")
add_definitions(${LLVM_DEFS_LIST})

# "native" pulls in the code generator of the host target (x86, aarch64...)
llvm_map_components_to_libnames(NZ_LLVM_LIBS core support bitwriter analysis passes native)

if(MSVC) # cl.exe (CI) or clang-cl
    add_compile_options(/EHsc /GR- /utf-8 /permissive- $<$<COMPILE_LANGUAGE:CXX>:/Zc:__cplusplus>)
    add_definitions(-DNOMINMAX -DWIN32_LEAN_AND_MEAN)
else()
    add_definitions(-D_GNU_SOURCE)
    add_compile_options($<$<COMPILE_LANGUAGE:CXX>:-fno-rtti>)
endif()

# Runtime (C)
add_library(nz_runtime STATIC runtime/nz_runtime.c)
target_include_directories(nz_runtime PUBLIC runtime)
target_link_libraries(nz_runtime PUBLIC ${CMAKE_DL_LIBS})
if(WIN32)
    target_link_libraries(nz_runtime PUBLIC winhttp advapi32)
endif()

# Core compiler library
add_library(nz_core
    src/Token.cpp
    src/Lexer.cpp
    src/Parser.cpp
    src/Symbol.cpp
    src/SemanticAnalyzer.cpp
    src/SemanticDecl.cpp
    src/SemanticStmt.cpp
    src/SemanticExpr.cpp
    src/Codegen.cpp
    src/CodegenGenerics.cpp
    src/CodegenClass.cpp
    src/CodegenStmt.cpp
    src/CodegenExpr.cpp
)
target_include_directories(nz_core PUBLIC include)
target_link_libraries(nz_core PUBLIC ${NZ_LLVM_LIBS})

# Driver  (nzc / nzc.exe)
add_executable(nzc tools/nzc.cpp)
target_link_libraries(nzc PRIVATE nz_core)
# Runtime linked into NZ programs: same source, with the Boehm garbage collector (third_party/bdwgc).
# nz_runtime (without it) is what the unit tests and sanitizers use. MSVC is skipped: the clang that nzc
# drives cannot link an MSVC .lib.
if(NOT MSVC)
    add_library(nz_runtime_gc STATIC runtime/nz_runtime.c third_party/bdwgc/extra/gc.c)
    target_include_directories(nz_runtime_gc PRIVATE runtime third_party/bdwgc/include)
    # NO_EXECUTE_PERMISSION: NZ programs are AOT-compiled; the GC heap never needs
    # executable pages. Without this, macOS arm64 aborts with
    # "Cannot allocate executable pages" (hardened runtime / no MAP_JIT).
    target_compile_definitions(nz_runtime_gc PRIVATE
        NZ_GC LARGE_CONFIG GC_THREADS GC_BUILTIN_ATOMIC GC_NOT_DLL DONT_USE_USER32_DLL _GNU_SOURCE
        NO_EXECUTE_PERMISSION)
    set_target_properties(nz_runtime_gc PROPERTIES OUTPUT_NAME nz_runtime POSITION_INDEPENDENT_CODE ON
                          ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}/libs/release/static)
    add_dependencies(nzc nz_runtime_gc)

    # NZStd: the same runtime + collector as a shared library next to nzc. NZ programs link to it,
    # so their executable only holds the program itself.
    find_package(Threads REQUIRED)
    add_library(nz_std SHARED runtime/nz_runtime.c third_party/bdwgc/extra/gc.c)
    target_include_directories(nz_std PRIVATE runtime third_party/bdwgc/include)
    target_compile_definitions(nz_std PRIVATE
        $<TARGET_PROPERTY:nz_runtime_gc,COMPILE_DEFINITIONS>)
    target_link_libraries(nz_std PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
    set_target_properties(nz_std PROPERTIES OUTPUT_NAME nz_libstd MACOSX_RPATH ON
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR} RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
    if(WIN32)
        target_link_libraries(nz_std PRIVATE ws2_32 winhttp advapi32)
        target_link_options(nz_std PRIVATE -Wl,--export-all-symbols)
    endif()
    add_dependencies(nzc nz_std)
endif()

# Tests
enable_testing()
foreach(t lexer parser semantic codegen audit generics poo system)
    add_executable(test_${t} tests/test_${t}.cpp)
    target_link_libraries(test_${t} PRIVATE nz_core)
    target_compile_options(test_${t} PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)   # keep assert() in Release
    add_test(NAME ${t}_unit_test COMMAND test_${t})
endforeach()

# Install: nzc + runtime sources (nzc compiles nz_runtime.c on demand)
install(TARGETS nzc RUNTIME DESTINATION bin)
if(NOT MSVC)   # an MSVC .lib cannot be linked by the clang that nzc drives
    install(TARGETS nz_runtime_gc ARCHIVE DESTINATION libs/release/static)
endif()
install(FILES
    runtime/nz_runtime.c
    runtime/nz_runtime.h
    runtime/nz_nznative_loader.c
  DESTINATION runtime)
install(DIRECTORY examples/ DESTINATION examples)
install(DIRECTORY lib/ DESTINATION lib)
install(DIRECTORY third_party/ DESTINATION third_party)

# End-to-end: compile + run examples and compare their output with expected.txt (skipped without clang)
add_test(NAME exceptions_e2e
         COMMAND sh ${CMAKE_SOURCE_DIR}/tests/e2e_examples.sh $<TARGET_FILE:nzc> ${CMAKE_SOURCE_DIR}
                 finally exception_kinds exceptions_edge_cases exceptions)
set_tests_properties(exceptions_e2e PROPERTIES SKIP_RETURN_CODE 77)
add_test(NAME uncaught_location_e2e
         COMMAND sh ${CMAKE_SOURCE_DIR}/tests/location.sh $<TARGET_FILE:nzc> ${CMAKE_SOURCE_DIR})
set_tests_properties(uncaught_location_e2e PROPERTIES SKIP_RETURN_CODE 77)
if(NOT MSVC)    # needs the prebuilt runtime; MSVC builds are covered by the packaged-archive step
    add_test(NAME nzc_test_command COMMAND nzc test ${CMAKE_CURRENT_SOURCE_DIR}/examples/testing)
    add_test(NAME runtime_behaviour_e2e
             COMMAND sh ${CMAKE_SOURCE_DIR}/tests/e2e_examples.sh $<TARGET_FILE:nzc> ${CMAKE_SOURCE_DIR}
                     ../tests/run/catch_scope ../tests/run/semantics ../tests/run/memory ../tests/run/threads_gc
                     ../tests/run/threads_future ../tests/run/string_order
                     ../tests/run/thread_failure ../tests/run/future_handled
                     ../tests/run/enum_array ../tests/run/stack_overflow ../tests/run/unicode ../tests/run/type_inference ../tests/run/raw_string ../tests/run/lambda ../tests/run/map_hash ../tests/run/null_method ../tests/run/image_pixels ../tests/run/polymorphism ../tests/run/media ../tests/run/csv ../tests/run/encoding ../tests/run/map_array ../tests/run/collections_split ../tests/run/foreach_list
                     ../tests/run/system_properties
                     ../tests/run/system_thread_pool
                     ../tests/run/system_thread_pool_errors
                     ../tests/run/inherited_overload ui_widget_state
                     array_functions)
    set_tests_properties(runtime_behaviour_e2e PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
endif()

# nzc create / build / run / clear on projects (skipped without clang)
add_test(NAME project_cli_e2e COMMAND sh ${CMAKE_SOURCE_DIR}/tests/project_cli.sh $<TARGET_FILE:nzc>)
set_tests_properties(project_cli_e2e PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)

# same class name in two packages, written with the full name
add_test(NAME qualified_names_e2e COMMAND sh ${CMAKE_SOURCE_DIR}/tests/qualified.sh $<TARGET_FILE:nzc> ${CMAKE_SOURCE_DIR}/tests/qualified)
set_tests_properties(qualified_names_e2e PROPERTIES TIMEOUT 300)

# Sanitizers for the C runtime and its tests only (LLVM / nzc stay uninstrumented):
#   cmake -B build-asan -DNZ_SANITIZE="address,undefined"
#   cmake -B build-tsan -DNZ_SANITIZE=thread
# Run with ASAN_OPTIONS=detect_leaks=0 (NZ strings are not freed by generated code yet).
# Recommended stress matrix after runtime changes:
#   - build-asan  + ctest -R 'runtime|exceptions|threads'
#   - build-tsan  + ctest -R 'threads_gc|runtime'
#   - normal GC build + multi-thread allocate/throw examples
set(NZ_SANITIZE "" CACHE STRING "Comma-separated -fsanitize list applied to nz_runtime and test_runtime")
if(NZ_SANITIZE AND NOT MSVC)
    target_compile_options(nz_runtime PUBLIC -fsanitize=${NZ_SANITIZE} -fno-omit-frame-pointer -g)
    target_link_options(nz_runtime PUBLIC -fsanitize=${NZ_SANITIZE})
endif()

# Programs that must be rejected with a given message, and a deterministic parser fuzzer.
file(GLOB NZ_FAIL_CASES ${CMAKE_SOURCE_DIR}/tests/compile_fail/*.nz)
foreach(f IN LISTS NZ_FAIL_CASES)
    get_filename_component(n ${f} NAME_WE)
    add_test(NAME compile_fail_${n} COMMAND ${CMAKE_COMMAND} -DNZC=$<TARGET_FILE:nzc> -DCASE=${f}
             -P ${CMAKE_SOURCE_DIR}/tests/compile_fail.cmake)
endforeach()
# Regression: file names with shell metacharacters must never be executed (skipped without clang)
if(NOT WIN32)
    add_test(NAME nzc_no_shell_injection
             COMMAND sh ${CMAKE_SOURCE_DIR}/tests/nzc_injection.sh $<TARGET_FILE:nzc>)
    set_tests_properties(nzc_no_shell_injection PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 300)
endif()
add_executable(fuzz_parser tests/fuzz_parser.cpp)
target_link_libraries(fuzz_parser PRIVATE nz_core)
add_test(NAME parser_fuzz COMMAND fuzz_parser ${CMAKE_SOURCE_DIR}/examples 20000 1)
set_tests_properties(parser_fuzz PROPERTIES TIMEOUT 300)

# Windows gives a program 1 MB of stack (Linux/macOS: 8 MB), too little for the recursive-descent parser
# at its nesting limit. Reserve the same 8 MB.
if(WIN32)
    foreach(t nzc fuzz_parser)
        if(MSVC)
            target_link_options(${t} PRIVATE /STACK:8388608)
        else()
            target_link_options(${t} PRIVATE -Wl,--stack,8388608)
        endif()
    endforeach()
endif()

# Runtime tests do not depend on LLVM.
add_executable(test_runtime tests/test_runtime.c)
target_link_libraries(test_runtime PRIVATE nz_runtime)
target_compile_options(test_runtime PRIVATE $<IF:$<C_COMPILER_ID:MSVC>,/UNDEBUG,-UNDEBUG>)
if(NOT WIN32)
    find_package(Threads REQUIRED)
    target_link_libraries(nz_runtime PUBLIC Threads::Threads)
else()
    # Winsock for nz.io HttpServer (nz_http_*)
    target_link_libraries(nz_runtime PUBLIC ws2_32)
endif()
add_test(NAME runtime_unit_test COMMAND test_runtime)
set_tests_properties(runtime_unit_test PROPERTIES TIMEOUT 120)

# ---------------------------------------------------------------------------
# ANTLR4 frontend migration (AST builder parity stage)
# Enable with -DNZ_ENABLE_ANTLR_FRONTEND=ON and provide ANTLR4_JAR.
# The frontend retains the legacy production parser until AST-builder parity
# covers every NZ construct and all regression tests pass. The new visitor
# currently implements the expression subset documented in docs/ANTLR4_MIGRATION.md.
# ---------------------------------------------------------------------------
option(NZ_ENABLE_ANTLR_FRONTEND "Enable ANTLR4 shadow parser + legacy AST bridge" OFF)
if(NZ_ENABLE_ANTLR_FRONTEND)
    find_package(Java COMPONENTS Runtime REQUIRED)
    find_package(antlr4-runtime CONFIG REQUIRED)

    set(ANTLR4_JAR "${CMAKE_SOURCE_DIR}/tools/antlr-4.13.2-complete.jar"
        CACHE FILEPATH "Path to ANTLR 4.13.2 complete JAR")
    if(NOT EXISTS "${ANTLR4_JAR}")
        message(FATAL_ERROR "ANTLR4 JAR not found: ${ANTLR4_JAR}. Download ANTLR 4.13.2 complete JAR and place it at tools/antlr-4.13.2-complete.jar or set -DANTLR4_JAR=...")
    endif()

    set(NZ_ANTLR_OUT "${CMAKE_CURRENT_BINARY_DIR}/generated/antlr")
    file(MAKE_DIRECTORY "${NZ_ANTLR_OUT}")
    set(NZ_ANTLR_LEXER_OUTPUTS
        "${NZ_ANTLR_OUT}/NZLexer.cpp"
        "${NZ_ANTLR_OUT}/NZLexer.h"
        "${NZ_ANTLR_OUT}/NZLexer.tokens")
    set(NZ_ANTLR_PARSER_OUTPUTS
        "${NZ_ANTLR_OUT}/NZParser.cpp"
        "${NZ_ANTLR_OUT}/NZParser.h"
        "${NZ_ANTLR_OUT}/NZParserVisitor.cpp"
        "${NZ_ANTLR_OUT}/NZParserVisitor.h"
        "${NZ_ANTLR_OUT}/NZParserBaseVisitor.cpp"
        "${NZ_ANTLR_OUT}/NZParserBaseVisitor.h")

    add_custom_command(
        OUTPUT ${NZ_ANTLR_LEXER_OUTPUTS}
        COMMAND "${Java_JAVA_EXECUTABLE}" -jar "${ANTLR4_JAR}" -Dlanguage=Cpp
                -o "${NZ_ANTLR_OUT}" NZLexer.g4
        DEPENDS "${CMAKE_SOURCE_DIR}/grammar/NZLexer.g4"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/grammar"
        COMMENT "Generating NZ ANTLR4 lexer"
        VERBATIM)
    add_custom_command(
        OUTPUT ${NZ_ANTLR_PARSER_OUTPUTS}
        COMMAND "${Java_JAVA_EXECUTABLE}" -jar "${ANTLR4_JAR}" -Dlanguage=Cpp
                -visitor -no-listener -lib "${NZ_ANTLR_OUT}"
                -o "${NZ_ANTLR_OUT}" NZParser.g4
        DEPENDS "${CMAKE_SOURCE_DIR}/grammar/NZParser.g4" ${NZ_ANTLR_LEXER_OUTPUTS}
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/grammar"
        COMMENT "Generating NZ ANTLR4 parser and visitor"
        VERBATIM)

    add_custom_target(nz_antlr_generated
        DEPENDS ${NZ_ANTLR_LEXER_OUTPUTS} ${NZ_ANTLR_PARSER_OUTPUTS})
    target_sources(nz_core PRIVATE
        src/ANTLRFrontend.cpp
        src/NZAstBuilder.cpp
        ${NZ_ANTLR_OUT}/NZLexer.cpp
        ${NZ_ANTLR_OUT}/NZParser.cpp
        ${NZ_ANTLR_OUT}/NZParserVisitor.cpp
        ${NZ_ANTLR_OUT}/NZParserBaseVisitor.cpp)
    add_dependencies(nz_core nz_antlr_generated)
    target_include_directories(nz_core PRIVATE "${NZ_ANTLR_OUT}")

    if(TARGET antlr4_shared)
        target_link_libraries(nz_core PUBLIC antlr4_shared)
    elseif(TARGET antlr4_static)
        target_link_libraries(nz_core PUBLIC antlr4_static)
    else()
        message(FATAL_ERROR "ANTLR4 runtime package found but neither antlr4_shared nor antlr4_static target exists")
    endif()

    # Focused smoke test for the expression-to-AST visitor.
    add_executable(test_antlr_ast_builder tests/test_antlr_ast_builder.cpp)
    target_include_directories(test_antlr_ast_builder PRIVATE "${NZ_ANTLR_OUT}")
    target_link_libraries(test_antlr_ast_builder PRIVATE nz_core)
    if(MSVC)
        target_compile_options(test_antlr_ast_builder PRIVATE /GR)
    else()
        target_compile_options(test_antlr_ast_builder PRIVATE -frtti)
    endif()
    add_test(NAME antlr_ast_builder_smoke COMMAND test_antlr_ast_builder)

    # Full AST path: NZAstBuilder maps the ANTLR parse tree to the production AST.
    # Set -DNZ_USE_ANTLR_AST=0 to keep the legacy Lexer/Parser as the AST authority
    # while still exercising the grammar (shadow parse + clear syntax messages).
    option(NZ_USE_ANTLR_AST "Use NZAstBuilder for production AST (requires NZ_ENABLE_ANTLR_FRONTEND)" ON)
    target_compile_definitions(nzc PRIVATE NZ_USE_ANTLR_FRONTEND=1)
    if(NZ_USE_ANTLR_AST)
        target_compile_definitions(nz_core PUBLIC NZ_USE_ANTLR_AST=1)
        target_compile_definitions(nzc PRIVATE NZ_USE_ANTLR_AST=1)
        message(STATUS "ANTLR frontend: full NZAstBuilder AST path enabled")
    else()
        target_compile_definitions(nz_core PUBLIC NZ_USE_ANTLR_AST=0)
        message(STATUS "ANTLR frontend: shadow parse + legacy AST bridge")
    endif()
    # ANTLR's C++ runtime and generated parser use RTTI; override the project's
    # global -fno-rtti / /GR- setting for the core and driver in this mode.
    if(MSVC)
        target_compile_options(nz_core PRIVATE /GR)
        target_compile_options(nzc PRIVATE /GR)
    else()
        target_compile_options(nz_core PRIVATE -frtti)
        target_compile_options(nzc PRIVATE -frtti)
    endif()
endif()

# --max-errors and --diagnostics=json
add_test(NAME diagnostics_cli_e2e COMMAND sh ${CMAKE_SOURCE_DIR}/tests/diagnostics_cli.sh $<TARGET_FILE:nzc>)

# ---------------------------------------------------------------------------
# NZNative C++20 desktop runtime (replaces the legacy sdk/ + bridge/).
#   cmake -S . -B build -DNZ_ENABLE_NZNATIVE=ON
# ---------------------------------------------------------------------------
option(NZ_ENABLE_NZNATIVE "Build NZNative C++20 desktop runtime" ON)
if(NZ_ENABLE_NZNATIVE)
    add_subdirectory(nznative)
    # nzc locates and deploys the shared NZNative runtime beside generated apps.
    target_compile_definitions(nzc PRIVATE NZ_ENABLE_NZNATIVE=1
        NZ_NZNATIVE_LIBRARY_DIR=\"$<TARGET_FILE_DIR:nznative>\")
    add_dependencies(nzc nznative)
endif()

# ---------------------------------------------------------------------------
# Media libraries (nz.audio / nz.images, nz.sqlite, nz.video), built next to nzc.
# nzc links the ones a program declares externs of.
# ---------------------------------------------------------------------------
foreach(lib nzaudio nzsqlite nzvideo nzsecurity nzzip)
    add_subdirectory(${lib})
    set_target_properties(${lib} PROPERTIES MACOSX_RPATH ON
        LIBRARY_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR} RUNTIME_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR}
        ARCHIVE_OUTPUT_DIRECTORY ${CMAKE_BINARY_DIR})
    add_dependencies(nzc ${lib})
endforeach()
