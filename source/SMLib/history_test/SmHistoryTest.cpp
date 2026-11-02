// SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

/*******************************************************************//**
* FILE NAME --- SmHistoryTest.cpp
* PURPOSE: Exercise SmModelingHistorySink against the kernel it collects
*          from, with no application layer between them.
*
* NOTES:
*   This is a native test, not part of the library. It exists because the
*   sink's guarantees are about what the kernel actually emits, and the two
*   places it could be checked from are both wrong: the Premake-driven
*   tests under tests/ need the SM_API layer this standalone build does not
*   produce, and the OCCT-side smoke harness deliberately compiles without
*   any SMLib header at all, so it cannot see a bridge ID.
*
*   What it asks, in order:
*     - does a bridge ID name the right kind of thing, and keep naming it
*       after the thing is gone;
*     - does an address handed back out by the allocator get a new ID
*       rather than inheriting the old one;
*     - does a brep copy produce a copied edge from every original entity
*       to its counterpart, resolvable forward;
*     - does a curve split produce two images and no self-edge;
*     - does an origin record written by a producer compose with the
*       transport records that follow it;
*     - does a callback already in the user slot keep hearing the stream,
*       and get its slot back on Stop;
*     - does a sink installed on two contexts hear both;
*     - does Clear invalidate the IDs handed out before it rather than
*       letting them name whatever now occupies their slots;
*     - does a real offset say which of its faces came from which input
*       face, edge and vertex, and does a real fillet say which strip came
*       from which seed edge.
*
*   The models here are a single planar square sheet, a few free curves and
*   one box. The sheet is the smallest thing with a face, a loop, four
*   edges and four vertices to relate, which is all the transport records
*   need. The box is what the two producers need: an offset has to have a
*   solid to offset, and a fillet has to have a convex edge between two
*   faces to roll along. Both producers are reached through their static
*   and instance entry points as an application would reach them, so what
*   is being checked is that the hooks are where the faces are made, not
*   that the hooks can be called.
**********************************************************************/

#include <SmModelingHistorySink.h>

#include <SmContext.h>
#include <SmObject.h>
#include <SmBrep.h>
#include <SmBrepData.h>
#include <SmRegion.h>
#include <SmShell.h>
#include <SmFace.h>
#include <SmLoop.h>
#include <SmEdge.h>
#include <SmVertex.h>
#include <SmFaceuse.h>
#include <SmEdgeuse.h>
#include <SmSurface.h>
#include <SmPlane.h>
#include <SmCurve.h>
#include <SmBSplineCurve.h>
#include <SmCopyBrepMap.h>
#include <SmAxis2Placement.h>
#include <SmExtent1d.h>
#include <SmExtent2d.h>
#include <SmVector3d.h>
#include <SmTArray.h>
#include <SmMessages.h>

// The producers under test. Everything above is what they are built out of.
#include <SmPrimitiveCreation.h>
#include <SmOffsetExecutive.h>
#include <SmFilletExecutive.h>

#include <stdio.h>

// --------------------------------------------------------------------------------
// Checking
// --------------------------------------------------------------------------------

static ULONG s_lChecks   = 0 ;
static ULONG s_lFailures = 0 ;

static void Check(SmBoolean bOk, const char * cpWhat)
{
  s_lChecks++ ;
  if (!bOk)
    {
      s_lFailures++ ;
      printf ("  FAIL: %s\n", cpWhat) ;
    }
}

static void CheckCount(ULONG lActual, ULONG lExpected, const char * cpWhat)
{
  s_lChecks++ ;
  if (lActual != lExpected)
    {
      s_lFailures++ ;
      printf ("  FAIL: %s (got %lu, expected %lu)\n", cpWhat, lActual, lExpected) ;
    }
}

static void Banner(const char * cpWhat)
{
  printf ("\n== %s\n", cpWhat) ;
}

// --------------------------------------------------------------------------------
// Models
// --------------------------------------------------------------------------------

// A square sheet on z = 0 from (0,0) to (10,10): one face on one plane, one
// loop, four line edges, four vertices. Built through SmBrepConstructor rather
// than assembled from SmBrepData, because the point of the model is that the
// kernel made it and the kernel therefore notified about making it.
static SmBrep * MakeSheet(const SmContext & crContext)
{
  static const SmPoint3d sCorner[4] =
    { SmPoint3d(0.0,  0.0, 0.0), SmPoint3d(10.0,  0.0, 0.0),
      SmPoint3d(10.0, 10.0, 0.0), SmPoint3d(0.0, 10.0, 0.0) } ;

  SmBrepConstructor sBuilder ;

  SmBrep * pBrep = sBuilder.StartBrep(crContext) ;
  if (pBrep == NULL) { return NULL ; }

  SmShell * pOuter = NULL ;
  SmShell * pInner = NULL ;
  if (sBuilder.StartShell(pOuter, pInner) != SM_SUCCESS) { return NULL ; }

  SmFace * pFace = sBuilder.StartFace(SM_OT_SAME) ;
  if (pFace == NULL) { return NULL ; }

  SmAxis2Placement sFrame ;
  sFrame.SetCanonical(SmPoint3d(0.0, 0.0, 0.0), SmVector3d(1.0, 0.0, 0.0),
                                                  SmVector3d(0.0, 1.0, 0.0)) ;

  SmPlane * pPlane = NULL ;
  if (SmPlane::CreateCanonical(crContext, sFrame, pPlane) != SM_SUCCESS) { return NULL ; }
  if (pPlane->AdjustSTEPUVDomain(SmExtent2d(-1.0, -1.0, 11.0, 11.0)) != SM_SUCCESS) { return NULL ; }
  if (sBuilder.SetFaceSurface(pPlane, pPlane->GetNaturalUVDomain()) != SM_SUCCESS) { return NULL ; }

  if (sBuilder.StartLoop(SM_OT_SAME) == NULL) { return NULL ; }

  SmVertex * pVertex[4] = { NULL, NULL, NULL, NULL } ;

  for (int ii = 0 ; ii < 4 ; ii++)
    {
      int jj = (ii + 1) % 4 ;

      if (pVertex[ii] == NULL) { pVertex[ii] = sBuilder.StartVertexOfLoop(sCorner[ii]) ; }
      if (pVertex[jj] == NULL) { pVertex[jj] = sBuilder.StartVertexOfLoop(sCorner[jj]) ; }
      if (pVertex[ii] == NULL || pVertex[jj] == NULL) { return NULL ; }

      SmEdge * pEdge = sBuilder.StartEdge(SM_OT_SAME, NULL, pVertex[ii], pVertex[jj]) ;
      if (pEdge == NULL) { return NULL ; }

      SmBSplineCurve * pLine = NULL ;
      if (SmBSplineCurve::CreateLineSegment(crContext, 3, sCorner[ii], sCorner[jj], pLine) != SM_SUCCESS)
        { return NULL ; }
      if (sBuilder.SetEdgeCurve(pLine, FALSE) != SM_SUCCESS) { return NULL ; }
      if (sBuilder.SetLimits(SmVertexNode(pVertex[ii]->GetPoint()),
                             SmVertexNode(pVertex[jj]->GetPoint())) != SM_SUCCESS)
        { return NULL ; }
      if (sBuilder.EndEdge() != SM_SUCCESS) { return NULL ; }
    }

  if (sBuilder.EndLoop()     != SM_SUCCESS) { return NULL ; }
  if (sBuilder.EndFace()     != SM_SUCCESS) { return NULL ; }
  if (sBuilder.EndShell(TRUE) != SM_SUCCESS) { return NULL ; }
  if (sBuilder.EndBrep()     != SM_SUCCESS) { return NULL ; }

  return pBrep ;
}

