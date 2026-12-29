cmake_minimum_required(VERSION 3.16.0 FATAL_ERROR)

if(WIN32)
    set(CMAKE_SYSTEM_VERSION 10.0 CACHE STRING "" FORCE)
endif()

# C is enabled because LLVM's exported CMake package (e.g. Homebrew/conda LLVM on macOS) runs
# check_c_source_compiles() in FindFFI/FindTerminfo/zlib/zstd; with CXX only, try_compile fails
# with 'Unknown extension ".c"'.
project(tessera C CXX)

################################################################################
# Set target arch type if empty. Visual studio solution generator provides it.
################################################################################
if(MSVC AND NOT CMAKE_VS_PLATFORM_NAME)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set(CMAKE_VS_PLATFORM_NAME "x64")
    else()
        set(CMAKE_VS_PLATFORM_NAME "x86")
    endif()
elseif(MSVC AND CMAKE_VS_PLATFORM_NAME STREQUAL "Win32")
    set(CMAKE_VS_PLATFORM_NAME "x86")
endif()
if(CMAKE_VS_PLATFORM_NAME)
    message("${CMAKE_VS_PLATFORM_NAME} architecture in use")
endif()

if(MSVC AND NOT ("${CMAKE_VS_PLATFORM_NAME}" STREQUAL "x64"
     OR "${CMAKE_VS_PLATFORM_NAME}" STREQUAL "x86"))
    message(FATAL_ERROR "${CMAKE_VS_PLATFORM_NAME} arch is not supported!")
endif()

################################################################################
# Global configuration types
################################################################################
set(CMAKE_CONFIGURATION_TYPES
    "Debug"
    "Release"
    CACHE STRING "" FORCE
)

################################################################################
# Global compiler options
################################################################################
if(MSVC)
    set(_csec_ipo_default OFF)
else()
    set(_csec_ipo_default ON)
endif()
option(CSEC_COMPILER_IPO "Enable interprocedural optimization in Release compiler targets" ${_csec_ipo_default})
option(CSEC_BRANCH_COVERAGE "Instrument compiler branches with Clang source coverage" OFF)
if(CSEC_BRANCH_COVERAGE)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "CSEC_BRANCH_COVERAGE requires Clang or clang-cl")
    endif()
    set(CSEC_COMPILER_IPO OFF)
endif()

# Clang compiler options
if(CMAKE_CXX_COMPILER_ID MATCHES "Clang" AND NOT MSVC)
    set(CMAKE_CXX_FLAGS "${CMAKE_CXX_FLAGS} -fcolor-diagnostics -fansi-escape-codes")
    set(CMAKE_CXX_FLAGS_DEBUG "-g -O0")
    set(CMAKE_CXX_FLAGS_RELEASE "-O3")
endif()

################################################################################
# Global linker options
################################################################################
if(MSVC)
    # remove default flags provided with CMake for MSVC
    set(CMAKE_EXE_LINKER_FLAGS "")
    set(CMAKE_MODULE_LINKER_FLAGS "")
    set(CMAKE_SHARED_LINKER_FLAGS "")
    set(CMAKE_STATIC_LINKER_FLAGS "")
    set(CMAKE_EXE_LINKER_FLAGS_DEBUG "${CMAKE_EXE_LINKER_FLAGS}")
    set(CMAKE_MODULE_LINKER_FLAGS_DEBUG "${CMAKE_MODULE_LINKER_FLAGS}")
    set(CMAKE_SHARED_LINKER_FLAGS_DEBUG "${CMAKE_SHARED_LINKER_FLAGS}")
    set(CMAKE_STATIC_LINKER_FLAGS_DEBUG "${CMAKE_STATIC_LINKER_FLAGS}")
    set(CMAKE_EXE_LINKER_FLAGS_RELEASE "${CMAKE_EXE_LINKER_FLAGS}")
    set(CMAKE_MODULE_LINKER_FLAGS_RELEASE "${CMAKE_MODULE_LINKER_FLAGS}")
    set(CMAKE_SHARED_LINKER_FLAGS_RELEASE "${CMAKE_SHARED_LINKER_FLAGS}")
    set(CMAKE_STATIC_LINKER_FLAGS_RELEASE "${CMAKE_STATIC_LINKER_FLAGS}")
endif()

################################################################################
# Nuget packages function stub.
################################################################################
function(use_package TARGET PACKAGE VERSION)
    message(WARNING "No implementation of use_package. Create yours. "
                    "Package \"${PACKAGE}\" with version \"${VERSION}\" "
                    "for target \"${TARGET}\" is ignored!")
