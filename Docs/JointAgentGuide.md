# Joint agent guide

This guide is for coding agents and scripts that create or change Joint graphs (dialogue, barks, sequences) and the C++ nodes they use. It assumes no open editor UI.

- [Text format](JointTextFormat.md): what a document may contain.
- [Tools](../Tools/README.md): every command and option.
- [Joint Native graph patterns](https://github.com/GGgRain/Unreal-Joint-Native/blob/main/Docs/JointNativeGraphPatterns.md): what the Joint Native fragments do, and how dialogue graphs (lines, choices, branches, interruptions, loops, multiplayer) are put together. Read it before you write a dialogue graph with them. In a project, it is in the Joint Native plugin's `Docs` folder.

Before you edit a graph, check what its source is: `JointScript.ps1 -Op status -Asset <package>` reports its document. A document that is linked read only is generated from another source: edit that source instead.

## 0. The idea: logic hung on a tree

Read this first. Every other part of Joint, and every text form of a graph, follows from it.

**Foundations hold the place, fragments hold the logic.** A Joint graph (a Joint manager asset) is a flow of base nodes linked by pins. The usual base node, the foundation (`JN_Foundation`), does nothing by itself: it is a point in the flow. What happens at that point is decided by the fragments stacked on it. A fragment is a small object with one job (show a text, name the speaker, wait, play a montage, test a condition, pick a branch), attached to the foundation or to another fragment, in order, to any depth. A foundation and its fragments form a tree.

```text
greet (JN_Foundation)                      a point in the flow
└─ greet.seq (DF_Sequence)                 begins the fragments under it one after another
   ├─ greet.who (DF_SpeakerAndListener)    who speaks to whom
   ├─ greet.text (DF_Text)                 the line
   └─ greet.wait (DF_ServerClient_WaitSkip) waits until the players skip
```

**Playing a node is walking its tree.** When a foundation begins, its fragments begin in pre-order: depth first, in the order they are attached, each one firing its logic as it begins. They run side by side; a fragment that sequences or selects its children (`DF_Sequence`, a branch, a random pick) changes that default for its subtree. Each fragment decides when its work is over (it becomes pending); when the whole tree is, the node ends, and the same tree is asked, in the same order, which node comes next. The foundation's `Out` link is the answer when no fragment gives one. [How a graph plays](#5-how-a-graph-plays) has the details.

**A narrative is a decision about where to hang which logic.** Dialogue, barks, cutscenes, quests and state machines are all the same thing to Joint: trees of fragments on foundations, linked into a flow. So:

- To make a graph, arrange existing fragments. A line of dialogue is not a node class: it is a sequence of a speaker, a text and a wait. A condition is a branch holding condition fragments, combined with AND, OR and NOT fragments.
- To add a kind of logic that no fragment has, write one fragment class (C++ or Blueprint, [Write a C++ fragment](#7-write-a-c-fragment)) that does that one job, and attach it where it is needed. Don't write a fragment that does what several existing fragments do together.
- What the whole graph shares (participants, the dialogue widget, text styles) goes on the manager as manager fragments. They begin first and end last, and other fragments point at them with node references (`FJointNodePointer`, `{"$node": id}`).
- Comment boxes, connectors, reroutes and positions are for people reading the graph. They never change how it plays.

**Every text form writes this model, one to one.** joint-text (this guide, [Text format](JointTextFormat.md)) writes each node with its `fragments` tree, its links by pin and its node references. Languages built on joint-text through a file format (`UJointFileFormat`), ex) the Joint DSL plugin, write the same nodes and trees in a shorter form and compile to joint-text. Whatever the form, the question to answer is the same: which fragments, on which foundation, in which order, linked to what.

## 1. Choose the route

| Situation | Route |
|---|---|
| The editor is closed | `Plugins/Joint/Tools/JointScript.ps1` (commandlet). It refuses to save while an editor has the project open. |
| The editor is open and the asset is linked | Edit the document. The editor applies it when the file changes. A person saves the asset in the editor, which rewrites the document in its canonical form. |
| The editor is open and the asset is not linked | Use `joint_scripting` in the editor's Python, or ask a person to close the editor. |
| You only need to read a graph | Read its document. For an asset that has none, use `JointScript.ps1 -Op export -Asset <package>`. |
| An operation the text format or the shortcuts above don't cover (file roots, a single node edit, pins, positions) | Call the library function by name: `JointScript.ps1 -List` shows them, `-Call <function> -Arguments @{...}` or `-Batch <file>` runs them, `js.call(...)` in the editor's Python. Same functions, same arguments ([Tools](../Tools/README.md#calls-by-name-every-function-of-the-scripting-libraries)). |

Linked assets: `JointScript.ps1 -Op status -Linked`, or the asset registry tag `JointFileLink` (`file|format class`).

## 2. Create a graph

1. **Catalog.** Make sure `JointScripts/_schema/joint-catalog.json` is current. Write it again after node classes or gameplay tags change: `JointScript.ps1 -Op catalog`. The offline validator reports a tag the catalog doesn't list.
2. **Find the classes.**
   ```
   python Plugins/Joint/Tools/joint_text.py classes --kind fragment --filter text
   python Plugins/Joint/Tools/joint_text.py describe DF_Text
   ```
   `describe` shows the class comment, each property's JSON type, default and comment, the enum values, the node classes a node pointer accepts, and the default pins. Read the class comment: it says what the node does while it plays (ex, whether it waits, and when its fragments begin).
3. **Start the document.**
   ```
   python Plugins/Joint/Tools/joint_text.py new /Game/Narrative/JM_Greeting --out JointScripts/Game/Narrative/JM_Greeting.joint.json
   ```
   Or copy a similar existing document and change its `asset`. For dialogue, start from the pattern in [Joint Native graph patterns](https://github.com/GGgRain/Unreal-Joint-Native/blob/main/Docs/JointNativeGraphPatterns.md) that is closest to what you need.
4. **Write the nodes.** Use readable ids. Leave out `guid` and `layout`. Use plain strings for texts. Example:
   ```json
   { "id": "greet", "class": "/Script/Joint.JN_Foundation", "fragments": [
       { "id": "greet.text", "class": "/Script/JointNative.DF_Text", "props": { "Text": "Hello!" } } ] },
   { "id": "reply", "class": "/Script/Joint.JN_Foundation" }
   ```
   And in the graph's `links`:
   ```json
   { "from": "manager", "fromPin": "Start", "to": "greet", "toPin": "In" },
   { "from": "greet", "fromPin": "Out", "to": "reply", "toPin": "In" }
   ```
5. **Check it without the engine:** `python Plugins/Joint/Tools/joint_text.py validate <file>`. Fix every error. A warning about a pin that is not a default pin is fine when the node creates that pin from its properties.
6. **Check it with the engine:** `JointScript.ps1 -Op validate -Path <file>`. This runs the attach rules and compile checks that node classes implement in code, and changes nothing.
7. **Apply it:** `JointScript.ps1 -Op apply -Create -Path <file>`. The asset is created, compiled and saved, and the document is rewritten with its guids and text keys.
8. **Link it** when the document should stay the source of truth: `JointScript.ps1 -Op link -Asset /Game/Narrative/JM_Greeting`.

Exit codes: 0 = success, 1 = invalid input, drift or format change, 2 = apply, compile or save failure, 3 = environment error (`RootMissing`: a file under a file root, `{Root}/...`, whose folder isn't set; pass `-JointRoot Root=<folder>`). The JSON report (`-Report`) has the details for each file: `status`, `errorCode`, `state`, the link's `format` and the messages.

## 3. Change a graph

- Edit the document, then `validate`, then `apply` (or just save the file, when the editor is open and the asset is linked).
- Keep `id`, `guid` and the text `key` values that are already there. They keep references and translations working. To change a line, change only `$text`.
- Remove a node from the document to delete it. Reorder `fragments` to change the order they begin in and which one answers first in the next node selection. The fragments of a node begin together, not one after another (see [How a graph plays](#5-how-a-graph-plays)). To play them one after another, put them under a fragment that sequences its fragments, ex) Joint Native's `DF_Sequence`.
- Don't write values that are equal to the class default. Remove a property to reset it.
- Sub graphs: add a `composite` node with `graph` and `pins`, and its graph with the `entry` and `exit` tunnel nodes (see [Sub graphs](JointTextFormat.md#sub-graphs)). Remove the composite node to remove its graph.
- For a single link, or a class that was renamed or removed, call a function by name instead of editing the document: `LinkNodes`, `UnlinkNodes`, `GetNodePins`, `GetMissingNodeClasses`, `RedirectNodeClass`, `ReplaceNodeClass` ([Tools/README.md](../Tools/README.md#calls-by-name-every-function-of-the-scripting-libraries)).
- Before you finish, check that everything is in sync: `JointScript.ps1 -Op status -Linked` (or `-Path <file>`).
- Commit each changed file together with its saved asset. The commandlet's `apply` saves the asset; with the editor open, a person saves it. The asset records the file it was saved with, so another machine sees at once whether they agree ([Source control](JointTextFormat.md#source-control)).

## 4. Common mistakes

| Mistake | What happens | Do instead |
|---|---|---|
| A fragment class at the top level of a graph | Validation error | Put it in a node's `fragments`. |
| Linking from the top level node when the pin belongs to a fragment | The link is made, but exports name the fragment, so the document keeps showing a difference (`status` reports drift) until it is rewritten | Use the fragment's id in `from` (ex, `"from": "greet.branch", "fromPin": "Pass"`). |
| A node pointer to a class it doesn't accept | Validation error, or a compile error | Check `accepts only` in `describe`. Joint compares the exact class, not its parents. |
| Properties on the manager node | Validation error | Manager properties go in the document's `props`. Manager fragments go in the manager node's `fragments`. |
| Copying a document without changing `asset` | The apply refuses it | Set `asset` to the target. Remove the copied `guid` values, so new guids are derived. |
| Inventing a gameplay tag | Engine validation error | Use the tags registered in the project. The offline validator can't check them. |
| Writing a property that is `VisibleAnywhere` | Unknown property error | It is derived, usually from links. Write the link instead. |
| Expecting the fragments of a node to play in turn | By default they all begin at once. A text and a wait placed side by side start together | Put them under a sequencing fragment, ex) `DF_Sequence`. |
| Writing the nodes a pin leads to as a property, ex) `BreakTo` or `TrueNode` | The links decide them; the apply warns that the value was changed | Write the link from the pin. |
| Setting a property the class edits on the class only | Ignored, with a warning. `describe` doesn't list it | Leave it out. A node can't have its own value. |
| Committing a file without its saved asset | The game still cooks the old graph; `status -Linked` fails in CI, and other editors list the asset as differing when they start | Apply, save, and commit the file and the asset together. |
| Two connectors meant as one jump with different `ConnectorGuid` values | The input connector leads nowhere | Give the output connector a guid and repeat it on its input connectors ([Connectors](JointTextFormat.md#connectors)). |

## 5. How a graph plays

Read this before you write a fragment, or game code that plays a graph. The functions are on `UJointNodeBase`, the base class of nodes and fragments, and on `AJointActor`.

### Words

Class tooltips (the catalog's `details`, `describe`) and these guides use the same words:

| Word | Meaning |
|---|---|
| begins | The node starts playing (`PreNodeBeginPlay`, then `PostNodeBeginPlay`). |
| becomes pending | The node's work is over: its parent may move on. The node is still active. |
| ends | The node stops. An ended node is also pending. |
| ends at once | It ends as soon as it begins: the default for a node without fragments, ex) a node that only holds data. |
| waits (until ...) | It doesn't become pending until something happens, and holds its base node meanwhile. |
| begins its fragments | It begins its own fragments: by default all at once, depth first. |
| gives the next nodes | What its `SelectNextNodes` returns. |
| fails / passes | The result of a condition fragment. |

Tooltips put a one-line summary first, then labeled lines: `Playback:`, `Fragments:`, `Next nodes:`, `Attach:`, `Network:`.

### Order

- An `AJointActor` plays one Joint manager. Its manager fragments begin first, when the Joint starts, and end last, when it ends.
- Then the base node linked to the manager's `Start` pin plays. One base node plays at a time.
- When a node begins, it begins all of its fragments in the same pass, in the order of `fragments`. Each fragment begins its own fragments the same way, before its next sibling begins: the tree of a base node begins in pre-order (depth first), ex) `b[f1[f1a, f1b], f2[f2a]]` begins `b f1 f1a f1b f2 f2a`. The requests go through the actor's execution queue, and what a request queues runs before the requests that were waiting, so the order is the one of nested calls. They run side by side: the order only decides which begins first.
- Begin, pending and end requests go through the actor's queue. A request made inside a lifecycle function runs after that function returns.

### States

A node or fragment goes through three states.

| State | Meaning |
|---|---|
| begun | It is playing. `PreNodeBeginPlay`, then the begin delegates, then `PostNodeBeginPlay`. |
| pending | It no longer holds the playback, but it is still active: a text stays on screen, a sound keeps playing. `MarkNodePendingByForce()` makes it pending. |
| ended | It is stopped. `PreNodeEndPlay`, then the end delegates, then `PostNodeEndPlay`, which ends its fragments. An ended node is also pending. |

- **A node without fragments ends as soon as it begins.** The default `PostNodeBeginPlay` begins the fragments when there are any, and otherwise requests the end. A fragment that must wait for something overrides it without calling `Super` (see [Waiting](#waiting)).
- A node becomes pending when all its fragments are pending (`CheckCanMarkNodeAsPending`, which a class can override). When a fragment becomes pending, its parent checks again.
- When the playing base node becomes pending, it ends, and that ends its fragments. Clean-up belongs in the end, not in the pending.

### Next node

After the playing base node ends, the actor calls its `SelectNextNodes`.

- The default asks the fragments in order, depth first, and takes the first answer that is not empty. Fragments that never began are skipped, ex) a branch that a select didn't choose, or a node excluded by a build preset.
- A foundation node (`JN_Foundation`) uses its `Out` link when no fragment answers.
- When nothing answers, the Joint ends.

### Networking

- Only the authority selects the next base node. It replicates which base node plays (a playback snapshot with the node's guid), so a client that joins late starts at the same node.
- Every machine plays the lifecycle of the nodes locally. The states of fragments are not replicated, on purpose: each client takes the time its content needs, ex) a voice line in its own language. A fragment that waits for all players must make them agree itself, ex) Joint Native's `DF_ServerClient_WaitSkip`.
- Logic in `SelectNextNodes` only matters on the authority. Replicate the state that clients show, ex) the result of a roll: `SetReplicates(true)` in the constructor, `UPROPERTY(Replicated)` and `GetLifetimeReplicatedProps`.
- A node can't run RPCs itself: no client owns it. Relay them through an actor the client owns, ex) its player controller. `bUsePlayerControllerAsRPCFunctionCallspace` sends a node's RPCs through the player controller instead; Joint marks it experimental.
- When manager fragments need gameplay context that is replicated separately, subclass `AJointActor` and override `IsExternalRuntimeContextReady` and `ApplyExternalRuntimeContext`. The local start waits until the context is ready (it retries on a short timer). Call `NotifyRuntimeContextChanged` when the context arrives.
- The Joint Runtime project settings have `MinimumReplicatedPlaybackLifetime` and `EndStateReplicationGracePeriod`, so short Joints still reach the clients.

## 6. Play a graph from game code

```cpp
#include "JointActor.h"
#include "SubSystem/JointSubsystem.h"

AJointActor* Joint = UJointSubsystem::CreateJoint(this, Manager, nullptr); // spawns, doesn't start
Joint->StartJoint();
```

- In multiplayer, create and start a Joint on the authority only. The actor replicates.
- `CreateJoint` only spawns the actor. Nothing plays until `StartJoint`. To start from another base node, change `StartNodes` of `Joint->GetJointManager()` before that.
- `UJointSubsystem` has `FindJoint`, `GetAllJoints`, and the delegates `OnJointBeginDelegate` and `OnJointEndDelegate`. A listener that binds after a Joint started on the same frame can read `GetJointsGuidStartedOnThisFrame` and `GetJointsGuidEndedOnThisFrame`.
- The actor plays a copy of the manager. Look nodes up on `Joint->GetJointManager()`, not on the asset.
- Put the nodes that game code must reach in manager fragments, and find them with `FindManagerFragmentByClass` or `FindManagerFragmentWithTag` (with `...OnLowerHierarchy` variants that search their fragments too). `FindManagerFragmentWithTag` looks at the fragments' `NodeTags`. `FindBaseNodeWithGuid` and `FindFragmentWithGuid` search the whole graph.
- Game code can fill a manager fragment between `CreateJoint` and `StartJoint`. Joint Native's `DF_Participant` is the usual case: set the participant yourself instead of letting it search the world by `ParticipantTag`. A value set before it begins is kept.

```cpp
#include "Node/DF_Participant.h"

AJointActor* Joint = UJointSubsystem::CreateJoint(this, DialogueAsset, nullptr); // on the authority
for (UJointFragment* Fragment : Joint->GetJointManager()->FindManagerFragmentsByClass(UDF_Participant::StaticClass()))
{
	UDF_Participant* Participant = Cast<UDF_Participant>(Fragment);
	if (Participant->ParticipantTag != HeroTag) continue; // ParticipantTag, not NodeTags

	Participant->SetParticipantComponent(HeroParticipantComponent); // also marks it for replication (push model)
}
Joint->StartJoint();
```
- To leave a node out of client, server or specific target builds, set its `BuildPreset` to a Joint Build Preset asset. Its fragments are left out with it.

## 7. Write a C++ fragment

Write a C++ fragment when no existing class does what the graph needs. Blueprint node classes also work with text, but C++ is preferred for logic.

### Where

- The fragment goes in a runtime module, and the game content belongs to that module. The module depends on `Joint`.
- An optional editor node class goes in an editor module of the same feature, and never in the runtime module.

### Template

A fragment with two output pins that plays `Pass` with a chance, else `Fail`. It shows the parts most fragments need: an editable property, lifecycle, the next node selection, pins created from code, connections read from the graph, a replicated decision, and a compile check. The automation test class `UJointScriptingTestFragment_Branch` holds the same code, and `Joint.Editor.Scripting.Apply.FragmentPins` checks it against text authoring.

`DF_ChanceBranch.h`:

```cpp
#pragma once

#include "CoreMinimal.h"
#include "Node/JointFragment.h"
#include "SharedType/JointSharedTypes.h"
#include "DF_ChanceBranch.generated.h"

/**
 * Plays the nodes linked to its "Pass" pin with the given chance, else the nodes linked to its "Fail" pin.
 */
UCLASS(Category = "MyGame|Flow", DisplayName = "Chance Branch")
class MYGAMERUNTIME_API UDF_ChanceBranch : public UJointFragment
{
	GENERATED_BODY()

public:

	UDF_ChanceBranch();

	/** Chance (0..1) to play the nodes linked to the Pass pin. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Chance Branch", meta = (ClampMin = "0", ClampMax = "1"))
	float PassChance = 0.5f;

	/** Nodes linked to the Pass pin. Filled from the graph links - text documents describe them with "links", not "props". */
	UPROPERTY(VisibleAnywhere, Category = "Chance Branch")
	FJointNodes PassNodes;

	/** Nodes linked to the Fail pin. */
	UPROPERTY(VisibleAnywhere, Category = "Chance Branch")
	FJointNodes FailNodes;

public:

	virtual void PostNodeBeginPlay_Implementation() override;
	virtual TArray<UJointNodeBase*> SelectNextNodes_Implementation(AJointActor* InHostingJointInstance) override;

	virtual void OnUpdatePinData_Implementation(TArray<FJointEdPinData>& PinData) override;
	virtual void OnPinConnectionChanged_Implementation(const TMap<FJointEdPinData, FJointNodes>& PinToConnections) override;
	virtual void OnCompileNode_Implementation(TArray<FJointEdLogMessage>& LogMessages) override;

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

private:

	UPROPERTY(Replicated)
	bool bPassed = false;
};
```

`DF_ChanceBranch.cpp`:

```cpp
#include "DF_ChanceBranch.h"

#include "JointActor.h"
#include "JointFunctionLibrary.h"
#include "Net/UnrealNetwork.h"

UDF_ChanceBranch::UDF_ChanceBranch()
{
	//Only the authority selects the next node. The result is replicated for the clients that show it.
	SetReplicates(true);
}

void UDF_ChanceBranch::PostNodeBeginPlay_Implementation()
{
	if (const AJointActor* JointActor = GetHostingJointInstance(); JointActor && JointActor->HasAuthority())
	{
		bPassed = FMath::FRand() < PassChance;
	}

	//Nothing to wait for. Without fragments, the default ends this fragment, which also marks it pending.
	Super::PostNodeBeginPlay_Implementation();
}

TArray<UJointNodeBase*> UDF_ChanceBranch::SelectNextNodes_Implementation(AJointActor* InHostingJointInstance)
{
	return ObjectPtrDecay(bPassed ? PassNodes.Nodes : FailNodes.Nodes);
}

void UDF_ChanceBranch::OnUpdatePinData_Implementation(TArray<FJointEdPinData>& PinData)
{
#if WITH_EDITOR
	TArray<FJointEdPinData> NeededPins;
	NeededPins.Add(FJointEdPinData(TEXT("Pass"), EGPD_Output));
	NeededPins.Add(FJointEdPinData(TEXT("Fail"), EGPD_Output));
	PinData = UJointFunctionLibrary::ImplementPins(PinData, NeededPins);
#endif
}

void UDF_ChanceBranch::OnPinConnectionChanged_Implementation(const TMap<FJointEdPinData, FJointNodes>& PinToConnections)
{
#if WITH_EDITOR
	PassNodes = FJointNodes();
	FailNodes = FJointNodes();

	for (const TPair<FJointEdPinData, FJointNodes>& Pair : PinToConnections)
	{
		if (Pair.Key.PinName == TEXT("Pass")) PassNodes = Pair.Value;
		else if (Pair.Key.PinName == TEXT("Fail")) FailNodes = Pair.Value;
	}
#endif
}

void UDF_ChanceBranch::OnCompileNode_Implementation(TArray<FJointEdLogMessage>& LogMessages)
{
	if (PassNodes.Nodes.IsEmpty() && FailNodes.Nodes.IsEmpty())
	{
		LogMessages.Add(FJointEdLogMessage(EJointEdMessageSeverity::Warning, INVTEXT("Chance Branch: nothing is linked to Pass or Fail.")));
	}
}

void UDF_ChanceBranch::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);
	DOREPLIFETIME(UDF_ChanceBranch, bPassed);
}
```

In a document:

```json
{ "id": "roll", "class": "/Script/Joint.JN_Foundation", "fragments": [
    { "id": "roll.branch", "class": "/Script/MyGameRuntime.DF_ChanceBranch", "props": { "PassChance": 0.25 } } ] }
```
```json
{ "from": "roll.branch", "fromPin": "Pass", "to": "lucky", "toPin": "In" },
{ "from": "roll.branch", "fromPin": "Fail", "to": "unlucky", "toPin": "In" }
```

### The parts

| Part | Use |
|---|---|
| `PreNodeBeginPlay` | Prepare before the begin delegates run. |
| `PostNodeBeginPlay` | Start the fragment's work. The default (`Super`) begins the fragment's own fragments, or ends it at once when it has none. Call it when the fragment doesn't wait. Leave it out when it waits (see [Waiting](#waiting)). |
| `MarkNodePendingByForce()` | Tell Joint the fragment's work is over: it becomes pending. It stays active until its base node ends. A node becomes pending when all its fragments are pending (`CheckCanMarkNodeAsPending`). |
| `PreNodeEndPlay` / `PostNodeEndPlay` | Clean up: unbind delegates, stop timers. Call `Super::PostNodeEndPlay_Implementation()`, which ends the fragment's own fragments. |
| `SelectNextNodes` | Return the nodes to play after the base node, ex) the nodes of a pin. It runs on the authority, after the base node ended. The base node asks the fragments that began, in order, and takes the first non-empty answer. A foundation node falls back to its `Out` link. Return an empty array to let the others decide. |
| `OnUpdatePinData` | Add or remove pins with `UJointFunctionLibrary::ImplementPins`, which keeps the existing pins (and their links) that still match. Pins can depend on properties, ex) one pin per option. Wrap it in `WITH_EDITOR`. |
| `OnPinConnectionChanged` | Store the linked nodes in `VisibleAnywhere` properties of type `FJointNodes`, so they are saved with the node and read at runtime. Wrap it in `WITH_EDITOR`. |
| `OnCompileNode` | Report authoring mistakes with `FJointEdLogMessage`. Warnings show in the apply result. An error fails the apply, so nothing is saved. The cook compiles every Joint manager again, so the messages also show there. |
| `CanAttachThisAtParentNode` / `CanAttachSubNodeOnThis` | Restrict where the fragment can be attached, or what can be attached to it. Text validation enforces them. |
| `SetReplicates(true)` in the constructor + `UPROPERTY(Replicated)` + `GetLifetimeReplicatedProps` | Replicate state that the authority decides and the clients need. The next node is already decided by the authority alone; `bPassed` is replicated for the clients that show the result. |
| `EdNodeSetting` (in `WITH_EDITORONLY_DATA`) | Cosmetic defaults of the node in the graph editor, ex) `EdNodeSetting.NodeBodyColor`. |

### Waiting

A fragment that waits for something (input, a timer, an animation, a widget) overrides `PostNodeBeginPlay` without calling `Super`, and marks itself pending when what it waits for has happened:

```cpp
void UDF_WaitSeconds::PostNodeBeginPlay_Implementation()
{
	//No Super: without fragments, the default would end this fragment right away.
	GetWorld()->GetTimerManager().SetTimer(WaitHandle, this, &UDF_WaitSeconds::OnWaitFinished, Seconds);
}

void UDF_WaitSeconds::OnWaitFinished()
{
	//Let the node move on. The fragment stays active until its base node ends.
	MarkNodePendingByForce();
}

void UDF_WaitSeconds::PostNodeEndPlay_Implementation()
{
	if (UWorld* World = GetWorld()) World->GetTimerManager().ClearTimer(WaitHandle);

	Super::PostNodeEndPlay_Implementation();
}
```

- A waiting fragment that never becomes pending holds its base node, and the whole Joint, until something ends it.
- Skipping `Super` also skips the begin of the fragment's own fragments. Call `SubNodesBeginPlay()` when they should play.
- To stop at once instead (nothing to show), call `RequestNodeEndPlay()`.

### Properties and text

- Text can only write properties with an edit specifier (`EditAnywhere` is the usual one). Give the class and every editable property a tooltip comment. The editor's node description, the catalog and `describe` show all of it: put a short summary on the first line (lists show only that line), and say on the next lines what the node does while it plays: whether it waits, when it becomes pending, what it does with its fragments, and which next nodes it gives. Use the [words](#words) and their labels, ex) `Playback: waits Seconds seconds, then becomes pending.` and `Next nodes: the nodes linked to True when it passed.`
- Use `VisibleAnywhere` for state that is derived from links or computed. It is saved but never written to text.
- Use `FJointNodePointer` to point to another node of the same graph, and set its `AllowedType` in the constructor when only some exact classes make sense. The catalog shows them.
- Use an `Instanced` property with an `EditInlineNew` class for a polymorphic value. Text writes it as `{"$class": ...}`.
- Prefer FText for anything a player reads, so it can be localized.

### Optional: an editor node

A fragment works with the default editor node. Add an editor node class only for a custom look in the graph editor, such as a preview. Subclass `UJointEdGraphNode_Fragment` in an editor module, and return the fragment class from `SupportedNodeClass()`. Joint finds the class by itself. Give each fragment class one editor node class: when two return the same class, the first one in the class cache is used. `ModifyGraphNodeSlate` fills a node's slate when the slate is built, not when a property changes; update it from `OnNodeInstancePropertyChanged`, or call `RequestModifyOfGraphNodeSlate`. Text writes `edClass` only when a node uses a class other than this default.

### After writing the class

1. Build the project.
2. Write the catalog again: `JointScript.ps1 -Op catalog`. Until you do, the offline validator doesn't know the class.
3. Check the new class: `joint_text.py describe <Class>` (properties and pins).
4. Use it in a document, then run `validate` and `apply`.
5. Add an automation test for the logic that matters, in the module's test folder.

## 8. Checklist before you finish

- `joint_text.py validate` reports no error.
- `JointScript.ps1 -Op validate` succeeds (exit code 0).
- The asset was applied and saved, and `status` reports `inSync`.
- New C++ classes are built, and the catalog was written again.
- Ids, guids and text keys that existed before were kept.