static SmBSplineCurve * MakeLine(const SmContext & crContext, double dY)
{
  SmBSplineCurve * pLine = NULL ;
  SmBSplineCurve::CreateLineSegment(crContext, 3,
                                    SmPoint3d(0.0, dY, 0.0),
                                    SmPoint3d(4.0, dY, 0.0), pLine) ;
  return pLine ;
}

// A 10x10x10 box with its minimum corner at the origin. SmPrimitiveCreation
// makes the solid region itself; the region it is handed is the brep's
// infinite one, which is what the kernel's own regression tests pass it.
static SmBrep * MakeBox(const SmContext & crContext)
{
  SmBrep * pBrep = new (crContext) SmBrep() ;
  if (pBrep == NULL) { return NULL ; }

  SmPrimitiveCreation sMaker(pBrep->GetInfiniteRegion()) ;
  if (sMaker.CreateBox(10.0, 10.0, 10.0, SmAxis2Placement()) != SM_SUCCESS)
    {
      delete pBrep ;
      return NULL ;
    }

  return pBrep ;
}

// Gives an ID to every entity of a brep that a history would have to talk
// about. This is what a consumer does before running an operation, and doing
// it is also what makes the "at least one endpoint is already known" side of
// the recording policy observable.
static void SeedBrep(SmModelingHistorySink & rSink, SmBrep * pBrep)
{
  if (pBrep == NULL) { return ; }

  rSink.IdFor(pBrep) ;

  SmTArray<SmRegion*>    sRegions ;
  SmTArray<SmShell*>     sShells ;
  SmTArray<SmFace*>      sFaces ;
  SmTArray<SmFaceuse*>   sFaceuses ;
  SmTArray<SmEdge*>      sEdges ;
  SmTArray<SmEdgeuse*>   sEdgeuses ;
  SmTArray<SmVertex*>    sVertices ;

  pBrep->GetRegions (sRegions) ;
  pBrep->GetShells  (sShells) ;
  pBrep->GetFaces   (sFaces) ;
  pBrep->GetFaceuses(sFaceuses) ;
  pBrep->GetEdges   (sEdges) ;
  pBrep->GetEdgeuses(sEdgeuses) ;
  pBrep->GetVertices(sVertices) ;

  ULONG ii ;
  for (ii = 0 ; ii < sRegions.GetSize()  ; ii++) { rSink.IdFor(sRegions[ii]) ; }
  for (ii = 0 ; ii < sShells.GetSize()   ; ii++) { rSink.IdFor(sShells[ii]) ; }
  for (ii = 0 ; ii < sFaces.GetSize()    ; ii++) { rSink.IdFor(sFaces[ii]) ; }
  for (ii = 0 ; ii < sFaceuses.GetSize() ; ii++) { rSink.IdFor(sFaceuses[ii]) ; }
  for (ii = 0 ; ii < sEdges.GetSize()    ; ii++) { rSink.IdFor(sEdges[ii]) ; }
  for (ii = 0 ; ii < sEdgeuses.GetSize() ; ii++) { rSink.IdFor(sEdgeuses[ii]) ; }
  for (ii = 0 ; ii < sVertices.GetSize() ; ii++) { rSink.IdFor(sVertices[ii]) ; }
}

// A callback that counts, used to check that installing a sink does not deafen
// an application that was already listening.
class SmCountingCallback : public SmNotifyCallback
{
 public:
  SmCountingCallback() : m_lCalls(0) { }
  virtual ~SmCountingCallback() { }

  virtual SmStatus Execute(SmNotifyOperation eAction, SmObject * pObj,
                           SmObject * pData1, SmObject * pData2, SmObject * pData3)
  {
    SM_REF5(eAction, pObj, pData1, pData2, pData3) ;
    m_lCalls++ ;
    return SM_SUCCESS ;
  }

  ULONG m_lCalls ;
} ;

// --------------------------------------------------------------------------------
// Tests
// --------------------------------------------------------------------------------

