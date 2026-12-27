# Standalone CMake build of the SMLib native geometry/topology kernel.
#
# The upstream build for this repository is Premake (premake5.lua), whose
# use_usd_tbb() helper stages TBB out of a packman-downloaded OpenUSD package.
# This file builds the native kernel alone, with no USD, Python, Hydra or
# rendering dependency, so that it can be consumed as an SDK by a third-party
# project (currently OCCT's optional TKSMLib bridge toolkit).
#
# Only the "SMLib" Premake target is reproduced here. SM_API, SmPyLib and the
# USD layers are out of scope and are not built.
#
# Compile settings mirror the upstream Windows/x86_64 release recipe in
# premake5.lua and source/SMLib/premake5.lua: C++17, RTTI, exceptions, dynamic
# CRT, /utf-8 /bigobj, NOMINMAX, SM_GRAPHICS_CALLBACKS=1, NL_DEBUG_CODE and a
# StdAfx.h precompiled header.
#
# Note on TBB: upstream links tbb/tbbmalloc but never defines SM_USE_TBB or
# SM_USE_TBB_SCALABLE, so every TBB code path in SMLib is compiled out and the
# resulting SMLib.dll imports no TBB library. SMLIB_USE_TBB therefore defaults
# to OFF, and enabling it removes the need for the USD-staged TBB entirely.
#
# One deliberate deviation: upstream builds with /W4 /WX (FatalCompileWarnings).
# That gate is enforced in upstream CI and is not validated here, so
# warnings-as-errors is opt-in via SMLIB_FATAL_WARNINGS rather than the default.
#
# A second deliberate deviation: SM_NO_DEBUG_CODE is defined for every
# configuration, where upstream defines SM_DEBUG_CODE=1 in its debug filter.
# SM_DEBUG_CODE changes class layout, so an SDK has to pick one ABI rather than
# expose two. See the compile-definitions section below.

cmake_minimum_required (VERSION 3.15...4.1 FATAL_ERROR)

project (SMLib
         VERSION 10.0.0
         DESCRIPTION "SMLib native BRep geometry and topology kernel"
         LANGUAGES CXX)

