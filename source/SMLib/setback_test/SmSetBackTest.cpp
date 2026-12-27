// SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

// Runs one fillet, on a body this driver builds or reads. Off by default; see
// SMLIB_BUILD_SETBACK_TEST in the top-level CMakeLists.txt.
//
// The fillet is the one the SDK's own regression case 303 runs: every edge of a
// 10x10x10 box at radius 1, with a set-back distance on every corner. The case
// itself is not reachable from here, because tests/prog_test does not link
// outside the SDK's own pipeline, so the sequence is written out in this driver.
//
// --file runs it on a body read from a named file, and --createbox runs it on a
// box built by SmPrimitiveCreation::CreateBox, so a body written by the OCCT
// bridge can be compared with both the SDK's test box and the SDK's own analytic
// primitive.
//
// --bound calls AdjustSTEPInterval on every line with the interval its edge carries.
// That keeps the line's scale, so where the analytic domain is shorter than the edge
// interval it moves the geometry away from the vertices and the body stops being
// valid. --rescale sets each line's scale to 1 and its analytic domain to the Nurb
// interval, which traces the same points and leaves the body valid. Both print the
// canonical data and report validity again, because after either the body that gets
// filleted is not the body that was built.
//
// --cone and --revol build a body with the SDK's own constructors from a recipe on
// the command line, so a case whose input OCCT builds on the fly can be run here
// without the OCCT bridge anywhere in the input path. That is the point: a refusal
// reproduced this way is the kernel's, and a fillet that succeeds this way says the
// body the bridge handed over was not the body OCCT built. --write saves the input
// body before it is filleted, which lets DRAW read the same model back with
// smlibread and compare it with the OCCT original. --boundsurf umin,vmin,umax,vmax
// rebuilds every cone as the finite frustum the OCCT bridge builds and narrows it
// to that analytic box, which the file format does not carry, so a body that
// fillets as read can be filleted again as the bridge hands it over.
//
// Edges to fillet are named either by number with --edges, or by a point they pass
// through with --edgeat. The point form is the one that matters across the two
// builds, because this driver and OCCT number the edges of the same body
// differently and the OCCT test names its edges by number.

#include <SmSmlibAll.h>
#include <SmBrepAssertDump.h>
#include <SmFilletExecutive.h>
#include <SmFilletStandardSolver.h>
#include <SmLine.h>
#include <SmPlane.h>
#include <SmCone.h>
#include <SmPrimitiveCreation.h>
#include <SmModelingHistorySink.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cmath>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <dbghelp.h>
#pragma comment(lib, "dbghelp.lib")

// A crash in the kernel otherwise leaves only a fault address. Walking the
// faulting context with the Debug PDBs names the function and line, which is what
// tells one null-pointer read from another.
static LONG WINAPI reportCrash (EXCEPTION_POINTERS* theInfo)
{
  const EXCEPTION_RECORD& aRec = *theInfo->ExceptionRecord;
  const bool anAccess = aRec.ExceptionCode == EXCEPTION_ACCESS_VIOLATION;
  printf ("\nCRASH: exception 0x%08lX at %p", aRec.ExceptionCode, aRec.ExceptionAddress);
  if (anAccess)
  {
    printf (", %s of address %p",
            aRec.ExceptionInformation[0] == 0 ? "READ" : "WRITE",
            reinterpret_cast<void*> (aRec.ExceptionInformation[1]));
  }
  printf ("\n");
  const CONTEXT& aRegs = *theInfo->ContextRecord;
  printf ("  rip=%p rsp=%p rbp=%p\n", (void*)aRegs.Rip, (void*)aRegs.Rsp, (void*)aRegs.Rbp);
  printf ("  rax=%p rbx=%p rcx=%p rdx=%p\n",
          (void*)aRegs.Rax, (void*)aRegs.Rbx, (void*)aRegs.Rcx, (void*)aRegs.Rdx);
  printf ("  rsi=%p rdi=%p r8=%p r9=%p r10=%p r11=%p\n",
          (void*)aRegs.Rsi, (void*)aRegs.Rdi, (void*)aRegs.R8,
          (void*)aRegs.R9, (void*)aRegs.R10, (void*)aRegs.R11);
  printf ("  code:");
  for (int anI = 0; anI < 16; ++anI) { printf (" %02X", ((const unsigned char*)aRegs.Rip)[anI]); }
  printf ("\n");
  fflush (stdout);

  HANDLE aProcess = GetCurrentProcess();
  SymSetOptions (SYMOPT_LOAD_LINES | SYMOPT_UNDNAME | SYMOPT_DEFERRED_LOADS);
  if (!SymInitialize (aProcess, NULL, TRUE))
  {
    printf ("  SymInitialize failed, error %lu\n", GetLastError());
    return EXCEPTION_EXECUTE_HANDLER;
  }

  CONTEXT aCtx = *theInfo->ContextRecord;
  STACKFRAME64 aFrame;
  memset (&aFrame, 0, sizeof (aFrame));
  aFrame.AddrPC.Offset    = aCtx.Rip;
  aFrame.AddrPC.Mode      = AddrModeFlat;
  aFrame.AddrFrame.Offset = aCtx.Rbp;
  aFrame.AddrFrame.Mode   = AddrModeFlat;
  aFrame.AddrStack.Offset = aCtx.Rsp;
  aFrame.AddrStack.Mode   = AddrModeFlat;

  for (int anI = 0; anI < 40; ++anI)
  {
    if (!StackWalk64 (IMAGE_FILE_MACHINE_AMD64, aProcess, GetCurrentThread(),
                      &aFrame, &aCtx, NULL, SymFunctionTableAccess64,
                      SymGetModuleBase64, NULL)
     || aFrame.AddrPC.Offset == 0)
    {
      break;
    }
    char aBuf[sizeof (SYMBOL_INFO) + 512];
    memset (aBuf, 0, sizeof (aBuf));
    SYMBOL_INFO* aSym = reinterpret_cast<SYMBOL_INFO*> (aBuf);
    aSym->SizeOfStruct = sizeof (SYMBOL_INFO);
    aSym->MaxNameLen   = 500;
    DWORD64 aDisp = 0;
    if (!SymFromAddr (aProcess, aFrame.AddrPC.Offset, &aDisp, aSym))
    {
      printf ("  #%02d %p (no symbol)\n", anI, reinterpret_cast<void*> (aFrame.AddrPC.Offset));
      continue;
    }
    IMAGEHLP_LINE64 aLine;
    memset (&aLine, 0, sizeof (aLine));
    aLine.SizeOfStruct = sizeof (aLine);
    DWORD aLineDisp = 0;
    if (SymGetLineFromAddr64 (aProcess, aFrame.AddrPC.Offset, &aLineDisp, &aLine))
    {
      printf ("  #%02d %s + 0x%llx  [%s:%lu]\n", anI, aSym->Name,
              static_cast<unsigned long long> (aDisp), aLine.FileName, aLine.LineNumber);
    }
    else
    {
      printf ("  #%02d %s + 0x%llx\n", anI, aSym->Name,
              static_cast<unsigned long long> (aDisp));
    }
    fflush (stdout);
  }
  SymCleanup (aProcess);
  fflush (stdout);
  return EXCEPTION_EXECUTE_HANDLER;
}
#endif

