// SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

/*******************************************************************//**
* FILE NAME --- SmModelingHistorySink.cpp
* PURPOSE: Methods for SmModelingHistorySink and the record store it
*          keeps behind SmModelingHistoryData.
*
* NOTES:
*   What becomes an edge and what becomes a flag
*   --------------------------------------------
*   The sixteen notifications divide into three groups by what a history
*   can do with them.
*
*   IDENTITY-CARRYING events are the ones that move an identity from one
*   entity to another: SM_NO_CONSTRUCTION with a CopyFromObj, SM_NO_COPY,
*   SM_NO_SPLIT and SM_NO_SPLIT_IN_BREP, SM_NO_MERGE and
*   SM_NO_MERGE_IN_BREP, and SM_NO_COINCIDENT. These always record an
*   edge, assigning an ID to whichever endpoint does not have one yet.
*   They are recorded unconditionally rather than only when something is
*   already known, because the entities that take part in them are model
*   entities by construction -- a copy, a split or a merge is never a
*   scratch object -- and because making them conditional would mean that
*   a consumer which forgot to walk the input brep first got no history at
*   all instead of a complete one.
*
*   LIFECYCLE events say something about one entity without relating it
*   to another: SM_NO_ADD_TO_BREP, SM_NO_RM_FROM_BREP,
*   SM_NO_TRIM_NO_SPLIT_IN_BREP and SM_NO_CHANGE_GEOMETRY. These set a
*   flag on an entity that already has an ID and assign no new ones, so
*   they cannot grow the record set on their own.
*
*   SM_NO_DESTRUCTION retires: the address-to-ID mapping is dropped and
*   the record is marked not live, in that order, so that an allocator
*   handing the same address to a different object afterwards finds
*   nothing there and mints a fresh ID. This is the property that makes a
*   bridge ID safe where a raw pointer is not.
*
*   IGNORED events are SM_NO_PRE_EDIT, SM_NO_POST_EDIT,
*   SM_NO_CHANGE_OWNER, SM_NO_REG_PROPAGATION and SM_NO_UNKNOWN. The
*   first two carry no identity and fire in pairs around edits that the
*   other notifications already describe. SM_NO_CHANGE_OWNER moves
*   geometry between topology owners and its owner payload is hard-defined
*   to NULL by the SM_NO_GET_* macros, so there is nothing to read.
*   SM_NO_REG_PROPAGATION is skipped deliberately and not out of
*   convenience: its pData1 and pData2 are SmTArray<SmRegion*> smuggled
*   through SmObject* slots, and dereferencing them as objects is
*   undefined behaviour -- SmTrackTopologyChanges::Execute refuses them
*   for the same reason. Region ancestry across a Boolean is therefore not
*   covered by transport records; if a consumer needs it, it has to come
*   from a producer hook the way offset and fillet origins do.
*
*   Recording policy for edges
*   --------------------------
*   An edge is never recorded from an entity to itself. SM_NO_SPLIT_IN_BREP
*   and SM_NO_SPLIT both pass the original object back as the first child
*   when the kernel reuses it rather than allocating a second one, so
*   without that test every reuse would add a self-loop and
*   ResolveForward would report the origin of a split among its own images.
*
*   SM_NO_COINCIDENT records both directions. It is not a transformation
*   with a survivor and a loser, it is the discovery that two entities of
*   the two Boolean operands are the same thing, and which of them the
*   merge keeps is decided afterwards by code that does not notify. Whichever
*   one survives is therefore reachable from whichever one the consumer
*   holds, and the one that is freed drops out of the result because
*   ResolveForward reports live endpoints only.
**********************************************************************/

#include "StdAfx.h"
#include <SmModelingHistorySink.h>

#include <SmObject.h>
#include <SmTopoTypes.h>
#include <SmMessages.h>

#include <atomic>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Process-wide rather than per-thread, so that IDs minted by two sinks on
// two threads cannot collide in a consumer that composes them.
static std::atomic<ULONG> s_lNextSinkSerial(1) ;

static ULONG sm_NextSinkSerial()
{
  return s_lNextSinkSerial.fetch_add(1) ;
}

/*******************************************************************//**
PURPOSE: What one bridge ID knows about the entity it was minted for.
***********************************************************************/
struct SmHistoryRecord
{
  SmHistoryId         m_Id ;
  SmHistoryEntityKind m_eKind ;
  const SmObject    * m_cpAddress ;   // meaningful only while m_bLive

  SmBoolean m_bLive ;
  SmBoolean m_bAddedToBrep ;
  SmBoolean m_bRemovedFromBrep ;
  SmBoolean m_bGeometryChanged ;
  SmBoolean m_bBoundaryAdded ;

  SmHistoryRecord()
    : m_eKind(SM_HE_UNKNOWN), m_cpAddress(NULL), m_bLive(FALSE),
      m_bAddedToBrep(FALSE), m_bRemovedFromBrep(FALSE),
      m_bGeometryChanged(FALSE), m_bBoundaryAdded(FALSE) { }
} ;

