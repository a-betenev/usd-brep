# SmSetBackTest — a test reproducing [usd-brep issue 88](https://github.com/NVIDIA-Omniverse/usd-brep/issues/88)

A test only. Nothing on this branch changes kernel behaviour. The driver
`SmSetBackTest.cpp` in this directory reproduces the set-back fillet crash
reported as issue 88, and the top-level `CMakeLists.txt` builds it only when the
option `SMLIB_BUILD_SETBACK_TEST` is ON. The option is OFF by default, so a
normal build of this branch does not compile the driver.

The branch also carries two commits below this one that are not part of the
test: a standalone CMake build of the kernel, and `SmModelingHistorySink`. The
driver needs the first, because that is where its build target lives. It does
not need the second, and the crash was confirmed on a kernel built without it.

## Building and running it

From the repository root (Windows, MSVC 2022):

```
cmake -S . -B ../smlib-setback-build -G "Visual Studio 17 2022" -A x64 ^
      -DSMLIB_BUILD_SETBACK_TEST=ON
cmake --build ../smlib-setback-build --config RelWithDebInfo ^
      --target SmSetBackTest -- -m
```

Then, from `RelWithDebInfo` in that build directory:

```
:: crashes; exit status -1073741819 in cmd.exe, 139 in Git Bash, both 0xC0000005
SmSetBackTest.exe --createbox 1.25

:: succeeds, exit status 0, prints "RESULT: 168 edges, expected 168, MATCHES"
SmSetBackTest.exe --file <repo>/TestFiles/pt_TestFiles/Solids/box.smb 1.25
```

Those two commands are the whole of the reported defect: the same fillet, at the
same set-back distance, on two bodies that are geometrically the same 10 x 10 x
10 box. One crashes and one succeeds, and the difference is only where the body
came from.

`--file` takes the path as given, so pass the fixture's absolute path or one
relative to the working directory. The fixture ships in this repository, so no
external data is needed. `--createbox 0` succeeds with 48 edges; `--createbox
1.0` is refused on both bodies with the same status and the same kernel error
code, and the report excludes it for that reason. `--bound` and `--rescale` are
the two experiments described under *Two experiments that look like fixes and
are not*. The driver's own file header lists every switch.

## The report filed as issue 88

Everything below the next rule is that report, unaltered. Filed 2026-12-27,
open, posted from the `a-betenev` account. It follows the section order of
`.agents/skills/usd-brep-bug-report/assets/bug-report.md`, and all seven
sections are present in the posted body, 63177 characters. Only the body from
`## Summary and classification` down was posted; these paragraphs above it are
ours and stayed out. No label was set — triage is the maintainers'.

Prepared 2026-12-10 on Release 1.0.2, re-tested 2026-12-26 on Release 2.0.0,
which is now upstream `main`. Both revisions crash the same way, so the report
covers both and says which revision each number came from. This branch is the
2.0.0 revision of the driver. A 1.0.2 revision also exists and differs only in
that it compiles three `tests/prog_test` sources as well, which 2.0.0 made
unlinkable outside the SDK's own pipeline.

Title as posted, 246 of GitHub's 256 characters:

> Set-back fillet on a `SmPrimitiveCreation::CreateBox` box crashes (0xC0000005)
> in `SmCurveClassification::MergeInterval`, on 1.0.2 and on 2.0.0; the same box
> read from `TestFiles/pt_TestFiles/Solids/box.smb` returns the 168 edges case
> 303 asserts

Two notes for reading the report on this branch:

- Where the report calls the harness *form A* and says its two files are not in
  a clean checkout, it means upstream's tree, not this branch. Here both are
  present: the driver beside this file, and the `SMLIB_BUILD_SETBACK_TEST`
  target in the top-level `CMakeLists.txt`. *Form B* — the four-line change to
  `tests/prog_test` case 303 that the issue puts first, because it is the only
  form a maintainer can run from a clean upstream checkout — is not on this
  branch. It is a patch to an upstream file and the report gives it as text.
- The run logs behind the numbers are not here either: 26 for 1.0.2 and 29 for
  2.0.0. The issue offers them, and the 1.0.2 revision of the driver, on request.
- This branch is not byte-for-byte the tree the report's numbers came from. The
  control build had `SmFilletExecutive.cpp` and `SmOffsetExecutive.cpp` reverted
  to the release, so no history-sink call was compiled into the kernel. The
  report's *Environment* section therefore counts 23 changed files and +4550/-36
  against the release, where this branch shows 25 and +4641/-37 once this README
  is left out; those two files are the difference, 91 insertions and one
  deletion. The branch was rebuilt and re-run on 2026-12-27 to settle whether
  they matter. They do not: `--createbox 1.25` crashes with `0xC0000005`, a READ
  of `FFFFFFFFFFFFFFFF`, in `SmCurveClassification::MergeInterval` at
  `source/SMLib/src/SmCurveClass.cpp:18256`, with the same six kernel frames the
  report quotes; `--file .../box.smb 1.25` returns `SM_SUCCESS` and the 168
  edges. Only the fault address differs, `00007FFA2BFF5D27` against the report's
  `00007FFA2ACE5D27`, which is what a fresh link does — the report records the
  same kind of shift between its own two sessions.

---

## Summary and classification

**Operation.** `SmFilletExecutive` circular fillet, radius 1.0, loaded on all 12
edges of a 10 x 10 x 10 box, with `SmFilletCorner::SetSetBackDist(d)` applied to
every corner, then `DoFilleting()`.

**Triggering condition.** Two conditions together:

1. the set-back distance is strictly greater than the fillet radius, and
2. the box was built in the same process by
   `SmPrimitiveCreation::CreateBox(10.0, 10.0, 10.0, SmAxis2Placement())`.

**Observed failure.** `DoFilleting()` does not return. The process dies with
`EXCEPTION_ACCESS_VIOLATION` (0xC0000005), a read of address
`0xFFFFFFFFFFFFFFFF`, inside `SmCurveClassification::MergeInterval`.

**Still present on Release 2.0.0.** The whole sweep was re-run on 2026-12-26
against tag `v2.0.0` (commit `f5aa90d`, now upstream `main`), on a control tree
whose `SmFilletExecutive.cpp` and `SmOffsetExecutive.cpp` are the unmodified 2.0.0
files. Every set-back value above the radius still crashes on the `CreateBox`
body, and every one still succeeds on the `box.smb` body. The read address, the
faulting instruction bytes, the value in `rbx` and the six kernel frames are the
same as on 1.0.2; only the fault address moves, as expected between separately
linked binaries. Frame #00 is the same statement, now at
`SmCurveClass.cpp:18256` instead of 18257, because 2.0.0 edited `MergeInterval`
above it. That statement itself is byte-identical between the two releases.
Details and logs: *Actual behavior* and *Environment*.

**Classification: suspected new bug.**

- It is not in `KNOWN_ISSUES.md` at either revision. At 1.0.2 (17 entries in 5
  categories, checked 2026-12-10) the two fillet entries are a shelling
  limitation and a tessellation winding problem, and the two crash entries are
  `stitch_brep_with_face` and malformed BrepArray import. At 2.0.0 (34 entries in
  6 categories, checked 2026-12-26) the fillet entries are `fillet_edges` on an
  edge a fillet created, two constant-radius fillet refusals and a chamfer that
  reports success and leaves a non-manifold body. Neither revision's file
  mentions a set-back distance, `CreateBox`, `MergeInterval` or
  `SmCurveClassification`.
- The whole tracker was searched twice: 76 issues on 2026-12-10 and 80 issues on
  2026-12-26, open and closed, for `SetSetBackDist`, `set-back`, `setback`,
  `MergeInterval`, `SmCurveClassification`, `MergeCurveOnSurfaces` and
  `InsertIntersectionTopology`. No issue reports this crash.
- It is not an API usage problem. The identical call sequence, in the same
  binary, on the repository's own `box.smb` fixture, returns `SM_SUCCESS` and
  168 edges — exactly the count `tests/prog_test/src/smFilletTest.cpp` asserts
  for this operation (line 2531 on 1.0.2, 2614 on 2.0.0). The only thing changed
  is how the box was obtained.
- It is not a documented limitation. `SmFilletCorner.h:70-71` documents
  `m_dSetBackDist` as "Distance of setback (from the filleted vertex). No
  setbacks if m_dSetBackDist = 0.0" and states no upper bound. `SetSetBackDist`
  (`SmFilletCorner.h:197`) is a plain setter with no range check. That header is
  byte-identical in the two release trees, so both lines are the same on both. A
  distance the kernel cannot honour should come back as a status — and at set-back
  equal to the radius it does, on both bodies.
- #41 is the closest open report and is related, not a duplicate. See
  *Repeatability and related reports*.

---

## Expected behavior

`DoFilleting()` returns `SM_SUCCESS` and the box ends with 168 edges.

Three independent grounds:

**1. The repository's own test asserts it.**
`tests/prog_test/src/smFilletTest.cpp`, `my_test_surface_fillet`, case
`lCount == 303` (lines 2468-2532 on 1.0.2, 2551-2615 on 2.0.0) reads
`../../TestFiles/pt_TestFiles/Solids/box.smb`, fillets all 12 edges with radius
1.0, calls `rCorners[j]->SetSetBackDist(1.25)` on every corner (line 2516 on
1.0.2, 2599 on 2.0.0), then requires success and a fixed edge count:

```cpp
      SER(pFilExec->DoFilleting());  // note: increments unlocked mark value
      ...
      ULONG lTotalEdges = sEdges.GetSize();
      SM_ASSERT(lTotalEdges == 168);
```

