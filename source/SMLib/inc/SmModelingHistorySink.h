// SPDX-FileCopyrightText: Copyright (c) 2026 NVIDIA CORPORATION & AFFILIATES. All rights reserved.
// SPDX-License-Identifier: Apache-2.0

/*******************************************************************//**
* FILE NAME --- SmModelingHistorySink.h
* PURPOSE: Collect the provenance of a modeling operation: which input
*          entity produced which output entity, by what route, and what
*          became of everything in between.
*
* NOTES:
*   Why this exists
*   ---------------
*   SmTrackTopologyChanges answers "which faces, edges and vertices were
*   added, removed or re-geometrised during this operation". That is a
*   set of entities, and an operation history is a relation between them:
*   a consumer that has to say "the face you selected generated these two
*   faces in the result, and the edge you selected was deleted after
*   generating that one" cannot get there from three sets, because nothing
*   in them says which output came from which input. It also tracks faces,
*   edges and vertices only, so faceuses, edgeuses, shells and regions --
*   exactly the entities an offset or a fillet is organised around -- are
*   invisible to it, and its removed list is a list of stale pointers that
*   an allocator is free to hand out again.
*
*   So this class records relations rather than sets, covers every topology
*   and geometry kind, and identifies entities by a bridge ID that survives
*   both destruction and address reuse.
*
*   Two kinds of record
*   -------------------
*   A TRANSPORT record says what the kernel did to an entity while it was
*   getting on with the operation: it was constructed, copied from another,
*   added to a brep, removed from one, split into two, merged with another,
*   found coincident with one from the other operand of a Boolean, had its
*   geometry replaced, or was destroyed. These come from the notification
*   stream and cost the producer code nothing.
*
*   An ORIGIN record says why an entity exists at all: this offset face came
*   from that source face, this fillet strip came from that selected edge,
*   this corner patch came from that vertex and those incident edges, this
*   sidewall came from that boundary edgeuse. The kernel knows this only at
*   the moment it creates the thing, and in several places it forgets it
*   again immediately afterwards -- SmOffsetExecutive clears m_vFUToF and its
*   siblings before the final merge, and SmFilletGeom::MakeFaceBrep does not
*   return the face it made -- so origin records are written by the producers
*   themselves, at the point of creation, through AddOrigin().
*
*   Composition
*   -------------
*   Both kinds are edges in one directed graph over bridge IDs, and the
*   answer a consumer wants is the transitive closure of it: ResolveForward()
*   on an input ID returns every ID reachable from it that still names a live
*   entity. That composes an origin edge with however many splits, merges,
*   copies and Boolean coincidences followed it, which is the whole point --
*   a face that was generated and then split twice has two final images and no
*   live intermediate, and a face that was merged away has none of its own and
*   contributes to the survivor's.
*
*   Installing it
*   -------------
*   The sink is an SmNotifyCallback and loads itself into the context's USER
*   notification slot, which nothing in SMLib itself uses (the healing
*   subsystem owns the system slot through SmTrackTopologyChanges, and that
*   slot is single-level and asserted non-nestable). Any callback already
*   installed there is preserved and called after the sink has done its work,
*   and put back by Stop(). The RAII pair Start()/Stop() is what a scoped
*   operation should use.
*
*   SmObject::Notify() is void and discards the SmStatus that Execute()
*   returns, so a sink cannot fail an operation and must not try to: it
*   observes. Execute() always returns SM_SUCCESS.
*
*   Every entry point that accepts one takes it as an optional pointer that
*   defaults to NULL, and every hook is guarded by a null test, so a kernel
*   built with this extension behaves exactly as it did without one when no
*   sink is supplied. Detection is by SM_HISTORY_VERSION in SmConfig.h, which
*   an unpatched kernel does not define at all.
**********************************************************************/

#ifndef __SM_MODELING_HISTORY_SINK_H__
#define __SM_MODELING_HISTORY_SINK_H__