// Defined below. The body has to be judged before anything here changes it.
static void reportValidity (const char* theLabel, SmBrep* theBrep);

// The setup of case 303, on a body of our choosing. The brep is not owned here.
// theBoundLines and theRescale each rewrite every line before filleting; the file
// header says what each one does to the geometry.
static int filletAllEdges (const SmContext& crContext, SmBrep* theBrep, double theSetBack,
                           bool theBoundLines, bool theRescale)
{
  reportValidity ("input", theBrep);

  SmTArray<SmEdge*> anEdges;
  theBrep->GetEdges (anEdges);
  printf ("Body has %lu edges\n", static_cast<unsigned long> (anEdges.GetSize()));

  // Tally every face and edge, not just the first: the stored type code in an old
  // format file is not necessarily the class the reader builds.
  SmTArray<SmFace*> aFaces;
  theBrep->GetFaces (aFaces);
  printf ("Faces %lu:", static_cast<unsigned long> (aFaces.GetSize()));
  for (ULONG anI = 0; anI < aFaces.GetSize(); ++anI)
  {
    printf (" %ls", aFaces[anI]->GetSurface()->GetTypeString());
  }
  printf ("\n");
  printf ("Edges %lu:", static_cast<unsigned long> (anEdges.GetSize()));
  for (ULONG anI = 0; anI < anEdges.GetSize(); ++anI)
  {
    printf (" %ls", anEdges[anI]->GetCurve()->GetTypeString());
  }
  printf ("\n");

  // The reader turns a planar B-spline into an SmPlane, so two bodies can hold the
  // same class and still differ in frame and domain. Print both.
  for (ULONG anI = 0; anI < aFaces.GetSize(); ++anI)
  {
    const SmPlane* aPlane = dynamic_cast<const SmPlane*> (aFaces[anI]->GetSurface());
    if (aPlane == NULL)
    {
      continue;
    }
    const SmAxis2Placement& aPos = aPlane->GetPosition();
    const SmPoint3d anO = aPos.GetOrigin();
    const SmVector3d anX = aPos.GetXAxis();
    const SmVector3d anY = aPos.GetYAxis();
    const SmVector2d aScale = aPlane->GetUVScale();
    const SmExtent2d aDom = aPlane->GetSTEPUVDomain();
    printf ("  face %lu: O(%g %g %g) X(%g %g %g) Y(%g %g %g) scale(%g %g) U[%g %g] V[%g %g]\n",
            static_cast<unsigned long> (anI),
            anO.x, anO.y, anO.z, anX.x, anX.y, anX.z, anY.x, anY.y, anY.z,
            aScale.x, aScale.y, aDom.GetUMin(), aDom.GetUMax(), aDom.GetVMin(), aDom.GetVMax());
  }

  // A line holds two intervals. GetNaturalInterval reports the Nurb's, and
  // AdjustSTEPInterval compares against the analytic one, so the two have to be
  // printed together: a body can hold different values in them, and SmLine's header
  // says a bounded line holds the same value in both.
  for (ULONG anI = 0; anI < anEdges.GetSize(); ++anI)
  {
    SmLine* aLine = dynamic_cast<SmLine*> (anEdges[anI]->GetCurve());
    if (aLine == NULL)
    {
      continue;
    }
    const SmExtent1d aNurb = aLine->GetNaturalInterval();
    const SmExtent1d aStep = aLine->GetSTEPInterval();
    printf ("  edge %lu: line nurb interval [%g %g], analytic domain [%g %g]\n",
            static_cast<unsigned long> (anI),
            aNurb.GetMin(), aNurb.GetMax(), aStep.GetMin(), aStep.GetMax());

    // The canonical data says which of the two intervals the geometry follows. The
    // edge's own vertices say where the ends have to fall.
    const SmPoint3d  aPnt   = aLine->GetLinePoint();
    const SmVector3d aVec   = aLine->GetLineVector();
    const double     aScale = aLine->GetLineScale();
    printf ("    line P(%g %g %g) V(%g %g %g) scale %g\n",
            aPnt.x, aPnt.y, aPnt.z, aVec.x, aVec.y, aVec.z, aScale);
    for (int anEnd = 0; anEnd < 2; ++anEnd)
    {
      const double    aS = anEnd ? aStep.GetMax() : aStep.GetMin();
      const SmVertex* aV = anEnd ? anEdges[anI]->GetEndVertex() : anEdges[anI]->GetStartVertex();
      printf ("    analytic at %g: (%g %g %g)", aS,
              aPnt.x + aS * aVec.x * aScale, aPnt.y + aS * aVec.y * aScale,
              aPnt.z + aS * aVec.z * aScale);
      if (aV != NULL)
      {
        const SmPoint3d aVp = aV->GetPoint();
        printf (", edge %s vertex (%g %g %g)", anEnd ? "end" : "start", aVp.x, aVp.y, aVp.z);
      }
      printf ("\n");
    }
    if (theBoundLines)
    {
      const SmStatus aStatus = aLine->AdjustSTEPInterval (anEdges[anI]->GetInterval());
      const SmExtent1d anAfter = aLine->GetNaturalInterval();
      printf ("    bounded to [%g %g], status %d, nurb interval now [%g %g]\n",
              anEdges[anI]->GetInterval().GetMin(), anEdges[anI]->GetInterval().GetMax(),
              static_cast<int> (aStatus), anAfter.GetMin(), anAfter.GetMax());

      // AdjustSTEPInterval keeps the scale, so what the line traces changes with the
      // domain. Print the canonical data again to show where the ends now fall.
      const SmPoint3d  aPntNow   = aLine->GetLinePoint();
      const SmVector3d aVecNow   = aLine->GetLineVector();
      const double     aScaleNow = aLine->GetLineScale();
      const SmExtent1d aStepNow  = aLine->GetSTEPInterval();
      printf ("    after: scale %g, analytic domain [%g %g], analytic at min (%g %g %g),"
              " at max (%g %g %g)\n",
              aScaleNow, aStepNow.GetMin(), aStepNow.GetMax(),
              aPntNow.x + aStepNow.GetMin() * aVecNow.x * aScaleNow,
              aPntNow.y + aStepNow.GetMin() * aVecNow.y * aScaleNow,
              aPntNow.z + aStepNow.GetMin() * aVecNow.z * aScaleNow,
              aPntNow.x + aStepNow.GetMax() * aVecNow.x * aScaleNow,
              aPntNow.y + aStepNow.GetMax() * aVecNow.y * aScaleNow,
              aPntNow.z + aStepNow.GetMax() * aVecNow.z * aScaleNow);
    }
    else if (theRescale)
    {
      // P + s*V*scale over [a,b] traces the same points as P + s'*V over
      // [a*scale, b*scale], so this leaves the geometry alone and makes the analytic
      // domain equal the Nurb interval.
      aLine->SetLineScale (1.0);
      aLine->SetAnalyticDomain (SmExtent1d (aStep.GetMin() * aScale, aStep.GetMax() * aScale));
      const SmExtent1d aStepNow = aLine->GetSTEPInterval();
      printf ("    rescaled: scale 1, analytic domain [%g %g]\n",
              aStepNow.GetMin(), aStepNow.GetMax());
    }
  }

  if (theBoundLines || theRescale)
  {
    // Both rewrite every line, so the body that gets filleted is not the one judged
    // above.
    reportValidity (theBoundLines ? "after bounding" : "after rescaling", theBrep);
  }

  SmTArray<SmEdgeuse*> anEus;
  theBrep->GetEdgeuses (anEus);
  ULONG aWithPcurve = 0;
  for (ULONG anI = 0; anI < anEus.GetSize(); ++anI)
  {
    if (anEus[anI]->GetUVTrimCurvePointer() != NULL)
    {
      ++aWithPcurve;
    }
  }
  printf ("Edgeuses %lu, with a p-curve %lu\n", static_cast<unsigned long> (anEus.GetSize()),
          static_cast<unsigned long> (aWithPcurve));

  SmCircularCrossSectionFSG aFsg (FALSE, SM_ZONE_TOL_3D);
  SmMakeSurfaceBlendSIH aSih (1.0);
  SmFilletExecutive anExec (crContext, theBrep);
  anExec.SetSelfIntersectionHandler (&aSih);

  ULONG aLoaded = 0;
  for (ULONG anI = 0; anI < anEdges.GetSize(); ++anI)
  {
    SmEdgeuse* anEu = anEdges[anI]->GetBlendEdgeuse();
    if (anEu == NULL)
    {
      continue;
    }
    SmConstantRadiusFS* aFs = new (crContext) SmConstantRadiusFS (
      crContext, SM_ZONE_TOL_3D, 30.0 * SM_PI / 180.0, 2.0 * SM_PI / 180.0, 1.0, anEu);
    aFs->SetFilletSurfaceGenerator (&aFsg);
    anExec.LoadFilletSolver (aFs);
    ++aLoaded;
  }
  printf ("Loaded %lu solvers\n", static_cast<unsigned long> (aLoaded));

  SmStatus aStatus = anExec.CreateFilletCorners();
  if (aStatus != SM_SUCCESS)
  {
    printf ("CreateFilletCorners returned %d\n", static_cast<int> (aStatus));
    return 1;
  }

  SmTArray<SmFilletCorner*>& aCorners = anExec.GetFilletCorners();
  for (ULONG anI = 0; anI < aCorners.GetSize(); ++anI)
  {
    aCorners[anI]->SetSetBackDist (theSetBack);
  }
  printf ("Set back %g on %lu corners\n", theSetBack,
          static_cast<unsigned long> (aCorners.GetSize()));

  aStatus = anExec.DoFilleting();
  printf ("DoFilleting returned %d\n", static_cast<int> (aStatus));
  if (aStatus != SM_SUCCESS)
  {
    printf ("Kernel error code: %d\n", static_cast<int> (anExec.GetFilletErrorInfo()->GetErrorCode()));
    return 1;
  }

  anEdges.ReSet();
  theBrep->GetEdges (anEdges);
  printf ("RESULT: %lu edges, expected 168, %s\n",
          static_cast<unsigned long> (anEdges.GetSize()),
          anEdges.GetSize() == 168 ? "MATCHES" : "DIFFERS");
  return 0;
}