The 65 lines of that case are byte-identical in the two release trees, so it
states the same expectation on both.

Running that sequence unchanged reproduces the expected result: `DoFilleting`
returned 1000 (`SM_SUCCESS`) and 168 edges.

**2. Analytic geometry says the two inputs are the same solid.**
`CreateBox(10, 10, 10, SmAxis2Placement())` and `box.smb` both describe the
axis-aligned cube [0,10]^3. Measured before the call, both bodies report:

| | `CreateBox` | `box.smb` |
|---|---|---|
| `AssertValid` SM_LEVEL_0 / 1 / 2 with `SM_WALK` | valid / valid / valid | valid / valid / valid |
| faces | 6 `SmPlane` | 6 `SmPlane` |
| edges | 12 `SmLine` | 12 `SmLine` |
| the six planes | x=0, x=10, y=0, y=10, z=0, z=10, outward normals, UV [0,10] x [0,10], scale (1,1) | the same six planes |
| edgeuses / of them with a p-curve | 48 / 24 | 48 / 24 |
| solvers loaded | 12 | 12 |
| corners created | 8 | 8 |

A fillet that is well defined on one is well defined on the other.

**3. A non-zero set-back is a supported request, not an out-of-range value.**
`SmFilletExecutive.cpp` reads `pFilCorner->GetSetBackDist() > SM_EFF_ZERO` to
choose `bFindMultipleEdges` (line 4248 on 1.0.2, 4262 on 2.0.0), and
`SmFilletGeom.cpp:3319-3350` walks the edge curve by `dSetBackDist` to find the
trimmed ends. That second file is byte-identical in the two release trees, so
those lines are the same on both. The kernel implements the feature; the value
1.25 with radius 1.0 is the value its own test uses.

**Parameter and ownership checks used to rule out misuse.**

- Every `SmEdgeuse*` handed to a `SmConstantRadiusFS` comes from
  `anEdges[i]->GetBlendEdgeuse()` on the same `theBrep` the executive was
  constructed with. No handle from another body is used.
- The executive is constructed as `SmFilletExecutive anExec(crContext, theBrep)`.
  Between construction and `DoFilleting()` the harness touches `theBrep` only to
  read it (validation and structure printing).
- `SetSetBackDist` is called on corners taken from `anExec.GetFilletCorners()`
  after `CreateFilletCorners()` returned `SM_SUCCESS`.
- The body is created once, used once, deleted once. No handle is reused after
  its owner is consumed. `DoFilleting()` mutates the body in place; the harness
  does not read the edge array again until after it returns.
- Radius, tolerances and the two handlers are the same values `prog_test` case
  303 uses: `SM_ZONE_TOL_3D`, angle tolerance 30 deg, tangency tolerance 2 deg,
  radius 1.0, `SmCircularCrossSectionFSG(FALSE, SM_ZONE_TOL_3D)`,
  `SmMakeSurfaceBlendSIH(1.0)`.
- The build and the loaded module are not in question: the succeeding `box.smb`
  run and the crashing `CreateBox` run use the same executable and the same
  `SMLib.dll` in the same directory, on the same day.

---

## Actual behavior

`DoFilleting()` never returns. The process terminates on an access violation.

**First operation whose output differs from expectation:**
`SmFilletExecutive::DoFilleting()`. Everything before it agrees between the two
bodies — `CreateFilletCorners()` returns `SM_SUCCESS`, 12 solvers load, 8 corners
are created, and the set-back is stored on all 8.

### Crashing run on Release 1.0.2 (`CreateBox` body, set-back 1.25)

Process exit status 139 (SIGSEGV as reported by the shell). Handler output, with
the per-face and per-edge structure dump elided — the complete log is available
on request:

```
VALIDITY input level 0: valid
VALIDITY input level 1: valid
VALIDITY input level 2: valid
Body has 12 edges
Faces 6: SmPlane_TYPE SmPlane_TYPE ... (6 names)
Edges 12: SmLine_TYPE SmLine_TYPE ... (12 names)
  face 0: O(0 0 0) X(0 1 0) Y(1 0 0) scale(1 1) U[0 10] V[0 10]
  ... (6 face lines and 12 edge blocks, quoted under Validation below)
Edgeuses 48, with a p-curve 24
Loaded 12 solvers
Set back 1.25 on 8 corners

CRASH: exception 0xC0000005 at 00007FFB2F9242E7, READ of address FFFFFFFFFFFFFFFF
  rip=00007FFB2F9242E7 rsp=0000006A460FBFE0 rbp=0000006A460FC0E0
  rax=0000006A460FC090 rbx=0061007300200065 rcx=000001DA405254D0 rdx=0000006A460FC0D0
  rsi=000001DA40B11FF8 rdi=000001DA405254D0 r8=0000000000000001 r9=0000000000000001
  r10=00007FFB2F3233C8 r11=0000000000000000
  code: FF D3 3D E8 03 00 00 0F 85 39 02 00 00 49 8B 04
  #00 SmCurveClassification::MergeInterval + 0x1357        [source/SMLib/src/SmCurveClass.cpp:18257]
  #01 SmCurveClassification::MergeClassifications + 0x4af  [source/SMLib/src/SmCurveClass.cpp:16743]
  #02 SmTopologyIntersector::MergeCurveClasses + 0x419     [source/SMLib/src/SmTopologyIntersector.cpp:3259]
  #03 SmTopologyIntersector::MergeCurveOnSurfaces + 0xafd  [source/SMLib/src/SmTopologyIntersector.cpp:4306]
  #04 SmFilletCorner::InsertIntersectionTopology + 0x49e   [source/SMLib/src/SmFilletCorner.cpp:2445]
  #05 SmFilletExecutive::DoFilleting + 0x313               [source/SMLib/src/SmFilletExecutive.cpp:3188]
  #06 filletAllEdges + 0xa48   [source/SMLib/setback_test/SmSetBackTest.cpp:340]  <- anExec.DoFilleting()
  #07 runOn + 0x40             [source/SMLib/setback_test/SmSetBackTest.cpp:1060]
  #08 runOnCreatedBox + 0xf2   [source/SMLib/setback_test/SmSetBackTest.cpp:1139]
  #09 main + 0x707             [source/SMLib/setback_test/SmSetBackTest.cpp:1231]
```

Only the two type-name lists and the structure dump are elided; every other line
is verbatim. Paths above are repository-relative; the symbolizer prints absolute
build paths. On 1.0.2, `SmCurveClassification::MergeInterval` spans
`SmCurveClass.cpp:17290-18386`.

**Observation at the fault, kept separate from any diagnosis.** The faulting
instruction bytes begin `FF D3`, which is `call rbx`, and `rbx` holds
`0x0061007300200065` — four UTF-16 code units that decode as the characters
`e`, space, `s`, `a`. All twenty-four crashing processes run on the two control
binaries — twelve on 1.0.2 and twelve on 2.0.0 — report that same `rbx`. The
Release configuration of
the older 1.0.2 instrumented tree (*Environment*) faulted on the same
instruction with a different `rbx`, `0x0077004F00200065` (`e`, space, `O`, `w`).
In every case the reported read address is `0xFFFFFFFFFFFFFFFF`. We have not
established which object or table slot either value was loaded from, and we do
not claim a cause.

Across repeated runs of the same binary the register dump is identical in `rip`,
`rbx`, `r8`, `r9`, `r10`, `r11` and the instruction bytes; only the
address-space-layout-dependent pointers (`rsp`, `rbp`, `rax`, `rcx`, `rdx`,
`rsi`, `rdi`) differ. The `--rescale` run below reproduces the same `rip`, the
same `rbx` and the same instruction bytes as the unmodified run.

### Crashing run on Release 2.0.0 (same body, same set-back)

Twelve separate 2.0.0 processes crashed; this is the first. Same body, same
set-back, same elision. The exit status is -1073741819, which is the same
`0xC0000005` that Git Bash reports as 139; this sweep was driven from `cmd.exe`:

```
VALIDITY input level 0: valid
VALIDITY input level 1: valid
VALIDITY input level 2: valid
Body has 12 edges
Faces 6: SmPlane_TYPE SmPlane_TYPE ... (6 names)
Edges 12: SmLine_TYPE SmLine_TYPE ... (12 names)
  ... (6 face lines and 12 edge blocks; the 63 lines up to and including
       "Set back 1.25 on 8 corners" are byte-identical to 1.0.2's, and are
       quoted under Validation below)
Edgeuses 48, with a p-curve 24
Loaded 12 solvers
Set back 1.25 on 8 corners

CRASH: exception 0xC0000005 at 00007FFA2ACE5D27, READ of address FFFFFFFFFFFFFFFF
  rip=00007FFA2ACE5D27 rsp=0000007DBFEFBED0 rbp=0000007DBFEFBFD0
  rax=0000007DBFEFBF80 rbx=0061007300200065 rcx=0000027BDAD3FB10 rdx=0000007DBFEFBFD0
  rsi=0000027BDB5C00E8 rdi=0000027BDAD3FB10 r8=0000000000000001 r9=0000000000000001
  r10=00007FFA2A6E33C8 r11=0000000000000000
  code: FF D3 3D E8 03 00 00 0F 85 38 02 00 00 48 8B 7D
  #00 SmCurveClassification::MergeInterval + 0x1337        [source/SMLib/src/SmCurveClass.cpp:18256]
  #01 SmCurveClassification::MergeClassifications + 0x4af  [source/SMLib/src/SmCurveClass.cpp:16741]
  #02 SmTopologyIntersector::MergeCurveClasses + 0x419     [source/SMLib/src/SmTopologyIntersector.cpp:3259]
  #03 SmTopologyIntersector::MergeCurveOnSurfaces + 0xafd  [source/SMLib/src/SmTopologyIntersector.cpp:4306]
  #04 SmFilletCorner::InsertIntersectionTopology + 0x49e   [source/SMLib/src/SmFilletCorner.cpp:2480]
  #05 SmFilletExecutive::DoFilleting + 0x313               [source/SMLib/src/SmFilletExecutive.cpp:3202]
  #06 filletAllEdges + 0xa48   [source/SMLib/setback_test/SmSetBackTest.cpp:333]  <- anExec.DoFilleting()
  #07 runOn + 0x40             [source/SMLib/setback_test/SmSetBackTest.cpp:1053]
  #08 runOnCreatedBox + 0xf2   [source/SMLib/setback_test/SmSetBackTest.cpp:1132]
  #09 main + 0x707             [source/SMLib/setback_test/SmSetBackTest.cpp:1224]
```