#include <SmTypes.h>
#include <SmContext.h>
#include <SmTArray.h>

/*******************************************************************//**
PURPOSE: The identity of an entity as this sink knows it.

NOTES: Two numbers rather than one, because a sink is scoped to an
       operation and a consumer composes several of them. The serial
       says which sink assigned the index, so an ID from one operation
       can never be mistaken for one from another even if the two happen
       to have counted to the same place; and it is the pair that lets a
       consumer detect that an ID has outlived the sink that minted it.

       The index starts at 1, so an all-zero SmHistoryId is the invalid
       one. That matters more than it looks: SmTArray::SetSize() memsets
       and calls no constructor, so every element of a resized array is
       the all-zero value whether or not this constructor ever ran, and
       invalid-has-to-mean-zero is what makes that safe.
***********************************************************************/
struct SmHistoryId
{
  ULONG m_lSink;      // serial of the sink that assigned this ID
  ULONG m_lIndex;     // entity generation within that sink, 0 = invalid

  SmHistoryId() : m_lSink(0), m_lIndex(0) { }
  SmHistoryId(ULONG lSink, ULONG lIndex) : m_lSink(lSink), m_lIndex(lIndex) { }

  SmBoolean IsValid() const { return m_lIndex != 0 ; }

  SmBoolean operator==(const SmHistoryId & crOther) const
    { return m_lSink == crOther.m_lSink && m_lIndex == crOther.m_lIndex ; }
  SmBoolean operator!=(const SmHistoryId & crOther) const
    { return !(*this == crOther) ; }
} ;

/*******************************************************************//**
PURPOSE: What kind of thing an ID names.

NOTES: Recorded per ID rather than asked of the pointer afterwards,
       because the pointer is exactly what stops being usable: a
       destroyed entity's address may be handed to a different object by
       the next allocation, and asking that object what it is would give
       a confident wrong answer. The kind is taken at the moment the ID
       is assigned and never re-read.
***********************************************************************/
enum SmHistoryEntityKind {
  SM_HE_UNKNOWN = 0,
  SM_HE_BREP,
  SM_HE_REGION,
  SM_HE_SHELL,
  SM_HE_FACE,
  SM_HE_LOOP,
  SM_HE_FACEUSE,
  SM_HE_EDGEUSE,
  SM_HE_VERTEXUSE,
  SM_HE_EDGE,
  SM_HE_VERTEX,
  SM_HE_SURFACE,
  SM_HE_CURVE,
  SM_HE_VOLUME,
  SM_HE_OTHER
} ;

/*******************************************************************//**
PURPOSE: What the kernel did to an entity while the operation ran.

NOTES: One value per notification the sink pays attention to. The ones
       that carry identity forward are COPIED, SPLIT, MERGED and
       COINCIDENT; DESTROYED is the one that ends a path. REMOVED is
       not DESTROYED: an entity taken out of a brep is usually about to
       be put into another one, and only the destruction notification
       says it is gone for good.
***********************************************************************/
enum SmHistoryTransportKind {
  SM_HT_NONE = 0,
  SM_HT_CONSTRUCTED,       // came into existence, possibly as a copy of another
  SM_HT_COPIED,            // FromObj -> ToObj
  SM_HT_ADDED_TO_BREP,     // now a member of a brep
  SM_HT_REMOVED_FROM_BREP, // no longer a member, not necessarily gone
  SM_HT_SPLIT,             // one became two
  SM_HT_MERGED,            // two became one, the second absorbed by the first
  SM_HT_COINCIDENT,        // identified with an entity of the other Boolean operand
  SM_HT_GEOMETRY_CHANGED,  // same topology, different geometry underneath
  SM_HT_BOUNDARY_ADDED,    // a boundary edge or vertex added to a face or edge without splitting it
  SM_HT_DESTROYED          // freed; the address it held means nothing from here on
} ;

