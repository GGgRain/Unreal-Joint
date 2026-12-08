# Headless playback (design)

Status: design only. Nothing in this document is implemented yet.

Joint graphs can already be written, checked, applied and compiled without the editor UI. They can't be *played* that way. To see what a graph does, someone has to start the game, reach the place that plays it, and click through it. This plan adds a way to play a Joint manager from a script, the commandlet or a test. The script feeds the inputs the graph waits for, and the run reports which nodes played, in what order, and where playback stopped.

## 1. Goals

- **Play a Joint manager with no game running**: from C++, Blueprint, Python, the JointScript commandlet and automation tests, through the same entry points as the rest of the headless API.
- **Script the inputs**: the choices, confirmations and waits that a player or a widget gives the graph during a normal game.
- **A readable trace**: begin, pending and end of every node, with the node ids of the text format, so a trace and a `joint-text` document name the same things.
- **Checks**: compare a trace with an expected one, or assert where playback ends, for CI and coding agents.
- **Deterministic**: the same manager, script and options give the same trace.

Not in scope:

- Drawing widgets, playing sounds or sequences, or simulating a player's input devices.
- Networking. Headless playback runs as a standalone authority (see [§8](#8-risks-and-limits)).
- Real time. Time only moves when the run moves it.

## 2. Where it runs

| Part | Module | Why |
|---|---|---|
| The run (world, actor, trace, script steps) | `Joint` (runtime), `Private/Headless` | A game build, a dedicated server test or a functional test can play a graph with no editor module. |
| Node ids → guids, entry points in the scripting library, commandlet `-op=play` | `JointEditor` | Node ids live in editor data. The scripting library and the commandlet are editor-side. |
| Optional node contract (`IJointHeadlessPlayable`) | `Joint` (runtime) | Node classes of other plugins (Joint Native) implement it without depending on the editor. |
| Execution gate shared with the debugger, step rules (into / over / out) | `Joint` (runtime) | The breakpoint debugger and headless runs stop playback the same way (see [§6](#6-the-execution-breakpoint-debugger)). |

## 3. How a run works

1. **World.** The runner creates a game world of its own (`UWorld::CreateWorld(EWorldType::Game)`) with a `UGameInstance`, because `UJointSubsystem` is a game instance subsystem. The world is standalone (`NM_Standalone`), so the Joint actor has authority and its server RPCs run locally. The world has no level content and no player.
2. **Joint actor.** `UJointSubsystem::CreateJoint(World, Manager, ActorClass)` spawns the actor the same way the game does. The runtime copy of the manager is prepared by the existing path (`PrepareRuntimeJointManager`). Headless playback adds no second playback implementation.
3. **Trace.** The runner binds the actor's existing delegates: `OnJointStartedDelegate`, `OnJointBaseNodePlayedDelegate`, `OnJointNodeBeginPlayDelegate`, `OnJointNodeMarkedAsPendingDelegate`, `OnJointNodeEndPlayDelegate` and `OnJointEndedDelegate`. Each event becomes one trace entry. Recording is event-driven: nothing scans the nodes.
4. **Start.** `StartJoint()`. The events of the start are recorded as they fire.
5. **Settle.** After the start and after each step, the runner lets the world finish what is already queued (the actor's execution queue, timers that are due now) by ticking it with zero time, until a tick records no new event. Then playback is *idle*: it is waiting for an input, a timer, or it has ended.
6. **Steps.** While playback is idle and not ended, the runner runs the next step of the script (see [§4](#4-the-script)). A step is a call on a node, a time advance, or a check.
7. **End.** The run stops when the Joint ends, the script has no step left, a check fails, or a limit is reached (`MaxSteps`, `MaxEvents`, `MaxTime`). The result says which one.

### Polling

There is one place that is not event-driven, by necessity: step 5 ticks the world to drain work that the engine schedules for a later frame (timers, latent Blueprint actions, the actor's queue). The runner ticks only after a step, only with zero or the scripted time, and stops at the first tick that records nothing. It never waits on wall clock time.

## 4. The script

A script is JSON. Each step does one thing; steps run in order, only when playback is idle.

```json
{
  "asset": "/Game/Narrative/JM_Greeting",
  "options": { "auto": "none", "maxSteps": 200, "seed": 1 },
  "steps": [
    { "expectPlaying": ["greet"] },
    { "call": "SetSelected", "node": "greet.yes", "args": { "bNewSelected": true } },
    { "call": "RequestNodeEndPlay", "node": "greet" },
    { "advance": 2.0 },
    { "expectPlaying": ["lucky"] },
    { "call": "Break", "node": "lucky.break" },
    { "expectEnded": true }
  ]
}
```

| Step | Does |
|---|---|
| `call` + `node` (+ `args`) | Calls a `BlueprintCallable` function of the node's **runtime instance** by name. Arguments use the `FJointScriptCall` conventions (JSON by parameter name, objects by path, nodes by `{"node": "<id>"}`). This is the same call route the commandlet's `-call` uses, extended from static library functions to functions of a target object. |
| `call` + `actor` | The same on the Joint actor (`RequestNodeEndPlay`, `EndJoint`, ...). |
| `advance` | Moves the world's time by that many seconds, in fixed ticks (`options.tickRate`, default 30 Hz), recording events as they fire. |
| `expectPlaying`, `expectPending`, `expectEnded`, `expectEvent` | Checks the current state, or that an event happened since the last check. A failed check ends the run with the expected and the actual state. |
| `breakAt` (node ids), `resume`, `stepInto`, `stepOver`, `stepOut` | Stop before a node begins, and go on, with the debugger's rules (see [§6](#6-the-execution-breakpoint-debugger)). While stopped, playback is idle, so `expect*` and `call` steps can look at and change the stopped state. |

`node` takes a node id of the text format (`greet`, `greet.yes`): fragments have ids of their own. The editor-side entry point maps each id to its node guid from the editor graph, then finds the runtime node with that guid in the runtime copy. A game-side caller without editor data passes guids instead (`"nodeGuid"`).

### Auto policies

`options.auto` answers what a script doesn't:

| Value | Does |
|---|---|
| `none` (default) | Only the script moves playback. A run whose script is exhausted while playback still waits ends as `Waiting`, with the nodes it waits on. |
| `first` | When playback is idle and the script has no step for now, every waiting node that implements `IJointHeadlessPlayable` takes its first headless input. |
| `random` | The same with a random input, from `options.seed`. |

## 5. Node contract (optional)

Most nodes need nothing: they begin, end and select their next nodes with the existing lifecycle. Nodes that wait for the outside world (a choice, a confirm, a widget's answer) can implement one runtime interface so that auto policies and reports can see what they wait for:

```cpp
UINTERFACE(MinimalAPI, BlueprintType)
class UJointHeadlessPlayable : public UInterface { GENERATED_BODY() };

class JOINT_API IJointHeadlessPlayable
{
	GENERATED_BODY()
public:
	/** The inputs this node waits for now, ex) one per option of a choice. Empty when it doesn't wait. */
	UFUNCTION(BlueprintNativeEvent, Category = "Joint|Headless")
	TArray<FJointHeadlessInput> GetHeadlessInputs() const;

	/** Give the node one of those inputs, as a player or a widget would. */
	UFUNCTION(BlueprintNativeEvent, Category = "Joint|Headless")
	void ApplyHeadlessInput(const FJointHeadlessInput& Input);
};
```

`FJointHeadlessInput` has a name and a description (`"Option 1: Sure!"`). The report lists the inputs of every waiting node, so a script author or an agent sees what the graph asks for without reading node code. Joint Native would implement it on `DF_Select` (choose this option), `DF_Text` (continue) and `DF_Break` (break); that is a change in Joint Native, done separately.

## 6. The execution breakpoint debugger

Joint already stops playback in the editor: breakpoints on nodes, disabled nodes, and step into / over / out (`UJointDebugger`). Headless playback must reuse its mechanism, not add a second one.

### How the debugger stops playback today

- Every node lifecycle step goes through the Joint actor's execution queue. `AJointActor::PopExecutionQueue` asks `FJointModule::OnJointExecutionExceptionDelegate` before it runs the element at the head of the queue (editor builds only). When the answer is "halt", the element stays at the head and the queue stops.
- `UJointDebugger::CheckWhetherToBreakExecution` answers, for `PreBeginPlay` elements only: a node with an enabled breakpoint (`UJointEdGraph::DebugData`, saved in the asset), a disabled node, or a pending step request halts. On a breakpoint or a step it also pauses PIE (`SetPIEWorldsPaused`) and focuses the node.
- Resuming PIE (or a single step) calls `ProcessExecutionQueue` on the halted actors. The last halted element is remembered per actor, so it doesn't halt twice.
- The debugger's views follow `JointDebuggerNode*Notification` from the same `Process*` functions that broadcast the actor's public delegates.

### What it means for headless runs

1. **The debugger acts on every world today.** It is created with the editor module, so it is bound in commandlets and automation runs too, and `CheckWhetherToBreakExecution` doesn't look at the world type. A saved breakpoint in an asset would halt a headless run; `PausePlaySession` does nothing without PIE, and nothing would resume it. **Change:** the debugger answers only for PIE and Simulate worlds (`EWorldType::PIE`).
2. **One listener.** `OnJointExecutionExceptionDelegate` is a single delegate that the debugger owns. **Change:** a runtime execution gate on the actor, asked before the module delegate. A headless run sets the gate of its actor, so it never replaces the debugger and never sees other actors.
3. **The same rules.** The decisions on breakpoints and steps (into: stop at the next `PreBeginPlay`; over: stop unless the node is a child of the last stopped node; out: stop at the next base node) move from `UJointDebugger` to a runtime helper that both use, so a script's `stepOver` means what the toolbar's Step Over means.
4. **Saved breakpoints.** Off by default in a headless run (a breakpoint left in an asset must not change a CI result). `options.honorBreakpoints: true` stops at them with the outcome `Breakpoint`, so a run can reproduce a debugging session.
5. **Disabled nodes.** The debugger halts a disabled node's `PreBeginPlay` without pausing PIE, and the element stays at the head of the queue, so everything after it waits too. This is to be checked in PIE (phase 0) before headless runs copy it: if it is a bug, it is fixed in the debugger first, then shared.

### The replication rework

Since the playback snapshot rework (`dfdb4e5`), the server publishes the playing node in `PlaybackSnapshot` and every peer begins it through `TryApplyPlaybackSnapshot` → `BeginPlayPlayingJointNode_Implementation` → `RequestNodeBeginPlay`. The queue and the gate are where they were, so the halt still happens on every peer that begins the node, as it did with the multicasts. What changed, and needs a check in PIE:

- The server sets the new snapshot (and `ForceNetUpdate`) **before** its own begin halts at a breakpoint. A client of the same process can receive it while PIE is paused (the net driver still runs) and halt at the same node. That happened with the multicasts too, but the order is now the snapshot's, not the RPCs'.
- A client that applies a later revision skips the nodes it never saw: a breakpoint on a skipped node doesn't stop that client. Expected with the snapshot model, but it differs from before for late clients.
- Client runtime managers are now prepared from the actor creation data (`OnActorChannelOpen`), with `OriginalJointManager` set as before (editor builds), so `FJointEdUtils::GetOriginalJointNodeFromJointNode` still finds the breakpoints of client nodes. To be confirmed with Iris on and off.

No automated test covers the debugger today.

## 7. Results and entry points

`FJointPlaybackResult` (and the commandlet's JSON report):

- `outcome`: `Ended`, `Waiting` (script exhausted, nodes still waiting), `Breakpoint` (stopped at a saved breakpoint, `honorBreakpoints`), `CheckFailed`, `LimitReached`, `Error`.
- `events`: `{ "time", "event": "start" | "begin" | "pending" | "end" | "basePlayed" | "ended", "node": "<id>", "guid", "class" }`, in order.
- `playing` and `waiting`: the nodes playing at the end, with their headless inputs.
- `messages`: script errors, missing nodes, failed calls, and warnings from the run (ex, a node that tried to create a widget with no player).
- `step`: the index of the step that failed, for `CheckFailed` and `Error`.

| Entry point | Form |
|---|---|
| C++ / Blueprint | `UJointScriptingLibrary::Play(UJointManager* Manager, const FString& Script, FJointPlaybackResult& Result)`; runtime: `FJointHeadlessRun` in `Joint` |
| Python | `js.play(asset, script)` → dict |
| Commandlet | `-run=JointScript -op=play -asset=<package> -script=<file.json> [-report=<file.json>] [-expect=<trace.json>]` |
| PowerShell | `JointScript.ps1 -Op play -Asset ... -Script ...` |
| Automation tests | `FJointHeadlessRun` directly, without the editor |

`-expect` compares the run's events with a saved trace (by event and node id, not time) and exits 1 on a difference, so a trace can be kept next to a `joint-text` document as a regression test of the graph's flow. The exit codes follow the existing commandlet: 0 ended or as expected, 1 check failed or trace differs, 2 error during the run, 3 argument or environment error.

## 8. Risks and limits

- **Game context.** Nodes that need a player, a pawn, widgets, a level sequence or an ability system find none in the empty world. Phase 1 records what they log as warnings and lets them fail as they would in a game without that context. A later phase can let a script spawn context actors (`"context": [{"class": ..., "as": "speaker"}]`) and pass them by reference.
- **Blueprint nodes with latent actions** (Delay, timelines) need ticks: they move only with `advance`.
- **Participants and the network.** A standalone world has authority only; client-side playback (`OnRep_PlaybackSnapshot`) is not exercised. Replication keeps its own tests.
- **Determinism** relies on the fixed tick rate and the seed; a node that reads the wall clock or an unseeded random stream breaks it, and the trace shows it as a difference.
- **Debugger.** Until the debugger is limited to PIE worlds (§6), a saved breakpoint or a disabled node halts a headless run for good; the runner reports a queue that stays halted as `Error` with the node, instead of waiting for `MaxSteps`.
- **Editor coupling.** The world and the run live in the runtime module and must not include editor headers. Only the id → guid mapping and the entry points are editor-side.

## 9. Phases

0. **The debugger after the replication rework** ([JointDebuggerVerificationPlan.md](JointDebuggerVerificationPlan.md)): automation tests for the execution gate in a standalone world (breakpoint halts before `PreBeginPlay`, resume runs the same element once, step into / over / out, a disabled node), and a PIE check of a listen server with a client in one process, Iris on and off. The debugger answers only for PIE worlds. Fixes found here come before phase 1.
1. **Run and trace**: world with a game instance, actor creation, event trace, `call` / `advance` / `expect*` steps, `Play` in the scripting library, commandlet `-op=play`, Python. Tests with a manager of foundation nodes and the scripting test fragments.
   The runtime execution gate on the actor and the shared step rules, with `breakAt` / `resume` / `step*`.
2. **Node contract and auto policies**: `IJointHeadlessPlayable`, `auto: first | random`, waiting inputs in the report. Joint Native implements it on its waiting fragments.
3. **Expected traces**: `-expect`, a trace file format next to the document, documentation for CI.
4. **Exploration**: play every combination of inputs up to a depth and report nodes that no input path reaches. Built on phase 2.
5. **Context actors**, if phase 1 shows that real graphs need them.

## 10. Open questions

- Should a `DF_Text` with no headless input end by itself in headless runs (a setting on the run), or always need a step?
- Should the trace include property values of nodes (ex, the text a node shows), and which ones: everything, or what a node returns from an interface function?
- Is a disabled node meant to stop playback there (as the queue does now) or to be skipped?
- Is the `JointHost` editor commandlet enough to run it in CI, or should a game-target commandlet (no editor) be supported from phase 1?