/*******************************************************************//**
PURPOSE: Classify an SM_TYPE into the coarse kind a history reports.

NOTES: The ten topology constants are matched exactly because they are
       the kinds a consumer of an operation history asks about by name.
       Geometry is matched by family rather than exactly, because there
       are dozens of curve, surface and volume subclasses and a history
       that distinguished them would be reporting a fact nobody uses.

       The base-type predicates are modulo tests against the family base,
       so they have to be tried after the exact topology matches: a
       topology type is not in any geometry family, but the predicates are
       not mutually exclusive in the way a range test would be.
***********************************************************************/
static SmHistoryEntityKind sm_HistoryKindOfType(SM_TYPE lType)
{
  switch (lType)
    {
      case SmBrep_TYPE      : return SM_HE_BREP ;
      case SmRegion_TYPE    : return SM_HE_REGION ;
      case SmShell_TYPE     : return SM_HE_SHELL ;
      case SmFace_TYPE      : return SM_HE_FACE ;
      case SmLoop_TYPE      : return SM_HE_LOOP ;
      case SmFaceuse_TYPE   : return SM_HE_FACEUSE ;
      case SmEdgeuse_TYPE   : return SM_HE_EDGEUSE ;
      case SmVertexuse_TYPE : return SM_HE_VERTEXUSE ;
      case SmEdge_TYPE      : return SM_HE_EDGE ;
      case SmVertex_TYPE    : return SM_HE_VERTEX ;
      default : break ;
    }

  if (sm_Is_SURF_BASE_TYPE(lType)) { return SM_HE_SURFACE ; }
  if (sm_Is_CURV_BASE_TYPE(lType)) { return SM_HE_CURVE ; }
  if (sm_Is_VOL_BASE_TYPE (lType)) { return SM_HE_VOLUME ; }

  return SM_HE_OTHER ;
}

static const TCHAR * sm_HistoryKindName(SmHistoryEntityKind eKind)
{
  switch (eKind)
    {
      case SM_HE_BREP       : return _T("brep") ;
      case SM_HE_REGION     : return _T("region") ;
      case SM_HE_SHELL      : return _T("shell") ;
      case SM_HE_FACE       : return _T("face") ;
      case SM_HE_LOOP       : return _T("loop") ;
      case SM_HE_FACEUSE    : return _T("faceuse") ;
      case SM_HE_EDGEUSE    : return _T("edgeuse") ;
      case SM_HE_VERTEXUSE  : return _T("vertexuse") ;
      case SM_HE_EDGE       : return _T("edge") ;
      case SM_HE_VERTEX     : return _T("vertex") ;
      case SM_HE_SURFACE    : return _T("surface") ;
      case SM_HE_CURVE      : return _T("curve") ;
      case SM_HE_VOLUME     : return _T("volume") ;
      case SM_HE_OTHER      : return _T("other") ;
      default               : return _T("unknown") ;
    }
}

static const TCHAR * sm_HistoryTransportName(SmHistoryTransportKind eKind)
{
  switch (eKind)
    {
      case SM_HT_COPIED   : return _T("copied") ;
      case SM_HT_SPLIT    : return _T("split") ;
      case SM_HT_MERGED   : return _T("merged") ;
      case SM_HT_COINCIDENT : return _T("coincident") ;
      default             : return _T("-") ;
    }
}

static const TCHAR * sm_HistoryOriginName(SmHistoryOriginKind eKind)
{
  switch (eKind)
    {
      case SM_HO_OFFSET_FACE     : return _T("offset-face") ;
      case SM_HO_OFFSET_EDGE_CAP : return _T("offset-edge-cap") ;
      case SM_HO_OFFSET_VERT_CAP : return _T("offset-vert-cap") ;
      case SM_HO_SIDEWALL        : return _T("sidewall") ;
      case SM_HO_RETAINED_WALL   : return _T("retained-wall") ;
      case SM_HO_FILLET_STRIP    : return _T("fillet-strip") ;
      case SM_HO_FILLET_CORNER   : return _T("fillet-corner") ;
      case SM_HO_TRIMMED_SOURCE  : return _T("trimmed-source") ;
      case SM_HO_COPIED_SOURCE   : return _T("copied-source") ;
      default                    : return _T("-") ;
    }
}

/*******************************************************************//**
PURPOSE: Everything a sink holds.

NOTES: m_Records is indexed by (bridge index - 1), which is why the index
       counter never resets while a serial is in force: a gap between an
       ID and its record is not recoverable, and reusing an index would
       silently hand an old ID a new entity's record.

       m_OutEdges and m_InEdges hold indices into m_Edges rather than
       copies of the edges, so that appending an edge is one push_back
       plus two map insertions and reading it back is a lookup.
***********************************************************************/
class SmModelingHistoryData
{
 public:
  SmModelingHistoryData(ULONG lSinkSerial)
    : m_lSinkSerial(lSinkSerial), m_lNextIndex(1) { }

  ULONG GetSinkSerial() const { return m_lSinkSerial ; }

  // ---- identity -----------------------------------------------------

  SmHistoryId IdOf(const SmObject * cpObj) const
  {
    if (cpObj == NULL) { return SmHistoryId() ; }
    std::unordered_map<const SmObject *, SmHistoryId>::const_iterator itPos = m_AddressToId.find(cpObj) ;
    return (itPos == m_AddressToId.end()) ? SmHistoryId() : itPos->second ;
  }