// The kernel's own verdict on a body, at every test level, with the failed checks
// spelled out. This is the same walk SmBrep::AssertValid makes and the same reader
// the bridge's diagnostic uses, so a body can be judged here without going through
// the OCCT export at all.
static void reportValidity (const char* theLabel, SmBrep* theBrep)
{
  const SmAssertTestLevel aLevels[] = { SM_LEVEL_0, SM_LEVEL_1, SM_LEVEL_2 };
  for (int anI = 0; anI < 3; ++anI)
  {
    const SmBoolean aValid = theBrep->AssertValid (NULL, aLevels[anI], SM_WALK);
    printf ("VALIDITY %s level %d: %s\n", theLabel, anI, aValid ? "valid" : "INVALID");
    if (!aValid)
    {
      char aDetail[16384];
      aDetail[0] = '\0';
      const ULONG aNbFailed = sm_FormatBrepAssertReports (theBrep, aLevels[anI], aDetail,
                                                          sizeof (aDetail));
      printf ("  %lu failed checks:\n%s", static_cast<unsigned long> (aNbFailed), aDetail);
    }
  }
}

// Whether a vertex loop really marks a pole. The vertex is dropped onto the face's
// surface and both iso-lines through the drop are walked across the whole domain:
// a pole is an iso-line that stays at the vertex's point, so a loop whose point the
// surface does not collapse to is not a pole whatever the kernel calls it.
static void probeVertexLoop (SmFace* theFace, SmVertex* theVertex)
{
  SmSurface* aSurface = theFace->GetSurface();
  if (aSurface == NULL)
  {
    return;
  }
  const SmPoint3d  aPnt    = theVertex->GetPoint();
  const SmExtent2d aDomain = aSurface->GetNaturalUVDomain();
  SmBoolean aSuccess = FALSE, aMulti = FALSE;
  SmPoint2d aUV;
  double    aGap = 0.0;
  const SmStatus aStatus =
    aSurface->DropPoint (aPnt, aDomain, NULL, aSuccess, aUV, aGap, aMulti);
  printf ("      drop: status %d, success %d, gap %.6g, uv (%.6g, %.6g), domain (%.6g..%.6g, %.6g..%.6g)\n",
          static_cast<int> (aStatus), static_cast<int> (aSuccess), aGap, aUV.x, aUV.y,
          aDomain.GetMin().x, aDomain.GetMax().x, aDomain.GetMin().y, aDomain.GetMax().y);
  if (!aSuccess)
  {
    return;
  }
  for (int anAxis = 0; anAxis < 2; ++anAxis)
  {
    const double aLow  = anAxis == 0 ? aDomain.GetMin().x : aDomain.GetMin().y;
    const double aHigh = anAxis == 0 ? aDomain.GetMax().x : aDomain.GetMax().y;
    double aMaxDev = 0.0;
    for (int anI = 0; anI <= 40; ++anI)
    {
      const double aT = aLow + (aHigh - aLow) * anI / 40.0;
      const SmPoint2d aSample = anAxis == 0 ? SmPoint2d (aT, aUV.y) : SmPoint2d (aUV.x, aT);
      SmPoint3d aQ;
      if (aSurface->EvaluatePoint (aSample, aQ) != SM_SUCCESS)
      {
        continue;
      }
      const double aDx = aQ[0] - aPnt[0], aDy = aQ[1] - aPnt[1], aDz = aQ[2] - aPnt[2];
      const double aDev = sqrt (aDx * aDx + aDy * aDy + aDz * aDz);
      if (aDev > aMaxDev)
      {
        aMaxDev = aDev;
      }
    }
    printf ("      iso-line %s through the drop: greatest distance from the vertex %.6g\n",
            anAxis == 0 ? "u" : "v", aMaxDev);
  }
}

