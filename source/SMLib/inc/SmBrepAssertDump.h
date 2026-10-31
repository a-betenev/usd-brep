// SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

/*******************************************************************//**
* FILE NAME --- SmBrepAssertDump.h
* PURPOSE: Additive diagnostic export that formats the individual failed
*          checks of SmBrep::AssertValid into a caller-supplied buffer.
**********************************************************************/

#ifndef _SmBrepAssertDump_h_
#define _SmBrepAssertDump_h_

#include <SmTypes.h>

class SmBrep;

// Run SmBrep::AssertValid at the given level, walking the whole topology graph,
// and write a one-line-per-failed-check report into pBuffer (narrow chars,
// NUL-terminated, truncated to nBufferSize). Returns the number of failed
// reports written, which is 0 when the body is valid.
//
// This lives inside SMLib rather than in a consumer because reading the results
// back means indexing an SmAssertArray, whose SmTArray<SmAssertReport*>
// operator[] SMLib.dll explicitly instantiates and exports; a consumer toolkit
// that indexed it would define the same accessor and collide with the exported
// one at link time. Inside the kernel the accessor is the exported one, so the
// reports can be read and formatted without that collision.
SM_EXPORT ULONG sm_FormatBrepAssertReports (SmBrep *            pBrep,
                                            SmAssertTestLevel   eLevel,
                                            char *              pBuffer,
                                            ULONG               nBufferSize);

#endif // _SmBrepAssertDump_h_