  SmHistoryId FirstIdOf(const SmObject * cpObj) const
  {
    if (cpObj == NULL) { return SmHistoryId() ; }
    std::unordered_map<const SmObject *, SmHistoryId>::const_iterator itPos = m_AddressToFirstId.find(cpObj) ;
    return (itPos == m_AddressToFirstId.end()) ? SmHistoryId() : itPos->second ;
  }

  SmHistoryId IdFor(const SmObject * cpObj)
  {
    if (cpObj == NULL) { return SmHistoryId() ; }

    std::unordered_map<const SmObject *, SmHistoryId>::iterator itPos = m_AddressToId.find(cpObj) ;
    if (itPos != m_AddressToId.end())
      {
        const SmHistoryRecord * pRec = FindRecord(itPos->second) ;
        if (pRec != NULL && pRec->m_bLive) { return itPos->second ; }

        // Arriving here means the entity this address was mapped to was
        // destroyed and the allocator has since handed the same address to a
        // new one, which is a different entity and has to be a different
        // identity. The dead record keeps its ID and stays dead, because a
        // caller that named the destroyed entity while it was alive resolves
        // against it and must go on getting the answer "removed" rather than
        // suddenly being told about the newcomer.
        itPos->second = NewRecord(cpObj) ;
        return itPos->second ;
      }

    SmHistoryId sId = NewRecord(cpObj) ;
    m_AddressToId.insert(std::make_pair(cpObj, sId)) ;
    m_AddressToFirstId.insert(std::make_pair(cpObj, sId)) ;
    return sId ;
  }

  // Appends a live record for an entity and returns its ID. Writing the address
  // map is left to the caller, because whether the address is being mapped for
  // the first time or remapped over a dead record decides how it is written.
  SmHistoryId NewRecord(const SmObject * cpObj)
  {
    SmHistoryRecord sRec ;
    sRec.m_Id        = SmHistoryId(m_lSinkSerial, m_lNextIndex) ;
    sRec.m_eKind     = sm_HistoryKindOfType(cpObj->GetType()) ;
    sRec.m_cpAddress = cpObj ;
    sRec.m_bLive     = TRUE ;

    m_Records.push_back(sRec) ;
    m_lNextIndex++ ;

    return sRec.m_Id ;
  }

  // Marks the record dead and keeps the address mapping, because the address is
  // how a caller that named the entity while it was alive finds out what became
  // of it afterwards. IdOf() never dereferences, so asking about an address that
  // has gone is safe, and "the entity that was here is deleted" is the only
  // answer that lets a consumer report an input the operation removed rather
  // than an input it never heard of -- which for a history is the whole point.
  // The mapping is claimed back by IdFor() the moment a new entity appears at
  // the same address, which is what keeps the two entities apart.
  void Retire(const SmObject * cpObj)
  {
    if (cpObj == NULL) { return ; }

    std::unordered_map<const SmObject *, SmHistoryId>::const_iterator itPos = m_AddressToId.find(cpObj) ;
    if (itPos == m_AddressToId.end()) { return ; }

    SmHistoryRecord * pRec = FindRecord(itPos->second) ;
    if (pRec != NULL)
      {
        pRec->m_bLive     = FALSE ;
        pRec->m_cpAddress = cpObj ;   // kept for reporting, never dereferenced
      }
  }

  const SmHistoryRecord * FindRecord(const SmHistoryId & crId) const
    { return const_cast<SmModelingHistoryData *>(this)->FindRecord(crId) ; }

  SmHistoryRecord * FindRecord(const SmHistoryId & crId)
  {
    // The serial is checked before the range, because an ID from another
    // sink, or from this sink before its last Clear(), can hold an index
    // that is in range here and belongs to a different entity.
    if (!crId.IsValid() || crId.m_lSink != m_lSinkSerial) { return NULL ; }
    size_t stIndex = (size_t)(crId.m_lIndex - 1) ;
    if (stIndex >= m_Records.size()) { return NULL ; }
    return &m_Records[stIndex] ;
  }

  // ---- edges --------------------------------------------------------

  // Records from -> to. Silently drops NULL endpoints and self-edges, and
  // assigns IDs to whichever end does not have one, because an event that
  // carries an identity carries it whether or not anybody asked about the
  // entities beforehand.
  void Relate(SmHistoryTransportKind eTransport, const SmObject * cpFrom, const SmObject * cpTo)
  {
    if (cpFrom == NULL || cpTo == NULL || cpFrom == cpTo) { return ; }
    AddEdge(IdFor(cpFrom), IdFor(cpTo), eTransport, SM_HO_UNKNOWN) ;
  }

  void RelateOrigin(SmHistoryOriginKind eOrigin, const SmObject * cpFrom, const SmObject * cpTo)
  {
    if (cpFrom == NULL || cpTo == NULL || cpFrom == cpTo) { return ; }
    AddEdge(IdFor(cpFrom), IdFor(cpTo), SM_HT_NONE, eOrigin) ;
  }

  void AddEdge(const SmHistoryId & crFrom, const SmHistoryId & crTo,
               SmHistoryTransportKind eTransport, SmHistoryOriginKind eOrigin)
  {
    if (!crFrom.IsValid() || !crTo.IsValid() || crFrom == crTo) { return ; }

    SmHistoryEdge sEdge ;
    sEdge.m_From       = crFrom ;
    sEdge.m_To         = crTo ;
    sEdge.m_eTransport = eTransport ;
    sEdge.m_eOrigin    = eOrigin ;

    ULONG lEdge = (ULONG)m_Edges.size() ;
    m_Edges.push_back(sEdge) ;
    m_OutEdges[crFrom.m_lIndex].push_back(lEdge) ;
    m_InEdges [crTo.m_lIndex  ].push_back(lEdge) ;
  }