// The native topology the export path reads: which region is a void, how many
// shells bound each, and for every face whether each of its loops is an edge loop
// or a vertex loop and whether the vertex a vertex loop names is one the face's
// own edges end at. That last is the placement the bridge refuses when it fails.
static void reportStructure (const char* theLabel, SmBrep* theBrep)
{
  printf ("STRUCTURE %s\n", theLabel);
  SmTArray<SmRegion*> aRegions;
  theBrep->GetRegions (aRegions);
  for (ULONG anI = 0; anI < aRegions.GetSize(); ++anI)
  {
    SmTArray<SmShell*> aShells;
    aRegions[anI]->GetShells (aShells);
    printf ("  region %lu: void=%d, %lu shells\n", static_cast<unsigned long> (anI),
            static_cast<int> (aRegions[anI]->IsVoid()),
            static_cast<unsigned long> (aShells.GetSize()));
    for (ULONG aJ = 0; aJ < aShells.GetSize(); ++aJ)
    {
      SmTArray<SmFaceuse*> aFus;
      aShells[aJ]->GetFaceuses (aFus);
      printf ("    shell %lu: %lu faceuses\n", static_cast<unsigned long> (aJ),
              static_cast<unsigned long> (aFus.GetSize()));
    }
  }

  SmTArray<SmFace*> aFaces;
  theBrep->GetFaces (aFaces);

  // Which faces each shell holds, by their index in the face list, so an unsewn
  // fillet face can be named rather than inferred from a count.
  for (ULONG anI = 0; anI < aRegions.GetSize(); ++anI)
  {
    SmTArray<SmShell*> aShells;
    aRegions[anI]->GetShells (aShells);
    for (ULONG aJ = 0; aJ < aShells.GetSize(); ++aJ)
    {
      SmTArray<SmFaceuse*> aFus;
      aShells[aJ]->GetFaceuses (aFus);
      printf ("  region %lu shell %lu holds faces:", static_cast<unsigned long> (anI),
              static_cast<unsigned long> (aJ));
      for (ULONG aK = 0; aK < aFus.GetSize(); ++aK)
      {
        SmFace* aFace = aFus[aK]->GetFace();
        ULONG anIndex = 0;
        const SmBoolean aFound = aFaces.FindElement (aFace, anIndex);
        printf (" %lu", aFound ? static_cast<unsigned long> (anIndex + 1) : 0UL);
      }
      printf ("\n");
    }
  }

  for (ULONG anI = 0; anI < aFaces.GetSize(); ++anI)
  {
    SmTArray<SmLoop*> aLoops;
    aFaces[anI]->GetLoops (aLoops);

    // The vertices the face's edge loops end at, which is where a degenerate edge
    // standing for a pole can be put.
    SmTArray<SmVertex*> aReached;
    for (ULONG aJ = 0; aJ < aLoops.GetSize(); ++aJ)
    {
      SmTArray<SmEdgeuse*> aEus;
      aLoops[aJ]->GetEdgeuses (aEus);
      for (ULONG aK = 0; aK < aEus.GetSize(); ++aK)
      {
        SmEdge* anEdge = aEus[aK]->GetEdge();
        if (anEdge == NULL)
        {
          continue;
        }
        SmVertex* aStart = anEdge->GetStartVertex();
        SmVertex* anEnd  = anEdge->GetEndVertex();
        if (aStart != NULL && !aReached.IsIn (aStart)) { aReached.Add (aStart); }
        if (anEnd  != NULL && !aReached.IsIn (anEnd))  { aReached.Add (anEnd); }
      }
    }

    printf ("  face %lu: %lu loops, %lu reached vertices, surface %ls\n",
            static_cast<unsigned long> (anI), static_cast<unsigned long> (aLoops.GetSize()),
            static_cast<unsigned long> (aReached.GetSize()),
            aFaces[anI]->GetSurface() ? aFaces[anI]->GetSurface()->GetTypeString() : L"?");
    for (ULONG aJ = 0; aJ < aLoops.GetSize(); ++aJ)
    {
      SmTArray<SmEdgeuse*>   aEus;
      SmTArray<SmVertexuse*> aVus;
      aLoops[aJ]->GetEdgeuses (aEus);
      aLoops[aJ]->GetVertexuses (aVus);
      printf ("    loop %lu: %lu edgeuses, %lu vertexuses%s\n",
              static_cast<unsigned long> (aJ), static_cast<unsigned long> (aEus.GetSize()),
              static_cast<unsigned long> (aVus.GetSize()),
              aLoops[aJ]->IsOuterLoop() ? " (outer)" : "");
      for (ULONG aK = 0; aK < aVus.GetSize(); ++aK)
      {
        SmVertex* aVertex = aVus[aK]->GetVertex();
        if (aVertex == NULL)
        {
          continue;
        }
        const SmPoint3d aPnt = aVertex->GetPoint();
        printf ("      vertexuse at (%.6g, %.6g, %.6g) reached by an edge of this face: %s\n",
                aPnt[0], aPnt[1], aPnt[2], aReached.IsIn (aVertex) ? "YES" : "NO");
        probeVertexLoop (aFaces[anI], aVertex);
      }
    }
  }
}

// The adapter's own path: SetFilletParameters, global merge, DoFillet, StitchAndOrient.
// The toggles exist to find which of those steps a bad result comes from.
//---------------------------------------------------------------------------
// Building a body here, with the SDK's own constructors, instead of reading one
// the OCCT bridge wrote. The whole point is that the bridge is then nowhere in the
// input path: a refusal reproduced on such a body is the kernel's own, and a fillet
// that succeeds on it says the body the bridge handed over was not the body OCCT
// built.
//---------------------------------------------------------------------------

//! A fillet target: a 1-based edge number, or a point the edge has to pass through.
struct EdgePick
{
  ULONG  Index;      //!< 1-based into GetEdges; 0 when the edge is picked by point
  double Point[3];   //!< read only when Index is 0
  double Radius;
};

//! Where an edge can be recognised: its two vertices and the middle of its curve.
//! The middle is what tells two circular edges of the same radius apart, since a
//! closed edge has one vertex used twice.
struct EdgeProbe
{
  bool      HasStart = false;
  bool      HasMid   = false;
  bool      HasEnd   = false;
  SmPoint3d Start;
  SmPoint3d Mid;
  SmPoint3d End;
};

static double distanceBetween (const SmPoint3d& theFirst, const SmPoint3d& theSecond)
{
  const double aX = theFirst.x - theSecond.x;
  const double aY = theFirst.y - theSecond.y;
  const double aZ = theFirst.z - theSecond.z;
  return sqrt (aX * aX + aY * aY + aZ * aZ);
}

static EdgeProbe probeEdge (SmEdge* theEdge)
{
  EdgeProbe aProbe;
  SmVertex* aStart = theEdge->GetStartVertex();
  SmVertex* anEnd  = theEdge->GetEndVertex();
  if (aStart != NULL) { aProbe.Start = aStart->GetPoint(); aProbe.HasStart = true; }
  if (anEnd  != NULL) { aProbe.End   = anEnd->GetPoint();  aProbe.HasEnd   = true; }

  SmCurve* aCurve = theEdge->GetCurve();
  if (aCurve != NULL)
  {
    SmPoint3d aMid;
    if (aCurve->EvaluatePoint (theEdge->GetInterval().GetMid(), aMid) == SM_SUCCESS)
    {
      aProbe.Mid = aMid;
      aProbe.HasMid = true;
    }
  }
  return aProbe;
}