static void TestIdsAndKinds(SmContext & rContext)
{
  Banner ("bridge IDs name what they were minted for, and keep naming it") ;

  SmBrep * pSheet = MakeSheet(rContext) ;
  Check(pSheet != NULL, "the sheet was built") ;
  if (pSheet == NULL) { return ; }
  SmObjDelete sCleanup(pSheet) ;

  SmTArray<SmFace*>   sFaces ;
  SmTArray<SmEdge*>   sEdges ;
  SmTArray<SmVertex*> sVertices ;
  pSheet->GetFaces(sFaces) ;
  pSheet->GetEdges(sEdges) ;
  pSheet->GetVertices(sVertices) ;

  CheckCount(sFaces.GetSize(),    1, "the sheet has one face") ;
  CheckCount(sEdges.GetSize(),    4, "the sheet has four edges") ;
  CheckCount(sVertices.GetSize(), 4, "the sheet has four vertices") ;

  SmModelingHistorySink sSink ;
  Check(sSink.GetSinkSerial() != 0, "a sink has a serial before it is installed") ;
  Check(sSink.Start(rContext) == SM_SUCCESS, "the sink installed itself") ;
  Check(sSink.IsStarted(), "the sink reports itself installed") ;
  CheckCount(sSink.CountContexts(), 1, "the sink holds one context") ;
  Check(sSink.GetContext(0) == &rContext, "the sink names the context it holds") ;
  Check(sSink.GetContext(1) == NULL, "asking past the last context gives nothing") ;
  Check(sSink.Start(rContext) == SM_ERR, "the sink refuses the same context twice") ;

  SeedBrep(sSink, pSheet) ;

  SmHistoryId sBrepId = sSink.IdOf(pSheet) ;
  Check(sBrepId.IsValid(), "the brep has an ID") ;
  Check(sBrepId.m_lSink == sSink.GetSinkSerial(), "the ID carries the sink's serial") ;
  Check(sSink.KindOf(sBrepId) == SM_HE_BREP, "the brep's ID says brep") ;

  SmHistoryId sFaceId = sSink.IdOf(sFaces[0]) ;
  Check(sSink.KindOf(sFaceId) == SM_HE_FACE, "the face's ID says face") ;
  Check(sSink.IsLive(sFaceId), "the face is live") ;
  Check(!sSink.IsDeleted(sFaceId), "the face is not deleted") ;
  Check(sSink.AddressOf(sFaceId) == (const SmObject *)sFaces[0], "the face's ID points at the face") ;

  Check(sSink.KindOf(sSink.IdOf(sEdges[0]))    == SM_HE_EDGE,   "an edge's ID says edge") ;
  Check(sSink.KindOf(sSink.IdOf(sVertices[0])) == SM_HE_VERTEX, "a vertex's ID says vertex") ;

  // Asking twice is not an event: an ID is a name, not a record of a visit.
  ULONG lIdsBefore = sSink.CountIds() ;
  Check(sSink.IdFor(sFaces[0]) == sFaceId, "asking again gives the same ID") ;
  CheckCount(sSink.CountIds(), lIdsBefore, "asking again assigned nothing") ;

  // A geometry kind, reached through an entity that owns one.
  SmHistoryId sPlaneId = sSink.IdFor(sFaces[0]->GetSurface()) ;
  Check(sSink.KindOf(sPlaneId) == SM_HE_SURFACE, "a plane's ID says surface") ;
  SmHistoryId sCurveId = sSink.IdFor(sEdges[0]->GetCurve()) ;
  Check(sSink.KindOf(sCurveId) == SM_HE_CURVE, "a line's ID says curve") ;

  // An entity of a different brep, or of none, is simply unknown.
  Check(!sSink.IdOf(NULL).IsValid(), "nothing has an ID") ;
  Check(sSink.KindOf(SmHistoryId()) == SM_HE_UNKNOWN, "an invalid ID names nothing") ;
  Check(!sSink.IsLive(SmHistoryId()), "an invalid ID is not live") ;
  Check(!sSink.IsDeleted(SmHistoryId()), "an invalid ID is not a deletion") ;
  Check(sSink.AddressOf(SmHistoryId()) == NULL, "an invalid ID points nowhere") ;

  // An ID from another sink is foreign, not merely absent.
  SmModelingHistorySink sOther ;
  Check(sOther.GetSinkSerial() != sSink.GetSinkSerial(), "two sinks have different serials") ;
  SmHistoryId sForeign(sOther.GetSinkSerial(), 1) ;
  Check(sForeign.IsValid(), "a foreign ID still looks well formed") ;
  Check(sSink.KindOf(sForeign) == SM_HE_UNKNOWN, "a foreign ID names nothing here") ;
  Check(!sSink.IsLive(sForeign), "a foreign ID is not live here") ;
  Check(!sSink.IsDeleted(sForeign), "a foreign ID is not a deletion here") ;

  Check(sSink.Stop() == SM_SUCCESS, "the sink gave the slot back") ;
  Check(!sSink.IsStarted(), "the sink reports itself uninstalled") ;
  Check(sSink.Stop() == SM_SUCCESS, "stopping twice is harmless") ;
}

static void TestCopyTransport(SmContext & rContext)
{
  Banner ("a brep copy relates every original entity to its counterpart") ;

  SmBrep * pSheet = MakeSheet(rContext) ;
  Check(pSheet != NULL, "the sheet was built") ;
  if (pSheet == NULL) { return ; }
  SmObjDelete sCleanup(pSheet) ;

  SmTArray<SmFace*>   sFaces ;
  SmTArray<SmEdge*>   sEdges ;
  SmTArray<SmVertex*> sVertices ;
  pSheet->GetFaces(sFaces) ;
  pSheet->GetEdges(sEdges) ;
  pSheet->GetVertices(sVertices) ;

  SmModelingHistorySink sSink ;
  sSink.Start(rContext) ;
  SeedBrep(sSink, pSheet) ;

  ULONG lIdsBeforeCopy = sSink.CountIds() ;

  // The reverse map is the kernel's own answer to "which copy came from which
  // original", so it is the independent witness the sink's records are checked
  // against rather than something derived from them.
  SmCopyBrepMap sOrigToCopy ;
  SmBrep * pCopy = new (rContext) SmBrep(*pSheet, NULL, &sOrigToCopy, TRUE, FALSE) ;
  Check(pCopy != NULL, "the sheet was copied") ;
  if (pCopy == NULL) { sSink.Stop() ; return ; }
  SmObjDelete sCopyCleanup(pCopy) ;

  Check(sSink.CountIds() > lIdsBeforeCopy, "the copy gave the new entities IDs") ;

  ULONG ii ;
  ULONG lResolved = 0 ;

  for (ii = 0 ; ii < sFaces.GetSize() ; ii++)
    {
      SmTopology * pCopiedFace = sOrigToCopy.GetAt(sFaces[ii]) ;
      Check(pCopiedFace != NULL, "the kernel's copy map names a face") ;
      if (pCopiedFace == NULL) { continue ; }

      SmHistoryId sFrom = sSink.IdOf(sFaces[ii]) ;
      SmHistoryId sTo   = sSink.IdOf(pCopiedFace) ;
      Check(sFrom.IsValid() && sTo.IsValid(), "both ends of a face copy have IDs") ;
      Check(sFrom != sTo, "a copied face is not the face it was copied from") ;

      SmTArray<SmHistoryId> sSurvivors ;
      ULONG lCount = sSink.ResolveForward(sFrom, sSurvivors) ;
      SmBoolean bFound = FALSE ;
      for (ULONG jj = 0 ; jj < lCount ; jj++)
        { if (sSurvivors[jj] == sTo) { bFound = TRUE ; } }
      Check(bFound, "a copied face resolves forward to its copy") ;
      if (bFound) { lResolved++ ; }

      SmTArray<SmHistoryId> sOneStep ;
      sSink.ResolveForwardOneStep(sFrom, sOneStep) ;
      bFound = FALSE ;
      for (ULONG jj = 0 ; jj < sOneStep.GetSize() ; jj++)
        { if (sOneStep[jj] == sTo) { bFound = TRUE ; } }
      Check(bFound, "a copied face is one step from its copy") ;
    }

  for (ii = 0 ; ii < sEdges.GetSize() ; ii++)
    {
      SmTopology * pCopiedEdge = sOrigToCopy.GetAt(sEdges[ii]) ;
      Check(pCopiedEdge != NULL, "the kernel's copy map names an edge") ;
      if (pCopiedEdge == NULL) { continue ; }

      SmTArray<SmHistoryId> sSurvivors ;
      sSink.ResolveForward(sSink.IdOf(sEdges[ii]), sSurvivors) ;
      SmBoolean bFound = FALSE ;
      for (ULONG jj = 0 ; jj < sSurvivors.GetSize() ; jj++)
        { if (sSurvivors[jj] == sSink.IdOf(pCopiedEdge)) { bFound = TRUE ; } }
      Check(bFound, "a copied edge resolves forward to its copy") ;
      if (bFound) { lResolved++ ; }
    }

  for (ii = 0 ; ii < sVertices.GetSize() ; ii++)
    {
      SmTopology * pCopiedVertex = sOrigToCopy.GetAt(sVertices[ii]) ;
      Check(pCopiedVertex != NULL, "the kernel's copy map names a vertex") ;
      if (pCopiedVertex == NULL) { continue ; }

      SmTArray<SmHistoryId> sSurvivors ;
      sSink.ResolveForward(sSink.IdOf(sVertices[ii]), sSurvivors) ;
      SmBoolean bFound = FALSE ;
      for (ULONG jj = 0 ; jj < sSurvivors.GetSize() ; jj++)
        { if (sSurvivors[jj] == sSink.IdOf(pCopiedVertex)) { bFound = TRUE ; } }
      Check(bFound, "a copied vertex resolves forward to its copy") ;
      if (bFound) { lResolved++ ; }
    }

  CheckCount(lResolved, sFaces.GetSize() + sEdges.GetSize() + sVertices.GetSize(),
             "every face, edge and vertex of the sheet was accounted for") ;

  // The recorded reason has to be a copy and not something else, or a consumer
  // cannot tell a retained original from a generated image.
  SmTArray<SmHistoryEdge> sEdgesRecorded ;
  ULONG lEdgeCount = sSink.GetAllEdges(sEdgesRecorded) ;
  Check(lEdgeCount > 0, "the copy was recorded") ;

  ULONG lCopied = 0 ;
  for (ii = 0 ; ii < lEdgeCount ; ii++)
    {
      if (sEdgesRecorded[ii].m_eTransport == SM_HT_COPIED) { lCopied++ ; }
      Check(sEdgesRecorded[ii].m_From != sEdgesRecorded[ii].m_To, "no edge relates an entity to itself") ;
      Check(sEdgesRecorded[ii].m_From.IsValid() && sEdgesRecorded[ii].m_To.IsValid(),
            "both ends of every recorded edge are real IDs") ;
    }
  Check(lCopied > 0, "some edges were recorded as copies") ;

  // A copy carries no origin: the kernel made a duplicate, it did not make a
  // feature, and inventing a reason would be worse than having none.
  SmTArray<SmHistoryEdge> sOrigins ;
  CheckCount(sSink.GetOriginsOf(sSink.IdOf(pCopy), sOrigins), 0,
             "a copy is not an origin") ;

  sSink.Stop() ;
}