/*******************************************************************//**
PURPOSE: Why an entity exists, as the producer that made it knows.

NOTES: These are the relations the notification stream cannot supply,
       because they are a fact about the algorithm rather than about the
       topology graph. They are written by the executives at the point
       of creation and are the only thing that distinguishes an offset
       face from the cap face that closed a gap next to it -- both are
       new faces in the same brep as far as the notifications are
       concerned.
***********************************************************************/
enum SmHistoryOriginKind {
  SM_HO_UNKNOWN = 0,
  SM_HO_OFFSET_FACE,      // source face or faceuse -> its offset
  SM_HO_OFFSET_EDGE_CAP,  // source edge -> the face joining or capping it
  SM_HO_OFFSET_VERT_CAP,  // source vertex -> the corner face at it
  SM_HO_SIDEWALL,         // boundary edgeuse -> the wall ruled to its offset
  SM_HO_RETAINED_WALL,    // original wall geometry kept or copied rather than offset
  SM_HO_FILLET_STRIP,     // selected seed edge -> a fillet strip face
  SM_HO_FILLET_CORNER,    // seed vertex and its incident edges -> a corner patch
  SM_HO_TRIMMED_SOURCE,   // source face trimmed or replaced by the operation
  SM_HO_COPIED_SOURCE     // source entity carried into the result unchanged
} ;

/*******************************************************************//**
PURPOSE: A single recorded edge, as a consumer reads it back.
***********************************************************************/
struct SmHistoryEdge
{
  SmHistoryId m_From;
  SmHistoryId m_To;
  SmHistoryTransportKind m_eTransport;  // SM_HT_NONE when this is an origin edge
  SmHistoryOriginKind    m_eOrigin;     // SM_HO_UNKNOWN when this is a transport edge

  SmHistoryEdge()
    : m_eTransport(SM_HT_NONE), m_eOrigin(SM_HO_UNKNOWN) { }
} ;

// Opaque. Everything the sink holds lives behind it, so that a consumer
// including this header does not have to parse the container templates the
// records are kept in, and so that adding a record kind is not an ABI change.
class SmModelingHistoryData ;

/*******************************************************************//**
PURPOSE: Collects the provenance of one modeling operation.

NOTES: Not copyable and not assignable: the records name entities by
       address, and a second sink holding the same records would retire
       addresses the first one still believed were live.
***********************************************************************/
class SM_EXPORT SmModelingHistorySink : public SmNotifyCallback
{
 public:
  SmModelingHistorySink() ;
  virtual ~SmModelingHistorySink() ;

  // ---- installation -------------------------------------------------

  // Takes the user notification slot of one context, preserving whatever was
  // there. Additive: a Boolean can run over two breps whose objects report to
  // two different contexts, and SmObject::Notify() looks the callback up on the
  // notifying object's own context, so a sink that is installed on only one of
  // them hears nothing from the other. Call this once per context involved.
  // SM_ERR when this context was already started.
  SmStatus  Start(const SmContext & crContext) ;

  // Gives every slot back. Safe to call when not started.
  SmStatus  Stop() ;

  SmBoolean IsStarted() const ;

  // The sink currently holding crContext's user slot, or NULL if it is empty or
  // held by something else. A producer uses this rather than a registry,
  // because the slot is already the single place where "is anyone listening"
  // lives, and a second source of truth would have to be kept in step with it.
  // A dynamic_cast is what makes it answerable: a healing subsystem that has
  // taken the slot with SmTrackTopologyChanges is a different callback and
  // correctly reports NULL rather than being recorded into.
  static SmModelingHistorySink * GetInstalled(const SmContext & crContext) ;

  // The contexts this sink is installed on, and how many.
  ULONG              CountContexts() const { return m_Contexts.GetSize() ; }
  const SmContext  * GetContext(ULONG lIndex = 0) const ;