static void printProbe (const EdgeProbe& theProbe)
{
  if (theProbe.HasStart)
  {
    printf (" start (%.10g, %.10g, %.10g)", theProbe.Start.x, theProbe.Start.y, theProbe.Start.z);
  }
  if (theProbe.HasMid)
  {
    printf (" mid (%.10g, %.10g, %.10g)", theProbe.Mid.x, theProbe.Mid.y, theProbe.Mid.z);
  }
  if (theProbe.HasEnd)
  {
    printf (" end (%.10g, %.10g, %.10g)", theProbe.End.x, theProbe.End.y, theProbe.End.z);
  }
  if (!theProbe.HasStart && !theProbe.HasMid && !theProbe.HasEnd)
  {
    printf (" (no vertex and no curve)");
  }
}

static bool probeHolds (const EdgeProbe& theProbe, const SmPoint3d& thePoint, double theTolerance)
{
  return (theProbe.HasStart && distanceBetween (theProbe.Start, thePoint) <= theTolerance)
      || (theProbe.HasMid   && distanceBetween (theProbe.Mid,   thePoint) <= theTolerance)
      || (theProbe.HasEnd   && distanceBetween (theProbe.End,   thePoint) <= theTolerance);
}

//! The edge table, printed the same way for every body so that the edges OCCT
//! numbered can be matched up with the edges here by where they are.
static void reportEdges (const SmTArray<SmEdge*>& theEdges)
{
  printf ("Body has %lu edges\n", static_cast<unsigned long> (theEdges.GetSize()));
  for (ULONG anI = 0; anI < theEdges.GetSize(); ++anI)
  {
    printf ("  edge %lu:", static_cast<unsigned long> (anI + 1));
    printProbe (probeEdge (theEdges[anI]));
    printf ("\n");
  }
}

static void addIndexPicks (std::vector<EdgePick>& thePicks, const char* theSpec)
{
  const char* aCursor = theSpec;
  while (*aCursor != '\0')
  {
    EdgePick aPick;
    aPick.Index    = static_cast<ULONG> (atoi (aCursor));
    aPick.Point[0] = aPick.Point[1] = aPick.Point[2] = 0.0;
    const char* aColon = strchr (aCursor, ':');
    aPick.Radius = (aColon != NULL) ? atof (aColon + 1) : 1.0;
    thePicks.push_back (aPick);

    const char* aComma = strchr (aCursor, ',');
    if (aComma == NULL) { break; }
    aCursor = aComma + 1;
  }
}

static bool addPointPick (std::vector<EdgePick>& thePicks, const char* theSpec)
{
  EdgePick aPick;
  aPick.Index = 0;
  aPick.Radius = 1.0;
  // "x,y,z" leaves the radius at 1; "x,y,z:radius" sets it.
  if (sscanf (theSpec, "%lf,%lf,%lf:%lf",
              &aPick.Point[0], &aPick.Point[1], &aPick.Point[2], &aPick.Radius) < 3)
  {
    printf ("cannot read a point from '%s', wanted x,y,z[:radius]\n", theSpec);
    return false;
  }
  thePicks.push_back (aPick);
  return true;
}

static bool parseProfile (const char* theSpec, std::vector<SmPoint3d>& thePoints)
{
  const char* aCursor = theSpec;
  while (*aCursor != '\0')
  {
    double aX = 0.0;
    double aY = 0.0;
    double aZ = 0.0;
    if (sscanf (aCursor, "%lf,%lf,%lf", &aX, &aY, &aZ) != 3)
    {
      printf ("cannot read a profile point from '%s', wanted x,y,z\n", aCursor);
      return false;
    }
    thePoints.push_back (SmPoint3d (aX, aY, aZ));

    const char* aSemi = strchr (aCursor, ';');
    if (aSemi == NULL) { break; }
    aCursor = aSemi + 1;
  }
  if (thePoints.size() < 2)
  {
    printf ("a profile needs at least two points, got %lu\n",
            static_cast<unsigned long> (thePoints.size()));
    return false;
  }
  return true;
}

static SmBrep* buildCone (const SmContext& crContext, double theHeight, double theBaseRadius,
                          double theTopRadius, double theStartDeg, double theEndDeg)
{
  SmBrep* aBrep = new (crContext) SmBrep();
  SmPrimitiveCreation aPc (aBrep->GetInfiniteRegion());
  const SmStatus aStatus = aPc.CreateCone (theHeight, theBaseRadius, theTopRadius,
                                           theStartDeg, theEndDeg, SmAxis2Placement());
  if (aStatus != SM_SUCCESS)
  {
    printf ("CreateCone returned %d\n", static_cast<int> (aStatus));
    delete aBrep;
    return NULL;
  }
  return aBrep;
}

// The bridge never hands the kernel the cone OCCT described. A cone crosses into
// SMLib with an unbounded analytic V domain that does not contain the face's own
// box, so the bridge rebuilds the frustum the face covers with the finite
// SmCone::CreateCanonical and only then narrows the domain to that box
// (BRepSMLib_ConvertGeom::BoundSurfaceDomain). None of that survives a write: the
// file records the canonical infinite cone and its generator line, so a body read
// back here carries the unbounded cone and fillets, while the body the bridge
// fillets carries the frustum and does not. --boundsurf rebuilds the frustum on a
// body that has none, which tells the two apart without the bridge in the path.
//
// The box is given on the command line rather than measured here, because the
// bridge takes it from OCCT in analytic parameters and the only box a face carries
// natively is the [0,1] one its NURB trims span, which bounds nothing.
static void boundCones (const SmContext& crContext, SmBrep* theBrep, const SmExtent2d& crBox)
{
  SmTArray<SmFace*> aFaces;
  theBrep->GetFaces (aFaces);
  for (ULONG anI = 0; anI < aFaces.GetSize(); ++anI)
  {
    SmFace*    aFace    = aFaces[anI];
    SmSurface* aSurface = aFace->GetSurface();
    if (aSurface == NULL || !aSurface->IsKindOf (SmCone_TYPE))
    {
      continue;
    }

    SmCone*          anInfinite = static_cast<SmCone*> (aSurface);
    SmAxis2Placement aPlacement;
    double           aRadius  = 0.0;
    double           aSemiDeg = 0.0;
    if (crBox.GetVMin() < 0.0
     || anInfinite->GetCanonical (aPlacement, aRadius, aSemiDeg) != SM_SUCCESS)
    {
      printf ("  face %lu: cone left unbounded, the bridge's own gate refuses this box\n",
              static_cast<unsigned long> (anI));
      continue;
    }

    const double aBotRadius = anInfinite->GetRadius (0.0);
    const double aTopRadius = anInfinite->GetRadius (crBox.GetVMax());
    SmCone*      aFrustum   = NULL;
    const SmStatus aMade = SmCone::CreateCanonical (crContext, aPlacement,
                                                    aBotRadius < 0.0 ? 0.0 : aBotRadius,
                                                    aTopRadius < 0.0 ? 0.0 : aTopRadius,
                                                    crBox.GetVMax(), aFrustum);
    if (aMade != SM_SUCCESS || aFrustum == NULL)
    {
      printf ("  face %lu: CreateCanonical returned %d\n",
              static_cast<unsigned long> (anI), static_cast<int> (aMade));
      continue;
    }
    if (aFrustum->AdjustSTEPUVDomain (crBox) != SM_SUCCESS)
    {
      printf ("  face %lu: the frustum refused to narrow to the box\n",
              static_cast<unsigned long> (anI));
      delete aFrustum;
      continue;
    }

    // The frustum is not the infinite cone's parameterization, so the trims that lay
    // on the one do not lie on the other. The bridge converts OCCT's p-curves against
    // the frustum; here they are re-derived from the 3D curves, which lands them on
    // it the same way and leaves the tolerances alone, as the bridge's call does.
    const SmBoolean anWasEditing = theBrep->m_bEditingEnabled;
    theBrep->m_bEditingEnabled   = TRUE;
    // The infinite cone goes on the brep's deleted-surface list rather than being
    // freed here: the validity walk that follows ray-fires the body and still reads
    // the surface it replaced, so freeing it faults on a pointer the brep has not
    // dropped yet.
    const SmStatus aReplaced = theBrep->ReplaceSurface (aFace, aFrustum, TRUE, NULL, FALSE);
    double aGap = 0.0;
    SmStatus aTrims = SM_ERR;
    if (aReplaced == SM_SUCCESS)
    {
      aTrims = aFace->CreateUVTrimCurves (FALSE, NULL, NULL, aGap, aGap, aGap, aGap, aGap, aGap);
    }
    theBrep->m_bEditingEnabled = anWasEditing;
    printf ("  face %lu: cone rebuilt as a frustum, bot %g top %g height %g, "
            "box U[%g %g] V[%g %g], replace %d trims %d\n",
            static_cast<unsigned long> (anI), aBotRadius, aTopRadius, crBox.GetVMax(),
            crBox.GetUMin(), crBox.GetUMax(), crBox.GetVMin(), crBox.GetVMax(),
            static_cast<int> (aReplaced), static_cast<int> (aTrims));
  }
}