endfunction()

################################################################################
# Common utils
################################################################################
include(CMake/Utils.cmake)

################################################################################
# Additional Global Settings(add specific info there)
################################################################################
include(CMake/GlobalSettingsInclude.cmake OPTIONAL)

################################################################################
# Use solution folders feature
################################################################################
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

set(PROJECT_NAME tess)

################################################################################
# Source groups
################################################################################
set(samples
    "sample1.csec"
    "sample2.csec"
)
source_group("samples" FILES ${samples})

file(GLOB PROJECT_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)
list(REMOVE_ITEM PROJECT_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/cli.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/compiler_driver.cpp"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeRuntime.cpp"
)
list(FILTER PROJECT_SOURCES EXCLUDE REGEX "/script_(transport(_linux)?|engine|worker)\\.cpp$")
file(GLOB PROJECT_HEADERS CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.h"
)
file(GLOB NATIVE_RUNTIME_MODULES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/native_runtime/*.inc"
)

source_group(TREE "${CMAKE_CURRENT_SOURCE_DIR}/src" PREFIX "Sources" FILES ${PROJECT_SOURCES} ${PROJECT_HEADERS})
add_library(tess_passes STATIC ${PROJECT_SOURCES} ${PROJECT_HEADERS} ${samples} README.md)
add_library(tess_compiler STATIC src/compiler_driver.cpp)
add_executable(${PROJECT_NAME} src/cli.cpp)
target_link_libraries(${PROJECT_NAME} PRIVATE tess_compiler)
target_compile_features(tess_passes PRIVATE cxx_std_17)

if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_precompile_headers(tess_passes PRIVATE
        <llvm/IR/IRBuilder.h>
        <llvm/IR/Module.h>
        <llvm/IR/ValueHandle.h>
        <filesystem>
        <sstream>
        <unordered_set>
    )
endif()

function(stage_windows_dlls target import_library)
    if(NOT WIN32 OR NOT import_library)
        return()
    endif()
    get_filename_component(lib_dir "${import_library}" DIRECTORY)
    foreach(dll IN LISTS ARGN)
        foreach(dir "${lib_dir}" "${lib_dir}/../bin")
            if(EXISTS "${dir}/${dll}")
                add_custom_command(TARGET ${target} POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${dir}/${dll}" "$<TARGET_FILE_DIR:${target}>"
                    VERBATIM)
                break()
            endif()
        endforeach()
    endforeach()
endfunction()

add_library(csec_native_runtime SHARED
    "src/NativeRuntime.cpp"
    "src/NativeRuntime.h"
    "src/native_runtime/symbolic_runtime.cpp"
    ${NATIVE_RUNTIME_MODULES}
)
source_group("Native Runtime" FILES ${NATIVE_RUNTIME_MODULES})
set(SYMBOLIC_RUNTIME_MODULE "${CMAKE_CURRENT_SOURCE_DIR}/src/native_runtime/symbolic_runtime.inc")
set(SHARED_RUNTIME_MODULES ${NATIVE_RUNTIME_MODULES})
list(REMOVE_ITEM SHARED_RUNTIME_MODULES "${SYMBOLIC_RUNTIME_MODULE}")
set_property(SOURCE src/NativeRuntime.cpp APPEND PROPERTY OBJECT_DEPENDS
    ${SHARED_RUNTIME_MODULES}
    "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeRuntime.h"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/script_engine.h")
set_property(SOURCE src/native_runtime/symbolic_runtime.cpp APPEND PROPERTY OBJECT_DEPENDS
    "${SYMBOLIC_RUNTIME_MODULE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/NativeRuntime.h")
target_compile_features(csec_native_runtime PRIVATE cxx_std_17)
target_compile_definitions(csec_native_runtime PRIVATE CSEC_NATIVE_RUNTIME_BUILD CSEC_SEPARATE_SYMBOLIC_RUNTIME)
if(MSVC)
    target_compile_options(csec_native_runtime PRIVATE /EHsc /utf-8)
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "MSVC")
    target_compile_options(csec_native_runtime PRIVATE /we4190)
elseif(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_options(csec_native_runtime PRIVATE -Werror=return-type-c-linkage)
endif()
# std.dataframe reads ZSTD-compressed Parquet pages only when libzstd is available (the other codecs
# are built in). AUTO uses it when found; point CMAKE_PREFIX_PATH at its install if it is elsewhere.
set(CSEC_WITH_ZSTD AUTO CACHE STRING "Link libzstd for ZSTD Parquet pages (AUTO, ON, OFF)")
set_property(CACHE CSEC_WITH_ZSTD PROPERTY STRINGS AUTO ON OFF)
if(NOT CSEC_WITH_ZSTD STREQUAL "OFF")
    find_path(CSEC_ZSTD_INCLUDE_DIR zstd.h)
    find_library(CSEC_ZSTD_LIBRARY NAMES zstd libzstd zstd_static)
    if(CSEC_ZSTD_INCLUDE_DIR AND CSEC_ZSTD_LIBRARY)
        message(STATUS "std.dataframe: ZSTD Parquet pages via ${CSEC_ZSTD_LIBRARY}")
        target_include_directories(csec_native_runtime PRIVATE "${CSEC_ZSTD_INCLUDE_DIR}")
        target_compile_definitions(csec_native_runtime PRIVATE CSEC_HAVE_ZSTD)
        target_link_libraries(csec_native_runtime PRIVATE "${CSEC_ZSTD_LIBRARY}")
        stage_windows_dlls(csec_native_runtime "${CSEC_ZSTD_LIBRARY}" zstd.dll libzstd.dll)
    elseif(CSEC_WITH_ZSTD STREQUAL "ON")
        message(FATAL_ERROR "CSEC_WITH_ZSTD=ON but zstd.h / libzstd were not found")
    else()
        message(STATUS "std.dataframe: libzstd not found; ZSTD Parquet pages are not supported")
    endif()
endif()
find_package(Threads REQUIRED)
find_package(OpenMP QUIET)
if(OpenMP_CXX_FOUND)
    target_link_libraries(csec_native_runtime PRIVATE OpenMP::OpenMP_CXX)
endif()
if(WIN32)
    target_compile_definitions(csec_native_runtime PRIVATE
        _CRT_SECURE_NO_WARNINGS
        _WINSOCK_DEPRECATED_NO_WARNINGS
    )
    if(CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        target_compile_definitions(csec_native_runtime PRIVATE _ALLOW_COMPILER_AND_STL_VERSION_MISMATCH)
        if(MSVC)
            execute_process(
                COMMAND "${CMAKE_CXX_COMPILER}" /clang:--rtlib=compiler-rt /clang:-print-libgcc-file-name
                OUTPUT_VARIABLE _csec_clang_builtins OUTPUT_STRIP_TRAILING_WHITESPACE)
            file(TO_CMAKE_PATH "${_csec_clang_builtins}" _csec_clang_builtins)
            if(NOT EXISTS "${_csec_clang_builtins}")
                message(FATAL_ERROR "clang-cl requires the compiler-rt builtins library for 128-bit arithmetic")
            endif()
            target_link_libraries(csec_native_runtime PRIVATE "${_csec_clang_builtins}")
        endif()
    endif()
endif()
set_target_properties(csec_native_runtime PROPERTIES
    OUTPUT_NAME "System.Native"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES
)
if(WIN32)
    target_link_libraries(csec_native_runtime PRIVATE ws2_32 winhttp)
else()
    target_link_libraries(csec_native_runtime PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
endif()
if(UNIX AND NOT APPLE)
    target_link_options(csec_native_runtime PRIVATE "LINKER:-Bsymbolic")
endif()
add_dependencies(${PROJECT_NAME} csec_native_runtime)
target_link_libraries(tess_passes PRIVATE csec_native_runtime Threads::Threads)
if(WIN32)
    set_target_properties(csec_native_runtime PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:tess>"
        ARCHIVE_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:tess>")
endif()
add_custom_command(TARGET csec_native_runtime POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        $<TARGET_FILE:csec_native_runtime>
        "$<TARGET_FILE_DIR:csec_native_runtime>/csec_native_runtime${CMAKE_SHARED_LIBRARY_SUFFIX}"
)
if(WIN32 AND CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    target_compile_definitions(tess_passes PRIVATE _ALLOW_COMPILER_AND_STL_VERSION_MISMATCH)
endif()

# `tess --verify` proves contracts with the Z3 SMT solver (an external library). AUTO uses it when
# found: deps/z3 (scripts/fetch_z3.ps1 / scripts/fetch_z3.sh), Z3_ROOT, or the system paths.
#
# CSEC_Z3_LINK=SHARED (default) links the shared library (libz3.dll / libz3.so / libz3.dylib): tess
# needs it at run time, and std.logic loads it on demand. CSEC_Z3_LINK=STATIC links a static libz3
# into both tess and the System.Native runtime, so neither needs the shared library; build it with
# scripts/build_z3_static.ps1 / scripts/build_z3_static.sh (deps/z3-static) or point Z3_ROOT at one.
set(CSEC_WITH_Z3 AUTO CACHE STRING "Link Z3 for --verify (AUTO, ON, OFF)")
set_property(CACHE CSEC_WITH_Z3 PROPERTY STRINGS AUTO ON OFF)
set(CSEC_Z3_LINK SHARED CACHE STRING "How to link Z3: SHARED (the libz3 shared library) or STATIC")
set_property(CACHE CSEC_Z3_LINK PROPERTY STRINGS SHARED STATIC)
if(NOT CSEC_WITH_Z3 STREQUAL "OFF" AND CSEC_Z3_LINK STREQUAL "STATIC")
    set(_csec_z3_hints "${CMAKE_CURRENT_SOURCE_DIR}/deps/z3-static" "$ENV{Z3_ROOT}" "${Z3_ROOT}")
    find_path(CSEC_Z3_STATIC_INCLUDE_DIR z3++.h HINTS ${_csec_z3_hints} PATH_SUFFIXES include NO_DEFAULT_PATH)
    if(WIN32)
        set(_csec_z3_static_names libz3-static.lib libz3.lib z3.lib)
    else()
        set(_csec_z3_static_names libz3.a libz3-static.a)
    endif()
    find_library(CSEC_Z3_STATIC_LIBRARY NAMES ${_csec_z3_static_names} HINTS ${_csec_z3_hints} PATH_SUFFIXES lib lib64 NO_DEFAULT_PATH)
    if(CSEC_Z3_STATIC_INCLUDE_DIR AND CSEC_Z3_STATIC_LIBRARY)
        message(STATUS "--verify and std.logic: static Z3 from ${CSEC_Z3_STATIC_LIBRARY}")
        foreach(_csec_target tess_passes csec_native_runtime)
            target_include_directories(${_csec_target} PRIVATE "${CSEC_Z3_STATIC_INCLUDE_DIR}")
            target_compile_definitions(${_csec_target} PRIVATE CSEC_HAVE_Z3 CSEC_Z3_STATIC)
            target_link_libraries(${_csec_target} PRIVATE "${CSEC_Z3_STATIC_LIBRARY}")
            if(NOT WIN32)
                target_link_libraries(${_csec_target} PRIVATE Threads::Threads)
            endif()
        endforeach()
    elseif(CSEC_WITH_Z3 STREQUAL "ON")
        message(FATAL_ERROR "CSEC_Z3_LINK=STATIC but no static libz3 was found in deps/z3-static or Z3_ROOT "
                            "(run scripts/build_z3_static.ps1 or scripts/build_z3_static.sh)")
    else()
        message(STATUS "--verify: no static Z3 found (CSEC_Z3_LINK=STATIC); tess is built without the verifier")
    endif()
elseif(NOT CSEC_WITH_Z3 STREQUAL "OFF")
    set(_csec_z3_hints "${CMAKE_CURRENT_SOURCE_DIR}/deps/z3" "$ENV{Z3_ROOT}" "${Z3_ROOT}")
    find_path(CSEC_Z3_INCLUDE_DIR z3++.h HINTS ${_csec_z3_hints} PATH_SUFFIXES include include/z3)
    find_library(CSEC_Z3_LIBRARY NAMES libz3 z3 HINTS ${_csec_z3_hints} PATH_SUFFIXES bin lib)
    if(CSEC_Z3_INCLUDE_DIR AND CSEC_Z3_LIBRARY)
        message(STATUS "--verify: Z3 from ${CSEC_Z3_LIBRARY}")
        target_include_directories(tess_passes PRIVATE "${CSEC_Z3_INCLUDE_DIR}")
        target_compile_definitions(tess_passes PRIVATE CSEC_HAVE_Z3)
        target_link_libraries(tess_passes PRIVATE "${CSEC_Z3_LIBRARY}")
        stage_windows_dlls(csec_native_runtime "${CSEC_Z3_LIBRARY}" libz3.dll)
    elseif(CSEC_WITH_Z3 STREQUAL "ON")
        message(FATAL_ERROR "CSEC_WITH_Z3=ON but z3++.h / libz3 were not found (run scripts/fetch_z3.ps1)")
    else()
        message(STATUS "--verify: Z3 not found; tess is built without the verifier")
    endif()
endif()

use_props(${PROJECT_NAME} "${CMAKE_CONFIGURATION_TYPES}" "${DEFAULT_CXX_PROPS}")
if(UNIX)
    set_target_properties(csec_native_runtime PROPERTIES LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:tess>")
endif()
set(ROOT_NAMESPACE csec)

set_target_properties(${PROJECT_NAME} PROPERTIES
    VS_GLOBAL_KEYWORD "Win32Proj"
)
set_target_properties(${PROJECT_NAME} tess_passes PROPERTIES
    INTERPROCEDURAL_OPTIMIZATION_RELEASE "${CSEC_COMPILER_IPO}"
)
################################################################################
# MSVC runtime library
################################################################################
# Release links the static CRT by default. Prebuilt LLVM packages built against the DLL CRT (/MD:
# e.g. conda-forge llvmdev) need -DCSEC_RELEASE_DLL_CRT=ON so the CRTs match.
option(CSEC_RELEASE_DLL_CRT "Use the DLL CRT (/MD) for Release builds of tess" OFF)
if(CSEC_RELEASE_DLL_CRT)
    set(CSEC_RELEASE_CRT MultiThreadedDLL)
else()
    set(CSEC_RELEASE_CRT MultiThreaded)
endif()
get_property(MSVC_RUNTIME_LIBRARY_DEFAULT TARGET ${PROJECT_NAME} PROPERTY MSVC_RUNTIME_LIBRARY)
string(CONCAT "MSVC_RUNTIME_LIBRARY_STR"
    $<$<CONFIG:Debug>:
        MultiThreadedDebugDLL
    >
    $<$<CONFIG:Release>:
        ${CSEC_RELEASE_CRT}
    >
    $<$<NOT:$<OR:$<CONFIG:Debug>,$<CONFIG:Release>>>:${MSVC_RUNTIME_LIBRARY_DEFAULT}>
)
set_target_properties(${PROJECT_NAME} tess_passes PROPERTIES MSVC_RUNTIME_LIBRARY ${MSVC_RUNTIME_LIBRARY_STR})

################################################################################
# Include directories
################################################################################
find_package(LLVM CONFIG QUIET
    PATHS "${CMAKE_CURRENT_SOURCE_DIR}/../llvm-project/build/lib/cmake/llvm"
    NO_DEFAULT_PATH
)
if(NOT LLVM_FOUND)
    find_package(LLVM CONFIG REQUIRED)
endif()

target_include_directories(tess_passes PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    ${LLVM_INCLUDE_DIRS}
)
# Some LLVM classes change layout with NDEBUG, so code using the LLVM headers must agree with the
# LLVM build. Prebuilt packages (Homebrew, conda-forge, apt) are built without assertions: compile
# tess with NDEBUG for them even in a Debug build, or it crashes inside LLVM. (MSVC builds use a
# matching vcpkg LLVM per configuration.)
if(NOT MSVC AND NOT LLVM_ENABLE_ASSERTIONS)
    target_compile_definitions(tess_passes PRIVATE NDEBUG)
endif()

################################################################################
# Compile definitions
################################################################################
if(MSVC AND "${CMAKE_VS_PLATFORM_NAME}" STREQUAL "x64")
    target_compile_definitions(tess_passes PRIVATE
        "$<$<CONFIG:Debug>:"
            "_DEBUG"
        ">"
        "$<$<CONFIG:Release>:"
            "NDEBUG"
        ">"
        "_CONSOLE;"
        "UNICODE;"
        "_UNICODE"
    )
elseif(MSVC AND "${CMAKE_VS_PLATFORM_NAME}" STREQUAL "x86")
    target_compile_definitions(tess_passes PRIVATE
        "$<$<CONFIG:Debug>:"
            "_DEBUG"
        ">"
        "$<$<CONFIG:Release>:"
            "NDEBUG"
        ">"
        "WIN32;"
        "_CONSOLE;"
        "UNICODE;"
        "_UNICODE"
    )
endif()

################################################################################
# Compile and link options
################################################################################
if(MSVC)
    target_compile_options(tess_passes PRIVATE
        $<$<CONFIG:Debug>:
            /TP
        >
        $<$<CONFIG:Release>:
            /Oi;
            /Gy
        >
        /permissive-;
        /std:c++17;
        /utf-8;
        /sdl-;
        /W3;
        ${DEFAULT_CXX_DEBUG_INFORMATION_FORMAT};
        ${DEFAULT_CXX_EXCEPTION_HANDLING}
    )
   
    target_link_options(tess_passes INTERFACE
        $<$<CONFIG:Release>:
            /OPT:REF;
            /OPT:ICF
        >
        /DEBUG;
        /SUBSYSTEM:CONSOLE
    )
endif()

################################################################################
# Dependencies
################################################################################
# tess targets the host (InitializeNativeTarget/AsmPrinter/AsmParser), so link the host target's
# libraries: X86 on x86-64, AArch64 on Apple Silicon and arm64 Linux. A target component expands to
# its CodeGen, AsmParser, Desc, Info, ... libraries.
if(NOT LLVM_NATIVE_ARCH)
    message(FATAL_ERROR "The LLVM package does not report LLVM_NATIVE_ARCH; cannot pick the host target.")
endif()
if(NOT LLVM_NATIVE_ARCH IN_LIST LLVM_TARGETS_TO_BUILD)
    message(FATAL_ERROR "LLVM was built without the host target ${LLVM_NATIVE_ARCH} (has: ${LLVM_TARGETS_TO_BUILD}).")
endif()
message(STATUS "LLVM ${LLVM_PACKAGE_VERSION}, host target ${LLVM_NATIVE_ARCH}")
llvm_map_components_to_libnames(LLVM_COMPONENT_LIBS
    AggressiveInstCombine
    Analysis
    AsmParser
    AsmPrinter
    BinaryFormat
    BitReader
    BitWriter
    CodeGen
    Core
    ExecutionEngine
    InstCombine
    Interpreter
    IPO
    IRPrinter
    IRReader
    JITLink
    Linker
    MC
    MCJIT
    MCParser
    Object
    OrcJIT
    Passes
    RuntimeDyld
    ScalarOpts
    Support
    Target
    TargetParser
    TransformUtils
    Vectorize
    ${LLVM_NATIVE_ARCH}
)

# Link the LLVM component libraries only. The C entry points tess uses (LLVMLinkInMCJIT,
# LLVMLinkInInterpreter) live in those static libraries; also linking the LLVM-C shared library
# (shipped e.g. by conda-forge) would give the process two copies of LLVM, so the JIT registered in
# the DLL's copy would be invisible to the static ExecutionEngine ("JIT has not been linked in").
#
# Packages built with LLVM_LINK_LLVM_DYLIB (conda-forge, Homebrew, apt's llvm-dev) are meant to be
# used through their single shared libLLVM; linking their static component archives instead
# crashes inside the X86 backend on Linux. Use libLLVM there (it also holds the C entry points),
# and keep the static components for vcpkg / source builds and on Windows.
if(NOT DEFINED CSEC_LLVM_SHARED)
    if(NOT WIN32 AND LLVM_LINK_LLVM_DYLIB AND TARGET LLVM)
        set(_csec_llvm_shared_default ON)
    else()
        set(_csec_llvm_shared_default OFF)
    endif()
    set(CSEC_LLVM_SHARED ${_csec_llvm_shared_default} CACHE BOOL "Link the shared libLLVM instead of the static LLVM components")
endif()
if(CSEC_LLVM_SHARED)
    message(STATUS "Linking the shared libLLVM")
    target_link_libraries(tess_passes PRIVATE LLVM)
else()
    target_link_libraries(tess_passes PRIVATE
        ${LLVM_COMPONENT_LIBS}
    )
endif()
if(WIN32)
    find_library(CSEC_ZLIB_DEBUG_LIBRARY
        NAMES zlibd z
        PATHS
            "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg_installed/x64-windows/debug/lib"
            "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg_installed/vcpkg/blds/zlib/x64-windows-dbg"
        NO_DEFAULT_PATH
    )
    find_library(CSEC_ZLIB_RELEASE_LIBRARY
        NAMES zlib z
        PATHS
            "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg_installed/x64-windows/lib"
            "${CMAKE_CURRENT_SOURCE_DIR}/vcpkg_installed/vcpkg/blds/zlib/x64-windows-rel"
        NO_DEFAULT_PATH
    )
    if(NOT CSEC_ZLIB_RELEASE_LIBRARY AND ZLIB_LIBRARY_RELEASE)
        set(CSEC_ZLIB_RELEASE_LIBRARY "${ZLIB_LIBRARY_RELEASE}")
    endif()
    if(NOT CSEC_ZLIB_DEBUG_LIBRARY AND ZLIB_LIBRARY_DEBUG)
        set(CSEC_ZLIB_DEBUG_LIBRARY "${ZLIB_LIBRARY_DEBUG}")
    endif()
    target_link_libraries(tess_passes PRIVATE
        "$<$<CONFIG:Debug>:${CSEC_ZLIB_DEBUG_LIBRARY}>"
        "$<$<CONFIG:Release>:${CSEC_ZLIB_RELEASE_LIBRARY}>"
        ntdll
    )
endif()

stage_windows_dlls(csec_native_runtime "${ZLIB_LIBRARY_RELEASE}" zlib.dll zlib1.dll)

if(WIN32 AND LLVM_LIBRARY_DIRS)
    target_link_directories(tess_passes INTERFACE
        ${LLVM_LIBRARY_DIRS}
    )
endif()


function(configure_compiler_component target)
    target_link_libraries(${target} PRIVATE tess_passes)
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_include_directories(${target} PRIVATE $<TARGET_PROPERTY:tess_passes,INCLUDE_DIRECTORIES>)
    target_compile_definitions(${target} PRIVATE $<TARGET_PROPERTY:tess_passes,COMPILE_DEFINITIONS>)
    target_compile_options(${target} PRIVATE $<TARGET_PROPERTY:tess_passes,COMPILE_OPTIONS>)
    set_target_properties(${target} PROPERTIES
        MSVC_RUNTIME_LIBRARY "${MSVC_RUNTIME_LIBRARY_STR}"
        INTERPROCEDURAL_OPTIMIZATION_RELEASE "${CSEC_COMPILER_IPO}")
endfunction()

configure_compiler_component(tess_compiler)
add_executable(tess-frontend-tests EXCLUDE_FROM_ALL
    tests/coverage/frontend_unit.cpp
    tests/coverage/bindings_unit.cpp
    tests/coverage/pattern_unit.cpp
    tests/coverage/rules_unit.cpp
    tests/coverage/checker_unit.cpp
    tests/coverage/binary_unit.cpp
    tests/coverage/calls_unit.cpp
    tests/coverage/resolution_unit.cpp
    tests/coverage/codegen_unit.cpp
    tests/coverage/parser_unit.cpp
    tests/coverage/expr_unit.cpp
    tests/coverage/expand_unit.cpp
    tests/coverage/math_unit.cpp)
configure_compiler_component(tess-frontend-tests)
if(CSEC_BRANCH_COVERAGE)
    include(CMake/BranchCoverage.cmake)
endif()
if(MSVC)
    target_link_options(tess-frontend-tests PRIVATE /STACK:16777216)
endif()
set_target_properties(tess_passes PROPERTIES POSITION_INDEPENDENT_CODE ON)
add_executable(tess-runtime-tests EXCLUDE_FROM_ALL tests/bench_string_runtime.cpp)
target_compile_features(tess-runtime-tests PRIVATE cxx_std_17)
target_link_libraries(tess-runtime-tests PRIVATE csec_native_runtime)
if(WIN32)
    set_target_properties(tess-runtime-tests tess-frontend-tests PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:tess>")
endif()
add_custom_target(check-components
    COMMAND $<TARGET_FILE:tess-frontend-tests>
    COMMAND $<TARGET_FILE:tess-runtime-tests> --check
    DEPENDS tess-frontend-tests tess-runtime-tests
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    VERBATIM
)

add_library(tess_bootstrap_passes SHARED selfhost/compiler_bridge.cpp)
configure_compiler_component(tess_bootstrap_passes)
set_target_properties(tess_bootstrap_passes PROPERTIES
    OUTPUT_NAME "System.Compiler"
    RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:tess>"
    LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:tess>"
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN YES)
if(WIN32)
    set_target_properties(tess_bootstrap_passes PROPERTIES ARCHIVE_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:tess>")
endif()
add_dependencies(tess tess_bootstrap_passes)

if(WIN32 OR APPLE OR CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set(worker_source "")
    if(WIN32)
        set(script_transport src/script_transport.cpp)
        set(script_libs userenv advapi32 ole32)
    elseif(APPLE)
        set(script_transport src/macos/script_transport.cpp)
        set(worker_source src/macos/script_service.cpp)
        set_target_properties(tess_compiler PROPERTIES POSITION_INDEPENDENT_CODE ON)
    else()
        set(script_transport src/script_transport_linux.cpp)
        set(script_libs ${CMAKE_DL_LIBS})
        set_target_properties(tess_compiler PROPERTIES POSITION_INDEPENDENT_CODE ON)
    endif()
    if(NOT APPLE)
        set(worker_source ${script_transport})
    endif()
    add_executable(tess-script-worker EXCLUDE_FROM_ALL src/script_worker.cpp src/lexer.cpp ${worker_source})
    add_library(tess_engine SHARED EXCLUDE_FROM_ALL src/script_engine.cpp ${script_transport})
    target_link_libraries(tess_engine PRIVATE tess_compiler)
    target_include_directories(tess_engine PUBLIC src)
    target_compile_definitions(tess_engine PRIVATE TESS_SCRIPT_BUILD)
    add_dependencies(tess_engine tess-script-worker)
    set_target_properties(tess_engine PROPERTIES PREFIX "" OUTPUT_NAME "Tessera.Engine" MSVC_RUNTIME_LIBRARY "${MSVC_RUNTIME_LIBRARY_STR}")
    set_target_properties(tess-script-worker PROPERTIES MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_executable(tess-script-test EXCLUDE_FROM_ALL tests/script_engine.cpp)
    target_link_libraries(tess-script-test PRIVATE tess_engine)
    set_target_properties(tess_engine tess-script-worker tess-script-test PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:tess>"
        LIBRARY_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:tess>")
    if(APPLE)
        include(CMake/ScriptEngineMac.cmake)
    endif()
    add_custom_target(check-script-engine
        COMMAND $<TARGET_FILE:tess-script-test>
        COMMAND $<TARGET_FILE:tess> --run tests/script_engine.t
        DEPENDS tess tess-script-test
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        VERBATIM)
    foreach(component tess-script-worker tess_engine)
        target_compile_features(${component} PRIVATE cxx_std_17)
        target_link_libraries(${component} PRIVATE ${script_libs} Threads::Threads)
        if(MSVC)
            target_compile_options(${component} PRIVATE /EHsc /utf-8)
        endif()
    endforeach()
endif()

file(GLOB SELFHOST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/selfhost/src/*.csec")
function(add_selfhost_compiler target bootstrap)
    set(driver "${CMAKE_CURRENT_BINARY_DIR}/${CMAKE_CFG_INTDIR}/${target}-driver${CMAKE_CXX_OUTPUT_EXTENSION}")
    add_custom_command(
        OUTPUT "${driver}"
        COMMAND $<TARGET_FILE:${bootstrap}> --emit-obj selfhost/src/full.csec -o "${driver}"
        DEPENDS ${bootstrap} ${SELFHOST_SOURCES}
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
        VERBATIM
    )
    set_source_files_properties("${driver}" PROPERTIES EXTERNAL_OBJECT TRUE)
    add_executable(${target} EXCLUDE_FROM_ALL "${driver}")
    target_link_libraries(${target} PRIVATE tess_bootstrap_passes csec_native_runtime)
    if(MSVC)
        if(CSEC_RELEASE_DLL_CRT)
            target_link_libraries(${target} PRIVATE msvcrt$<$<CONFIG:Debug>:d>)
        else()
            target_link_libraries(${target} PRIVATE debug msvcrtd optimized libcmt)
        endif()
    endif()
    set_target_properties(${target} PROPERTIES LINKER_LANGUAGE CXX)
    set_target_properties(${target} PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "$<TARGET_FILE_DIR:tess>"
        MSVC_RUNTIME_LIBRARY "${MSVC_RUNTIME_LIBRARY_STR}"
        INTERPROCEDURAL_OPTIMIZATION_RELEASE "${CSEC_COMPILER_IPO}"
    )
endfunction()

add_selfhost_compiler(tess-selfhost tess)
add_selfhost_compiler(tess-selfhost-stage2 tess-selfhost)
if(MSVC)
    set_property(TARGET tess_bootstrap_passes APPEND PROPERTY LINK_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compiler.manifest"
        "${CMAKE_CURRENT_SOURCE_DIR}/src/compiler_manifest.rc")
    add_custom_command(TARGET tess_bootstrap_passes POST_BUILD
        COMMAND "${CMAKE_RC_COMPILER}" /nologo /fo
            "$<TARGET_FILE_DIR:tess_bootstrap_passes>/System.Compiler.res" compiler_manifest.rc
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/src"
        VERBATIM)
    foreach(driver tess tess-selfhost tess-selfhost-stage2)
        target_sources(${driver} PRIVATE src/compiler.manifest)
    endforeach()
endif()
if(APPLE)
    set_target_properties(tess tess-selfhost tess-selfhost-stage2 tess_bootstrap_passes PROPERTIES
        BUILD_RPATH "@loader_path")
elseif(UNIX)
    set_target_properties(tess tess-selfhost tess-selfhost-stage2 tess_bootstrap_passes PROPERTIES
        BUILD_RPATH "$ORIGIN")
endif()