On 2.0.0, `SmCurveClassification::MergeInterval` spans
`SmCurveClass.cpp:17288-18385`.

**What is the same on the two revisions, and what is not.** Stated as measured
facts, with no claim about a cause:

- the read address is `0xFFFFFFFFFFFFFFFF` on both;
- `rbx` holds `0x0061007300200065` on both, and the faulting instruction bytes
  begin `FF D3` (`call rbx`) on both;
- all six kernel frames are the same six functions in the same order, and the
  byte offsets of frames #01 to #09 are unchanged (`+0x4af`, `+0x419`, `+0xafd`,
  `+0x49e`, `+0x313`, `+0xa48`, `+0x40`, `+0xf2`, `+0x707`);
- the faulting statement, `SmCurveClass.cpp` line 18256 on 2.0.0 and 18257 on
  1.0.2, is byte-identical between the two revisions:
  `SER(m_cpCurve->Evaluate(rIvl.m_vInterval.Evaluate(0.5),1,TRUE,sPV));`. Only
  its line number moved, because 2.0.0 edited `MergeInterval` above it;
- the instruction bytes after `FF D3` differ (`... 0F 85 39 02 00 00 49 8B 04`
  on 1.0.2, `... 0F 85 38 02 00 00 48 8B 7D` on 2.0.0), as do the `rip` and the
  frame #00 offset (`+0x1357` and `+0x1337`) and the line numbers of frames #00,
  #01, #04 and #05. Those are the only differences, and every one of them is in
  code 2.0.0 changed.

The two revisions also agree on which values crash and which do not; see the
sweep below.

### Succeeding run (`box.smb` body, set-back 1.25)

Process exit status 0, on 1.0.2 and on 2.0.0 — the two logs are byte-identical.
Same elision as above:

```
VALIDITY input level 0: valid
VALIDITY input level 1: valid
VALIDITY input level 2: valid
Body has 12 edges
Faces 6: SmPlane_TYPE SmPlane_TYPE ... (6 names)
Edges 12: SmLine_TYPE SmLine_TYPE ... (12 names)
  ... (6 face lines and 12 edge blocks, quoted under Validation below)
Edgeuses 48, with a p-curve 24
Loaded 12 solvers
Set back 1.25 on 8 corners
DoFilleting returned 1000
RESULT: 168 edges, expected 168, MATCHES
```

### Set-back sweep

Eleven set-back values on each of the two bodies, one fresh process per run, so
22 runs per revision and 44 in total. Each revision used one control binary that
did not change during its sweep; the 1.0.2 files were checked before and after
and are the same (md5 `0b19cff8f0ebc0ce07b68faea3c39f5e` and
`422f65435e8f2ded038c9ee9931ec530`, timestamps 2026-12-10). The 2.0.0 binary is
md5 `2324872c7d737d6bcbe2d06fc94bcf75` with `SMLib.dll` md5
`d7e1352bb19056d86fae5e9925fc90bb`.

The five 1.0.2 rows marked with a dagger were run on 2026-12-10; the other six
were run on 2026-12-26 from those same two files, so that both revisions cover
the same eleven values. All 22 of the 2.0.0 runs are from 2026-12-26.

Shell exit status in brackets. `AV` is the access violation, quoted with the
address that run reported. The two exit statuses for a crash are the same
`0xC0000005` seen by two different shells: the 2026-12-10 runs were driven from
Git Bash, which reports 139, and the 2026-12-26 runs from `cmd.exe`, which
reports -1073741819.