static void TestSplitTransport(SmContext & rContext)
{
  Banner ("a split gives two images and no self-edge") ;

  SmModelingHistorySink sSink ;
  sSink.Start(rContext) ;

  SmBSplineCurve * pLine = MakeLine(rContext, 0.0) ;
  Check(pLine != NULL, "a line was made") ;
  if (pLine == NULL) { sSink.Stop() ; return ; }
  SmObjDelete sCleanup(pLine) ;

  SmHistoryId sBefore = sSink.IdFor(pLine) ;
  Check(sSink.KindOf(sBefore) == SM_HE_CURVE, "the line's ID says curve") ;

  SmExtent1d sInterval = pLine->GetNaturalInterval() ;
  double dMid = 0.5 * (sInterval.GetMin() + sInterval.GetMax()) ;

  SmCurve * pSecond = NULL ;
  SmStatus eSplit = pLine->CreateBySplitCurve(rContext, dMid, pSecond) ;
  Check(eSplit == SM_SUCCESS, "the line split") ;

  if (eSplit == SM_SUCCESS)
    {
      SmObjDelete sSecondCleanup(pSecond) ;

      SmTArray<SmHistoryId> sImages ;
      ULONG lCount = sSink.ResolveForwardOneStep(sBefore, sImages) ;
      Check(lCount >= 1, "a split line has at least one image") ;

      SmBoolean bFoundSecond = FALSE ;
      for (ULONG ii = 0 ; ii < lCount ; ii++)
        {
          Check(sImages[ii] != sBefore, "a split line is not its own image") ;
          if (pSecond != NULL && sImages[ii] == sSink.IdOf(pSecond)) { bFoundSecond = TRUE ; }
        }
      if (pSecond != NULL)
        { Check(bFoundSecond, "the second piece of a split line is an image of the first") ; }

      // The original is edited into the first piece, so it stays live and keeps
      // its identity -- which is why a split is two images and not a
      // replacement.
      Check(sSink.IsLive(sBefore), "the first piece of a split line kept its identity") ;
    }

  sSink.Stop() ;
}