static SmBrep* buildRevolve (const SmContext& crContext, const std::vector<SmPoint3d>& theProfile,
                             const SmPoint3d& theAxisPoint, const SmVector3d& theAxisDir,
                             double theAngleDeg)
{
  SmBrep* aBrep = new (crContext) SmBrep();
  SmPrimitiveCreation aPc (aBrep->GetInfiniteRegion());

  SmTArray<SmCurve*> aCurves;
  for (size_t anI = 0; anI + 1 < theProfile.size(); ++anI)
  {
    aCurves.Add (new (crContext) SmLine (theProfile[anI], theProfile[anI + 1], 3, &crContext));
  }

  // The curves are consumed: the sweep owns them through the edges it makes.
  const SmStatus aStatus =
    aPc.CreateRotationalSweep (aCurves, theAxisPoint, theAxisDir, theAngleDeg, 1, TRUE, TRUE);
  if (aStatus != SM_SUCCESS)
  {
    printf ("CreateRotationalSweep returned %d\n", static_cast<int> (aStatus));
    delete aBrep;
    return NULL;
  }
  return aBrep;
}

// The OCCT bridge calls SmFace::CreateUVTrimCurves on every face of the body it built
// and only then writes it. A file carries the curves that call produced but not
// whatever else it left on the faces, so a body read back is not quite the body the
// bridge hands the fillet. Recreating the trims here puts the two back in step.
static void recreateUvTrims (SmBrep* theBrep)
{
  SmTArray<SmFace*> aFaces;
  theBrep->GetFaces (aFaces);
  for (ULONG anI = 0; anI < aFaces.GetSize(); ++anI)
  {
    double aGap = 0.0;
    const SmStatus aTrims = aFaces[anI]->CreateUVTrimCurves (FALSE, NULL, NULL,
                                                             aGap, aGap, aGap, aGap, aGap, aGap);
    printf ("  face %lu: UV trims recreated, status %d\n",
            static_cast<unsigned long> (anI + 1), static_cast<int> (aTrims));
  }
}