| set-back | `CreateBox` body, 1.0.2 | `CreateBox` body, 2.0.0 | `box.smb` body, 1.0.2 | `box.smb` body, 2.0.0 |
|---|---|---|---|---|
| 0 † | `SM_SUCCESS` (1000), 48 edges [0] | `SM_SUCCESS` (1000), 48 edges [0] | `SM_SUCCESS` (1000), 48 edges [0] | `SM_SUCCESS` (1000), 48 edges [0] |
| 0.1 | `SM_ERR` 1001, kernel error code 3 [1] | `SM_ERR` 1001, kernel error code 3 [1] | `SM_ERR` 1001, kernel error code 3 [1] | `SM_ERR` 1001, kernel error code 3 [1] |
| 0.5 | `SM_ERR` 1001, kernel error code 3 [1] | `SM_ERR` 1001, kernel error code 3 [1] | `SM_ERR` 1001, kernel error code 3 [1] | `SM_ERR` 1001, kernel error code 3 [1] |
| 1.0 (equal to the radius) † | `SM_ERR` 1001, kernel error code 3 [1] | `SM_ERR` 1001, kernel error code 3 [1] | `SM_ERR` 1001, kernel error code 3 [1] | `SM_ERR` 1001, kernel error code 3 [1] |
| 1.01 † | `AV` at `00007FFB2F9242E7` [139] | `AV` at `00007FFA2ACE5D27` [-1073741819] | `SM_SUCCESS` (1000), 168 edges [0] | `SM_SUCCESS` (1000), 168 edges [0] |
| 1.05 | `AV` at `00007FFA29CC42E7` [-1073741819] | `AV` at `00007FFA2ACE5D27` [-1073741819] | `SM_SUCCESS` (1000), 168 edges [0] | `SM_SUCCESS` (1000), 168 edges [0] |
| 1.1 | `AV` at `00007FFA29CC42E7` [-1073741819] | `AV` at `00007FFA2ACE5D27` [-1073741819] | `SM_SUCCESS` (1000), 168 edges [0] | `SM_SUCCESS` (1000), 168 edges [0] |
| 1.2 | `AV` at `00007FFA29CC42E7` [-1073741819] | `AV` at `00007FFA2ACE5D27` [-1073741819] | `SM_SUCCESS` (1000), 168 edges [0] | `SM_SUCCESS` (1000), 168 edges [0] |
| 1.25 (`prog_test`'s value) † | `AV` at `00007FFB2F9242E7` [139] | `AV` at `00007FFA2ACE5D27` [-1073741819] | `SM_SUCCESS` (1000), 168 edges [0] | `SM_SUCCESS` (1000), 168 edges [0] |
| 2.0 † | `AV` at `00007FFB2F9242E7` [139] | `AV` at `00007FFA2ACE5D27` [-1073741819] | `SM_SUCCESS` (1000), 168 edges [0] | `SM_SUCCESS` (1000), 168 edges [0] |
| 3.0 | `AV` at `00007FFA29CC42E7` [-1073741819] | `AV` at `00007FFA2ACE5D27` [-1073741819] | `SM_SUCCESS` (1000), 168 edges [0] | `SM_SUCCESS` (1000), 168 edges [0] |

**Every cell agrees between the two revisions.** For each set-back value, the
1.0.2 run and the 2.0.0 run agree on the outcome: the returned status, the
kernel error code where one is printed, and the edge count and verdict where the
fillet ran to completion. Two things in the table differ, and neither is a
difference in behaviour. One is the fault address, which depends on where Windows
loaded `SMLib.dll`: the 1.0.2 binary reported `00007FFB2F9242E7` in the
2026-12-10 session and `00007FFA29CC42E7` in the 2026-12-26 one, and all twelve
2.0.0 crashing processes of 2026-12-26 reported `00007FFA2ACE5D27`; within one
session the address never varied. The other is the crash exit status, which is
the same `0xC0000005` reported by two different shells.

The 1.0 row is **not** part of this report: both bodies refuse it with the same
status and the same kernel error code, on both revisions, so that refusal is a
shared, consistent response. The divergence begins at the first value above the
radius.

---

## Environment

- **Repository and revisions.** `NVIDIA-Omniverse/usd-brep`. Two revisions were
  tested, each in its own control tree with its own build:

  | revision | `VERSION` | commit | public `main` when tested |
  |---|---|---|---|
  | 1.0.2 | 1.0.2 | `9701dd0cf4b8f4fe379290b3032e9407deb220df` ("Release 1.0.2.", 2026-11-19) | `9701dd0`, re-queried 2026-12-10 |
  | 2.0.0 | 2.0.0 | `f5aa90de99424f9beaec02f78cdcabbada3d2167` (tag `v2.0.0`) | `f5aa90d`, re-queried 2026-12-26 |

  In both cases the revision tested was current upstream `main` at the time.
- **Harness changes.** The reproduction is a new file,
  `source/SMLib/setback_test/SmSetBackTest.cpp`, plus a `CMakeLists.txt` target
  for it. Production code is unchanged in the crashing path — see below.
- **Kernel sources in the crashing path are byte-identical to the release under
  test.** In each control tree the command below produces no output — the
  1.0.2 tree was diffed against `9701dd0`, the 2.0.0 tree against `v2.0.0`:

  ```
  git diff <release> -- source/SMLib/src/SmFilletExecutive.cpp \
                        source/SMLib/src/SmOffsetExecutive.cpp \
                        source/SMLib/src/SmCurveClass.cpp \
                        source/SMLib/src/SmTopologyIntersector.cpp \
                        source/SMLib/src/SmFilletCorner.cpp \
                        source/SMLib/src/SmFilletGeom.cpp \
                        source/SMLib/src/SmLine.cpp
  ```

  None of those seven files was edited in either tree.

- **Everything the control tree adds**, from `git diff --stat` against the
  release: 23 files in both trees, the same 23 names, +4589/-36 on 1.0.2 and
  +4550/-36 on 2.0.0.
  New files: `CMakeLists.txt`, `cmake/SMLibConfig.cmake.in`, `OCCT_SUPPORT.md`,
  `source/SMLib/inc/SmBrepAssertDump.h`, `source/SMLib/src/SmBrepAssertDump.cpp`,
  `source/SMLib/inc/SmModelingHistorySink.h`,
  `source/SMLib/src/SmModelingHistorySink.cpp`,
  `source/SMLib/history_test/SmHistoryTest.cpp`,
  `source/SMLib/setback_test/SmSetBackTest.cpp`.
  Edits: `SmConfig.h` +14 (a `SM_HISTORY_VERSION` define); `SmTypes.h` +28
  (`SM_IMPORT_DLL` / `SM_EXPORT_TEMPLATE_TYPE`, needed to build the kernel as a
  DLL with MSVC); class-template undecorations in `SmHashTable.h`,
  `SmHealProbArray.h`, `SmMapPtrToPtr.h`, `SmMapTypeToType.h`, `SmRelation.h`,
  `SmRelationMM.h`, `SmRelationV.h`, `SmSArray.h`, `SmTArray.h`, `SmTList.h`
  (same reason); `SmFilletExecutive.h` +12 and `SmOffsetExecutive.h` +14 (one
  `SmModelingHistorySink*` member and two inline accessors each).
  The one content difference between the two harness revisions is that the 2.0.0
  one does not compile in the three `tests/prog_test` sources; see
  *Reproduction*, form B.
- **Effect of instrumentation: none.** The two executive `.cpp` files are
  unmodified, so the added member in `SmFilletExecutive.h` is never initialised
  and never read in the control build. The reported runs use the `--createbox`
  path, which never installs a history sink; only the separate `--adapter` path
  does. We could not build a tree with none of our changes at all, because MSVC
  needs the `SmTypes.h` macros and the template undecorations listed above to
  compile the kernel as a DLL; the byte-identical-sources argument is what rules
  our additions out.
- **OS and architecture.** Windows 11 x64, build 10.0.26300.10248.
  CPU: 11th Gen Intel Core i7-11370H.
- **Compiler.** MSVC 19.44.35217.0 (Visual Studio 2022 Community, toolset
  14.44.35207). CMake generator "Visual Studio 17 2022", platform x64.
  C++17, `/utf-8 /W3 /EHsc /bigobj`, dynamic CRT, wide `TCHAR`
  (`SMLIB_UNICODE=ON`), no TBB.
- **Build configurations tested.** All on 1.0.2; the 2.0.0 re-test used
  RelWithDebInfo only. All three crash on the same six kernel
  functions in the same order, and all three report the same read address
  `0xFFFFFFFFFFFFFFFF`. The fault address differs between configurations, as
  expected for separately linked binaries:

  | configuration | fault address | frame #00 line | notes |
  |---|---|---|---|
  | RelWithDebInfo (control tree) | `00007FFB2F9242E7` | `SmCurveClass.cpp:18257` | fillet path byte-identical to the release |
  | Debug | `00007FFB273B4069` | `SmCurveClass.cpp:18179` | `/Od /Zi`, `_DEBUG`, debug CRT |
  | Release | `00007FFB2FC5C2A1` | no line printed | frames #06 and #07 have no symbol either |

  All three are on 1.0.2. The 2.0.0 control build is RelWithDebInfo, faults at
  `00007FFA2ACE5D27`, and reports frame #00 at `SmCurveClass.cpp:18256`.

  The RelWithDebInfo row quotes the 2026-12-10 session. The six 1.0.2 rows
  re-run on 2026-12-26 used the same two files and reported
  `00007FFA29CC42E7` instead, so one binary reported two addresses in two
  sessions; within one session the address never varied. The sweep table quotes
  each row's own address.

  The instruction bytes at the fault were printed by the RelWithDebInfo and
  Release handlers only, and both begin `FF D3` (`call rbx`). The Debug handler
  of that older harness revision printed no register and no instruction state, so
  "the same faulting instruction" is a claim about those two configurations and
  not about all three.

  `SM_DEBUG_CODE` is **off in all three**. Our `CMakeLists.txt` defines
  `SM_NO_DEBUG_CODE` for every configuration on purpose: `SM_DEBUG_CODE` changes
  class layout (`SmCacheMgr` gains members), so an SDK has to pin one ABI rather
  than vary it per configuration. That is why the Debug run faulted without any
  assertion firing — `SM_ASSERT` is compiled out, so the kernel's own invariant
  checks were never exercised here. A maintainer building through the
  repository's debug filter, which defines `SM_DEBUG_CODE=1`, may get an
  assertion instead of this crash; we did not test that.
  The Debug and Release binaries were also built from a tree that carries our
  history-sink instrumentation in `SmFilletExecutive.cpp` and an older revision
  of the harness, so their harness frames point at different lines and their
  kernel lines are not directly comparable to the control build's. Debug reports
  frame #05 at `SmFilletExecutive.cpp:3224` and frames #01 to #03 at 16665 /
  3254 / 4301, against the 1.0.2 control build's 16743 / 3259 / 4306 and the
  2.0.0 control build's 16741 / 3259 / 4306; Release printed
  function names and offsets only, with no source line for any frame. Neither
  build re-ran the input `AssertValid` check; that check was run on both bodies
  in the control RelWithDebInfo build, on both revisions. What is the same in all
  three is the six kernel functions, their order, and the read address.
- **Reported binaries (control, RelWithDebInfo).**

  | revision | `SMLib.dll` | `SMLib.pdb` | `SmSetBackTest.exe` |
  |---|---|---|---|
  | 1.0.2 | 17,964,544 bytes, md5 `422f65435e8f2ded038c9ee9931ec530` | 67,719,168 bytes | 2,830,336 bytes, md5 `0b19cff8f0ebc0ce07b68faea3c39f5e` |
  | 2.0.0 | 18,029,568 bytes, md5 `d7e1352bb19056d86fae5e9925fc90bb` | 68,014,080 bytes | 2,060,800 bytes, md5 `2324872c7d737d6bcbe2d06fc94bcf75` |

  The two executables are not the same program: the 2.0.0 harness revision
  compiles in three fewer translation units than the 1.0.2 one. See
  *Reproduction*, form B. We did not measure how much of the size difference
  that accounts for.
- **Loaded module paths.** `SmSetBackTest.exe` loads the `SMLib.dll` built beside
  it in the same configuration directory. No other SMLib build is on `PATH`, and
  both binaries came from one CMake configure, so version mixing is excluded.
- **Units, tolerances, seeds.** Kernel default units; the box is 10 x 10 x 10.
  Solver tolerances as listed in *Expected behavior*. No seeds and no randomness:
  the input is generated deterministically by `CreateBox` and the run takes no
  external data.
- **Other revisions tested.** Only 1.0.2 / `9701dd0` and 2.0.0 / `f5aa90d`. We
  did not test 1.0.0, 1.0.1, or any commit between the two releases for this
  symptom, and we did not test a Debug build of either control tree (only of the
  1.0.2 instrumented tree).

---

## Reproduction

Two forms. **Form B is the reproduction that runs from a clean checkout.** It is
a four-line change to the repository's own `prog_test` case 303, built and run by
the repository's own documented pipeline, and it needs nothing from us. **We could
not run form B**, for the reason given there, so every number in this report comes
from form A.

Form A is what we ran: the same request as a standalone driver. Our environment
builds this kernel with CMake and has never run the repository's Premake pipeline,
so the driver and its build target are ours and are not in a clean checkout. The
whole of the failing request is inlined under *The minimal call sequence*, so it
can be dropped into any kernel harness, including form B's.

### Form A — the harness we ran (not repo-native)

The harness is one new file plus a CMake target, both written by us and neither
present in a clean checkout; the commands below only work on a tree that has them.
It uses only kernel APIs and the repository's own fixture, and builds the
repository's own kernel sources unmodified. The fillet sequence in it is a
line-for-line copy of `prog_test` case 303 with the source of the body changed. A
maintainer should use form B; we will supply both files on request.

Build, from the repository root (Windows, MSVC 2022):

```
cmake -S . -B ../smlib-setback-build -G "Visual Studio 17 2022" -A x64 ^
      -DSMLIB_BUILD_SETBACK_TEST=ON
cmake --build ../smlib-setback-build --config RelWithDebInfo ^
      --target SmSetBackTest -- -m
```

The same two lines configure both revisions. This was verified on a clean build
directory for each: 226 translation units for the `SMLib` target on 1.0.2 and on
2.0.0. `SMLIB_UNICODE`, `SMLIB_USE_TBB` and `SMLIB_FATAL_WARNINGS` are left at
their defaults (ON, OFF, OFF); `SMLIB_TBB_DIR` is only consulted when
`SMLIB_USE_TBB` is ON.

Run:

```
cd ../smlib-setback-build/RelWithDebInfo

:: crashes; exit status -1073741819 in cmd.exe, 139 in Git Bash, both 0xC0000005
SmSetBackTest.exe --createbox 1.25

:: succeeds, exit status 0, prints "RESULT: 168 edges, expected 168, MATCHES"
SmSetBackTest.exe --file <repo>/TestFiles/pt_TestFiles/Solids/box.smb 1.25
```

`--file` takes the path as given; pass the fixture's absolute path or one
relative to the working directory. The fixture is in the repository, so no
external data is needed.

The harness switches used in the experiments below are documented in its file
header: `--bound` and `--rescale` rewrite the edge lines before the fillet, and
`--createbox` / `--file` choose where the body comes from.

### The minimal call sequence

This is the whole of the failing request. It can be dropped into any kernel
harness; the idioms match `tests/prog_test/src/smMergeTest.cpp` (the
`SmPrimitiveCreation sPC0(pBrep0->GetInfiniteRegion())` / `CreateBox(10, 10, 10,
SmAxis2Placement())` pair at lines 516 and 526 on 1.0.2, 519 and 529 on 2.0.0)
and `tests/prog_test/src/smFilletTest.cpp:2490-2531` on 1.0.2, `2573-2614` on
2.0.0.

```cpp
  SmBrep * pBrep = new (crContext) SmBrep();

  // The body that crashes. Replacing these two lines with the box.smb read
  // from prog_test case 303 makes the same code below succeed with 168 edges.
  SmPrimitiveCreation sPc (pBrep->GetInfiniteRegion());
  SER (sPc.CreateBox (10.0, 10.0, 10.0, SmAxis2Placement()));

  // Input is valid here: AssertValid returns TRUE at SM_LEVEL_0, 1 and 2
  // with SM_WALK, with no assertion reports.

  SmTArray<SmEdge*> sEdges;
  pBrep->GetEdges (sEdges);                       // 12 edges, all SmLine

  SmCircularCrossSectionFSG sFSG (FALSE, SM_ZONE_TOL_3D);
  SmMakeSurfaceBlendSIH     sSIH (1.0);
  SmFilletExecutive         sExec (crContext, pBrep);
  sExec.SetSelfIntersectionHandler (&sSIH);

  for (ULONG i = 0; i < sEdges.GetSize(); ++i)
    {
      SmEdgeuse * pEU = sEdges[i]->GetBlendEdgeuse();
      if (pEU == NULL) continue;
      SmConstantRadiusFS * pFS = new (crContext) SmConstantRadiusFS
        (crContext, SM_ZONE_TOL_3D, 30.0*SM_PI/180.0, 2.0*SM_PI/180.0, 1.0, pEU);
      pFS->SetFilletSurfaceGenerator (&sFSG);
      sExec.LoadFilletSolver (pFS);               // 12 solvers loaded
    }

  SER (sExec.CreateFilletCorners());              // returns SM_SUCCESS, 8 corners

  SmTArray<SmFilletCorner*> & rCorners = sExec.GetFilletCorners();
  for (ULONG j = 0; j < rCorners.GetSize(); ++j)
    {
      rCorners[j]->SetSetBackDist (1.25);         // prog_test case 303's value
    }

  SER (sExec.DoFilleting());                      // <-- does not return
```

### Form B — the same case in `tests/prog_test`

`AGENTS.md` asks for a kernel fix to get a `tests/prog_test` case, so here is the
case expressed there. In `tests/prog_test/src/smFilletTest.cpp`, case
`lCount == 303`, replace the four lines that read the fixture — 2472-2475 on
1.0.2, 2555-2558 on 2.0.0:

```cpp
      SmBrep *pBrep = new(crContext) SmBrep();
      MYPRINTF(_T("\nReading test file ../../TestFiles/pt_TestFiles/Solids/box.smb"));
      SER(pBrep->ReadFromFile(crContext, _T("../../TestFiles/pt_TestFiles/Solids/box.smb"),SM_ASCII));
      rPartBreps.Add(pBrep);
```

with an in-process construction of the same cube:

```cpp
      SmBrep *pBrep = new(crContext) SmBrep();
      SmPrimitiveCreation sPc(pBrep->GetInfiniteRegion());
      SER(sPc.CreateBox(10.0, 10.0, 10.0, SmAxis2Placement()));
      rPartBreps.Add(pBrep);
```

Nothing else in case 303 changes — in particular `SetSetBackDist(1.25)` (line
2516 on 1.0.2, 2599 on 2.0.0) and `SM_ASSERT(lTotalEdges == 168)` (line 2531 on
1.0.2, 2614 on 2.0.0) stay as they are.

Build and run it with the repository's own documented pipeline, from the
repository root (`CONTRIBUTING.md` *Getting Started*, `BUILDING.md`,
`tests/prog_test/README.md`):

```bat
prebuild.bat
repo.bat build
tests\prog_test\prog_test.bat --suite fillets
```

`--suite fillets` selects the registry entry at
`tests/prog_test/src/prog_test.cpp:54`, whose function
`my_test_fillet_const_radius()` at line 43 calls
`my_test_fillet_regression(SM_FS_CONST_RADIUS)` in
`tests/prog_test/src/smFilletTest.cpp:3630`. That function walks its numbered
cases and dispatches case 303 to `my_test_suite_3` at line 3706; the lines
quoted above are inside `my_test_suite_3`. Case 303 is not in
`gKnownFailingFilletCases` (`smFilletTest.cpp:3490`), so it is expected to pass,
and the suite reports a failure through `prog_test_accumulate_status` as
`fillet case 303`. `tests/prog_test/README.md:80` records that there is no
command-line option for an individual numbered case, so `--suite fillets` runs
every fillet case; narrow to 303 in a debugger. `tests.bat` runs the full suite
against an existing build tree and does not build.

**We did not run form B, on either revision.** `tests/prog_test` is not buildable
from a source checkout: `tests/prog_test/src/prog_test.cpp` unconditionally
includes `../../../_build/generated/SmGitBranch.h` (line 24 on 1.0.2, line 25 on
2.0.0), which the repository pipeline generates and which is absent here — there
is no `_build` directory in either checkout, because `./repo.bat build`
(premake + Packman) needs network downloads and has never been run here.

2.0.0 adds a second reason, and it is the one that made us change our own
harness. Since 2.0.0, `tests/prog_test/inc/prog_test.h:26` declares
`prog_test_accumulate_status` and the `PT_RUN` macro at line 37 calls it; the
definition is only in `prog_test.cpp:130`. All three of the `tests/prog_test`
sources our 1.0.2 harness compiled in now reference it — `smFilletTest.cpp`
directly at line 3666 and through five `PT_RUN` uses, `smCurveTest.cpp` through
28, `smTessTest.cpp` through five. So those sources no longer link into any
executable that does not also compile `prog_test.cpp`, and `prog_test.cpp` cannot
compile without the generated header. The 2.0.0 revision of our harness therefore
compiles no `tests/prog_test` source at all, and offers only its `--createbox`
and `--file` paths.

The other unresolved quoted include, `machineBrep.h` at
`smAdvancedTest.cpp:1430`, sits inside `#ifdef NCLIB` on both revisions and
`NCLIB` is never defined, so it is not a blocker. Form B is supplied so a
maintainer can run the case in their own pipeline; the results reported in this
issue all come from form A.

### Expected versus actual check

```
SmSetBackTest.exe --createbox 1.25
  expected: DoFilleting returned 1000, RESULT: 168 edges, expected 168, MATCHES
  actual:   CRASH: exception 0xC0000005, READ of address FFFFFFFFFFFFFFFF,
            process does not return from DoFilleting
            at 00007FFB2F9242E7 on 1.0.2, at 00007FFA2ACE5D27 on 2.0.0

SmSetBackTest.exe --file .../box.smb 1.25
  expected: DoFilleting returned 1000, RESULT: 168 edges, expected 168, MATCHES
  actual:   as expected, exit status 0, on both revisions
```

Both outputs are quoted in full in *Actual behavior*. The complete structural
dumps the harness prints before the fillet — the six per-face plane frames and
the per-edge line data for all 12 edges, for both bodies — are reproduced
verbatim under *Validation before and after the operation*, and the full logs
are available on request.

---

## Validation before and after the operation

- **Original USD input: not applicable.** The reproduction is entirely in-memory
  kernel geometry. No USD asset is imported, exported or referenced, and no
  export/import round trip was added to create one. The `box.smb` comparison
  input is a native SMLib file that ships in the repository
  (`TestFiles/pt_TestFiles/Solids/box.smb`) and is read with
  `SmBrep::ReadFromFile`, not through USD.

- **Each live input BRep immediately before the call.** `SmBrep::AssertValid`
  was called in native C++ as the skill prescribes —
  `pBrep->AssertValid(&sReports, level, SM_WALK)` with an `SmAssertArray` — at
  `SM_LEVEL_0`, `SM_LEVEL_1` and `SM_LEVEL_2`, as the first statement of the
  fillet routine, before anything in the harness can change the body. The
  convenience helper `sm_AssertValid` is not used.
  Result on **both** bodies: valid at all three levels, with no assertion
  reports. Printed as `VALIDITY input level N: valid`. This is the state at a
  completed modeling boundary: the `CreateBox` body has just been created, the
  `box.smb` body has just been read.

- **`AssertValid` does not change what it judges.** Measured separately, with a
  temporary second `reportValidity` call added to the harness: calling it twice in
  a row on the same body returned the same verdict both times
  (`VALIDITY input level N: valid` then `VALIDITY input again level N: valid`,
  N = 0, 1, 2), so the validation itself is not what makes the body fillet-able or
  un-fillet-able. This one measurement was taken on the earlier harness revision,
  not on the control binary quoted above; that temporary call is not in the
  harness we supply. It is a secondary point — the reported crash and the whole
  sweep come from the control binary, which calls `AssertValid` once.

- **Output and surviving inputs.** There is no output to validate — the operation
  terminates the process. The input `SmBrep` is destroyed with it, so no
  post-condition on the surviving input can be checked either. This is stated
  rather than worked around: the crash is the finding.

- **The check that demonstrates this specific defect.** Within each revision: one
  binary, one call sequence, one set-back value, one day; only the provenance of
  the body changes. `box.smb` returns `SM_SUCCESS` and the 168 edges that
  `smFilletTest.cpp` asserts for this operation (line 2531 on 1.0.2, 2614 on
  2.0.0). `CreateBox` dies inside `SmCurveClassification::MergeInterval`. The
  set-back sweep in *Actual behavior* shows the divergence is not a single lucky
  value: it holds at every set-back tested above the radius, on both revisions.

- **Measured differences between the two validated inputs.** Both are valid and
  structurally identical at the counts level (see the table in *Expected
  behavior*). The differences we did measure:

  - **Edge curves.** From `CreateBox`: every `SmLine` has analytic domain
    `[0, 1]`, scale 10, and a direction vector that is a positive coordinate
    axis; `GetNaturalInterval()` reports `[0, 10]` because the line carries a
    Nurb. From `box.smb`: every `SmLine` has analytic domain `[0, 10]`, scale 1,
    and the direction vectors run around each face loop, so both signs appear.
    In both bodies the analytic form evaluated at the two domain ends gives
    exactly the edge's own start and end vertex points, to the printed precision.
  - **Face planes.** Both bodies carry the same six planes with outward normals.
    Four of the six have identical origins and in-plane frames. Two differ: the
    plane x=0 is `O(0 0 0) X(0 0 1) Y(0 1 0)` from `CreateBox` and
    `O(0 10 0) X(0 -1 0) Y(0 0 1)` from `box.smb`; the plane y=10 is
    `O(0 10 0) X(0 0 1) Y(1 0 0)` from `CreateBox` and
    `O(10 10 0) X(-1 0 0) Y(0 0 1)` from `box.smb`.
  - **Not compared.** Edgeuse senses, vertex and edge ordering, per-entity
    tolerances, and the region / infinite-region structure. We therefore cannot
    say which of these differences, if any, the fillet path depends on.

  These measurements were taken on 1.0.2 and carry over to 2.0.0 unchanged: at
  set-back 1.25 the 63 lines each harness prints before the fillet, which include
  the whole of both dumps, are byte-identical between the two revisions.

The two complete structure dumps the harness printed before the fillet, verbatim:

<details><summary><code>CreateBox</code> body — crashes</summary>

```
  face 0: O(0 0 0) X(0 1 0) Y(1 0 0) scale(1 1) U[0 10] V[0 10]
  face 1: O(0 0 10) X(1 0 0) Y(0 1 0) scale(1 1) U[0 10] V[0 10]
  face 2: O(0 0 0) X(0 0 1) Y(0 1 0) scale(1 1) U[0 10] V[0 10]
  face 3: O(10 0 0) X(0 1 0) Y(0 0 1) scale(1 1) U[0 10] V[0 10]
  face 4: O(0 0 0) X(1 0 0) Y(0 0 1) scale(1 1) U[0 10] V[0 10]
  face 5: O(0 10 0) X(0 0 1) Y(1 0 0) scale(1 1) U[0 10] V[0 10]
  edge 0: line nurb interval [0 10], analytic domain [0 1]
    line P(10 0 10) V(0 1 0) scale 10
    analytic at 0: (10 0 10), edge start vertex (10 0 10)
    analytic at 1: (10 10 10), edge end vertex (10 10 10)
  edge 1: line nurb interval [0 10], analytic domain [0 1]
    line P(0 10 10) V(1 0 0) scale 10
    analytic at 0: (0 10 10), edge start vertex (0 10 10)
    analytic at 1: (10 10 10), edge end vertex (10 10 10)
  edge 2: line nurb interval [0 10], analytic domain [0 1]
    line P(0 0 0) V(0 1 0) scale 10
    analytic at 0: (0 0 0), edge start vertex (0 0 0)
    analytic at 1: (0 10 0), edge end vertex (0 10 0)
  edge 3: line nurb interval [0 10], analytic domain [0 1]
    line P(0 0 10) V(0 1 0) scale 10
    analytic at 0: (0 0 10), edge start vertex (0 0 10)
    analytic at 1: (0 10 10), edge end vertex (0 10 10)
  edge 4: line nurb interval [0 10], analytic domain [0 1]
    line P(10 0 0) V(0 1 0) scale 10
    analytic at 0: (10 0 0), edge start vertex (10 0 0)
    analytic at 1: (10 10 0), edge end vertex (10 10 0)
  edge 5: line nurb interval [0 10], analytic domain [0 1]
    line P(10 10 0) V(0 0 1) scale 10
    analytic at 0: (10 10 0), edge start vertex (10 10 0)
    analytic at 1: (10 10 10), edge end vertex (10 10 10)
  edge 6: line nurb interval [0 10], analytic domain [0 1]
    line P(0 0 0) V(0 0 1) scale 10
    analytic at 0: (0 0 0), edge start vertex (0 0 0)
    analytic at 1: (0 0 10), edge end vertex (0 0 10)
  edge 7: line nurb interval [0 10], analytic domain [0 1]
    line P(0 0 0) V(1 0 0) scale 10
    analytic at 0: (0 0 0), edge start vertex (0 0 0)
    analytic at 1: (10 0 0), edge end vertex (10 0 0)
  edge 8: line nurb interval [0 10], analytic domain [0 1]
    line P(10 0 0) V(0 0 1) scale 10
    analytic at 0: (10 0 0), edge start vertex (10 0 0)
    analytic at 1: (10 0 10), edge end vertex (10 0 10)
  edge 9: line nurb interval [0 10], analytic domain [0 1]
    line P(0 0 10) V(1 0 0) scale 10
    analytic at 0: (0 0 10), edge start vertex (0 0 10)
    analytic at 1: (10 0 10), edge end vertex (10 0 10)
  edge 10: line nurb interval [0 10], analytic domain [0 1]
    line P(0 10 0) V(0 0 1) scale 10
    analytic at 0: (0 10 0), edge start vertex (0 10 0)
    analytic at 1: (0 10 10), edge end vertex (0 10 10)
  edge 11: line nurb interval [0 10], analytic domain [0 1]
    line P(0 10 0) V(1 0 0) scale 10
    analytic at 0: (0 10 0), edge start vertex (0 10 0)
    analytic at 1: (10 10 0), edge end vertex (10 10 0)
```

</details>

<details><summary><code>box.smb</code> body — succeeds, 168 edges</summary>

```
  face 0: O(0 0 0) X(0 1 0) Y(1 0 0) scale(1 1) U[0 10] V[0 10]
  face 1: O(0 0 10) X(1 0 0) Y(0 1 0) scale(1 1) U[0 10] V[0 10]
  face 2: O(0 0 0) X(1 0 0) Y(0 0 1) scale(1 1) U[0 10] V[0 10]
  face 3: O(10 0 0) X(0 1 0) Y(0 0 1) scale(1 1) U[0 10] V[0 10]
  face 4: O(10 10 0) X(-1 0 0) Y(0 0 1) scale(1 1) U[0 10] V[0 10]
  face 5: O(0 10 0) X(0 -1 0) Y(0 0 1) scale(1 1) U[0 10] V[0 10]
  edge 0: line nurb interval [0 10], analytic domain [0 10]
    line P(0 0 10) V(1 0 0) scale 1
    analytic at 0: (0 0 10), edge start vertex (0 0 10)
    analytic at 10: (10 0 10), edge end vertex (10 0 10)
  edge 1: line nurb interval [0 10], analytic domain [0 10]
    line P(10 0 10) V(0 1 0) scale 1
    analytic at 0: (10 0 10), edge start vertex (10 0 10)
    analytic at 10: (10 10 10), edge end vertex (10 10 10)
  edge 2: line nurb interval [0 10], analytic domain [0 10]
    line P(10 10 10) V(-1 0 0) scale 1
    analytic at 0: (10 10 10), edge start vertex (10 10 10)
    analytic at 10: (0 10 10), edge end vertex (0 10 10)
  edge 3: line nurb interval [0 10], analytic domain [0 10]
    line P(0 10 10) V(0 -1 0) scale 1
    analytic at 0: (0 10 10), edge start vertex (0 10 10)
    analytic at 10: (0 0 10), edge end vertex (0 0 10)
  edge 4: line nurb interval [0 10], analytic domain [0 10]
    line P(0 0 0) V(1 0 0) scale 1
    analytic at 0: (0 0 0), edge start vertex (0 0 0)
    analytic at 10: (10 0 0), edge end vertex (10 0 0)
  edge 5: line nurb interval [0 10], analytic domain [0 10]
    line P(10 0 0) V(0 0 1) scale 1
    analytic at 0: (10 0 0), edge start vertex (10 0 0)
    analytic at 10: (10 0 10), edge end vertex (10 0 10)
  edge 6: line nurb interval [0 10], analytic domain [0 10]
    line P(10 0 0) V(0 1 0) scale 1
    analytic at 0: (10 0 0), edge start vertex (10 0 0)
    analytic at 10: (10 10 0), edge end vertex (10 10 0)
  edge 7: line nurb interval [0 10], analytic domain [0 10]
    line P(10 10 0) V(0 0 1) scale 1
    analytic at 0: (10 10 0), edge start vertex (10 10 0)
    analytic at 10: (10 10 10), edge end vertex (10 10 10)
  edge 8: line nurb interval [0 10], analytic domain [0 10]
    line P(10 10 0) V(-1 0 0) scale 1
    analytic at 0: (10 10 0), edge start vertex (10 10 0)
    analytic at 10: (0 10 0), edge end vertex (0 10 0)
  edge 9: line nurb interval [0 10], analytic domain [0 10]
    line P(0 10 0) V(0 0 1) scale 1
    analytic at 0: (0 10 0), edge start vertex (0 10 0)
    analytic at 10: (0 10 10), edge end vertex (0 10 10)
  edge 10: line nurb interval [0 10], analytic domain [0 10]
    line P(0 10 0) V(0 -1 0) scale 1
    analytic at 0: (0 10 0), edge start vertex (0 10 0)
    analytic at 10: (0 0 0), edge end vertex (0 0 0)
  edge 11: line nurb interval [0 10], analytic domain [0 10]
    line P(0 0 0) V(0 0 1) scale 1
    analytic at 0: (0 0 0), edge start vertex (0 0 0)
    analytic at 10: (0 0 10), edge end vertex (0 0 10)
```

</details>

- **Validation not run, unavailable dependencies, effect of instrumentation.**
  - The local USD BRep asset validator
    (`tools/brep_usdschema_validator_cli/validate_usd.bat`) was not run: there is
    no USD asset in this reproduction. Its Python, USD and schema-plugin
    dependencies were not set up in this checkout.
  - `_smlib_dev.assert_valid_reports` was not used; the native C++ call was used
    instead, which the skill allows and which keeps the reproduction free of the
    Python layer.
  - `tests/prog_test` could not be built (`_build/generated/SmGitBranch.h` is
    absent on both revisions, and 2.0.0 adds a second blocker) and the repository
    pipeline could not be run (Packman downloads), so no result in this report
    comes from the repository's own test executable. See *Reproduction*, form B.
  - Instrumentation effect: none on the reported runs. See *Environment*.
  - `SM_DEBUG_CODE` was off in every build used here, so the kernel's own
    `SM_ASSERT` checks did not run. The validation reported above is
    `SmBrep::AssertValid`, which the skill notes works in debug and release
    builds alike and is not gated on `SM_DEBUG_CODE`.

### Two experiments that look like fixes and are not

Both are recorded so a maintainer who tries them does not draw a wrong
conclusion. Both were re-run on 2.0.0 with the same outcome; the numbers quoted
below are the 1.0.2 ones, and the 2.0.0 differences are listed at the end of
this section.

**1. Re-bounding the edge lines turns the crash into a refusal on an invalid
body.** `SmLine.h` states the invariant for a bounded line — the analytic domain
equals the natural one — and `CreateBox`'s lines do not satisfy it (analytic
domain `[0, 1]`, Nurb interval `[0, 10]`). The harness `--bound` switch calls
`SmLine::AdjustSTEPInterval(edge->GetInterval())` on each line to restore it. All
12 calls return `SM_SUCCESS` and the harness prints
`bounded to [0 10], status 1000, nurb interval now [0 10]`.
`AdjustSTEPInterval` (`SmLine.cpp:309-329`) sets `m_vAnalDomain`, sends the
no-edit notifications and calls `MakeNurb()`, but it never changes `m_dScale`. On
a line with scale 10 the widened domain `[0, 10]` therefore makes the line trace
100 units instead of 10. Measured after the call, edge 0 reads:

```
    after: scale 10, analytic domain [0 10], analytic at min (10 0 10), at max (10 100 10)
```

against an end vertex at `(10 10 10)`. `AssertValid` then prints three lines,
`VALIDITY after bounding level 0: INVALID`, `... level 1: INVALID` and
`... level 2: INVALID`, each followed by the same `36 failed checks:`, made up of:

| count | message |
|---|---|
| 12 | `Bad Edge fails pE->ValidateGeometry(FALSE) check` |
| 12 | `end edge/vertex gap must be less than edge + vertex tolerance` |
| 6 | `SmLoopuse::AssertValid - found loop with out of tol of Gap/XSectTol3d:[127.2792206135785591/0.0000200000000000]` |
| 6 | `A UpperLoopuse->Edgeuse's 'Inside' is Outside Surface Natural Boundary - loop may have wrong orientation` |

The loop gap 127.27922061357856 equals 90 * sqrt(2), and 90 is the overshoot
measured above (analytic at max reaches 100 where the end vertex is at 10). We
have not established how the kernel composes that into the loop gap.
`DoFilleting()` then returns `SM_ERR` 1001 with kernel error code 3 instead of
crashing. That refusal is a correct response to an invalid input and is **not**
evidence about this defect.

**2. Making the lines match `box.smb` exactly keeps the body valid and still
crashes.** The harness `--rescale` switch rewrites each line in place to the form
`box.smb` uses — `SetLineScale(1.0)` and
`SetAnalyticDomain([0 * scale, 10 * scale])`. `P + s*V*scale` over `[a, b]`
traces the same points as `P + s'*V` over `[a*scale, b*scale]`, so the geometry
does not move. All 12 lines report `rescaled: scale 1, analytic domain [0 10]`.
Measured afterwards, on the same control binary: three lines
`VALIDITY after rescaling level 0: valid`, `... level 1: valid`,
`... level 2: valid`, and then `DoFilleting()` still crashes at
`00007FFB2F9242E7` with the same registers, the same `FF D3` instruction bytes
and the same six-frame chain as the unmodified run. So the analytic-domain and
scale difference is real and measurable, but it is **ruled out as the trigger**.