  ULONG CountEdges() const { return (ULONG)m_Edges.size() ; }
  ULONG CountIds()   const { return (ULONG)m_Records.size() ; }

  // ---- forward resolution -------------------------------------------

  // Walks out from crFrom and reports every live entity reachable, going
  // through dead ones without reporting them. The visited set is what makes
  // the bidirectional SM_NO_COINCIDENT edges and any merge/split diamond
  // terminate, and also what makes each survivor appear once however many
  // routes reach it.
  ULONG ResolveForward(const SmHistoryId & crFrom, SmTArray<SmHistoryId> & rSurvivors,
                       SmBoolean bStopAtLive) const
  {
    rSurvivors.RemoveAll() ;

    if (FindRecord(crFrom) == NULL) { return 0 ; }

    std::vector<ULONG>          vQueue ;
    std::unordered_set<ULONG>   sVisited ;

    vQueue.push_back(crFrom.m_lIndex) ;
    sVisited.insert(crFrom.m_lIndex) ;

    for (size_t stHead = 0 ; stHead < vQueue.size() ; stHead++)
      {
        ULONG lIndex = vQueue[stHead] ;

        std::unordered_map<ULONG, std::vector<ULONG> >::const_iterator itPos = m_OutEdges.find(lIndex) ;
        if (itPos == m_OutEdges.end()) { continue ; }

        for (size_t st = 0 ; st < itPos->second.size() ; st++)
          {
            const SmHistoryEdge & crEdge = m_Edges[itPos->second[st]] ;
            ULONG lNext = crEdge.m_To.m_lIndex ;

            if (sVisited.find(lNext) != sVisited.end()) { continue ; }
            sVisited.insert(lNext) ;

            const SmHistoryRecord * pRec = FindRecord(crEdge.m_To) ;
            SmBoolean bLive = (pRec != NULL && pRec->m_bLive) ;

            if (bLive) { rSurvivors.Add(crEdge.m_To) ; }

            // A live endpoint ends this path when the caller asked for the
            // first live entity on it; a dead one is always stepped over,
            // because it is exactly the intermediate that has to be
            // transparent for a generated-then-split face to resolve.
            if (!bLive || !bStopAtLive) { vQueue.push_back(lNext) ; }
          }
      }

    return rSurvivors.GetSize() ;
  }

  // ---- lifecycle flags ------------------------------------------------

  void SetFlag(const SmHistoryId & crId, ULONG lWhich)
  {
    SmHistoryRecord * pRec = FindRecord(crId) ;
    if (pRec == NULL) { return ; }

    switch (lWhich)
      {
        case 0 : pRec->m_bAddedToBrep     = TRUE ; break ;
        case 1 : pRec->m_bRemovedFromBrep = TRUE ; break ;
        case 2 : pRec->m_bGeometryChanged = TRUE ; break ;
        case 3 : pRec->m_bBoundaryAdded   = TRUE ; break ;
        default : break ;
      }
  }

  void FlagIfKnown(SmObject * pObj, ULONG lWhich)
  {
    SmHistoryId sId = IdOf(pObj) ;
    if (sId.IsValid()) { SetFlag(sId, lWhich) ; }
  }

  // ---- reset ----------------------------------------------------------

  // Takes a fresh serial as well as emptying the containers. Without that
  // the indices would restart at 1 and an ID handed out before the clear
  // would find a record belonging to a different entity, which is worse
  // than finding none.
  void Clear()
  {
    m_AddressToId.clear() ;
    m_AddressToFirstId.clear() ;
    m_Records.clear() ;
    m_Edges.clear() ;
    m_OutEdges.clear() ;
    m_InEdges.clear() ;
    m_lNextIndex  = 1 ;
    m_lSinkSerial = sm_NextSinkSerial() ;
  }

  ULONG                            m_lSinkSerial ;
  ULONG                            m_lNextIndex ;
  std::vector<SmHistoryRecord>     m_Records ;
  std::vector<SmHistoryEdge>       m_Edges ;

  // The identity an address carries now, and the one it was first given. The
  // two come apart the moment the allocator hands a freed address to a new
  // entity, and which of them is the right answer depends on when the caller
  // captured the pointer it is asking about: a producer holding a live one asks
  // the first map, a consumer holding one captured before the operation asks
  // the second. Keeping both is what lets an operation destroy its input and
  // reuse the addresses without the input's history going with them.
  std::unordered_map<const SmObject *, SmHistoryId> m_AddressToId ;
  std::unordered_map<const SmObject *, SmHistoryId> m_AddressToFirstId ;
  std::unordered_map<ULONG, std::vector<ULONG> >    m_OutEdges ;
  std::unordered_map<ULONG, std::vector<ULONG> >    m_InEdges ;
} ;

