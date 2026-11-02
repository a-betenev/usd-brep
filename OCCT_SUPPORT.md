# OCCT support in this fork

This branch adds what a third-party C++ project needs in order to build against
the SMLib kernel and use it as a modeling backend. Everything here is additive:
no existing entry point or call signature changes, and a build that defines none
of the new switches behaves as upstream does.

The consumer these were written for is OCCT's optional `TKSMLib` toolkit, which
converts `TopoDS_Shape` to and from `SmBrep`, and runs offset and fillet on the
kernel. Nothing in this branch depends on OCCT.

The rationale for each piece lives next to the piece, because that is where it
stays true. This file only says where to look.

## Building and installing the kernel

| What | Where it is | Where it is explained |
| --- | --- | --- |
| Standalone CMake build of the `SMLib` Premake target | `CMakeLists.txt`, `cmake/SMLibConfig.cmake.in` | the file header of `CMakeLists.txt`: why not Premake, what is in scope, the compile recipe, and each deliberate deviation from upstream |
| TCHAR width as a build option | `SMLIB_UNICODE` in `CMakeLists.txt` | the comment above that option: the width is an ABI choice, not a cosmetic one |
| One install directory per configuration | the `install(TARGETS ...)` call and `SMLIB_INSTALL_DIR_SUFFIX` | the comment above the suffix: why a generator expression and not one call per configuration |
| ABI macros and provenance carried to the consumer | the `SMLib::SMLib` export and `SMLibSDKInfo.cmake` | the comments in the install section, and `cmake/SMLibConfig.cmake.in` |

## Consuming a prebuilt kernel

| What | Where it is | Where it is explained |
| --- | --- | --- |
| dllimport for a consumer, opt-in | `SM_IMPORT_DLL` in `source/SMLib/inc/SmTypes.h` | the comment above the `#if defined(SM_IMPORT_DLL)` block |
| Class templates left undecorated under it | `SM_EXPORT_TEMPLATE_TYPE` in `source/SMLib/inc/SmTypes.h` | the comment on that macro: why a template needs no import decoration, and why this is not the existing `SM_EXPORT_TEMPLATE` |

## Reading back validity checks

| What | Where it is | Where it is explained |
| --- | --- | --- |
| `sm_FormatBrepAssertReports` | `source/SMLib/inc/SmBrepAssertDump.h`, `source/SMLib/src/SmBrepAssertDump.cpp` | the file header of `SmBrepAssertDump.h`: why the read-back has to live inside the kernel, and how the message is narrowed |

## Recovering the history of a modeling operation

| What | Where it is | Where it is explained |
| --- | --- | --- |
| The collector, its two record kinds and how they compose | `source/SMLib/inc/SmModelingHistorySink.h`, `source/SMLib/src/SmModelingHistorySink.cpp` | the file header of `SmModelingHistorySink.h`: why `SmTrackTopologyChanges` is not enough, transport versus origin records, `ResolveForward`, and how the sink installs |
| Which notifications are recorded and which are skipped | the `Execute()` switch in `SmModelingHistorySink.cpp` | the file header of `SmModelingHistorySink.cpp`, and the comment at each skipped case |
| Identity across destruction and address reuse | `IdOf()`, `IdFor()` and `FirstIdOf()` | the comments on those three methods: which caller wants which answer, and why |
| Capability detection | `SM_HISTORY_VERSION` in `source/SMLib/inc/SmConfig.h` | the comment above the `#define`: why this is not `SM_VERSION_NUMBER`, and what each value means |
| Producer hooks that record where a face came from | `SmOffsetExecutive`, `SmFilletExecutive` | the comment on `SmModelingHistorySink::GetInstalled()`, and the comment at each hook site |
| The native test | `source/SMLib/history_test/SmHistoryTest.cpp`, built by `SMLIB_BUILD_HISTORY_TEST` | the comments in the test, including why the address-reuse case is written to be repeatable |