**Both experiments on 2.0.0.** Re-run on the 2.0.0 control binary on
2026-12-26:

- `--bound` prints the same 12 `bounded to [0 10], status 1000, nurb interval
  now [0 10]` lines, the same three `VALIDITY after bounding level N: INVALID`
  lines, the same `36 failed checks:` with the same four messages in the same
  counts (12 / 12 / 6 / 6) and the same loop gap
  `127.2792206135785591`, and `DoFilleting()` again returns `SM_ERR` 1001 with
  kernel error code 3. The two logs are identical apart from the 18 heap
  addresses in the `starting on Edge:[0x...]` text.
- `--rescale` prints the same 12 `rescaled: scale 1, analytic domain [0 10]`
  lines and the same three `VALIDITY after rescaling level N: valid` lines; the
  63 lines up to `Set back 1.25 on 8 corners` are byte-identical to the 1.0.2
  run. `DoFilleting()` then crashes at `00007FFA2ACE5D27` with the same read
  address, the same `rbx`, the same `FF D3` bytes and the same six-frame chain.

The two functions each experiment rests on are unchanged between the releases,
compared body by body: `SmLine::AdjustSTEPInterval` is identical, and so is
`SmPrimitiveCreation::CreateBox` (1.0.2 `SmPrimitiveCreation.cpp:270-389`, 2.0.0
`268-387`). Their files did change elsewhere — `SmLine.cpp` by 42 lines,
`SmPrimitiveCreation.cpp` by 281 — and the only 2.0.0 edits that mention
`AdjustSTEPInterval` by name are in `SmEllipse.h`, `SmEllipse.cpp`,
`SmSurfOfRevolution.cpp` and `smCurveTest.cpp`. So neither experiment's premise
changed.

