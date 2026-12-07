# Joint agent guide

This guide is for coding agents and scripts that create or change Joint graphs (dialogue, barks, sequences) and the C++ nodes they use. It assumes no open editor UI.

- [Text format](JointTextFormat.md): what a document may contain.
- [Tools](../Tools/README.md): every command and option.

Before you edit a graph, check what its source is: `JointScript.ps1 -Op status -Asset <package>` reports its document. A document that is linked read only is generated from another source: edit that source instead.

## 1. Choose the route

| Situation | Route |
|---|---|
| The editor is closed | `Plugins/Joint/Tools/JointScript.ps1` (commandlet). It refuses to save while an editor has the project open. |
| The editor is open and the asset is linked | Edit the document. The editor applies it when the file changes. A person saves the asset in the editor, which rewrites the document in its canonical form. |
| The editor is open and the asset is not linked | Use `joint_scripting` in the editor's Python, or ask a person to close the editor. |
| You only need to read a graph | Read its document. For an asset that has none, use `JointScript.ps1 -Op export -Asset <package>`. |

Linked assets: `JointScript.ps1 -Op status -Linked`, or the asset registry tag `JointTextSource`.

## 2. Create a graph

1. **Catalog.** Make sure `JointScripts/_schema/joint-catalog.json` is current. Write it again after node classes change: `JointScript.ps1 -Op catalog`.
2. **Find the classes.**
   ```
   python Plugins/Joint/Tools/joint_text.py classes --kind fragment --filter text
   python Plugins/Joint/Tools/joint_text.py describe DF_Text
   ```
   `describe` shows each property's JSON type, the enum values, the node classes a node pointer accepts, and the default pins.
3. **Start the document.**
   ```
   python Plugins/Joint/Tools/joint_text.py new /Game/Narrative/JM_Greeting --out JointScripts/Game/Narrative/JM_Greeting.joint.json
   ```
   Or copy a similar existing document and change its `asset`.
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
6. **Check it with the engine:** `JointScript.ps1 -Op validate -Compile -Path <file>`. This runs the attach rules and compile checks that node classes implement in code.
7. **Apply it:** `JointScript.ps1 -Op apply -Create -Path <file>`. The asset is created, compiled and saved, and the document is rewritten with its guids and text keys.
8. **Link it** when the document should stay the source of truth: `JointScript.ps1 -Op link -Asset /Game/Narrative/JM_Greeting`.

Exit codes: 0 = success, 1 = validation failure or drift, 2 = apply, compile or save failure, 3 = environment error. The JSON report (`-Report`) has the details for each document.

## 3. Change a graph

- Edit the document, then `validate`, then `apply` (or just save the file, when the editor is open and the asset is linked).
- Keep `id`, `guid` and the text `key` values that are already there. They keep references and translations working. To change a line, change only `$text`.
- Remove a node from the document to delete it. Reorder `fragments` to change their execution order.
- Don't write values that are equal to the class default. Remove a property to reset it.
- Before you finish, check that everything is in sync: `JointScript.ps1 -Op status -Linked` (or `-Path <file>`).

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

## 5. Write a C++ fragment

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
	//The result is decided on the authority and replicated, so every machine plays the same branch.
	SetReplicates(true);
}

void UDF_ChanceBranch::PostNodeBeginPlay_Implementation()
{
	Super::PostNodeBeginPlay_Implementation();

	if (const AJointActor* JointActor = GetHostingJointInstance(); JointActor && JointActor->HasAuthority())
	{
		bPassed = FMath::FRand() < PassChance;
	}

	//Nothing to wait for: let the parent node finish.
	MarkNodePendingByForce();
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
| `PreNodeBeginPlay` / `PostNodeBeginPlay` | Start the fragment's work. Call `Super::..._Implementation()` first. |
| `MarkNodePendingByForce()` | Tell Joint the fragment is done. A node finishes when all its fragments are pending (`CheckCanMarkNodeAsPending`). A fragment that waits for something (input, an animation, a widget) calls it later. A fragment that never calls it holds its node forever. |
| `PreNodeEndPlay` / `PostNodeEndPlay` | Clean up: unbind delegates, stop timers. |
| `SelectNextNodes` | Return the nodes to play after this node. The base node asks its fragments in order and takes the first non-empty answer. A foundation node falls back to its `Out` link. Return an empty array to let the others decide. |
| `OnUpdatePinData` | Add or remove pins with `UJointFunctionLibrary::ImplementPins`, which keeps the existing pins (and their links) that still match. Pins can depend on properties, ex) one pin per option. Wrap it in `WITH_EDITOR`. |
| `OnPinConnectionChanged` | Store the linked nodes in `VisibleAnywhere` properties of type `FJointNodes`, so they are saved with the node and read at runtime. Wrap it in `WITH_EDITOR`. |
| `OnCompileNode` | Report authoring mistakes with `FJointEdLogMessage`. Warnings show in the apply result. An error fails the apply, so nothing is saved. |
| `CanAttachThisAtParentNode` / `CanAttachSubNodeOnThis` | Restrict where the fragment can be attached, or what can be attached to it. Text validation enforces them. |
| `SetReplicates(true)` in the constructor + `UPROPERTY(Replicated)` + `GetLifetimeReplicatedProps` | Replicate state that the authority decides. Every peer plays its own copy of the graph, so decide once and replicate it, as `bPassed` does. |
| `EdNodeSetting` (in `WITH_EDITORONLY_DATA`) | Cosmetic defaults of the node in the graph editor, ex) `EdNodeSetting.NodeBodyColor`. |

### Properties and text

- Text can only write properties with an edit specifier (`EditAnywhere` is the usual one). Give every editable property a tooltip comment. The catalog and `describe` show its first line.
- Use `VisibleAnywhere` for state that is derived from links or computed. It is saved but never written to text.
- Use `FJointNodePointer` to point to another node of the same graph, and set its `AllowedType` in the constructor when only some exact classes make sense. The catalog shows them.
- Use an `Instanced` property with an `EditInlineNew` class for a polymorphic value. Text writes it as `{"$class": ...}`.
- Prefer FText for anything a player reads, so it can be localized.

### Optional: an editor node

A fragment works with the default editor node. Add an editor node class only for a custom look in the graph editor, such as a preview. Subclass `UJointEdGraphNode_Fragment` in an editor module, and return the fragment class from `SupportedNodeClass()`. Joint finds the class by itself. Text writes `edClass` only when a node uses a class other than this default.

### After writing the class

1. Build the project.
2. Write the catalog again: `JointScript.ps1 -Op catalog`. Until you do, the offline validator doesn't know the class.
3. Check the new class: `joint_text.py describe <Class>` (properties and pins).
4. Use it in a document, then run `validate -Compile` and `apply`.
5. Add an automation test for the logic that matters, in the module's test folder.

## 6. Checklist before you finish

- `joint_text.py validate` reports no error.
- `JointScript.ps1 -Op validate -Compile` succeeds (exit code 0).
- The asset was applied and saved, and `status` reports `inSync`.
- New C++ classes are built, and the catalog was written again.
- Ids, guids and text keys that existed before were kept.
