# Debugger verification after the replication rework (plan)

Status: steps 1 and 2 done (2026-12-08): results in [§7](#7-results-of-step-1), changes in [§8](#8-step-2-changes) and [JointPlaybackCatchUpPlan.md](JointPlaybackCatchUpPlan.md#7-implementation-joint). Phase 0 of [JointHeadlessPlaybackPlan.md](JointHeadlessPlaybackPlan.md#9-phases).

The execution breakpoint debugger (`UJointDebugger`) has no automated test. The playback replication rework (`dfdb4e5`: playback snapshot, push model, Iris) changed how peers begin nodes. Reading the code says the debugger's path is kept, but nothing has checked it. Reading it also found three problems that are older than the rework. This plan checks all of them with tests first, reports what the tests show, and only then fixes.

## 1. What is checked

| Id | Question | Expected from reading the code |
|---|---|---|
| V1 | Does the execution gate halt before a node's `PreBeginPlay`, keep the element, and run it exactly once on resume? | Yes (`PopExecutionQueue` keeps the head element; the last halted element is skipped once per actor). |
| V2 | Do breakpoints and step into / over / out stop where the toolbar says? | Into: next `PreBeginPlay`. Over: next one that isn't a child of the last stopped node. Out: next base node. |
| V3 | With a listen server and a client, Generic and Iris: does each peer halt at the breakpoint, resume, and end with the same trace? | Yes. The server publishes the snapshot before it halts, so a client in the same process can halt at the same node while the server is halted. |
| V4 | A client that joins late, after the breakpoint node: does it skip that breakpoint? | Yes: it applies the latest revision only. A change from the multicast era, to document. |
| P1 | Does the debugger halt playback outside PIE (a game world in a commandlet or test) when the asset has a saved breakpoint? | Worse than a halt: `CheckWhetherToBreakExecution` doesn't check the world, `SetPIEWorldsPaused` pauses every game world (`IsGameWorld()`), and `PlaySessionPaused` then reads the unset `PlayInEditorSessionInfo` (`TOptional` check): a fatal error. |
| P2 | A disabled node (`FJointNodeDebugData::bDisabled`, "will not be played on this playback"): is it skipped? | No: the gate halts without pausing, the element stays at the head, and everything after it waits for good. Also, nothing in the editor seems to set `bDisabled`. |
| P3 | Can a second listener (a headless run) use the gate while the debugger is bound? | No: `OnJointExecutionExceptionDelegate` is a single delegate the debugger owns. |

## 2. How

All tests go in `Source/JointEditor/Private/Tests/JointDebuggerTests.cpp`, named `Joint.Editor.Debugger.*`, and run headless in JointHost (`-nullrhi`), like the other Joint tests.

### Worlds

| Case | World |
|---|---|
| V1, V2, P1, P2, P3 | A standalone game world: `UWorld::CreateWorld(EWorldType::Game)` with a `UGameInstance` (Joint's subsystem is a game instance subsystem). No PIE, so P1 shows up as it would in a commandlet. |
| V3, V4 | The engine's `FTestWorlds` (`Engine/Public/Tests/NetTestHelpers.h`): a listen server and clients in one process, ticked together, with `EReplicationSystem::Generic` or `::Iris`. Each case runs once per system. Late join (V4) is `ConnectNewClient()` after the server has moved past the node. |
| Real PIE | `FStartPIEForAutomationCommand` with a listen server and one client in one process, or the manual check in [§4](#4-manual-check-in-the-editor), for what only the editor does: `SetPIEWorldsPaused`, the toolbar, node focus. |

`FTestWorlds` makes PIE-type world contexts but doesn't set `GEditor->PlayWorld`. The debugger's own `IsPIESimulating()` is false there, so its known-instance list stays empty. The tests read the world type, not `IsPIESimulating()`, and the P1 fix must do the same.

### The graph

A manager made with `ApplyText` in memory (`/Game/JointDebuggerTests/JM_Flow`): manager → `a` → `b` → `c`, foundation nodes, plus `b.frag` and `b.frag.inner` (scripting test fragments) for step over and out. Foundation nodes without waiting fragments end at once, so the whole graph plays in one tick unless something halts it. Clients resolve the manager by path in the same process. A trace (begin / pending / end per node id) is recorded on each peer from the actor's public delegates.

Breakpoints are set the way the editor sets them: an `FJointNodeDebugData` with `bHasBreakpoint` and `bIsBreakpointEnabled` in the `DebugData` of the editor graph.

### Two layers

- **Gate contract (V1, P3)**: the test binds its own gate (it keeps the debugger's binding and restores it after). This checks the actor's queue with no editor side effect.
- **The debugger itself (V2, V3, V4, P1, P2)**: the real `UJointDebugger::CheckWhetherToBreakExecution`. A halt calls `FocusGraphOnNode` and `PausePlaySession`, so the tests check first what these do under `-nullrhi`: `FocusGraphOnNode` opens the Joint editor of the manager, and `PausePlaySession` pauses the PIE-type worlds of `FTestWorlds` (`SetPIEWorldsPaused`) but has nothing to pause in a game world. Resume uses `RestartExecutionOfPausedJointActors`, as the Resume button does.

### Step 1 tests describe the current behavior

The first version of each P test asserts what the code does today (P1 halts, P2 blocks the queue). The run reports them as confirmed problems. Each test is changed to assert the fixed behavior in the change that fixes it, so a fix is never merged without its test passing.

## 3. Fixes (after the results)

| Problem | Fix | Needs a decision |
|---|---|---|
| P1 | The debugger answers only for PIE and Simulate worlds (`World->WorldType == EWorldType::PIE`). Saved breakpoints no longer affect commandlets, tests and headless runs. | No |
| P2 | Make a disabled node actually not play. The gate returns *continue / halt / skip* instead of a bool. For a fragment, skip means the fragment counts as begun and ended, so its parent can finish. For a base node, playback moves on to the node it would select next. If `bDisabled` has no way to be set in the editor, add it to the node's debugger menu next to the breakpoint, or remove it. | Yes: skip, or stop there? Add the menu item, or remove the flag? |
| P3 | A gate on the actor, asked before the module delegate, for a headless run of that actor only. | Done with headless phase 1, not here, unless the tests need it. |
| V3 / V4 | If a client halts twice or ends with a different trace, fix the order in `PlayNextNode` / `TryApplyPlaybackSnapshot`. V4 is documented as the behavior of the snapshot model. | Only if V3 fails |

Each fix gets a line under Bug Fixes in the 2.14.0 release note.

## 4. Manual check in the editor

In CookingGame (Iris on, `net.Iris.UseIrisReplication=1`) and in JointHost (Generic), with **Run Under One Process**, a listen server and one client:

1. Breakpoint on a node in the middle of a dialogue. Play: the editor pauses, focuses the node, and the node's debugger animation plays. Record which peer halts first and whether the second peer halts too.
2. Resume: both peers continue and the dialogue finishes the same on both.
3. Step Into, Step Over and Step Out from that breakpoint.
4. A client that joins after the breakpoint node: no halt on that client.
5. Repeat with `-UseIrisReplication=0` in CookingGame.

## 5. Order and size

1. `JointDebuggerTests.cpp` with the world helpers, V1–V4 and P1–P3 as they are today. Build and run in JointHost. **Report the results** (no fix yet).
2. Decisions on P2.
3. P1 fix, then P2 fix, each with its test turned around. V3 fixes if needed.
4. Manual check (§4) with the user. Mirror to CookingGame and build.
5. Release note, and §6 of the headless plan updated with the results.

## 6. Risks

- `FTestWorlds` is engine test code for the engine's own tests. If it doesn't work in an editor automation run of a plugin (missing map, game mode, ports), V3 and V4 fall back to the real PIE command.
- Iris must be compiled in the editor build. The Iris case logs which replication system each net driver uses, and fails if it isn't Iris.
- `FocusGraphOnNode` opens a Joint editor when one isn't open (`FindOrOpenJointEditorInstanceFor(..., true)`). If that happens under `-nullrhi`, the debugger tests close the editors they caused, and the P1 fix also covers it (no focus outside PIE).

## 7. Results of step 1

`Source/JointEditor/Private/Tests/JointDebuggerTests.cpp`, run in JointHost (Iris plugin enabled, `net.SubObjects.DefaultUseSubObjectReplicationList=1` as in CookingGame). All 63 Joint.Editor tests pass.

| Test | What it covers |
|---|---|
| `Joint.Editor.Debugger.Gate` | V1, P3, and step into at the gate, in a standalone game world |
| `Joint.Editor.Debugger.DisabledNode` | P2 with the real debugger |
| `Joint.Editor.Debugger.Net.Generic`, `.Net.Iris` | V3, V4 with `FTestWorlds`, a test gate in place of breakpoints |

Generic and Iris give the same results everywhere.

- **V1 holds.** The gate halts before `b` begins; the snapshot already names `b` as the playing node. Resume runs the halted element once, and the Joint ends. Halting before every begin gives `a, b, b.frag, b.frag.inner, c`, in order.
- **P1 is a crash, not a halt** (code reading, confirmed against the engine; not run, since it would kill the test process). The same applies to `FTestWorlds` worlds. The real debugger can only be exercised in a PIE session until P1 is fixed, so V2 (step rules of the debugger itself) waits for the P1 fix.
- **P2 is confirmed.** With `b` disabled: `a` plays, then nothing: `b` and `c` never begin, the Joint never ends, and resuming changes nothing. The debugger doesn't treat the actor as paused.
- **P3 is confirmed.** Binding a second listener unbinds the debugger until it is restored.
- **V3, the server halted at `b`:** the client began and finished `b` (with its fragments) **before** the server did. The server publishes the snapshot before its own begin halts. The client is one node ahead of a halted server.
- **V3, the client skips nodes that the server finishes within one frame.** `a` begins and ends on the server in the same frame as `StartJoint`, so the client only receives the revision for `b`: its base nodes are `b c`, not `a b c`. This is not limited to late clients: any node that starts and ends within one server frame never plays on clients. With the multicasts, every node played on every client.
- **V3, every peer halted at `b`, only the server resumed:** the client didn't wait for its own resume. The server's next snapshot (`c`) released the client's queue, and **the client never played `b`**: its trace is `begin:c end:c ended`. In PIE, a client stopped at a breakpoint is moved on by the server, and the node it stopped at is skipped on that client.
- **V4 holds.** A client that joins while the server is halted at `c` plays only `c`.
- **Order to look at:** on every peer a fragment can end after its parent and after the next node begins (`end:b ... begin:c end:b.frag`). Not checked yet whether this is older than the rework.
- **Test environment:** a Joint manager made in memory has no name stable for networking, so the server sends no source manager and clients never prepare the runtime manager. The tests mark it as loaded. Managers created at runtime and played over the network would have the same problem.

### Decisions (2026-12-08)

1. **`bDisabled` is a node-level switch, which Joint doesn't support.** It is not the breakpoint's own on/off (`bIsBreakpointEnabled`, which works). Nothing in the editor sets it. The branch in `CheckWhetherToBreakExecution` and the field are removed. Assets that saved the field load without it (tagged properties are skipped).
2. **Clients play every node.** A node that begins and ends within one server frame is part of what Joint supports, and must play on every client, in order.
3. **A halted client catches up after its own resume.** Breakpoints are a PIE feature, and a breakpoint stops every host of the session (`SetPIEWorldsPaused` pauses every PIE world), so in practice the server doesn't run ahead. Net drivers still tick while PIE is paused (`TickDispatch` / `TickFlush` don't check the pause), so a snapshot sent just before the halt does reach the client, which then stops at the same breakpoint. A breakpoint debugger across processes (networked debugging) was never in scope and stays out of it.

## 8. Step 2: changes

| Change | Where | Test turned around |
|---|---|---|
| P1: the debugger answers only for PIE worlds (`World->WorldType == EWorldType::PIE` and a PIE session running); otherwise it never halts and never pauses. | `UJointDebugger::CheckWhetherToBreakExecution` | A new test: a saved breakpoint in a standalone world doesn't halt (and doesn't crash). |
| Decision 1: remove `bDisabled` and its branch. | `FJointNodeDebugData`, `UJointDebugger` | `Debugger.DisabledNode` is removed. |
| Decision 2: the snapshot carries the recent node transitions, and clients apply each one they haven't applied, in order. | `FJointPlaybackSnapshot`, `AJointActor` | V3a: the client plays `a b c`. |
| Decision 3: while an actor's queue is halted, it doesn't apply newer snapshots; after its queue runs again, it applies the ones it deferred, in order. | `AJointActor` | V3b: after the server's resume, the client stays at `b`; after its own resume it plays `b`, then `c`. |

### Decision 2 in detail

- `FJointPlaybackSnapshot` gets `TArray<FJointPlaybackStep> Steps`: `{ Revision, NodeGuid, ServerStartTime }` for each node the server started, oldest first, the last `MaxReplicatedPlaybackSteps` of them (runtime setting, default 32). `PlayingNodeGuid` stays: it is the last step.
- A client applies the steps whose revision is above `LocallyAppliedPlaybackRevision`, one after another: each one ends the previous node and begins its own, through the same `ApplyPlayingSnapshot` path. A node the server already finished begins and ends on the client.
- When the client has missed more steps than the snapshot holds, it begins at the oldest step it has and logs a warning that names the setting.
- `Ended` is applied after the steps.
- Late joiners: see the open question below.

### Open question

What does a client that receives the actor **after** the Joint started play? With the history, it could replay what the history still holds, or begin at the current node (today's behavior). A one-shot Joint (spawned, started and ended in one frame) is received by every client "late", so "current node only" would skip it.

## 9. Results in PIE (2026-12-08)

CGJointLab, `CGJointLab.PIE.Breakpoints`: a listen server and a client in one editor, Iris.

- A breakpoint stops both peers, and both go on after the resume. Step into and step out stop both peers where §1 says.
- **Fixed:** step over stopped at grandchildren of the stopped node (it only skipped direct children). It skips the whole tree under the node now.
- **Fixed:** stopping PIE at a breakpoint began the halted nodes while the world was torn down (an ensure in UMG). The end of a Joint now drops what was halted. Test: `Joint.Editor.Debugger.Gate`.
- **Fixed:** a step moved only the first stopped peer, and the others ran on. Every stopped peer takes the step now (decided 2026-12-08). A plain resume cancels a step that some peer hasn't finished.