static void TestDestructionAndAddressReuse(SmContext & rContext)
{
  Banner ("a freed address goes on naming what died there, until something else takes it") ;

  SmModelingHistorySink sSink ;
  sSink.Start(rContext) ;

  ULONG lReuseObserved = 0 ;

  // Repeated because whether the allocator hands back the block just freed is
  // its business and not the test's. One reuse in five attempts is enough to
  // exercise the property; the loop is what makes it not depend on luck.
  for (int iAttempt = 0 ; iAttempt < 5 && lReuseObserved == 0 ; iAttempt++)
    {
      // One attempt is one operation as far as the sink is concerned, and
      // FirstIdOf() is only exact for an address first seen after the records
      // were dropped -- which is the contract a consumer of it is under, since
      // it installs the collector, names the entities it is about to hand over,
      // and only then runs anything.
      sSink.Clear() ;

      SmBSplineCurve * pGone = MakeLine(rContext, (double)iAttempt) ;
      if (pGone == NULL) { continue ; }

      // Something for the entity that is about to die to have produced, so that
      // what follows can ask whether the relation survives the reuse of its
      // address rather than only whether the record does.
      SmBSplineCurve * pMade = MakeLine(rContext, 50.0 + (double)iAttempt) ;
      if (pMade == NULL) { delete pGone ; continue ; }

      SmHistoryId     sGoneId   = sSink.IdFor(pGone) ;
      const SmObject * cpAddress = (const SmObject *)pGone ;
      sSink.AddOrigin(SM_HO_COPIED_SOURCE, pMade, pGone) ;

      delete pGone ;

      // The unconditional half of the property: the address still resolves to
      // the entity that died there, and the record still says what it was and
      // that it is gone. Keeping the mapping is what lets a consumer ask about
      // an input after the operation that removed it; dropping it would leave
      // such a consumer able to say only that it never heard of the thing,
      // which is not the same answer and is the wrong one.
      Check(sSink.IdOf(cpAddress) == sGoneId, "a freed address still resolves to what died there") ;
      Check(sSink.FirstIdOf(cpAddress) == sGoneId, "and so does the first identity it was given") ;
      Check(sSink.IsDeleted(sGoneId), "a freed entity is reported deleted") ;
      Check(!sSink.IsLive(sGoneId), "a freed entity is not live") ;
      Check(sSink.KindOf(sGoneId) == SM_HE_CURVE, "a freed entity still reports its kind") ;
      Check(sSink.AddressOf(sGoneId) == cpAddress, "a freed entity still reports where it was") ;

      // What it produced goes on resolving out of it, which is how a consumer
      // tells "this input was removed" from "this input has an image": both are
      // true of a seed edge a fillet rolled, and the answer a history needs is
      // the pair.
      SmTArray<SmHistoryId> sSurvivors ;
      CheckCount(sSink.ResolveForward(sGoneId, sSurvivors), 1,
                 "a freed entity still resolves to what it produced") ;
      Check(sSurvivors.GetSize() == 1 && sSurvivors[0] == sSink.IdOf(pMade),
            "and what it resolves to is the entity it produced") ;

      // Now something to take the address over. Constructed rather than made by
      // a factory, because a factory builds its arrays first and its object last
      // and one of the arrays can land in the block the object just left; and
      // not copy-constructed from pMade, which would be the natural way to give
      // the newcomer some geometry, because a copy is a relation the kernel
      // announces -- the newcomer would arrive as an image of the entity the dead
      // one produced, and both halves of the property above would be testing the
      // copy instead of the address.
      //
      // Repeated, and every miss held rather than freed, because whether the
      // allocator hands back a particular block is its business and not the
      // test's: a freed miss goes back on the same list the next request is
      // answered from, so a loop that released them could circle forever on the
      // blocks it had just been given. Holding them makes each attempt a fresh
      // request, and the address the dead entity left is the one that answers.
      const int            lAttemptsMax = 64 ;
      SmBSplineCurve *     apHeld[lAttemptsMax] ;
      int                  lHeld     = 0 ;
      SmBSplineCurve *     pBack     = NULL ;

      for (int iTry = 0 ; iTry < lAttemptsMax && pBack == NULL ; iTry++)
        {
          SmBSplineCurve * pCandidate = new (rContext) SmBSplineCurve(3) ;
          if (pCandidate == NULL) { break ; }

          if ((const SmObject *)pCandidate == cpAddress)
            {
              pBack = pCandidate ;
            }
          else if (lHeld < lAttemptsMax)
            {
              apHeld[lHeld++] = pCandidate ;
            }
          else
            {
              delete pCandidate ;
            }
        }

      if (pBack != NULL)
        {
          lReuseObserved++ ;

          SmHistoryId sBackId = sSink.IdFor(pBack) ;
          Check(sBackId.IsValid(), "an object at a reused address got an ID") ;
          Check(sBackId != sGoneId, "an object at a reused address did not inherit the old ID") ;
          Check(sSink.IsLive(sBackId), "an object at a reused address is live") ;
          Check(!sSink.IsDeleted(sBackId), "an object at a reused address is not deleted") ;
          Check(sSink.IsDeleted(sGoneId), "the old ID still reports deleted alongside the new one") ;
          Check(sSink.AddressOf(sBackId) == cpAddress, "the new ID points at the same address") ;
          Check(sSink.AddressOf(sGoneId) == cpAddress, "and so does the old one, which is why they had to be separated") ;
          Check(sSink.IdOf(cpAddress) == sBackId, "the address resolves to the newcomer once it has been asked about") ;

          // The property the two mappings exist to keep apart. A consumer that
          // captured the address before the operation asks the first one and
          // still reaches what the dead entity produced; asking the current one
          // would resolve against the newcomer, which produced nothing, and
          // report the input as having no image at all.
          Check(sSink.FirstIdOf(cpAddress) == sGoneId,
                "the first identity of a reused address is still the one that died there") ;
          SmTArray<SmHistoryId> sFromFirst ;
          CheckCount(sSink.ResolveForward(sSink.FirstIdOf(cpAddress), sFromFirst), 1,
                     "and what it produced still resolves from it after the address was reused") ;
          SmTArray<SmHistoryId> sFromCurrent ;
          CheckCount(sSink.ResolveForward(sSink.IdOf(cpAddress), sFromCurrent), 0,
                 "while the newcomer at that address resolves to nothing of the sort") ;
        }

      for (int iHeld = 0 ; iHeld < lHeld ; iHeld++)
        {
          delete apHeld[iHeld] ;
        }

      delete pBack ;
      delete pMade ;
    }

  Check(lReuseObserved > 0, "the allocator handed a freed address back at least once") ;

  sSink.Stop() ;
}

static void TestOriginRecords(SmContext & rContext)
{
  Banner ("an origin written by a producer composes with the transport that follows it") ;

  SmBrep * pSheet = MakeSheet(rContext) ;
  Check(pSheet != NULL, "the sheet was built") ;
  if (pSheet == NULL) { return ; }
  SmObjDelete sCleanup(pSheet) ;

  SmTArray<SmFace*> sFaces ;
  SmTArray<SmEdge*> sEdges ;
  pSheet->GetFaces(sFaces) ;
  pSheet->GetEdges(sEdges) ;

  SmModelingHistorySink sSink ;
  sSink.Start(rContext) ;
  SeedBrep(sSink, pSheet) ;

  // Stand in for a producer: an offset executive that has just made a face and
  // knows which source face it came from, which is the fact the notification
  // stream does not carry.
  SmBSplineCurve * pOffsetSurfaceLine = MakeLine(rContext, 5.0) ;
  Check(pOffsetSurfaceLine != NULL, "a stand-in offset face was made") ;
  if (pOffsetSurfaceLine == NULL) { sSink.Stop() ; return ; }
  SmObjDelete sOffsetCleanup(pOffsetSurfaceLine) ;

  sSink.AddOrigin(SM_HO_OFFSET_FACE, pOffsetSurfaceLine, sFaces[0], sEdges[0], NULL) ;

  SmHistoryId sTargetId = sSink.IdOf(pOffsetSurfaceLine) ;
  SmHistoryId sFaceId   = sSink.IdOf(sFaces[0]) ;
  SmHistoryId sEdgeId   = sSink.IdOf(sEdges[0]) ;
  Check(sTargetId.IsValid(), "the target of an origin got an ID") ;

  SmTArray<SmHistoryEdge> sOrigins ;
  CheckCount(sSink.GetOriginsOf(sTargetId, sOrigins), 2, "the target has two origins") ;

  SmBoolean bFromFace = FALSE, bFromEdge = FALSE ;
  for (ULONG ii = 0 ; ii < sOrigins.GetSize() ; ii++)
    {
      Check(sOrigins[ii].m_eOrigin == SM_HO_OFFSET_FACE, "the origin says why") ;
      Check(sOrigins[ii].m_eTransport == SM_HT_NONE, "an origin is not a transport") ;
      if (sOrigins[ii].m_From == sFaceId) { bFromFace = TRUE ; }
      if (sOrigins[ii].m_From == sEdgeId) { bFromEdge = TRUE ; }
    }
  Check(bFromFace, "the origin names the source face") ;
  Check(bFromEdge, "the origin names the source edge") ;

  SmTArray<SmHistoryEdge> sFromFace ;
  CheckCount(sSink.GetOriginsFrom(sFaceId, sFromFace), 1, "the source face has one origin out of it") ;

  // NULL sources are dropped rather than counted, so a producer can pass
  // whatever it holds. Asked into a fresh array, because the getters append
  // and the second ask would otherwise be reporting the first one's answers
  // again.
  SmTArray<SmHistoryEdge> sOriginsAgain ;
  CheckCount(sSink.GetOriginsOf(sTargetId, sOriginsAgain), 2, "a NULL source added nothing") ;

  // ... which is also the documented behaviour, so check it rather than
  // assume it: a caller accumulating across targets wants the accumulation.
  CheckCount(sSink.GetOriginsOf(sTargetId, sOriginsAgain), 2, "the origins getter appends") ;
  CheckCount(sOriginsAgain.GetSize(), 4, "and leaves what was already there") ;

  // The composition the class exists for: the source face is copied, and the
  // origin target is copied too, and a consumer asking what became of the
  // source face has to be told about both the copied face and whatever the
  // origin pointed at.
  SmCopyBrepMap sOrigToCopy ;
  SmBrep * pCopy = new (rContext) SmBrep(*pSheet, NULL, &sOrigToCopy, TRUE, FALSE) ;
  Check(pCopy != NULL, "the sheet was copied after the origin was recorded") ;
  if (pCopy != NULL)
    {
      SmObjDelete sCopyCleanup(pCopy) ;

      SmTArray<SmHistoryId> sSurvivors ;
      sSink.ResolveForward(sFaceId, sSurvivors) ;

      SmBoolean bCopiedFace = FALSE ;
      for (ULONG ii = 0 ; ii < sSurvivors.GetSize() ; ii++)
        { if (sSurvivors[ii] == sSink.IdOf(sOrigToCopy.GetAt(sFaces[0]))) { bCopiedFace = TRUE ; } }
      Check(bCopiedFace, "the source face still resolves to its copy after an origin was added") ;

      // Every survivor reported is a live entity, which is the guarantee a
      // consumer relies on when it turns the list into real subshapes.
      for (ULONG ii = 0 ; ii < sSurvivors.GetSize() ; ii++)
        { Check(sSink.IsLive(sSurvivors[ii]), "every survivor reported is live") ; }
    }

  sSink.Stop() ;
}