/*******************************************************************//**
PURPOSE: Constructor

NOTES: The serial is drawn here rather than at Start(), because IDs are
       meaningful for a sink that was never installed -- a producer can be
       handed one to write origin records into without the notification
       stream being involved at all.
***********************************************************************/
SmModelingHistorySink::SmModelingHistorySink()
  : m_pData(NULL), m_lSinkSerial(sm_NextSinkSerial())
{
  m_pData = new SmModelingHistoryData(m_lSinkSerial) ;
}

/*******************************************************************//**
PURPOSE: Destructor

NOTES: Gives the slots back before freeing the records. The order matters:
       a notification arriving after the data is gone and before the slot
       is released would be delivered to a sink with nothing to write into.
***********************************************************************/
SmModelingHistorySink::~SmModelingHistorySink()
{
  Stop() ;

  delete m_pData ;
  m_pData = NULL ;
}

/*******************************************************************//**
PURPOSE: Take the user notification slot of one context.

NOTES: The slot is written through a non-const SmContext pointer even
       though the caller's reference is const, because
       SmContext::GetUserNotifyCallback() is const and
       SetUserNotifyCallback() is not, and an object reaches its context as
       a const pointer. SmTrackTopologyChanges does the same cast for the
       system slot.

       Unlike the system slot, the user one is not asserted single-level,
       so nothing here has to refuse to nest -- but a second Start() on the
       same context is still refused, because it would save this sink as
       its own predecessor and Stop() would then restore the sink into a
       slot it is about to leave.
***********************************************************************/
SmStatus SmModelingHistorySink::Start(const SmContext & crContext)
{
  ULONG lCount = m_Contexts.GetSize() ;
  for (ULONG ii = 0 ; ii < lCount ; ii++)
    {
      if (m_Contexts[ii] == &crContext) { return SM_ERR ; }
    }

  SmContext * pContext = (SmContext *)&crContext ;

  SmNotifyCallback * pPrevious = pContext->GetUserNotifyCallback() ;
  pContext->SetUserNotifyCallback(this) ;

  m_Contexts.Add(&crContext) ;
  m_Previous.Add(pPrevious) ;

  return SM_SUCCESS ;
}

/*******************************************************************//**
PURPOSE: Give every slot back.

NOTES: Each slot is written back only if this sink is still the one in it.
       A consumer that installed its own callback over a started sink has
       taken responsibility for the slot, and putting the saved value back
       would drop that callback without telling anybody.
***********************************************************************/
SmStatus SmModelingHistorySink::Stop()
{
  ULONG lCount = m_Contexts.GetSize() ;
  for (ULONG ii = 0 ; ii < lCount ; ii++)
    {
      if (IsLoaded(ii))
        {
          SmContext * pContext = (SmContext *)m_Contexts[ii] ;
          pContext->SetUserNotifyCallback(m_Previous[ii]) ;
        }
    }

  m_Contexts.RemoveAll() ;
  m_Previous.RemoveAll() ;

  return SM_SUCCESS ;
}

SmBoolean SmModelingHistorySink::IsStarted() const
{
  return m_Contexts.GetSize() > 0 ;
}

SmModelingHistorySink * SmModelingHistorySink::GetInstalled(const SmContext & crContext)
{
  return dynamic_cast<SmModelingHistorySink *>(crContext.GetUserNotifyCallback()) ;
}

SmBoolean SmModelingHistorySink::IsLoaded(ULONG lIndex) const
{
  if (lIndex >= m_Contexts.GetSize()) { return FALSE ; }

  const SmContext * cpContext = m_Contexts[lIndex] ;
  return (cpContext != NULL && cpContext->GetUserNotifyCallback() == (SmNotifyCallback *)this) ;
}

const SmContext * SmModelingHistorySink::GetContext(ULONG lIndex) const
{
  return (lIndex < m_Contexts.GetSize()) ? m_Contexts[lIndex] : NULL ;
}

/*******************************************************************//**
PURPOSE: The ID already assigned to an entity, or an invalid one.
***********************************************************************/
SmHistoryId SmModelingHistorySink::IdOf(const SmObject * cpObj) const
{
  return m_pData->IdOf(cpObj) ;
}

/*******************************************************************//**
PURPOSE: The ID an address was first given, which is the one a caller
         holding a pointer captured before the operation has to ask about.
***********************************************************************/
SmHistoryId SmModelingHistorySink::FirstIdOf(const SmObject * cpObj) const
{
  return m_pData->FirstIdOf(cpObj) ;
}

/*******************************************************************//**
PURPOSE: The ID of an entity, assigning one the first time it is asked.
***********************************************************************/
SmHistoryId SmModelingHistorySink::IdFor(const SmObject * cpObj)
{
  return m_pData->IdFor(cpObj) ;
}

SmHistoryEntityKind SmModelingHistorySink::KindOf(const SmHistoryId & crId) const
{
  const SmHistoryRecord * pRec = m_pData->FindRecord(crId) ;
  return (pRec != NULL) ? pRec->m_eKind : SM_HE_UNKNOWN ;
}

SmBoolean SmModelingHistorySink::IsLive(const SmHistoryId & crId) const
{
  const SmHistoryRecord * pRec = m_pData->FindRecord(crId) ;
  return (pRec != NULL) ? pRec->m_bLive : FALSE ;
}

