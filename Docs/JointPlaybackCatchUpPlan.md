# Playback catch-up on clients (design)

Status: the Joint part is implemented (2026-12-08, [§7](#7-implementation-joint)). Joint Native: the class rules and channels of §2 are set (C++ fragments and 29 Blueprint fragments, channels `JointNative.CatchUp.*`); the rest is in [§8](#8-open-points). Follows decision 2 of [JointDebuggerVerificationPlan.md](JointDebuggerVerificationPlan.md#decisions-2026-12-08): clients play every node, including nodes that begin and end within one server frame.

## 1. The problem

A client applies the server's node transitions late: a node that the server begins and ends in one frame, a client that lags, a client that receives the actor after the Joint started. With a history of transitions in the snapshot, the client can apply every transition it missed. But not every node should play again the same way when it is late:

- some must play (a level sequence the story depends on, a widget later nodes draw into);
- some only matter as their last value (the dialogue text, the camera target);
- some only matter when they happen (a sound, a montage);
- some must not happen again (a choice that was already made, a command that the server already carried out).

Only the node's author knows which one a node is. So the node declares it, and the runtime applies it.

## 2. Joint Native nodes, by nature

Every class of Joint Native 1.x in CookingGame's catalog (Blueprint and C++). "Missed" means: the client applies the node while catching up, after the server has moved past it.

### Data and references (no effect of their own)

| Node | When missed |
|---|---|
| `DF_Participant`, `DF_Players`, `DF_SpeakerAndListener`, `DF_TextStyle`, `DF_DialogueVoice`, `DF_JointInstance`, `DF_Dummy` | **Play.** Nothing visible happens; other nodes read them. |
| `DF_Text` | **Play, latest per channel** (the dialogue widget's text). The text is drawn by the dialogue widget, which reacts to the base node being played (`OnJointBaseNodePlayedDelegate`), not by `DF_Text` itself: the widget must read the decision (see [§3.4](#34-consumers)). |

### Creating something that later nodes use

| Node | When missed |
|---|---|
| `DF_Camera` (spawns the camera actor if missing), `DF_DialogueWidget` (creates the widget if missing), `DF_DW_Locator`, `DF_DW_Portrait`, `DF_DW_Portrait_FollowSpeakerAndListener`, `DF_CameraUpdater` | **Play.** Later nodes refer to what they create. |
| `DF_PopulateDialogueWidget`, `DF_CloseDialogueWidget` | **Play, latest per channel** (the widget being on screen). Shown then closed while catching up: only the close plays, and nothing flashes. |
| `DF_SpawnLevelSequence` | **Play.** It loads its sequence first, so it keeps when it began and whether `DF_EndLevelSequence` asked for its end until then: the sequence starts at the elapsed time, goes to its end when it would be over, and stops at once when its end was asked for. `bUseReliableSpawnOnNetwork` (off by default) is not a second delivery: it makes the server wait until the clients have loaded the sequence. No restore rule: a save doesn't tell when a sequence began. |
| `DF_EndLevelSequence` | **Play** (the pair of the spawn). |

### Setting a state (only the last value matters)

| Node | Channel (tag + the target it sets) |
|---|---|
| `DF_SetCameraTransform` | camera transform of its camera updater |
| `DF_ChangeCameraUpdaterMode` | mode of its camera updater |
| `DF_SetViewTarget`, `DF_SetViewTargetToControlledPawn` | view target of the target players (one channel for both classes) |
| `DF_DW_Locator_FixOnScreen`, `DF_DW_Locator_StartFollowingSpeakers`, `DF_DW_Locator_StopFollowingSpeakers` | mode of its widget locator (one channel for the three) |
| `DF_DW_SetTextUpdateSpeed` | text speed of its widget |
| `DF_DW_ClearText` | text of its widget (the same channel as `DF_Text`) |
| `DF_DW_ClearContent` | content of its widget |
| `DF_DW_UpdatePortrait` | the portraits it updates |

All **Play, latest per channel.** They snap instead of blending while catching up (`bSnap`, `BlendTime`), using the context.

`DF_GrabPlayers` and `DF_LinkParticipantsToJointInstance` fill other nodes with data that later nodes read on this peer: **Play** (they can run again without harm).

### Momentary events (they matter when they happen)

| Node | When missed |
|---|---|
| `DF_SpawnSound` | **Play if recent.** It can start at the elapsed time (`Start Time`), and overrides `GetCatchUpRule` to use the sound's length as `MaxAge`. |
| `DF_PlayDialogueWave`, `DF_PlayDialogueWaveWithParticipant` | **Play if recent, latest per channel** (the speaker's voice: two missed lines of one speaker don't play over each other). |
| `DF_PlayMontage` | **Play if recent, latest per channel** (the participant's mesh). It can start at the elapsed time (`Starting Position`), with the montage's length as `MaxAge`. |
| `DF_DW_PlayAnimation` | **Play if recent.** |

### Commands to other systems (already carried out by the server)

| Node | When missed |
|---|---|
| `DF_SendEventTagToJoint` (ex, skip), `DF_SendEventTagToParticipants`, `DF_CreateJoint`, `DF_StartJoint`, `DF_EndJoint`, `DF_Break`, `DF_Break_OnEventGameplayTagReceived` | **Skip.** Sending them again would repeat the command: skip a node twice, create a second Joint. `DF_SendEventTagToParticipants` is also used for cosmetic reactions; Skip is its default, and such uses override it per node (decided 2026-12-08). |

### Waiting and interaction

| Node | When missed |
|---|---|
| `DF_Select` | **Skip.** The choice was made. The dialogue widget draws the options from the played base node, so it must read the decision too. |
| `DF_ServerClient_Vote`, `DF_ServerClient_WaitSkip` | **Skip.** No vote or skip prompt for a node that is over. |
| `DF_Sustain`, `DF_DW_WaitTextUpdate`, `DF_WaitLevelSequenceEnd` | **Skip.** A wait has nothing to wait for. |

### Flow and conditions (they decide which children play)

| Node | When missed |
|---|---|
| `DF_Sequence`, `DF_Branching`, `DF_Condition_AND`, `DF_Condition_OR`, `DF_Condition_NOT`, `DF_Condition_IsActorValid`, `DF_Condition_IsNetworking`, `DF_Condition_IsParticipantValid`, `DF_SimpleRandomization`, `DF_PlayRandomChild`, `DF_OnAuthority`, `DF_OnClient`, `DF_OnServer`, `DF_OnNetworking`, `DF_OnStandalone`, `DF_LOC_CultureSpecific` | **Play.** Their children decide for themselves. But a flow node waits for each child (`DF_Sequence` begins the next child when the previous one is pending), and while catching up the base node is ended by the next transition right after it begins: children after the first would never begin. See [§3.2](#32-runtime). |

Deprecated C++ classes (`DF_Branch`, `DF_Condition`, `DF_LevelSequence`) follow their replacements.

**Not part of catch-up:** a client evaluates conditions and random picks on its own, so it can pick another child than the server, while catching up or not. That is a question of its own.

## 3. What this asks of Joint

### 3.1 The policy (on `UJointNodeBase`)

The nodes above need two independent choices, and nothing else:

| Setting | Values | Used by |
|---|---|---|
| **When missed** | `Play` (default) · `PlayIfRecent` (with `MaxAge`, seconds) · `Skip` | every node |
| **Channel** | none (default) · a gameplay tag; the node gives the target the channel is about | `Play` and `PlayIfRecent` nodes that set a state or play a voice |

- Within one catch-up, of the nodes with the same channel and target, only the last one plays. A channel member in the live node (the one the server is playing now) wins over all of them.
- The live node always plays normally: no policy applies to it.
- A skipped node's sub nodes don't play either.
- `GetCatchUpChannelTarget()` (BlueprintNativeEvent) gives the target of the channel, ex) the widget or camera updater node it refers to.

**Where the policy comes from**, first match wins:

1. **The node instance's override**: `CatchUpOverride` (`FJointCatchUpSettings` behind an edit-condition toggle, Networking category). Set on one node in the graph, it is used as it is, and the class's logic is not asked. It is in the details panel, the text format (`props`, only when set) and the catalog.
2. **The class's logic**: `GetCatchUpPolicy(const FJointCatchUpContext&)` (BlueprintNativeEvent), for classes that decide at run time (ex, a level sequence: play when it would still be running, else skip).
3. **The class's defaults**: `DefaultCatchUpSettings` in the class defaults (C++ constructor, Blueprint class defaults); what `GetCatchUpPolicy` returns unless a class overrides it.

That makes **three policies and one option**, from the nodes: `Play`, `PlayIfRecent`, `Skip`, and an optional channel for the first two.

### 3.2 Runtime

1. **History**: the snapshot carries the recent transitions `{Revision, NodeGuid, ServerStartTime}` (decision 2 of the verification plan).
2. **Age**: when a client receives the actor, the creation data carries the server's time, so the client knows how old each transition is without a synchronized clock. A client that received the actor long after the Joint started sees old transitions, and their policies (`PlayIfRecent`, `Skip`) drop them. The late joiner needs no rule of its own.
3. **Instant completion**: while catching up, every node that begins is marked pending as soon as it has begun, so flow nodes go through their children in their own order without waiting, and the base node ends before the next transition. Waits that are played complete at once.
4. **Order and the debugger**: catch-up goes through the execution queue like any playback, so breakpoints stop in it, and a halted client catches up after its own resume (decision 3).

### 3.3 Context for nodes

`IsCatchingUp()` and `GetCatchUpContext()` (`Age`: seconds since the server began the node) on the node, for nodes that play differently when late: snap instead of blend, start a sound or a sequence at the elapsed time.

### 3.4 Consumers

Some presentation is drawn by a listener, not by the node: the dialogue widget draws the text and options of the base node it is told about. The runtime records the decision for each node of a catch-up (`Played`, `Skipped`, `Superseded` by a later node of its channel), and listeners read it: `AJointActor::GetCatchUpDecision(Node)`, and a catch-up flag on the base-node-played event. The Joint Native dialogue widget uses them to show only the latest text and no options of a missed node.

## 4. Save and restore

### What it replaces

Until now, a Joint that must resume in the middle is split into several Joint managers at the points where the game can save, so that each one plays atomically. After loading, the game starts the next manager. It is simple, but the game has to rebuild by hand, at every such point, the scene the earlier part had shown (camera, widget, portraits, text, sequences) before the next manager starts.

### Restore is a catch-up

Loading a save is a catch-up from the start, by a peer that has seen nothing: the same problem as a late client, with an infinite age. So the same machinery restores a Joint:

- **Capture**: `UJointSubsystem::CaptureJoint(AJointActor*)` returns `FJointPlaybackSave` (a USTRUCT the game puts in its own `USaveGame`): the source manager (soft path), the transitions played so far (node guids, in order), the node playing now, and the `SaveGame` properties of the nodes (`UPROPERTY(SaveGame)`, serialized the way `USaveGame` does).
- **Restore**: `UJointSubsystem::RestoreJoint(World, Save, Options)` spawns the Joint actor, applies the saved transitions as a catch-up with the reason `Restore`, then plays the saved node from its beginning as the live node.
- **Only what says so plays again**: a restore skips every node whose class (or whose own override) has no restore rule, because it plays the saved nodes on the server too: a node that gives an item must not give it again at every load. The nodes that rebuild a scene have a restore rule: `JN_Foundation`, and in Joint Native the flow, data, widget and camera fragments. Their channels leave only the last state (the text on screen, the view target, the locator mode). Sounds, voices, montages, choices, commands, waits and level sequences have none.
- **Context**: `FJointCatchUpContext::Reason` (`Missed`, `LateJoin`, `Restore`) lets a node play differently on restore, ex) a level sequence that ended before the save jumps to its last frame (`Restore`) instead of playing again.
- **Networking**: restore runs on the server. Clients receive the restored Joint as late joiners, with the same history, so they rebuild the same scene.

### Atomicity

- The unit is the base node. A save records which base node is playing; a restore begins it again from its start. Partial progress inside a base node is kept only through `SaveGame` properties that its nodes chose to save.
- `CanSaveNow(AJointActor*)` says whether a save point is valid now. A node can forbid saving while it plays (`bBlocksSave`, ex, a cutscene that must play whole); the default allows it. The old way, a new Joint manager per part, still works and benefits too: restoring the previous manager's last state rebuilds its scene before the next manager starts.

### Changed graphs

A save made before the graph was edited: transitions whose node no longer exists are skipped with a warning; when the saved live node is gone, `Options.FallbackNode` or the end. Stable node guids from the text format keep most saves valid.

### What still plays again

- The saved node itself: it begins again, live, with all its fragments. Give results in a node of their own before a node that waits, or set `bBlocksSave`.
- Manager fragments: they begin when the Joint starts, and a restored Joint starts too.

### Not Joint's to restore

Gameplay results of nodes (items given, quest flags, world changes) belong to the game's own save. Joint restores its playback and the presentation that its nodes rebuild. Joints created by a Joint (`DF_CreateJoint`) are skipped on restore in the first version.

### Checking restores

With headless playback (see [JointHeadlessPlaybackPlan.md](JointHeadlessPlaybackPlan.md)), a test can capture at every save point of a graph, restore it in a new world and compare the rebuilt state (the decisions of §3.4 and chosen node properties) with the one reached by playing.

## 5. Order of work

1. Joint: history, age, instant completion, settings and context, decisions for listeners. All defaults `Play`: nothing changes for existing nodes except that missed nodes now play. Tests: V3a plays `a b c`; channels keep the last; `PlayIfRecent` drops old nodes for a late client; `Skip` drops the subtree; the debugger stops inside a catch-up.
2. Joint Native (its own change): the settings of §2, the widget reading the decisions, and the level sequence reconciled with its own delivery mechanism.

## 6. Decisions (2026-12-08)

- A restore skips by default (changed later the same day): a forgotten rule leaves out a visual, instead of repeating a gameplay result.
- A restore has its own rule, per class and per node: some nodes must play on a restore whatever they do when missed, and the reason in the context can't replace a rule set in the graph.
- `DF_SpawnLevelSequence`: catch-up brings its sequence to the clients. `bUseReliableSpawnOnNetwork` was to be removed as a second delivery; it turned out to be a wait for the clients, so it is kept until that is decided again.
- `DF_SendEventTagToParticipants`: Skip by default (closer to a command); cosmetic uses override it per node.
- `PlayIfRecent`: `MaxAge` 1 s by default. Nodes with a length (sound, voice, montage, sequence) override `GetCatchUpRule` to use it.
- Rules and channels take many forms depending on what a node does: the extension points of §7 are part of the contract.

## 7. Implementation (Joint)

Types (`SharedType/JointCatchUpTypes.h`): `EJointCatchUpPolicy` (`Play`, `PlayIfRecent`, `Skip`), `FJointCatchUpRule` (`Policy`, `MaxAge`, `Channel`), `EJointCatchUpReason` (`Missed`, `LateJoin`, `Restore`), `FJointCatchUpContext` (`Reason`, `Age`), `EJointCatchUpDecision` (`Played`, `Skipped`, `Superseded`), `FJointPlaybackStep`, `FJointPlaybackSave`, `FJointNodeSaveData`, `FJointRestoreOptions`.

On `UJointNodeBase` (Networking > Catch Up):

| Level | Members |
|---|---|
| Node in the graph (instance) | `bOverrideCatchUpRule` + `CatchUpRuleOverride`; `bOverrideRestoreRule` + `RestoreRuleOverride` (EditInstanceOnly) |
| Class logic | `GetCatchUpRule(Context)` (BlueprintNativeEvent), `GetCatchUpChannelTarget()` (BlueprintNativeEvent) |
| Class defaults | `CatchUpRule`; `bUseRestoreRule` + `RestoreRule` (EditDefaultsOnly) |
| Reading | `IsCatchingUp()`, `GetCatchUpContext()`, `GetCatchUpDecision()` |
| Save | `bBlocksSave`; `UPROPERTY(SaveGame)` properties are saved and restored |

Resolution: the node's override (on a restore its restore override, otherwise its catch-up override; neither stands in for the other), then the class's `GetCatchUpRule` (by default `CatchUpRule`; on a restore its `RestoreRule` when it has one, else skip). Then `AJointActor::AdjustCatchUpRule`.

On `AJointActor`: `IsCatchingUp()`, `GetCatchUpContext()`, `GetCatchUpDecision(Node)` for listeners; project hooks `AdjustCatchUpRule` and `SelectCatchUpChannelWinners` (BlueprintNativeEvent, in a Joint actor subclass); `CanSavePlayback`, `CapturePlayback`, `RestorePlayback`.

On `UJointSubsystem`: `CanSaveJoint`, `CaptureJoint`, `RestoreJoint`. Runtime setting `MaxReplicatedPlaybackSteps` (32).

How it runs:

- The authority records every transition (`PlaybackSnapshot.Steps`, the last `MaxReplicatedPlaybackSteps`; `RestoredSteps` for a restore, all of them). Each peer queues the transitions it hasn't applied and applies them in order once its execution queue has drained; the last one plays live when it is the node the server plays.
- Before applying a batch, the peer plans it: the rule of every node of every catch-up step, the channels (the live node's channels win), and the sub nodes of nodes that don't play.
- A node that doesn't play is marked pending without beginning, so a parent waiting for it goes on. A played leaf completes at once.
- A transition that arrives while the queue is halted by the debugger waits for the resume (the decision 3 of the verification plan).
- A client computes each transition's age from the game state's server time (kept corrected by the engine); before the game state arrives, from the server's time in the actor creation data.

Tests: `Joint.Runtime.CatchUp.RestorePolicies`, `Joint.Runtime.CatchUp.SaveRestore`, and `Joint.Editor.Debugger.Net.Generic` / `.Iris` (V3a, V3b, V4).

## 8. Open points

- Joint Native, Blueprint graph work: `GetCatchUpRule` with the length as `MaxAge` for sounds, voices and montages; `GetCatchUpChannelTarget` for the widget and camera fragments (today a channel is shared by the whole Joint, so two widgets of one Joint replace each other's text).
- Joint Native, dialogue widget: a catch-up runs within one frame, so only the last text and options are drawn; effects the widget starts on a node (typewriter sound, animations) can still start for missed nodes. Check in PIE before changing it (a new widget version, never the existing one).
- Joint Native: `DF_DW_NormalChatBubble` (only in the Joint Native repository) has no rule yet.
- A late joiner of a long Joint gets only the last `MaxReplicatedPlaybackSteps` transitions: `Play` nodes older than that (a widget created early) don't rebuild. A compacted history (only the transitions with a node that would play) would lift that limit.
- Joints created by a Joint (`DF_CreateJoint`) are not part of a save.