static void TestChaining(SmContext & rContext)
{
  Banner ("an application already listening keeps hearing, and gets its slot back") ;

  SmBrep * pSheet = MakeSheet(rContext) ;
  Check(pSheet != NULL, "the sheet was built") ;
  if (pSheet == NULL) { return ; }
  SmObjDelete sCleanup(pSheet) ;

  SmCountingCallback sCounter ;
  rContext.SetUserNotifyCallback(&sCounter) ;

  // The operation used throughout is a brep copy rather than the creation of a
  // free curve, because a construction that copies nothing is deliberately not
  // a recorded event -- every scratch object an algorithm makes would
  // otherwise get an ID -- and a test of chaining has to use something the
  // sink actually collects.
  ULONG lBefore = sCounter.m_lCalls ;
  SmBrep * pWarmUp = new (rContext) SmBrep(*pSheet, NULL, NULL, TRUE, FALSE) ;
  Check(pWarmUp != NULL, "the sheet was copied with the counter installed") ;
  if (pWarmUp != NULL) { delete pWarmUp ; }
  Check(sCounter.m_lCalls > lBefore, "the counter heard the kernel before the sink existed") ;

  SmModelingHistorySink sSink ;
  Check(sSink.Start(rContext) == SM_SUCCESS, "the sink installed over the counter") ;
  Check(rContext.GetUserNotifyCallback() == (SmNotifyCallback *)&sSink,
        "the sink is in the user slot") ;

  ULONG lAtStart = sCounter.m_lCalls ;
  SmBrep * pThrough = new (rContext) SmBrep(*pSheet, NULL, NULL, TRUE, FALSE) ;
  Check(pThrough != NULL, "the sheet was copied with the sink installed") ;
  if (pThrough != NULL) { delete pThrough ; }
  Check(sCounter.m_lCalls > lAtStart, "the counter still heard the kernel through the sink") ;
  Check(sSink.CountEdges() > 0, "the sink heard it too") ;

  Check(sSink.Stop() == SM_SUCCESS, "the sink gave the slot back") ;
  Check(rContext.GetUserNotifyCallback() == (SmNotifyCallback *)&sCounter,
        "the counter is back in the slot") ;

  ULONG lAfterStop = sCounter.m_lCalls ;
  SmBrep * pAgain = new (rContext) SmBrep(*pSheet, NULL, NULL, TRUE, FALSE) ;
  if (pAgain != NULL) { delete pAgain ; }
  Check(sCounter.m_lCalls > lAfterStop, "the counter hears the kernel again on its own") ;

  ULONG lEdgesAfterStop = sSink.CountEdges() ;
  SmBrep * pUnheard = new (rContext) SmBrep(*pSheet, NULL, NULL, TRUE, FALSE) ;
  if (pUnheard != NULL) { delete pUnheard ; }
  CheckCount(sSink.CountEdges(), lEdgesAfterStop, "and the sink no longer hears it") ;

  // A consumer that takes the slot over from a started sink has taken
  // responsibility for it, and Stop must not write the old value back over
  // the top of what is there now.
  SmModelingHistorySink sSecond ;
  sSecond.Start(rContext) ;
  rContext.SetUserNotifyCallback(&sCounter) ;
  sSecond.Stop() ;
  Check(rContext.GetUserNotifyCallback() == (SmNotifyCallback *)&sCounter,
        "a sink does not reclaim a slot something else has taken over") ;

  rContext.SetUserNotifyCallback(NULL) ;
}

static void TestTwoContexts()
{
  Banner ("a sink installed on two contexts hears both") ;

  SmContext sFirst ;
  SmContext sSecond ;

  SmModelingHistorySink sSink ;
  Check(sSink.Start(sFirst)  == SM_SUCCESS, "the sink installed on the first context") ;
  Check(sSink.Start(sSecond) == SM_SUCCESS, "the sink installed on the second context") ;
  CheckCount(sSink.CountContexts(), 2, "the sink holds two contexts") ;
  Check(sSink.GetContext(0) == &sFirst,  "the first context is the first one started") ;
  Check(sSink.GetContext(1) == &sSecond, "the second context is the second one started") ;

  SmBSplineCurve * pInFirst = NULL ;
  SmBSplineCurve::CreateLineSegment(sFirst, 3, SmPoint3d(0, 0, 0), SmPoint3d(1, 0, 0), pInFirst) ;
  SmBSplineCurve * pInSecond = NULL ;
  SmBSplineCurve::CreateLineSegment(sSecond, 3, SmPoint3d(0, 0, 0), SmPoint3d(1, 0, 0), pInSecond) ;
  Check(pInFirst != NULL && pInSecond != NULL, "a curve was made in each context") ;

  if (pInFirst != NULL && pInSecond != NULL)
    {
      SmHistoryId sFirstId  = sSink.IdFor(pInFirst) ;
      SmHistoryId sSecondId = sSink.IdFor(pInSecond) ;
      Check(sFirstId.IsValid() && sSecondId.IsValid(), "both curves have IDs") ;
      Check(sFirstId != sSecondId, "the two curves have different IDs") ;
      Check(sFirstId.m_lSink == sSecondId.m_lSink, "and the same serial, because one sink minted both") ;

      delete pInFirst ;
      delete pInSecond ;
      Check(sSink.IsDeleted(sFirstId),  "the curve in the first context retired") ;
      Check(sSink.IsDeleted(sSecondId), "the curve in the second context retired") ;
    }

  sSink.Stop() ;
  CheckCount(sSink.CountContexts(), 0, "stopping released both contexts") ;
  Check(sFirst.GetUserNotifyCallback()  == NULL, "the first slot is empty again") ;
  Check(sSecond.GetUserNotifyCallback() == NULL, "the second slot is empty again") ;
}