SmBoolean SmModelingHistorySink::IsDeleted(const SmHistoryId & crId) const
{
  // A record that is absent is not a deletion. It is an ID this sink has
  // never heard of, or one it dropped at Clear(), and reporting either as
  // "deleted" would turn every miss into a claim that the entity was
  // removed by the operation.
  const SmHistoryRecord * pRec = m_pData->FindRecord(crId) ;
  return (pRec != NULL && !pRec->m_bLive) ;
}

SmBoolean SmModelingHistorySink::WasRemovedFromBrep(const SmHistoryId & crId) const
{
  const SmHistoryRecord * pRec = m_pData->FindRecord(crId) ;
  return (pRec != NULL) ? pRec->m_bRemovedFromBrep : FALSE ;
}

SmBoolean SmModelingHistorySink::HadGeometryChanged(const SmHistoryId & crId) const
{
  const SmHistoryRecord * pRec = m_pData->FindRecord(crId) ;
  return (pRec != NULL) ? pRec->m_bGeometryChanged : FALSE ;
}

const SmObject * SmModelingHistorySink::AddressOf(const SmHistoryId & crId) const
{
  const SmHistoryRecord * pRec = m_pData->FindRecord(crId) ;
  return (pRec != NULL) ? pRec->m_cpAddress : NULL ;
}

/*******************************************************************//**
PURPOSE: Record why an entity exists, as the producer that made it knows.

NOTES: NULL sources are ignored rather than rejected so that a producer
       can pass whatever it happens to hold. A target of NULL records
       nothing at all: an origin without a target has nowhere to be read
       back from.
***********************************************************************/
void SmModelingHistorySink::AddOrigin(SmHistoryOriginKind eKind, const SmObject * cpTarget,
                                      const SmObject * cpSource1, const SmObject * cpSource2,
                                      const SmObject * cpSource3)
{
  if (cpTarget == NULL) { return ; }

  m_pData->RelateOrigin(eKind, cpSource1, cpTarget) ;
  m_pData->RelateOrigin(eKind, cpSource2, cpTarget) ;
  m_pData->RelateOrigin(eKind, cpSource3, cpTarget) ;
}

/*******************************************************************//**
PURPOSE: Record one transport event directly.

NOTES: Available to a producer that has already interpreted what happened
       and does not want the sink to infer it from a notification.
***********************************************************************/
void SmModelingHistorySink::Record(SmHistoryTransportKind eKind, SmObject * pSubject,
                                   SmObject * pOther1, SmObject * pOther2)
{
  switch (eKind)
    {
      case SM_HT_COPIED :
      case SM_HT_SPLIT :
        // pSubject is the source, the others are what came out of it.
        m_pData->Relate(eKind, pSubject, pOther1) ;
        m_pData->Relate(eKind, pSubject, pOther2) ;
        break ;

      case SM_HT_MERGED :
      case SM_HT_COINCIDENT :
        // pSubject is the one absorbed, pOther1 the one that carries on.
        m_pData->Relate(eKind, pSubject, pOther1) ;
        break ;

      case SM_HT_ADDED_TO_BREP :     m_pData->FlagIfKnown(pSubject, 0) ; break ;
      case SM_HT_REMOVED_FROM_BREP : m_pData->FlagIfKnown(pSubject, 1) ; break ;
      case SM_HT_GEOMETRY_CHANGED :  m_pData->FlagIfKnown(pSubject, 2) ; break ;
      case SM_HT_BOUNDARY_ADDED :    m_pData->FlagIfKnown(pSubject, 3) ; break ;
      case SM_HT_DESTROYED :         m_pData->Retire(pSubject) ;          break ;

      default : break ;
    }
}