  // The serial half of every ID this sink mints. Drawn from a process-wide
  // counter, so IDs from two sinks never collide. Clear() takes a fresh one,
  // which is how the IDs handed out before it stop resolving instead of
  // quietly naming whatever now occupies their old slots.
  ULONG GetSinkSerial() const { return m_lSinkSerial ; }

  // ---- bridge IDs ---------------------------------------------------

  // The ID already assigned to cpObj, or an invalid one. Assigns nothing,
  // so this is the one to ask when a miss is meaningful.
  //
  // An entity that has been destroyed goes on resolving to its own ID until
  // its address is claimed by something else, which is what lets a consumer
  // ask what became of an input after the operation that removed it rather
  // than only while it still had it. The pointer is never dereferenced here,
  // so asking about an address that has gone is safe; IsDeleted() on the
  // answer is what says it is gone.
  SmHistoryId IdOf(const SmObject * cpObj) const ;

  // The ID this address was first given, or an invalid one. This is the one a
  // consumer composing a history asks, and the difference from IdOf() is the
  // whole reason it exists.
  //
  // An operation that consumes its input frees the entities it was given, and
  // the allocator is free to hand one of those addresses straight back out for
  // something it builds. From then on the address names two entities at once:
  // IdOf() answers for the newcomer, which is right for a producer holding a
  // live pointer and wrong for a consumer holding one it captured before the
  // operation ran. Such a consumer resolving against the newcomer would lose
  // everything recorded about the entity it came to ask about, and would report
  // the newcomer's work as that entity's.
  //
  // Exact for a collector that covers one operation, which is the only kind
  // there is: Clear() drops both mappings, so the first identity at an address
  // is the identity of whatever held it when the operation started.
  SmHistoryId FirstIdOf(const SmObject * cpObj) const ;

  // The ID of cpObj, assigning one the first time it is asked. This is how
  // an entity that already existed when the sink was installed -- every
  // entity of the input brep, in practice -- gets an identity. Assigning
  // lazily rather than up front is what keeps the cost proportional to the
  // entities the operation actually touches.
  //
  // An address left by a destroyed entity and since taken by a new one is
  // claimed back here: the newcomer gets an ID of its own and the dead
  // record keeps the one it had.
  //
  // The entity is a const pointer here and everywhere below, because the
  // sink only ever records its address and reads its type; it never writes
  // to it. That matters to a producer, which is often holding exactly the
  // const pointer its kernel API handed back -- SmFilletCorner::
  // GetFilletedVertex() is one -- and would otherwise have to cast.
  SmHistoryId IdFor(const SmObject * cpObj) ;

  // What an ID names, and whether it still names anything at all. Both are
  // answerable after the entity is gone, which is the point of them.
  SmHistoryEntityKind KindOf(const SmHistoryId & crId) const ;
  SmBoolean           IsLive(const SmHistoryId & crId) const ;

  // What happened to an entity besides the relations it took part in.
  // IsDeleted is the destruction notification and is what a consumer should
  // forward a "was this input removed" question to; the other two are the
  // events that do not end a path but that a history may still need to
  // report -- an entity taken out of a brep without being freed, and one that
  // kept its identity while the geometry underneath it was replaced.
  SmBoolean           IsDeleted(const SmHistoryId & crId) const ;
  SmBoolean           WasRemovedFromBrep(const SmHistoryId & crId) const ;
  SmBoolean           HadGeometryChanged(const SmHistoryId & crId) const ;

  // The address an ID was assigned to. Returned for reporting only: it is
  // meaningful while IsLive() is true and must not be dereferenced
  // afterwards, because by then it may belong to something else entirely.
  const SmObject * AddressOf(const SmHistoryId & crId) const ;

  // ---- origin records -----------------------------------------------