static void TestClear(SmContext & rContext)
{
  Banner ("clearing drops the records and the IDs that named them") ;

  SmBrep * pSheet = MakeSheet(rContext) ;
  Check(pSheet != NULL, "the sheet was built") ;
  if (pSheet == NULL) { return ; }
  SmObjDelete sCleanup(pSheet) ;

  SmTArray<SmFace*> sFaces ;
  pSheet->GetFaces(sFaces) ;

  SmModelingHistorySink sSink ;
  sSink.Start(rContext) ;
  SeedBrep(sSink, pSheet) ;

  SmHistoryId sFaceId = sSink.IdOf(sFaces[0]) ;
  ULONG lSerialBefore = sSink.GetSinkSerial() ;
  Check(sFaceId.IsValid(), "the face had an ID before the clear") ;
  Check(sSink.CountIds() > 0, "there were records before the clear") ;

  sSink.Clear() ;

  CheckCount(sSink.CountIds(), 0, "clearing dropped every record") ;
  CheckCount(sSink.CountEdges(), 0, "clearing dropped every edge") ;
  Check(sSink.GetSinkSerial() != lSerialBefore, "clearing took a fresh serial") ;
  Check(!sSink.IdOf(sFaces[0]).IsValid(), "clearing dropped the address mapping") ;
  Check(sSink.KindOf(sFaceId) == SM_HE_UNKNOWN, "an ID from before the clear names nothing") ;
  Check(!sSink.IsLive(sFaceId), "an ID from before the clear is not live") ;
  Check(!sSink.IsDeleted(sFaceId), "an ID from before the clear is not reported deleted") ;

  SmTArray<SmHistoryId> sSurvivors ;
  CheckCount(sSink.ResolveForward(sFaceId, sSurvivors), 0,
             "an ID from before the clear resolves to nothing") ;

  // And the sink is still usable, still installed, and the face -- which is
  // still there and still the same face -- simply gets a new identity.
  Check(sSink.IsStarted(), "clearing left the sink installed") ;
  SmHistoryId sNewFaceId = sSink.IdFor(sFaces[0]) ;
  Check(sNewFaceId.IsValid(), "the face got a new ID after the clear") ;
  Check(sNewFaceId != sFaceId, "and it is not the old one") ;
  Check(sSink.KindOf(sNewFaceId) == SM_HE_FACE, "and it says face") ;

  sSink.Stop() ;
}

static void TestNotInstalled(SmContext & rContext)
{
  Banner ("a sink that was never installed collects nothing and breaks nothing") ;

  SmModelingHistorySink sSink ;

  SmBrep * pSheet = MakeSheet(rContext) ;
  Check(pSheet != NULL, "the sheet was built with an uninstalled sink in scope") ;
  if (pSheet == NULL) { return ; }

  SmCopyBrepMap sOrigToCopy ;
  SmBrep * pCopy = new (rContext) SmBrep(*pSheet, NULL, &sOrigToCopy, TRUE, FALSE) ;
  Check(pCopy != NULL, "the sheet was copied with an uninstalled sink in scope") ;

  SmTArray<SmFace*> sFaces ;
  pSheet->GetFaces(sFaces) ;
  if (sFaces.GetSize() > 0) { Check(sSink.IdOf(sFaces[0]) == SmHistoryId(), "nothing was recorded") ; }
  CheckCount(sSink.CountIds(), 0, "an uninstalled sink has no records") ;
  CheckCount(sSink.CountEdges(), 0, "an uninstalled sink has no edges") ;

  // Asking an uninstalled sink for an ID is still meaningful: it just names
  // nothing, because nothing notified and nobody asked.
  if (pCopy != NULL) { delete pCopy ; }
  delete pSheet ;
}

// --------------------------------------------------------------------------------