---

## Repeatability and related reports

**Fresh-process attempts on 1.0.2.** All from the one control RelWithDebInfo
binary: twelve crashing processes in total, every one reading
`0xFFFFFFFFFFFFFFFF` and every one with the same `rbx`.

- 5 / 5 fresh processes at `--createbox 1.25` crashed at the same instruction
  address `00007FFB2F9242E7`. They are three repeats taken on the morning of
  2026-12-10, one standalone run later that morning, and the sweep's own 1.25
  row; the five logs are five distinct files.
- The sweep's seven crashing set-back values (1.01, 1.05, 1.1, 1.2, 1.25, 2.0,
  3.0) each ran in their own process. Three of them (1.01, 1.25, 2.0) ran on
  2026-12-10 and faulted at `00007FFB2F9242E7`; the other four (1.05, 1.1, 1.2,
  3.0) were added on 2026-12-26 from the same two unchanged files and faulted at
  `00007FFA29CC42E7`.
- The `--rescale` experiment is the twelfth crashing process, at
  `00007FFB2F9242E7`.
- The sweep's `box.smb` runs each ran in their own process; none crashed. The
  seven above the radius each produced 168 edges, the set-back 0 run produced 48,
  and the three at or below the radius each returned `SM_ERR` 1001 with kernel
  error code 3.
- Debug and Release builds of the same case each crashed once in their own
  process, at the addresses in *Environment*. Those two are not part of the
  twelve: they come from a different tree and a different harness revision.

**Fresh-process attempts on 2.0.0.** All from the one control RelWithDebInfo
binary, all on 2026-12-26:

