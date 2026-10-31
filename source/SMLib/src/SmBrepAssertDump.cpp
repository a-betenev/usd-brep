// SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

/*******************************************************************//**
* FILE NAME --- SmBrepAssertDump.cpp
* PURPOSE: Implementation of sm_FormatBrepAssertReports, the additive
*          diagnostic export declared in SmBrepAssertDump.h.
**********************************************************************/

#include "StdAfx.h"

#include <SmBrep.h>
#include <SmAssertArray.h>
#include <SmBrepAssertDump.h>

ULONG sm_FormatBrepAssertReports (SmBrep *          pBrep,
                                  SmAssertTestLevel eLevel,
                                  char *            pBuffer,
                                  ULONG             nBufferSize)
{
  if (pBuffer != NULL && nBufferSize > 0)
    { pBuffer[0] = '\0'; }

  if (pBrep == NULL || pBuffer == NULL || nBufferSize == 0)
    { return 0; }

  // Collect the failed checks. Inside the kernel the SmAssertArray accessor is
  // the exported instantiation, so indexing it here does not collide the way it
  // would in a consumer toolkit.
  SmAssertArray aList;
  pBrep->AssertValid (&aList, eLevel, SM_WALK, NULL);

  const ULONG nReports = aList.GetSize();
  ULONG       nUsed    = 0;

  for (ULONG ii = 0; ii < nReports; ii++)
    {
      SmAssertReport * pReport = aList[ii];
      if (pReport == NULL)
        { continue; }

      TCHAR szMsg[SM_TBLOCK_SIZE];
      szMsg[0] = _T('\0');
      pReport->FormatLogMessage (szMsg, SM_TBLOCK_SIZE);

      // FormatLogMessage writes build-width TCHARs, which are wchar_t when the SDK
      // is built wide (SMLIB_UNICODE ON, the default). smos_FromTChar narrows them
      // to UTF-8 for the caller's char buffer. Copying the TCHARs byte-wise instead
      // would stop at the first zero high-byte of each wide character and keep only
      // its first byte, truncating every report to a single character.
      const std::string sMsg = smos_FromTChar (szMsg);
      for (size_t cc = 0; cc < sMsg.size () && nUsed + 1 < nBufferSize; cc++)
        { pBuffer[nUsed++] = sMsg[cc]; }

      if (nUsed + 1 < nBufferSize)
        { pBuffer[nUsed++] = '\n'; }
    }

  pBuffer[nUsed] = '\0';
  return nReports;
}