static void TestOffsetProducer(SmContext & rContext)
{
  Banner ("an offset records where each of its faces came from") ;

  SmModelingHistorySink sSink ;
  Check(sSink.Start(rContext) == SM_SUCCESS, "the sink installed itself") ;
  Check(SmModelingHistorySink::GetInstalled(rContext) == &sSink,
        "and a producer can find it from the context alone") ;

  SmBrep * pBox = MakeBox(rContext) ;
  Check(pBox != NULL, "a box was built") ;
  if (pBox == NULL) { sSink.Stop() ; return ; }

  SmTArray<SmFace*>   sBoxFaces ;
  SmTArray<SmEdge*>   sBoxEdges ;
  pBox->GetFaces(sBoxFaces) ;
  pBox->GetEdges(sBoxEdges) ;
  CheckCount(sBoxFaces.GetSize(), 6, "the box has six faces") ;
  CheckCount(sBoxEdges.GetSize(), 12, "and twelve edges") ;

  // Identity is given to every input before the operation runs, because the
  // operation consumes them: afterwards there is nothing left to ask.
  SeedBrep(sSink, pBox) ;

  SmTArray<SmHistoryId> sFaceIds ;
  SmTArray<SmHistoryId> sEdgeIds ;
  ULONG ii ;
  for (ii = 0 ; ii < sBoxFaces.GetSize() ; ii++) { sFaceIds.Add(sSink.IdOf(sBoxFaces[ii])) ; }
  for (ii = 0 ; ii < sBoxEdges.GetSize() ; ii++) { sEdgeIds.Add(sSink.IdOf(sBoxEdges[ii])) ; }
  Check(sFaceIds[0].IsValid(), "seeding gave the inputs identities") ;

  SmBrep * pOffset = NULL ;
  // Outward, with the convex gaps joined by cap faces rather than by
  // extending and intersecting the offset surfaces, so that the edge-cap
  // producer runs instead of being skipped.
  SmStatus eStat = SmOffsetExecutive::OffsetBrep(rContext, pBox, 1.0, FALSE, FALSE, pOffset) ;
  pBox = NULL ;   // consumed by the operation either way
  Check(eStat == SM_SUCCESS && pOffset != NULL, "the box was offset") ;
  if (pOffset == NULL) { sSink.Stop() ; return ; }

  // The question a history exists to answer: for each input face, what is in
  // the result, and why is it there.
  ULONG lFacesResolved = 0 ;
  ULONG lOffsetFaceOrigins = 0 ;
  for (ii = 0 ; ii < sFaceIds.GetSize() ; ii++)
    {
      SmTArray<SmHistoryId> sSurvivors ;
      sSink.ResolveForward(sFaceIds[ii], sSurvivors) ;
      if (sSurvivors.GetSize() > 0) { lFacesResolved++ ; }

      SmTArray<SmHistoryEdge> sOrigins ;
      sSink.GetOriginsFrom(sFaceIds[ii], sOrigins) ;
      for (ULONG jj = 0 ; jj < sOrigins.GetSize() ; jj++)
        {
          if (sOrigins[jj].m_eOrigin == SM_HO_OFFSET_FACE) { lOffsetFaceOrigins++ ; }
        }
    }
  CheckCount(lFacesResolved, 6, "every input face resolves to something in the result") ;
  Check(lOffsetFaceOrigins >= 6,
        "and each is recorded as the source of at least one offset face") ;

  // What an input face resolves to has to be a live face, not a record of one
  // that the final merge consumed on the way to the result.
  SmTArray<SmHistoryId> sSurvivors ;
  sSink.ResolveForward(sFaceIds[0], sSurvivors) ;
  ULONG lLiveFaces = 0 ;
  for (ii = 0 ; ii < sSurvivors.GetSize() ; ii++)
    {
      if (sSink.IsLive(sSurvivors[ii]) && sSink.KindOf(sSurvivors[ii]) == SM_HE_FACE)
        { lLiveFaces++ ; }
    }
  Check(lLiveFaces > 0, "and what it resolves to is a face that is still live") ;

  // Every edge of a box is convex, so every one of them should have had a cap
  // face built over it.
  ULONG lEdgeCaps = 0 ;
  for (ii = 0 ; ii < sEdgeIds.GetSize() ; ii++)
    {
      SmTArray<SmHistoryEdge> sOrigins ;
      sSink.GetOriginsFrom(sEdgeIds[ii], sOrigins) ;
      for (ULONG jj = 0 ; jj < sOrigins.GetSize() ; jj++)
        {
          if (sOrigins[jj].m_eOrigin == SM_HO_OFFSET_EDGE_CAP) { lEdgeCaps++ ; }
        }
    }
  Check(lEdgeCaps >= 12, "every convex edge generated at least one cap face") ;

  // The result is a solid with more faces than the input: six offsets plus the
  // caps. Reporting the count keeps an honest record of what was exercised.
  SmTArray<SmFace*> sOffsetFaces ;
  pOffset->GetFaces(sOffsetFaces) ;
  Check(sOffsetFaces.GetSize() > 6, "the result has more faces than the box did") ;

  sSink.Stop() ;
  Check(SmModelingHistorySink::GetInstalled(rContext) == NULL,
        "Stop gave the slot back, so a later producer finds nothing") ;

  delete pOffset ;
}

static void TestFilletProducer(SmContext & rContext)
{
  Banner ("a fillet records the seed edge of every strip it makes") ;

  SmModelingHistorySink sSink ;
  Check(sSink.Start(rContext) == SM_SUCCESS, "the sink installed itself") ;

  SmBrep * pBox = MakeBox(rContext) ;
  Check(pBox != NULL, "a box was built") ;
  if (pBox == NULL) { sSink.Stop() ; return ; }

  SmTArray<SmEdge*> sBoxEdges ;
  pBox->GetEdges(sBoxEdges) ;
  if (sBoxEdges.GetSize() == 0) { sSink.Stop() ; delete pBox ; return ; }

  SeedBrep(sSink, pBox) ;

  SmTArray<SmEdge*> sSeedEdges ;
  sSeedEdges.Add(sBoxEdges[0]) ;
  SmHistoryId sSeedId = sSink.IdOf(sBoxEdges[0]) ;
  Check(sSeedId.IsValid(), "the seed edge has an identity") ;

  // Constructed after Start, so that the executive picks the sink up from the
  // context the way an application that never hears of SetHistorySink would.
  SmFilletExecutive sExec(rContext, pBox) ;
  Check(sExec.GetHistorySink() == &sSink, "the fillet executive found the installed sink") ;

  SmStatus eStat = sExec.SetFilletParameters(pBox, sSeedEdges,
                                             SM_FSG_CIRCULAR, SM_FS_CONST_RADIUS,
                                             1.0, NULL, 0.0, 0.0, 0.0, 0.0) ;
  Check(eStat == SM_SUCCESS, "the fillet parameters were accepted") ;
  if (eStat == SM_SUCCESS) { eStat = sExec.DoFillet() ; }
  Check(eStat == SM_SUCCESS, "one edge of the box was filleted") ;

  if (eStat == SM_SUCCESS)
    {
      SmTArray<SmHistoryEdge> sOrigins ;
      sSink.GetOriginsFrom(sSeedId, sOrigins) ;
      ULONG lStrips = 0 ;
      for (ULONG jj = 0 ; jj < sOrigins.GetSize() ; jj++)
        {
          if (sOrigins[jj].m_eOrigin == SM_HO_FILLET_STRIP) { lStrips++ ; }
        }
      Check(lStrips >= 1, "the seed edge is recorded as the origin of a fillet strip") ;

      // A filleted edge is deleted and generates faces, which is the case the
      // plan singles out: removed, but not without images.
      SmTArray<SmHistoryId> sSurvivors ;
      sSink.ResolveForward(sSeedId, sSurvivors) ;
      Check(sSurvivors.GetSize() > 0, "and it resolves forward into the result anyway") ;

      ULONG lLiveFaces = 0 ;
      for (ULONG kk = 0 ; kk < sSurvivors.GetSize() ; kk++)
        {
          if (sSink.IsLive(sSurvivors[kk]) && sSink.KindOf(sSurvivors[kk]) == SM_HE_FACE)
            { lLiveFaces++ ; }
        }
      Check(lLiveFaces > 0, "and at least one of those is a live face") ;
    }

  sSink.Stop() ;
  delete pBox ;
}

// --------------------------------------------------------------------------------

int main()
{
  printf ("SmModelingHistorySink native test\n") ;

  SmContext sContext ;

  TestIdsAndKinds(sContext) ;
  TestCopyTransport(sContext) ;
  TestSplitTransport(sContext) ;
  TestDestructionAndAddressReuse(sContext) ;
  TestOriginRecords(sContext) ;
  TestChaining(sContext) ;
  TestTwoContexts() ;
  TestClear(sContext) ;
  TestNotInstalled(sContext) ;
  TestOffsetProducer(sContext) ;
  TestFilletProducer(sContext) ;

  printf ("\n%lu checks, %lu failures\n", s_lChecks, s_lFailures) ;
  return (s_lFailures == 0) ? 0 : 1 ;
}