static int filletAdapterPath (const SmContext& crContext, SmBrep* theBrep,
                              bool theGlobal, bool theStitch, const char* theDump,
                              const std::vector<EdgePick>& thePicks, bool theHistory,
                              bool theListOnly, const char* theWrite, const char* theBoundBox,
                              bool theUvTrims)
{
  reportValidity ("input", theBrep);

  SmTArray<SmEdge*> anAllEdges;
  theBrep->GetEdges (anAllEdges);
  reportEdges (anAllEdges);

  if (theWrite != NULL)
  {
    TCHAR aWide[SM_TBLOCK_SIZE];
    aWide[0] = _T('\0');
    for (int anI = 0; anI < SM_TBLOCK_SIZE - 1 && theWrite[anI] != '\0'; ++anI)
    {
      aWide[anI] = static_cast<TCHAR> (theWrite[anI]);
      aWide[anI + 1] = _T('\0');
    }
    printf ("input written to '%s', status %d\n", theWrite,
            static_cast<int> (theBrep->WriteToFile (aWide, SM_ASCII)));
  }

  if (theListOnly)
  {
    return 0;
  }

  // With no picks at all, every edge is filleted at radius 1, which is what the
  // set-back measurements want.
  SmTArray<SmEdge*> aEdges;
  SmTArray<double> aRadii;
  SmTArray<SmFilletSurfaceGeneratorType> aXSec;
  SmTArray<SmFilletSolverType> aSolvers;
  if (thePicks.empty())
  {
    for (ULONG anI = 0; anI < anAllEdges.GetSize(); ++anI)
    {
      aEdges.Add (anAllEdges[anI]);
      aRadii.Add (1.0);
      aXSec.Add (SM_FSG_CIRCULAR);
      aSolvers.Add (SM_FS_CONST_RADIUS);
    }
  }
  for (size_t aPick = 0; aPick < thePicks.size(); ++aPick)
  {
    const EdgePick& aWanted = thePicks[aPick];
    if (aWanted.Index != 0)
    {
      if (aWanted.Index > anAllEdges.GetSize())
      {
        printf ("edge index %lu out of range, the body has %lu\n",
                static_cast<unsigned long> (aWanted.Index),
                static_cast<unsigned long> (anAllEdges.GetSize()));
        return 1;
      }
      aEdges.Add (anAllEdges[aWanted.Index - 1]);
      printf ("selected edge %lu at radius %.6g\n",
              static_cast<unsigned long> (aWanted.Index), aWanted.Radius);
    }
    else
    {
      // By point, because the same body built here and built by OCCT numbers its
      // edges differently and the OCCT test names them by number. A pick that
      // matches no edge, or more than one, is reported rather than guessed at.
      const SmPoint3d aTarget (aWanted.Point[0], aWanted.Point[1], aWanted.Point[2]);
      ULONG aFound = 0;
      SmEdge* aMatch = NULL;
      for (ULONG anI = 0; anI < anAllEdges.GetSize(); ++anI)
      {
        if (probeHolds (probeEdge (anAllEdges[anI]), aTarget, 1.0e-6))
        {
          ++aFound;
          aMatch = anAllEdges[anI];
          printf ("point (%.10g, %.10g, %.10g) is on edge %lu\n",
                  aTarget.x, aTarget.y, aTarget.z, static_cast<unsigned long> (anI + 1));
        }
      }
      if (aFound != 1)
      {
        printf ("point (%.10g, %.10g, %.10g) matched %lu edges, wanted exactly one\n",
                aTarget.x, aTarget.y, aTarget.z, static_cast<unsigned long> (aFound));
        return 1;
      }
      aEdges.Add (aMatch);
    }
    aRadii.Add (aWanted.Radius);
    aXSec.Add (SM_FSG_CIRCULAR);
    aSolvers.Add (SM_FS_CONST_RADIUS);
  }
  printf ("filleting %lu edges\n", static_cast<unsigned long> (aEdges.GetSize()));

  if (theBoundBox != NULL)
  {
    double aU0 = 0.0;
    double aV0 = 0.0;
    double aU1 = 0.0;
    double aV1 = 0.0;
    if (sscanf (theBoundBox, "%lf,%lf,%lf,%lf", &aU0, &aV0, &aU1, &aV1) != 4)
    {
      printf ("cannot read a box from '%s', wanted umin,vmin,umax,vmax\n", theBoundBox);
      return 1;
    }
    boundCones (crContext, theBrep, SmExtent2d (aU0, aV0, aU1, aV1));
    reportValidity ("after bounding the cones", theBrep);
  }

  if (theUvTrims)
  {
    recreateUvTrims (theBrep);
    reportValidity ("after recreating the UV trims", theBrep);
  }

  SmFilletExecutive anExec (crContext, theBrep);
  SmModelingHistorySink aSink;
  if (theHistory)
  {
    aSink.Start (crContext);
    anExec.SetHistorySink (&aSink);
    printf ("history sink installed\n");
  }
  SmStatus aStatus = anExec.SetFilletParameters (theBrep, aEdges, aXSec, aSolvers, aRadii,
                                                 NULL, -1.0, -1.0, -1.0, -1.0, 1, 1.0);
  printf ("SetFilletParameters returned %d\n", static_cast<int> (aStatus));
  if (aStatus != SM_SUCCESS)
  {
    return 1;
  }
  anExec.SetDoGlobalMerge (theGlobal ? TRUE : FALSE);
  printf ("global merge %s, stitch %s\n", theGlobal ? "on" : "off", theStitch ? "on" : "off");

  aStatus = anExec.DoFillet();
  if (theHistory) { aSink.Stop(); }
  printf ("DoFillet returned %d\n", static_cast<int> (aStatus));
  if (aStatus != SM_SUCCESS)
  {
    SmFilletErrorInfo* anInfo = anExec.GetFilletErrorInfo();
    printf ("Kernel error code: %d\n", static_cast<int> (anInfo->GetErrorCode()));
    // The kernel's own account of the refusal, which is what the OCCT bridge puts
    // in its report, so the two can be compared word for word.
    printf ("Kernel comment: %ls\n", anInfo->m_cComment);
    printf ("Kernel entity : %ls\n", anInfo->m_cEntityName);
    if (anInfo->m_pFilletedVertex != NULL)
    {
      const SmPoint3d aPoint = anInfo->m_pFilletedVertex->GetPoint();
      printf ("Kernel vertex : (%.10g, %.10g, %.10g), corner type %d\n",
              aPoint.x, aPoint.y, aPoint.z, static_cast<int> (anInfo->m_eCornerType));
    }
    return 1;
  }
  reportValidity ("after DoFillet", theBrep);
  if (theStitch)
  {
    theBrep->StitchAndOrient();
    reportValidity ("after StitchAndOrient", theBrep);
  }

  SmTArray<SmRegion*> aRegions;
  SmTArray<SmShell*> aShells;
  SmTArray<SmFace*> aFaces;
  theBrep->GetRegions (aRegions);
  theBrep->GetShells (aShells);
  theBrep->GetFaces (aFaces);
  aEdges.ReSet();
  theBrep->GetEdges (aEdges);
  printf ("RESULT: %lu regions, %lu shells, %lu faces, %lu edges\n",
          static_cast<unsigned long> (aRegions.GetSize()),
          static_cast<unsigned long> (aShells.GetSize()),
          static_cast<unsigned long> (aFaces.GetSize()),
          static_cast<unsigned long> (aEdges.GetSize()));
  for (ULONG anI = 0; anI < aShells.GetSize(); ++anI)
  {
    SmTArray<SmFaceuse*> aFus;
    aShells[anI]->GetFaceuses (aFus);
    printf ("  shell %lu: %lu faceuses\n", static_cast<unsigned long> (anI),
            static_cast<unsigned long> (aFus.GetSize()));
  }

  reportStructure ("result", theBrep);

  if (theDump != NULL)
  {
    TCHAR aWide[SM_TBLOCK_SIZE];
    aWide[0] = _T('\0');
    for (int anI = 0; anI < SM_TBLOCK_SIZE - 1 && theDump[anI] != '\0'; ++anI)
    {
      aWide[anI] = static_cast<TCHAR> (theDump[anI]);
      aWide[anI + 1] = _T('\0');
    }
    const SmStatus aWritten = theBrep->WriteToFile (aWide, SM_ASCII);
    printf ("dump status %d\n", static_cast<int> (aWritten));
  }
  return 0;
}

struct Options
{
  double      SetBack    = 1.25;
  bool        BoundLines = false;
  bool        Rescale    = false;
  bool        Adapter    = false;
  bool        Global     = true;
  bool        Stitch     = true;
  bool        History    = false;
  bool        ListOnly   = false;
  bool        NoHeal     = false;
  bool        UvTrims    = false;
  const char* BoundBox   = NULL;
  const char* Dump       = NULL;
  const char* Write      = NULL;
  std::vector<EdgePick> Picks;
};

//! Runs whichever of the two fillet paths was asked for on a body the caller owns.
static int runOn (const SmContext& crContext, SmBrep* theBrep, const Options& theOpts)
{
  const int aResult = theOpts.Adapter || theOpts.ListOnly || !theOpts.Picks.empty()
    ? filletAdapterPath (crContext, theBrep, theOpts.Global, theOpts.Stitch, theOpts.Dump,
                         theOpts.Picks, theOpts.History, theOpts.ListOnly, theOpts.Write,
                         theOpts.BoundBox, theOpts.UvTrims)
    : filletAllEdges (crContext, theBrep, theOpts.SetBack, theOpts.BoundLines, theOpts.Rescale);
  delete theBrep;
  return aResult;
}