/*******************************************************************//**
PURPOSE: Take one notification and turn it into records.

NOTES:        event                | caller      |  pData1  | pData2                | pData3
       ----------------------------+-------------+----------+-----------------------+--------------------------
        SM_NO_ADD_TO_BREP          | Brep        | AddObj   | Brep                  | AddObj's GeomPtr or NULL
        SM_NO_SPLIT_IN_BREP        | Brep/TopoObj| OrigObj  | Child1                | Child2
        SM_NO_MERGE_IN_BREP        | Brep/TopoObj| SurvObj  | DelObj                | Brep
        SM_NO_TRIM_NO_SPLIT_IN_BREP| Brep        | TgtObj   | AddedBndryObj         | NULL
        SM_NO_COINCIDENT           | BrepA       | BrepAObj | BrepBObj              | BrepB
        SM_NO_RM_FROM_BREP         | Brep        | RmObj    | Brep                  | RmObj's GeomPtr or NULL
        SM_NO_CHANGE_GEOMETRY      | TopoObj     | NewGeom  | Brep or NULL          | OldGeom or NULL
        SM_NO_CHANGE_OWNER         | GeomObj     | NewOwner | NewOwner Brep or NULL | OldOwner or NULL
        SM_NO_CONSTRUCTION         | NewObj      | NewObj   | CopyFromObj or NULL   | NULL
        SM_NO_COPY                 | FromObj     | ToObj    | ToObj's Owner or NULL | FromObj's Owner or NULL
        SM_NO_SPLIT                | SplitGeomObj| Child1   | Child2                | SplitObj's Owner or NULL
        SM_NO_MERGE                | MergeGeomObj| OrigObj1 | OrigObj2              | MergeObj's Owner or NULL
        SM_NO_DESTRUCTION          | DelObj      | DelObj   |  NULL                 |  NULL

       Always returns SM_SUCCESS. SmObject::Notify() is void and discards
       whatever this returns, so a failure here would be a failure nobody
       hears about, and a sink that tried to reject an operation would
       appear to have accepted it.
***********************************************************************/
SmStatus SmModelingHistorySink::Execute(SmNotifyOperation eAction, SmObject * pObj,
                                        SmObject * pData1, SmObject * pData2,
                                        SmObject * pData3)
{
  switch (eAction)
    {
      case SM_NO_CONSTRUCTION :
        // pData1 is the new object again and is NULL in several
        // constructors, so the caller is the only reliable handle on it.
        // A construction with no CopyFromObj is not recorded: that is every
        // scratch curve and surface an algorithm makes on the way to
        // something else, and giving each one an ID would make the record
        // set a multiple of the model for no gain in what can be resolved.
        if (pData2 != NULL) { m_pData->Relate(SM_HT_COPIED, pData2, pObj) ; }
        break ;

      case SM_NO_COPY :
        m_pData->Relate(SM_HT_COPIED, pObj, pData1) ;
        break ;

      case SM_NO_SPLIT_IN_BREP :
        m_pData->Relate(SM_HT_SPLIT, pData1, pData2) ;
        m_pData->Relate(SM_HT_SPLIT, pData1, pData3) ;
        break ;

      case SM_NO_SPLIT :
        m_pData->Relate(SM_HT_SPLIT, pObj, pData1) ;
        m_pData->Relate(SM_HT_SPLIT, pObj, pData2) ;
        break ;

      case SM_NO_MERGE_IN_BREP :
      case SM_NO_MERGE :
        // pData1 survives, pData2 is absorbed. The edge points the way
        // identity travels, which is from the loser to the winner.
        m_pData->Relate(SM_HT_MERGED, pData2, pData1) ;
        break ;

      case SM_NO_COINCIDENT :
        // Both ways: see the file header.
        m_pData->Relate(SM_HT_COINCIDENT, pData1, pData2) ;
        m_pData->Relate(SM_HT_COINCIDENT, pData2, pData1) ;
        break ;

      case SM_NO_ADD_TO_BREP :
        m_pData->FlagIfKnown(pData1, 0) ;
        break ;

      case SM_NO_RM_FROM_BREP :
        m_pData->FlagIfKnown(pData1, 1) ;
        break ;

      case SM_NO_TRIM_NO_SPLIT_IN_BREP :
        m_pData->FlagIfKnown(pData1, 3) ;
        break ;

      case SM_NO_CHANGE_GEOMETRY :
        m_pData->FlagIfKnown(pObj, 2) ;
        break ;

      case SM_NO_DESTRUCTION :
        m_pData->Retire(pObj) ;
        break ;

      case SM_NO_REG_PROPAGATION :
        // pData1 and pData2 are SmTArray<SmRegion*> behind SmObject* and
        // must not be touched. See the file header.
        break ;

      case SM_NO_CHANGE_OWNER :
      case SM_NO_PRE_EDIT :
      case SM_NO_POST_EDIT :
      case SM_NO_UNKNOWN :
      default :
        break ;
    }

  // Hand the event on to whatever the slot held before, in the order the
  // contexts were started. An application callback that was installed
  // before the sink has to keep seeing the stream, or installing a history
  // collector would silently turn off somebody else's feature.
  ULONG lCount = m_Contexts.GetSize() ;
  for (ULONG ii = 0 ; ii < lCount ; ii++)
    {
      SmNotifyCallback * pPrevious = m_Previous[ii] ;
      if (pPrevious != NULL && pPrevious != this)
        {
          pPrevious->Execute(eAction, pObj, pData1, pData2, pData3) ;
        }
    }

  return SM_SUCCESS ;
}

/*******************************************************************//**
PURPOSE: Every live entity reachable from an ID.
***********************************************************************/
ULONG SmModelingHistorySink::ResolveForward(const SmHistoryId & crId,
                                            SmTArray<SmHistoryId> & rSurvivors) const
{
  return m_pData->ResolveForward(crId, rSurvivors, FALSE) ;
}

/*******************************************************************//**
PURPOSE: The first live entity on each path out of an ID.
***********************************************************************/
ULONG SmModelingHistorySink::ResolveForwardOneStep(const SmHistoryId & crId,
                                                   SmTArray<SmHistoryId> & rImages) const
{
  return m_pData->ResolveForward(crId, rImages, TRUE) ;
}

/*******************************************************************//**
PURPOSE: The origin edges recorded for a target.

NOTES: Appends, so that a caller can accumulate across several targets
       without copying. Origin edges only: the transport edges into the
       same entity are how it got there, not why it exists, and mixing the
       two would make a consumer that asked for the reason a face is an
       offset face also be told it was copied.
***********************************************************************/
ULONG SmModelingHistorySink::GetOriginsOf(const SmHistoryId & crTarget,
                                          SmTArray<SmHistoryEdge> & rEdges) const
{
  if (!crTarget.IsValid() || crTarget.m_lSink != m_pData->GetSinkSerial()) { return 0 ; }

  ULONG lAdded = 0 ;
  std::unordered_map<ULONG, std::vector<ULONG> >::const_iterator itPos
    = m_pData->m_InEdges.find(crTarget.m_lIndex) ;

  if (itPos != m_pData->m_InEdges.end())
    {
      for (size_t st = 0 ; st < itPos->second.size() ; st++)
        {
          const SmHistoryEdge & crEdge = m_pData->m_Edges[itPos->second[st]] ;
          if (crEdge.m_eOrigin != SM_HO_UNKNOWN) { rEdges.Add(crEdge) ; lAdded++ ; }
        }
    }

  return lAdded ;
}