  // Records that cpTarget exists because of the sources given, for the reason
  // eKind says. Up to three sources, because that is the widest relation the
  // instrumented producers have: a corner patch knows its vertex and the
  // edges incident on it. A source that has no ID yet is given one, so a
  // producer does not have to have touched the entity beforehand.
  //
  // NULL arguments are ignored rather than rejected, so a producer can pass
  // whatever it happens to hold without first testing it.
  void AddOrigin(SmHistoryOriginKind eKind, const SmObject * cpTarget,
                 const SmObject * cpSource1,
                 const SmObject * cpSource2 = NULL,
                 const SmObject * cpSource3 = NULL) ;

  // ---- reading it back ----------------------------------------------

  // Every ID reachable from crId by following transport and origin edges,
  // that still names a live entity. This is the composition the class exists
  // for: it collapses an origin and however many splits, merges, copies and
  // Boolean coincidences followed it down to what survived.
  //
  // An ID whose every path ends in destruction yields nothing, which is how
  // a deleted input is distinguished from one that has images. Duplicate
  // survivors are reported once.
  ULONG ResolveForward(const SmHistoryId & crId,
                       SmTArray<SmHistoryId> & rSurvivors) const ;

  // The same walk, but stopping at the first live entity on each path
  // instead of continuing through it. Useful for telling "this input
  // survived as itself" apart from "this input generated something new".
  ULONG ResolveForwardOneStep(const SmHistoryId & crId,
                              SmTArray<SmHistoryId> & rImages) const ;

  // The origin edges recorded for a target, which is how a consumer
  // recovers the reason a face exists after ResolveForward has told it
  // that it does. Appends, so the caller can accumulate across targets.
  ULONG GetOriginsOf(const SmHistoryId & crTarget,
                     SmTArray<SmHistoryEdge> & rEdges) const ;

  // The origin edges recorded from a source.
  ULONG GetOriginsFrom(const SmHistoryId & crSource,
                       SmTArray<SmHistoryEdge> & rEdges) const ;

  // Every edge recorded, in the order it was recorded. Reporting and
  // diagnosis; a consumer building a history should use the resolvers.
  ULONG GetAllEdges(SmTArray<SmHistoryEdge> & rEdges) const ;

  ULONG CountEdges() const ;
  ULONG CountIds() const ;

  // Drops every record but keeps the sink installed and its serial, so an
  // operation can reuse one sink across several steps without their records
  // running into each other. IDs already handed out stay valid as far as
  // liveness goes and stop resolving to anything.
  void Clear() ;

  void Dump(SmBoolean bTerse = TRUE) const ;

  // ---- SmNotifyCallback ---------------------------------------------

  virtual SmStatus Execute(SmNotifyOperation eAction,
                           SmObject         * pObj,
                           SmObject         * pData1,
                           SmObject         * pData2,
                           SmObject         * pData3) ;

 protected:
  // Records one notification. Split out from Execute() so that a producer
  // which has already done the work of interpreting an event -- a fillet
  // executive that knows which faces its solver just made -- can record the
  // transport edge directly instead of the sink having to infer it.
  void Record(SmHistoryTransportKind eKind,
              SmObject * pSubject,
              SmObject * pOther1 = NULL,
              SmObject * pOther2 = NULL) ;

 private:
  SmModelingHistorySink(const SmModelingHistorySink &) ;
  SmModelingHistorySink & operator=(const SmModelingHistorySink &) ;

  SmModelingHistoryData * m_pData;       // owned; every record and edge lives here
  ULONG                   m_lSinkSerial;

  // The contexts this sink holds the user slot of, and what each slot held
  // before. Parallel arrays rather than a pair, because there are one or two
  // of them and a container of pairs would be more machinery than the case
  // needs.
  SmTArray<const SmContext *>  m_Contexts;
  SmTArray<SmNotifyCallback *> m_Previous;

  // Whether this sink is the one currently in the slot of the context at
  // lIndex. Tested before restoring anything, because a consumer that
  // installed its own callback over the top of a started sink has taken
  // responsibility for the slot and writing the old value back would silently
  // discard that.
  SmBoolean IsLoaded(ULONG lIndex) const ;
} ;

#endif // __SM_MODELING_HISTORY_SINK_H__