static int runOnFile (const char* theFileName, const Options& theOpts)
{
  SmContext aContext;
  SmBrep* aBrep = new (aContext) SmBrep();

  TCHAR aWide[SM_TBLOCK_SIZE];
  aWide[0] = _T('\0');
  for (int anI = 0; anI < SM_TBLOCK_SIZE - 1 && theFileName[anI] != '\0'; ++anI)
  {
    aWide[anI] = static_cast<TCHAR> (theFileName[anI]);
    aWide[anI + 1] = _T('\0');
  }

  // ReadFromFile builds the topology with the healer enabled and the analytics
  // recognised, which is not how the OCCT bridge builds the body it fillets. This
  // path reproduces the bridge's own call so the two can be told apart: a fillet
  // that succeeds here and fails there is not failing on the body's contents.
  if (theOpts.NoHeal)
  {
    SmBrepData* aData = NULL;
    SmStatus aStatus = SmBrepData::ReadFromFile (aContext, aWide, aData, SM_ASCII);
    if (aStatus != SM_SUCCESS)
    {
      printf ("SmBrepData::ReadFromFile returned %d\n", static_cast<int> (aStatus));
      delete aBrep;
      return 1;
    }
    SmTArray<SmAttribute*> anAttributes;
    aStatus = aBrep->MakeTopologyFromData (aData, anAttributes,
                                           FALSE,   // bMakeUVTrimCurves
                                           FALSE,   // bAddAnalytics
                                           TRUE,    // bForceSameTol
                                           FALSE,   // bCheckUVTrimCurves
                                           FALSE,   // bAlwaysHeal
                                           FALSE);  // bHealerIsEnabled
    anAttributes.ReSet();
    delete aData;
    if (aStatus != SM_SUCCESS)
    {
      printf ("MakeTopologyFromData returned %d\n", static_cast<int> (aStatus));
      delete aBrep;
      return 1;
    }
    aBrep->m_bEditingEnabled = TRUE;
    return runOn (aContext, aBrep, theOpts);
  }

  const SmStatus aStatus = aBrep->ReadFromFile (aContext, aWide, SM_ASCII);
  if (aStatus != SM_SUCCESS)
  {
    printf ("ReadFromFile returned %d\n", static_cast<int> (aStatus));
    delete aBrep;
    return 1;
  }
  return runOn (aContext, aBrep, theOpts);
}

static int runOnCreatedBox (const Options& theOpts)
{
  SmContext aContext;
  SmBrep* aBrep = new (aContext) SmBrep();
  SmPrimitiveCreation aPc (aBrep->GetInfiniteRegion());

  const SmStatus aStatus = aPc.CreateBox (10.0, 10.0, 10.0, SmAxis2Placement());
  if (aStatus != SM_SUCCESS)
  {
    printf ("CreateBox returned %d\n", static_cast<int> (aStatus));
    delete aBrep;
    return 1;
  }
  return runOn (aContext, aBrep, theOpts);
}

int main (int argc, char* argv[])
{
  setvbuf (stdout, NULL, _IONBF, 0);
#ifdef _WIN32
  SetErrorMode (SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  SetUnhandledExceptionFilter (reportCrash);
#endif

  Options anOpts;
  const char* aFile = NULL;
  bool aCreateBox = false;
  double aCone[5] = { 0.0, 0.0, 0.0, 0.0, 360.0 };
  bool aHasCone = false;
  const char* aProfile = NULL;
  double anAngleDeg = 360.0;
  const char* anAxis = NULL;
  for (int anI = 1; anI < argc; ++anI)
  {
    const char* anArg = argv[anI];
    if (strcmp (anArg, "--bound") == 0)          { anOpts.BoundLines = true; }
    else if (strcmp (anArg, "--rescale") == 0)   { anOpts.Rescale = true; }
    else if (strcmp (anArg, "--adapter") == 0)   { anOpts.Adapter = true; }
    else if (strcmp (anArg, "--noglobal") == 0)  { anOpts.Global = false; }
    else if (strcmp (anArg, "--nostitch") == 0)  { anOpts.Stitch = false; }
    else if (strcmp (anArg, "--history") == 0)   { anOpts.History = true; }
    else if (strcmp (anArg, "--noheal") == 0)    { anOpts.NoHeal = true; }
    else if (strcmp (anArg, "--uvtrims") == 0)   { anOpts.UvTrims = true; }
    else if (strcmp (anArg, "--boundsurf") == 0 && anI + 1 < argc) { anOpts.BoundBox = argv[++anI]; }
    else if (strcmp (anArg, "--list") == 0)      { anOpts.ListOnly = true; }
    else if (strcmp (anArg, "--file") == 0 && anI + 1 < argc)      { aFile = argv[++anI]; }
    else if (strcmp (anArg, "--dump") == 0 && anI + 1 < argc)      { anOpts.Dump = argv[++anI]; }
    else if (strcmp (anArg, "--write") == 0 && anI + 1 < argc)     { anOpts.Write = argv[++anI]; }
    else if (strcmp (anArg, "--edges") == 0 && anI + 1 < argc)     { addIndexPicks (anOpts.Picks, argv[++anI]); }
    else if (strcmp (anArg, "--edgeat") == 0 && anI + 1 < argc)
    {
      if (!addPointPick (anOpts.Picks, argv[++anI])) { return 1; }
    }
    else if (strcmp (anArg, "--cone") == 0 && anI + 5 < argc)
    {
      for (int aJ = 0; aJ < 5; ++aJ) { aCone[aJ] = atof (argv[++anI]); }
      aHasCone = true;
    }
    else if (strcmp (anArg, "--revol") == 0 && anI + 2 < argc)
    {
      aProfile  = argv[++anI];
      anAngleDeg = atof (argv[++anI]);
    }
    else if (strcmp (anArg, "--axis") == 0 && anI + 1 < argc)    { anAxis = argv[++anI]; }
    else if (strcmp (anArg, "--createbox") == 0) { aCreateBox = true; }
    else if (anArg[0] != '-')                    { anOpts.SetBack = atof (anArg); }
  }

  if (aFile != NULL)
  {
    return runOnFile (aFile, anOpts);
  }
  if (aHasCone)
  {
    SmContext aContext;
    SmBrep* aBrep = buildCone (aContext, aCone[0], aCone[1], aCone[2], aCone[3], aCone[4]);
    return aBrep == NULL ? 1 : runOn (aContext, aBrep, anOpts);
  }
  if (aProfile != NULL)
  {
    std::vector<SmPoint3d> aPoints;
    if (!parseProfile (aProfile, aPoints)) { return 1; }

    SmPoint3d  anAxisPoint (0.0, 0.0, 0.0);
    SmVector3d anAxisDir (0.0, 0.0, 1.0);
    if (anAxis != NULL)
    {
      double aValues[6] = { 0.0, 0.0, 0.0, 0.0, 0.0, 1.0 };
      if (sscanf (anAxis, "%lf,%lf,%lf,%lf,%lf,%lf",
                  &aValues[0], &aValues[1], &aValues[2],
                  &aValues[3], &aValues[4], &aValues[5]) != 6)
      {
        printf ("cannot read an axis from '%s', wanted px,py,pz,dx,dy,dz\n", anAxis);
        return 1;
      }
      anAxisPoint = SmPoint3d  (aValues[0], aValues[1], aValues[2]);
      anAxisDir   = SmVector3d (aValues[3], aValues[4], aValues[5]);
    }

    SmContext aContext;
    SmBrep* aBrep = buildRevolve (aContext, aPoints, anAxisPoint, anAxisDir, anAngleDeg);
    return aBrep == NULL ? 1 : runOn (aContext, aBrep, anOpts);
  }
  if (aCreateBox)
  {
    return runOnCreatedBox (anOpts);
  }

  printf ("nothing to fillet: pass --createbox, --file <path>, --cone or --revol\n");
  printf ("the SDK's own regression cases are not reachable from this driver, because\n");
  printf ("tests/prog_test does not link outside the SDK's own build pipeline\n");
  return 1;
}