ULONG SmModelingHistorySink::GetOriginsFrom(const SmHistoryId & crSource,
                                            SmTArray<SmHistoryEdge> & rEdges) const
{
  if (!crSource.IsValid() || crSource.m_lSink != m_pData->GetSinkSerial()) { return 0 ; }

  ULONG lAdded = 0 ;
  std::unordered_map<ULONG, std::vector<ULONG> >::const_iterator itPos
    = m_pData->m_OutEdges.find(crSource.m_lIndex) ;

  if (itPos != m_pData->m_OutEdges.end())
    {
      for (size_t st = 0 ; st < itPos->second.size() ; st++)
        {
          const SmHistoryEdge & crEdge = m_pData->m_Edges[itPos->second[st]] ;
          if (crEdge.m_eOrigin != SM_HO_UNKNOWN) { rEdges.Add(crEdge) ; lAdded++ ; }
        }
    }

  return lAdded ;
}

ULONG SmModelingHistorySink::GetAllEdges(SmTArray<SmHistoryEdge> & rEdges) const
{
  ULONG lCount = m_pData->CountEdges() ;
  for (ULONG ii = 0 ; ii < lCount ; ii++)
    {
      rEdges.Add(m_pData->m_Edges[ii]) ;
    }
  return lCount ;
}

ULONG SmModelingHistorySink::CountEdges() const
{
  return m_pData->CountEdges() ;
}

ULONG SmModelingHistorySink::CountIds() const
{
  return m_pData->CountIds() ;
}

/*******************************************************************//**
PURPOSE: Drop every record, keeping the sink installed.

NOTES: Also takes a fresh serial, so the IDs handed out before the clear
       stop resolving instead of silently naming whatever occupies their
       old slots. A caller holding one will see it reported as unknown and
       not live, which is the honest answer.

       The installed slot keeps its serial half unchanged from the point of
       view of GetSinkSerial(), which reports the serial now in force.
***********************************************************************/
void SmModelingHistorySink::Clear()
{
  m_pData->Clear() ;
  m_lSinkSerial = m_pData->GetSinkSerial() ;
}

/*******************************************************************//**
PURPOSE: Pretty print.

NOTES: Terse by default, because the interesting question when a history
       looks wrong is nearly always "which relation is missing" rather than
       "what is every entity", and a full dump of a real operation is
       thousands of lines.
***********************************************************************/
void SmModelingHistorySink::Dump(SmBoolean bTerse) const
{
  TCHAR sBuff[SM_TBLOCK_SIZE] ;

  smos_sprintf(sBuff, _T("\nSmModelingHistorySink [0x%p] serial %ld, %s, %ld ids, %ld edges"),
               (void *)this, (long)m_lSinkSerial,
               IsStarted() ? _T("started") : _T("not started"),
               (long)CountIds(), (long)CountEdges()) ;
  smos_WriteBuffer(sBuff) ;

  ULONG lContexts = m_Contexts.GetSize() ;
  for (ULONG ii = 0 ; ii < lContexts ; ii++)
    {
      smos_sprintf(sBuff, _T("\n  context %ld [0x%p] slot %s, previous [0x%p]"),
                   (long)ii, (void *)m_Contexts[ii],
                   IsLoaded(ii) ? _T("ours") : _T("taken over"),
                   (void *)m_Previous[ii]) ;
      smos_WriteBuffer(sBuff) ;
    }

  if (bTerse) { return ; }

  ULONG lEdges = m_pData->CountEdges() ;
  for (ULONG jj = 0 ; jj < lEdges ; jj++)
    {
      const SmHistoryEdge & crEdge = m_pData->m_Edges[jj] ;

      const SmHistoryRecord * pFrom = m_pData->FindRecord(crEdge.m_From) ;
      const SmHistoryRecord * pTo   = m_pData->FindRecord(crEdge.m_To) ;

      smos_sprintf(sBuff, _T("\n  [%4ld] %ld %s%s -> %ld %s%s : %s %s"),
                   (long)jj,
                   (long)crEdge.m_From.m_lIndex,
                   (pFrom != NULL) ? sm_HistoryKindName(pFrom->m_eKind) : _T("?"),
                   (pFrom != NULL && !pFrom->m_bLive) ? _T("(gone)") : _T(""),
                   (long)crEdge.m_To.m_lIndex,
                   (pTo != NULL) ? sm_HistoryKindName(pTo->m_eKind) : _T("?"),
                   (pTo != NULL && !pTo->m_bLive) ? _T("(gone)") : _T(""),
                   sm_HistoryTransportName(crEdge.m_eTransport),
                   sm_HistoryOriginName(crEdge.m_eOrigin)) ;
      smos_WriteBuffer(sBuff) ;
    }
}