if (NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set (CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()

# Set explicitly rather than relying on the CMake default, because a shared
# SMLib crossing a DLL boundary must agree with its consumer on the CRT.
# Dynamic CRT matches the upstream Premake setting staticruntime "Off".
if (POLICY CMP0091)
  cmake_policy (SET CMP0091 NEW)
endif()
set (CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

set (SMLIB_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/source/SMLib")

# --------------------------------------------------------------------------------
# Options
# --------------------------------------------------------------------------------

set (SMLIB_BUILD_SHARED ON CACHE BOOL
     "Build SMLib as a shared library. Shared matches the upstream Premake target; \
a static SMLib additionally requires validating its TBB scalable-allocator and \
CRT linkage against every consumer.")

set (SMLIB_FATAL_WARNINGS OFF CACHE BOOL
     "Treat compiler warnings as errors, as the upstream Premake build does.")

set (SMLIB_INSTALL_TBB_RUNTIME ON CACHE BOOL
     "Copy the TBB runtime DLLs into the installed bin directory. Only applies \
when SMLIB_USE_TBB is ON.")

set (SMLIB_USE_TBB OFF CACHE BOOL
     "Define SM_USE_TBB and link oneTBB. Default OFF matches the upstream Premake \
build, which never defines SM_USE_TBB or SM_USE_TBB_SCALABLE, so every TBB code \
path in SMLib is compiled out and SMLib.dll has no TBB runtime dependency.")

set (SMLIB_TBB_DIR "" CACHE PATH
     "TBB CMake package directory. Empty means search the standard prefixes.")

set (SMLIB_BUILD_HISTORY_TEST OFF CACHE BOOL
     "Build SmHistoryTest, a native executable that exercises the \
SmModelingHistorySink extension against the kernel it collects from. Off by \
default because it tests the extension rather than shipping with the SDK, and \
because it links the kernel directly and so has to be rebuilt whenever the \
kernel is. Requires SM_HISTORY_VERSION to be defined in inc/SmConfig.h.")

# --------------------------------------------------------------------------------
# Dependency: oneTBB (optional, off by default)
#
# All TBB use in SMLib sits behind SM_USE_TBB (tbb::parallel_for / task_arena in
# SmBrep.cpp, SmTess.cpp, SmTopologyIntersector.cpp) or SM_USE_TBB_SCALABLE
# (SmMemory.cpp, NL_Util.cpp). Neither macro is defined by premake5.lua,
# premake5-libraries.lua or SmConfig.h, so the shipped kernel is single-threaded
# on those paths and allocates through the plain CRT heap.
#
# SM_USE_TBB_SCALABLE is deliberately not offered here: it overrides global
# operator new/delete inside SMLib and reroutes smos_Malloc to TBB's scalable
# allocator, which changes the heap backing objects whose lifetime crosses the
# DLL boundary into a consumer. Enabling it needs its own allocator audit.
# --------------------------------------------------------------------------------

if (SMLIB_USE_TBB)
  if (SMLIB_TBB_DIR)
    find_package (TBB REQUIRED CONFIG HINTS "${SMLIB_TBB_DIR}" NO_DEFAULT_PATH)
  else()
    find_package (TBB REQUIRED CONFIG)
  endif()

  if (NOT TARGET TBB::tbb)
    message (FATAL_ERROR
      "SMLIB_USE_TBB is ON but the TBB package found at '${TBB_DIR}' does not \
provide the TBB::tbb imported target.")
  endif()
endif()

# --------------------------------------------------------------------------------
# Sources
# --------------------------------------------------------------------------------

file (GLOB SMLIB_SOURCES CONFIGURE_DEPENDS "${SMLIB_ROOT}/src/*.cpp")
file (GLOB SMLIB_HEADERS CONFIGURE_DEPENDS "${SMLIB_ROOT}/inc/*.h")

if (NOT SMLIB_SOURCES)
  message (FATAL_ERROR "No SMLib sources found under '${SMLIB_ROOT}/src'.")
endif()

list (LENGTH SMLIB_SOURCES SMLIB_SOURCE_COUNT)
message (STATUS "SMLib: ${SMLIB_SOURCE_COUNT} translation units from ${SMLIB_ROOT}/src")

if (SMLIB_BUILD_SHARED)
  add_library (SMLib SHARED ${SMLIB_SOURCES} ${SMLIB_HEADERS})
else()
  add_library (SMLib STATIC ${SMLIB_SOURCES} ${SMLIB_HEADERS})
endif()

add_library (SMLib::SMLib ALIAS SMLib)

set_target_properties (SMLib PROPERTIES
  VERSION   ${PROJECT_VERSION}
  SOVERSION ${PROJECT_VERSION_MAJOR}
  OUTPUT_NAME "SMLib"
  CXX_STANDARD 17
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF
  POSITION_INDEPENDENT_CODE ON)

target_include_directories (SMLib
  PUBLIC
    $<BUILD_INTERFACE:${SMLIB_ROOT}/inc>
    $<INSTALL_INTERFACE:include/SMLib>)

# SMLib's headers include each other unprefixed (#include <SmTypes.h>), so the
# installed headers live in include/SMLib and that is the directory advertised
# above. Keeping the two consistent avoids the include/include-SMLib mismatch.

# --------------------------------------------------------------------------------
# Compile definitions
#
# SM_USE_EXCEPTIONS is enabled by SmConfig.h only when _DEBUG is not defined, so
# the Release and Debug kernels report memory errors differently. That is
# upstream behavior and is reproduced rather than normalized here.
# --------------------------------------------------------------------------------

target_compile_definitions (SMLib PRIVATE NOMINMAX)

# SmConfig.h turns SM_DEBUG_CODE on automatically whenever _DEBUG is defined, and
# SM_DEBUG_CODE changes layout: SmCacheMgr gains an s_pCacheStack pointer and two
# SmGlobalCacheSize members. A consumer that compiles these headers in a debug
# configuration against a release-built kernel would therefore disagree with the
# DLL about sizeof and member offsets.
#
# This build is an SDK for a third-party consumer, not upstream's own debug
# workflow, so the ABI is pinned: one SM_DEBUG_CODE state for every
# configuration. A Debug build of this SDK then differs from Release only in
# optimization and debug info. The definitions a consumer must compile with to
# match are exported through SMLibSDKInfo.cmake.
set (SMLIB_ABI_CONSUMER_DEFINES "SM_NO_DEBUG_CODE")

if (WIN32)
  # Upstream's Windows recipe defines NL_DEBUG_CODE for the SMLib project in
  # every configuration. It only gates the NL_ASSERT macro, but matching it keeps
  # header-inline code identical between the kernel and a consumer.
  list (APPEND SMLIB_ABI_CONSUMER_DEFINES "NL_DEBUG_CODE")

  if (SMLIB_BUILD_SHARED)
    # SmTypes.h keys the dllexport/dllimport choice off SM_IMPORT_DLL, which this
    # build leaves undefined so that SM_EXPORT stays dllexport here and becomes
    # dllimport only in a consumer. SMLIB_EXPORTS is not read by any header; it
    # is defined so that the shared/static distinction is explicit at build level.
    target_compile_definitions (SMLib PRIVATE SMLIB_EXPORTS)
  else()
    target_compile_definitions (SMLib PRIVATE SMLIB_STATIC)
  endif()
endif()

target_compile_definitions (SMLib PRIVATE ${SMLIB_ABI_CONSUMER_DEFINES})

# --------------------------------------------------------------------------------
# Character width
#
# SmTypes.h defines TCHAR as wchar_t when _UNICODE is defined and as char
# otherwise. That choice is not cosmetic: SmObject::Dump takes a const TCHAR* and
# is virtual, so its decorated name and the meaning of its vtable slot both depend
# on the width, and smos_WriteBuffer is exported in only one width. A consumer
# compiling these headers with the opposite width cannot link, and would misread
# the vtable if it somehow did.
#
# Upstream's Windows recipe defines neither _UNICODE nor UNICODE for SMLib, so a
# stock SDK is narrow. The consumer here is OCCT, which defines UNICODE and
# _UNICODE globally on Windows, so a narrow SDK would disagree with every OCCT
# translation unit that includes SmTypes.h and force each consumer to undefine
# the macros OCCT just set. Defaulting the SDK to the wide character set makes the
# two match outright: TCHAR is wchar_t on both sides, SmObject::Dump and
# smos_WriteBuffer carry the same decorated names, and no consumer needs a
# width-fixup trick. The narrow recipe is still available for a consumer that
# reproduces upstream's recipe, by configuring with -DSMLIB_UNICODE=OFF.
# --------------------------------------------------------------------------------

option (SMLIB_UNICODE "Build SMLib with the wide (wchar_t) TCHAR character set instead of narrow char" ON)

if (SMLIB_UNICODE)
  set (_smlib_unicode_defines "UNICODE" "_UNICODE")
  set (_smlib_unicode_options)
else()
  set (_smlib_unicode_defines)
  # A compile definition cannot remove one, so the narrow width is enforced with
  # explicit undefines. Undoing a macro that was never defined is harmless, so
  # this is applied unconditionally rather than only where it is needed.
  if (MSVC)
    set (_smlib_unicode_options "/U_UNICODE" "/UUNICODE")
  else()
    set (_smlib_unicode_options "-U_UNICODE" "-UUNICODE")
  endif()
endif()

target_compile_definitions (SMLib PRIVATE ${_smlib_unicode_defines})
target_compile_options     (SMLib PRIVATE ${_smlib_unicode_options})

# A consumer that links the exported target has to compile SMLib's headers with
# the same ABI macros, and against a shared kernel it has to see SM_EXPORT as
# dllimport rather than dllexport. Both are interface properties so that they
# travel with SMLib::SMLib instead of having to be rediscovered by hand.
set (_smlib_interface_defines ${SMLIB_ABI_CONSUMER_DEFINES} ${_smlib_unicode_defines})
if (WIN32 AND SMLIB_BUILD_SHARED)
  list (APPEND _smlib_interface_defines "SM_IMPORT_DLL")
endif()
set_target_properties (SMLib PROPERTIES
  INTERFACE_COMPILE_DEFINITIONS "${_smlib_interface_defines}"
  INTERFACE_COMPILE_OPTIONS     "${_smlib_unicode_options}")
unset (_smlib_interface_defines)
unset (_smlib_unicode_defines)
# Kept for SMLibSDKInfo.cmake below: a consumer that links the raw library rather
# than SMLib::SMLib sees no interface properties and needs the flags from there.
set (_smlib_sdk_unicode_options_record "${_smlib_unicode_options}")
unset (_smlib_unicode_options)

# Matches SM_GRAPHICS_CALLBACKS=1 in the upstream release filter. The draw
# callbacks default to null, so this only keeps the dispatch compiled in.
target_compile_definitions (SMLib PRIVATE SM_GRAPHICS_CALLBACKS=1)

if (SMLIB_USE_TBB)
  target_compile_definitions (SMLib PRIVATE
    SM_USE_TBB
    TBB_SUPPRESS_DEPRECATED_MESSAGES
    $<$<CONFIG:Debug>:TBB_USE_DEBUG=1>
    $<$<NOT:$<CONFIG:Debug>>:TBB_USE_DEBUG=0>)
endif()

if (MSVC)
  target_compile_options (SMLib PRIVATE /utf-8 /bigobj /wd4244 /wd4305 /wd4267)
  if (SMLIB_FATAL_WARNINGS)
    target_compile_options (SMLib PRIVATE /W4 /WX)
  else()
    target_compile_options (SMLib PRIVATE /W3)
  endif()
  target_precompile_headers (SMLib PRIVATE "${SMLIB_ROOT}/inc/StdAfx.h")
else()
  target_compile_options (SMLib PRIVATE -Wall -Wno-unused-parameter)
  if (SMLIB_FATAL_WARNINGS)
    target_compile_options (SMLib PRIVATE -Werror)
  endif()
endif()

# --------------------------------------------------------------------------------
# Linkage
# --------------------------------------------------------------------------------

if (SMLIB_USE_TBB)
  # tbbmalloc is intentionally not linked: SM_USE_TBB_SCALABLE stays off, so
  # nothing references the scalable allocator.
  target_link_libraries (SMLib PRIVATE TBB::tbb)
endif()

# --------------------------------------------------------------------------------
# Install and export
# --------------------------------------------------------------------------------

include (GNUInstallDirs)
include (CMakePackageConfigHelpers)

set (SMLIB_INSTALL_CMAKE_DIR "${CMAKE_INSTALL_LIBDIR}/cmake/SMLib")

# One prefix holds every configuration, separated by directory the way OCCT
# separates its own binaries: bin/lib for Release, bind/libd for Debug, bini/libi
# for RelWithDebInfo. The file name stays SMLib in all of them, so a consumer
# selects the configuration by directory rather than by a name postfix.
#
# This is only safe because the ABI is pinned above: every configuration has the
# same class layout, so one shared include/SMLib and one package describe them
# all. MinSizeRel shares the Release directories, matching OCCT's own convention.
#
# The suffix is a generator expression rather than one install call per
# configuration: a target may appear only once in an export set, and this single
# call is what gives the imported target IMPORTED_LOCATION_DEBUG and its siblings.
set (SMLIB_INSTALL_DIR_SUFFIX "$<$<CONFIG:Debug>:d>$<$<CONFIG:RelWithDebInfo>:i>")

install (TARGETS SMLib
         EXPORT SMLibTargets
         RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}${SMLIB_INSTALL_DIR_SUFFIX}"
         LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}${SMLIB_INSTALL_DIR_SUFFIX}"
         ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}${SMLIB_INSTALL_DIR_SUFFIX}")

install (DIRECTORY "${SMLIB_ROOT}/inc/"
         DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/SMLib"
         FILES_MATCHING PATTERN "*.h")

install (FILES "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE"
         DESTINATION "${CMAKE_INSTALL_DOCDIR}")
install (FILES "${CMAKE_CURRENT_SOURCE_DIR}/THIRD_PARTY_NOTICES.md"
         DESTINATION "${CMAKE_INSTALL_DOCDIR}")

install (EXPORT SMLibTargets
         NAMESPACE SMLib::
         DESTINATION "${SMLIB_INSTALL_CMAKE_DIR}")

# The exported SMLib target links TBB privately, so a consumer importing it does
# not need TBB's package to be present. A shared SMLib built with SMLIB_USE_TBB
# does need TBB's runtime DLL next to it, so stage it into the bin directory of
# each configuration. With SMLIB_USE_TBB off there is no TBB runtime closure to
# ship.
if (SMLIB_USE_TBB AND SMLIB_INSTALL_TBB_RUNTIME AND WIN32)
  # $<TARGET_FILE:...> rather than the LOCATION property: LOCATION is not
  # configuration-aware and resolves to whichever TBB configuration was listed
  # first, which would stage the debug TBB runtime into a Release install.
  install (FILES "$<TARGET_FILE:TBB::tbb>"
           DESTINATION "${CMAKE_INSTALL_BINDIR}${SMLIB_INSTALL_DIR_SUFFIX}")
endif()

write_basic_package_version_file (
  "${CMAKE_CURRENT_BINARY_DIR}/SMLibConfigVersion.cmake"
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion)

configure_package_config_file (
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake/SMLibConfig.cmake.in"
  "${CMAKE_CURRENT_BINARY_DIR}/SMLibConfig.cmake"
  INSTALL_DESTINATION "${SMLIB_INSTALL_CMAKE_DIR}")

install (FILES "${CMAKE_CURRENT_BINARY_DIR}/SMLibConfig.cmake"
               "${CMAKE_CURRENT_BINARY_DIR}/SMLibConfigVersion.cmake"
         DESTINATION "${SMLIB_INSTALL_CMAKE_DIR}")

# --------------------------------------------------------------------------------
# Record the exact configuration this SDK was produced with, so that a consumer
# can validate ABI compatibility instead of assuming it.
# --------------------------------------------------------------------------------

set (SMLIB_SDK_CXX_STANDARD 17)
set (SMLIB_SDK_VERSION_STRING "10.0.0")

# --------------------------------------------------------------------------------
# The modeling-history extension
#
# SM_HISTORY_VERSION in inc/SmConfig.h is what a consumer tests with #ifdef to
# tell a history-capable kernel from an unpatched one reporting the same
# SM_VERSION_NUMBER. Read out of the header rather than written down here, so
# that the recorded value cannot drift from the one this SDK was actually built
# with -- a drift in either direction is the exact failure the macro exists to
# prevent.
# --------------------------------------------------------------------------------

set (SMLIB_SDK_HISTORY_VERSION 0)
file (STRINGS "${SMLIB_ROOT}/inc/SmConfig.h" _smlib_history_line
      REGEX "^[ \t]*#define[ \t]+SM_HISTORY_VERSION[ \t]+[0-9]+")
if (_smlib_history_line)
  string (REGEX REPLACE "^[ \t]*#define[ \t]+SM_HISTORY_VERSION[ \t]+([0-9]+).*$" "\\1"
          SMLIB_SDK_HISTORY_VERSION "${_smlib_history_line}")
endif()
unset (_smlib_history_line)
message (STATUS "SMLib: SM_HISTORY_VERSION ${SMLIB_SDK_HISTORY_VERSION}")

# Provenance is read from the checkout rather than written down, because a
# recorded constant silently goes stale on the next commit. The dirty flag is
# what makes an SDK built from uncommitted local edits distinguishable from one
# built from the recorded revision.
set (SMLIB_SDK_GIT_COMMIT "unknown")
set (SMLIB_SDK_GIT_DIRTY  "unknown")
find_package (Git QUIET)
if (GIT_FOUND)
  execute_process (COMMAND "${GIT_EXECUTABLE}" rev-parse HEAD
                   WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                   OUTPUT_VARIABLE _smlib_git_commit
                   OUTPUT_STRIP_TRAILING_WHITESPACE
                   ERROR_QUIET RESULT_VARIABLE _smlib_git_rc)
  if (_smlib_git_rc EQUAL 0)
    set (SMLIB_SDK_GIT_COMMIT "${_smlib_git_commit}")
  endif()

  execute_process (COMMAND "${GIT_EXECUTABLE}" status --porcelain
                   WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
                   OUTPUT_VARIABLE _smlib_git_status
                   OUTPUT_STRIP_TRAILING_WHITESPACE
                   ERROR_QUIET RESULT_VARIABLE _smlib_git_rc)
  if (_smlib_git_rc EQUAL 0)
    if (_smlib_git_status)
      set (SMLIB_SDK_GIT_DIRTY "yes")
    else()
      set (SMLIB_SDK_GIT_DIRTY "no")
    endif()
  endif()

  unset (_smlib_git_commit)
  unset (_smlib_git_status)
  unset (_smlib_git_rc)
endif()

if (SMLIB_USE_TBB)
  set (SMLIB_SDK_TBB_DIR_RECORD    "${TBB_DIR}")
  set (SMLIB_SDK_TBB_VERSION_RECORD "${TBB_VERSION}")
else()
  set (SMLIB_SDK_TBB_DIR_RECORD    "not used")
  set (SMLIB_SDK_TBB_VERSION_RECORD "not used")
endif()

file (WRITE "${CMAKE_CURRENT_BINARY_DIR}/SMLibSDKInfo.cmake"
"# Generated by the standalone SMLib CMake build. Records the configuration the
# SDK was compiled with; consumers should compare these against their own.
set (SMLIB_SDK_VERSION        \"${PROJECT_VERSION}\")
set (SMLIB_SDK_GIT_COMMIT     \"${SMLIB_SDK_GIT_COMMIT}\")
set (SMLIB_SDK_GIT_DIRTY      \"${SMLIB_SDK_GIT_DIRTY}\")
set (SMLIB_SDK_CXX_STANDARD   ${SMLIB_SDK_CXX_STANDARD})
set (SMLIB_SDK_BUILD_SHARED   ${SMLIB_BUILD_SHARED})
set (SMLIB_SDK_MSVC_RUNTIME   \"${CMAKE_MSVC_RUNTIME_LIBRARY}\")
set (SMLIB_SDK_GENERATOR      \"${CMAKE_GENERATOR}\")
set (SMLIB_SDK_COMPILER_ID    \"${CMAKE_CXX_COMPILER_ID}\")
set (SMLIB_SDK_COMPILER_VER   \"${CMAKE_CXX_COMPILER_VERSION}\")
set (SMLIB_SDK_USE_TBB        ${SMLIB_USE_TBB})
set (SMLIB_SDK_TBB_DIR        \"${SMLIB_SDK_TBB_DIR_RECORD}\")
set (SMLIB_SDK_TBB_VERSION    \"${SMLIB_SDK_TBB_VERSION_RECORD}\")
# SM_USE_TBB_SCALABLE is never defined by this build, so smos_Malloc/smos_Free
# use the plain CRT heap and global operator new/delete are not overridden. A
# consumer may therefore delete an SMLib object from its own module as long as
# both share the same dynamic CRT recorded above.
set (SMLIB_SDK_ALLOCATOR      \"crt\")
# Macros a consumer must compile SMLib's headers with to get the same ABI as
# this SDK. Recorded as well as exported on the target, because a build system
# that links the raw library instead of SMLib::SMLib sees no interface
# properties at all.
set (SMLIB_SDK_CONSUMER_DEFINES \"${SMLIB_ABI_CONSUMER_DEFINES}\")
# The width of TCHAR in SmTypes.h, which is wchar_t when _UNICODE is defined and
# char otherwise. It changes the decorated name of the virtual SmObject::Dump and
# of the exported smos_WriteBuffer, so a consumer must match it. Recorded as a
# flag rather than a definition because the narrow width has to be enforced by
# undefining whatever the consumer's own build system set.
set (SMLIB_SDK_UNICODE          ${SMLIB_UNICODE})
set (SMLIB_SDK_UNICODE_OPTIONS  \"${_smlib_sdk_unicode_options_record}\")
# The modeling-history extension this SDK carries, 0 when it carries none. A
# consumer should still gate on the SM_HISTORY_VERSION macro at compile time;
# this is the record of what was actually built, for a build system that has to
# decide before compiling anything.
set (SMLIB_SDK_HISTORY_VERSION  ${SMLIB_SDK_HISTORY_VERSION})
")

install (FILES "${CMAKE_CURRENT_BINARY_DIR}/SMLibSDKInfo.cmake"
         DESTINATION "${SMLIB_INSTALL_CMAKE_DIR}")

# --------------------------------------------------------------------------------
# Native test of the modeling-history extension
#
# Separate from the library and off by default. It is not part of the SDK, and
# the two places it might otherwise have lived are both wrong: the Premake tests
# under tests/ need the SM_API layer this build does not produce, and a consumer
# of the SDK cannot see a bridge ID at all, since the whole point of consuming
# SMLib through a facade is that the facade hides it.
# --------------------------------------------------------------------------------

if (SMLIB_BUILD_HISTORY_TEST)
  if (SMLIB_SDK_HISTORY_VERSION EQUAL 0)
    message (FATAL_ERROR
      "SMLIB_BUILD_HISTORY_TEST is ON but inc/SmConfig.h does not define \
SM_HISTORY_VERSION, so this checkout has no SmModelingHistorySink to test.")
  endif()

  add_executable (SmHistoryTest "${SMLIB_ROOT}/history_test/SmHistoryTest.cpp")

  # Linked through the alias so the test compiles the headers the way an
  # external consumer does -- SM_IMPORT_DLL, the pinned ABI definitions and the
  # narrow TCHAR options all arrive as interface properties rather than being
  # restated here, where they could disagree with the kernel.
  target_link_libraries (SmHistoryTest PRIVATE SMLib::SMLib)

  set_target_properties (SmHistoryTest PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF)

  if (MSVC)
    target_compile_options (SmHistoryTest PRIVATE /utf-8 /W3 /EHsc)
  endif()

  add_dependencies (SmHistoryTest SMLib)
endif()

# --------------------------------------------------------------------------------
# A fillet diagnostic driver
#
# Separate from the library and off by default, for the same reason as the history
# test. It runs one fillet on a body it builds itself or reads from a file, which
# tells a kernel refusal or crash apart from anything the caller did to the body.
# The switches are documented in the driver's own header.
#
# Nothing from tests/prog_test is built, and the driver does not call into it. It
# cannot: prog_test.cpp wants _build/generated/SmGitBranch.h and smAdvancedTest.cpp
# wants machineBrep.h, neither of which is in a source checkout, and since Release
# 2.0.0 the test sources also call prog_test_accumulate_status, which is defined
# only in prog_test.cpp. Compiling any of them without it does not link.
# --------------------------------------------------------------------------------

option (SMLIB_BUILD_SETBACK_TEST
  "Build SmSetBackTest, a fillet diagnostic driver. \
Off by default; it links the kernel directly and so has to be rebuilt whenever \
the kernel is." OFF)

if (SMLIB_BUILD_SETBACK_TEST)
  add_executable (SmSetBackTest
    "${SMLIB_ROOT}/setback_test/SmSetBackTest.cpp")

  # Linked through the alias so the test compiles the headers the way an external
  # consumer does, with the same pinned ABI definitions as the kernel.
  target_link_libraries (SmSetBackTest PRIVATE SMLib::SMLib)

  set_target_properties (SmSetBackTest PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF)

  if (MSVC)
    target_compile_options (SmSetBackTest PRIVATE /utf-8 /W3 /EHsc /bigobj)
    target_compile_definitions (SmSetBackTest PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()

  add_dependencies (SmSetBackTest SMLib)
endif()