- 12 / 12 fresh processes at `--createbox` crashed at `00007FFA2ACE5D27` with the
  same read address `0xFFFFFFFFFFFFFFFF`, the same `rbx` and the same frame #00
  line: the seven crashing set-back values (1.01, 1.05, 1.1, 1.2, 1.25, 2.0,
  3.0), four extra repeats of 1.25, and the `--rescale` run.
- 5 / 5 repeats of `--createbox 1.25` crashed — the value's own sweep run plus
  four more.
- The 11 `box.smb` runs each ran in their own process; none crashed. The seven
  above the radius each produced 168 edges, the set-back 0 run produced 48, and
  the three at or below the radius each returned `SM_ERR` 1001 with kernel error
  code 3.
- No Debug or Release build was made of the 2.0.0 control tree.

**Elapsed time and timeouts.** No timeout is involved and no run was killed. Each
run reaches the fillet and dies in well under a second; every crashing run prints
`Set back <value> on 8 corners` as its last line before the fault. A killed
process and a returned error are distinguishable here: the shell reports 139 (Git
Bash) or -1073741819 (`cmd.exe`) for the crash, 1 for a refusal, 0 for success.

**Separate workaround experiments.** The `--bound` and `--rescale` runs described
under *Validation before and after the operation*. Both were run in their own
processes on the same control binary as the sweep, and neither is part of the
reproduction. No healing, tolerance change or input repair is applied anywhere in
the reported runs: the `CreateBox` body is filleted exactly as constructed, and
the `box.smb` body is read with the default `ReadFromFile` (healer enabled,
analytics recognised) exactly as `prog_test` case 303 reads it.

**`KNOWN_ISSUES.md`.** Checked at both revisions: 2026-12-10 against 1.0.2
(`9701dd0`, which was public `main`), and 2026-12-26 against 2.0.0 (`f5aa90d`,
which is public `main`). 17 entries in 5 categories at 1.0.2, 34 entries in 6
categories at 2.0.0. Neither file mentions a set-back distance, `CreateBox`,
`MergeInterval` or `SmCurveClassification`; the fillet and crash entries in each
are listed under *Summary and classification*.

**Tracker search.** Searched three times: all 76 issues on 2026-12-10, all 80 on
2026-12-26, and all 80 again on 2026-12-27 before posting, open and closed,
titles and bodies, for `SetSetBackDist`, `set-back`, `setback`, `MergeInterval`,
`SmCurveClassification`, `MergeCurveOnSurfaces`, `InsertIntersectionTopology`,
`CreateBox`. No report of this crash, and no issue mentions a set-back distance.
Two keywords did hit, on three open issues that are not this defect and are listed
under *Related reports* below: `MergeInterval` and `SmCurveClassification` in #47
and #48, `SmCurveClassification` in #58. No source was unavailable.

**Related reports.** Issue states re-checked on 2026-12-26.

- **#41 (open, `SimonFischer66`, 2026-11-02) — related, not a duplicate.**
  "Fillet/chamfer leaves the blend face unglued (lamina edges) when a face split
  by the rail merge is intersected with the blend surface again." Its first
  differing operation is `SmTopologyIntersector::IntersectInsertRelate()` called
  from `SmFilletExecutive` at `SmFilletExecutive.cpp` around line 3261 — the
  neighbourhood of our frame #05 (`SmFilletExecutive.cpp:3188` on 1.0.2, 3202 on
  2.0.0) — and it names the same two functions as our frames #03 and #04
  (`MergeCurveOnSurfaces`, `InsertIntersectionTopology`). The symptoms differ:
  #41 gets a success status and a wrong body, this report gets an access
  violation before any status. The inputs differ (a ring-with-boss body, no
  set-back) and so does the revision (1.0.1 against our 1.0.2 and 2.0.0). This
  report adds a second, distinct failure mode in the same region of the fillet
  intersection path, and a case where one operation on two representations of the
  same cube diverges.
- **#48 and #47 (both open, `SimonFischer66`, 2026-11-03) — same function,
  different call path, different symptom.** #48 traces a failed seam insertion on
  a cylinder face through `SmTrimmingTools::SplitAtSeams` → `SmFace::SplitAtSeam` →
  `SmCurveClassification::MergeInterval`, quotes `SmCurveClass.cpp` around line
  18130 with the diagnostics "TgtIvl ends failed to classify to TgtFace" and
  "Recovery Failed - CrvIvl->Ends failed to find common face sectors", and
  classifies the defect as being in `SmVertexuse::ComputeUVSector`. #47 reports
  `SmCurveClassification::MergeIntervals` inserting nothing when `MoveSeam` places
  a cone seam on a vertex where two loops touch. This report reaches
  `MergeInterval` from the fillet path instead — frames #02 to #00,
  `SmTopologyIntersector::MergeCurveClasses` → `MergeClassifications` →
  `MergeInterval` — and the symptom is an access violation rather than a diagnostic
  and a missing seam. The two lines are close, 18130 against 18256 on 2.0.0 and
  18257 on 1.0.2, and all are inside `MergeInterval`, so a maintainer who fixes one
  may want to look at the other. They are not the same finding, and this report
  adds no evidence to either. **#58** (open, `SimonFischer66`, 2026-11-12) names
  `SmCurveClassification` as well, but for a loop bound in
  `IntersectCurveWithSilhouettes` that leaves a classification undivided; it does
  not involve `MergeInterval`.
- **#70 (now closed, `scott-green-3ds`, 2026-11-12) — a different fillet crash,
  fixed in 2.0.0.** `fillet_edges` on a chain of collinear edges, SIGSEGV when a
  fillet corner cannot be built, at a different site (a virtual call on a vertex
  returned as an `SmFilletCorner` in `ProcessCorners`). No set-back, 1.0.1,
  Linux. The 2.0.0 `CHANGELOG.md` records the fix under *Fillets*: "Filleting a
  chain of collinear edges no longer crashes when corner construction fails;
  temporary edge-use arrays are freed and the operation reports
  `SM_ERR_INVALID_INPUT`." **That fix is not this one.** This report's crash is
  after corner construction succeeded — the harness prints `Set back 1.25 on 8
  corners` first — and it is in `SmCurveClassification::MergeInterval`, not in
  `ProcessCorners`. It reproduces unchanged on 2.0.0, which carries the #70 fix.
- **#29, #40, #46 (open) — fillet refusals, not crashes.** All return `SM_ERR`;
  none uses a set-back distance.
- **#6 (closed) — `SmApiRemoveFillet` returns `SM_SUCCESS` without changing a
  filleted box.** Different operation, and closed.

**A nearby 2.0.0 fix that is not this one.** The 2.0.0 `CHANGELOG.md` records,
under *Memory and internal checks*, that "Curve/curve intersection read past a
stack array at a point where a curve has a zero tangent." The change is in
`SmCurve.cpp`: `sm_FilterSolution`'s `SmVector3d sPV1[2], sPV2[2]` became
`sPV1[3] = {}, sPV2[3] = {}, sPVV[3]` with two conditional re-evaluations, and
`sm_UnitizeTangent`'s parameter became `const SmVector3d (&rPVV)[3]`. It is a
different file and a different function from this crash path
(`SmCurveClass.cpp`, `SmCurveClassification::MergeInterval`), and the recorded
symptom — a garbage second derivative — is not the one observed here, which is a
virtual call through a garbage pointer. Recorded so a maintainer does not assume
the two are the same finding; we make no claim either way about whether they
share a root cause.

**Remaining uncertainty.** Stated without presenting a proposed cause as fact.

- We have not established why the two representations of the same cube diverge.
  The measurable differences are listed above. The plane-frame difference on x=0
  and y=10 and the edge direction vectors were not tested in isolation; the
  edgeuse senses were not compared at all. The one difference we did test in
  isolation — the line analytic domain and scale — is ruled out by the `--rescale`
  experiment.
- The faulting line inside `MergeInterval` is not pinned down. RelWithDebInfo
  reports `SmCurveClass.cpp:18257` on 1.0.2 and `:18256` on 2.0.0, both of which
  are `SER(m_cpCurve->Evaluate(...))`, a virtual call consistent with the
  observed `call rbx`, and both byte-identical statements. Debug reports
  `SmCurveClass.cpp:18179`, a blank line following a call to
  `sm_SetDoFilletingGeometry`. All three lines are inside `MergeInterval`
  (17290-18386 on 1.0.2, 17288-18385 on 2.0.0) and the builds disagree, so we
  report the function as established and the line as approximate.
- We did not bisect between the two releases. Only `9701dd0` and `f5aa90d` were
  tested, so we cannot say which commit, if any, changed anything near this path
  between them.
- We did not run a memory checker, a page heap or Application Verifier, and we
  did not trace where the value in `rbx` came from. The register content is
  reported as an observation only.
- No build with `SM_DEBUG_CODE` on was tested, in any configuration. The kernel's
  own `SM_ASSERT` checks are compiled out of every binary used here, so this
  report cannot say whether the kernel detects the condition before it faults.
- We do not know whether this is specific to `CreateBox`, to any in-process
  primitive construction, or to the particular parameterisation `CreateBox`
  produces. Only `CreateBox` and `box.smb` were compared.
- We did not test whether the divergence is reachable through `SM_API` or
  `_omni_solid`. `SetSetBackDist` is declared only in `SmFilletCorner.h:197`;
  nothing in `source/SM_API`, `source/SmPyLib` or `docs/` exposes a set-back
  distance. That is why the reproduction is native C++.
