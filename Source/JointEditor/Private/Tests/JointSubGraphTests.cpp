//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Tests/JointScriptingTestTypes.h"

#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointEdGraphNode_Composite.h"
#include "JointEdGraphNode_Tunnel.h"
#include "JointEditorFunctionLibrary.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "Dom/JsonObject.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Misc/AutomationTest.h"
#include "Node/Derived/JN_Foundation.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace JointSubGraphTests
{
	UJointManager* CreateManager(const FString& Name)
	{
		UPackage* Package = CreatePackage(*(TEXT("/Game/JointScriptingTests/") + Name));
		UJointManager* Manager = NewObject<UJointManager>(Package, *Name, RF_Public | RF_Standalone | RF_Transactional);
		UJointManagerFactory::CreateDefaultRootGraphForJointManager(Manager);
		return Manager;
	}

	void DestroyManager(UJointManager* Manager)
	{
		if (!Manager) return;

		UPackage* Package = Manager->GetPackage();
		Manager->ClearFlags(RF_Public | RF_Standalone);
		Manager->MarkAsGarbage();
		Package->SetDirtyFlag(false);
		Package->MarkAsGarbage();
	}

	FString Export(UJointManager* Manager)
	{
		FString Text;
		UJointScriptingLibrary::ExportText(Manager, FJointExportOptions(), Text);
		return Text;
	}

	TSharedPtr<FJsonObject> Parse(const FString& Text)
	{
		TSharedPtr<FJsonObject> Object;
		FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object);
		return Object;
	}

	const TSharedPtr<FJsonObject> FindGraph(const TSharedPtr<FJsonObject>& Document, const FString& Id)
	{
		for (const TSharedPtr<FJsonValue>& Graph : Document->GetArrayField(TEXT("graphs")))
		{
			if (Graph->AsObject()->GetStringField(TEXT("id")) == Id) return Graph->AsObject();
		}
		return nullptr;
	}

	const TSharedPtr<FJsonObject> FindNode(const TSharedPtr<FJsonObject>& Graph, const FString& Id)
	{
		for (const TSharedPtr<FJsonValue>& Node : Graph->GetArrayField(TEXT("nodes")))
		{
			if (Node->AsObject()->GetStringField(TEXT("id")) == Id) return Node->AsObject();
		}
		return nullptr;
	}

	FString Strings(const TSharedPtr<FJsonObject>& Object, const TCHAR* Field)
	{
		TArray<FString> Values;
		for (const TSharedPtr<FJsonValue>& Value : Object->GetArrayField(Field)) Values.Add(Value->AsString());
		return FString::Join(Values, TEXT(","));
	}

	FString Serialize(const TSharedPtr<FJsonObject>& Object)
	{
		FString Text;
		FJsonSerializer::Serialize(Object.ToSharedRef(), TJsonWriterFactory<>::Create(&Text));
		return Text;
	}

	/** The exported document, changed by Edit. */
	FString EditExport(UJointManager* Manager, TFunctionRef<void(const TSharedPtr<FJsonObject>&)> Edit)
	{
		const TSharedPtr<FJsonObject> Document = Parse(Export(Manager));
		Edit(Document);
		return Serialize(Document);
	}

	TArray<UJointEdGraphNode_Composite*> GetComposites(UJointManager* Manager)
	{
		TArray<UJointEdGraphNode_Composite*> Composites;
		for (UJointEdGraph* Graph : UJointEdGraph::GetAllGraphsFrom(Manager))
		{
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (UJointEdGraphNode_Composite* Composite = Cast<UJointEdGraphNode_Composite>(Node)) Composites.Add(Composite);
			}
		}
		return Composites;
	}

	UEdGraphNode* FindNodeByClass(UJointManager* Manager, const UClass* Class)
	{
		for (UJointEdGraph* Graph : UJointEdGraph::GetAllGraphsFrom(Manager))
		{
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (Node && Node->IsA(Class)) return Node;
			}
		}
		return nullptr;
	}

	/**
	 * The root graph: the manager, a composite node "sub" and a node "after". The sub graph "Branch" holds a node "inside" between its tunnels,
	 * and a composite node "deep" whose graph "Inner" is listed before "Branch" (it is made after it).
	 */
	FString MakeDocument(const FString& Asset)
	{
		return FString::Printf(TEXT(R"JSON({
	"format": "joint-text",
	"version": 1,
	"asset": "%s",
	"graphs": [
		{
			"id": "root",
			"nodes": [
				{ "id": "manager", "kind": "manager" },
				{ "id": "sub", "kind": "composite", "graph": "Branch", "pins": { "in": ["In"], "out": ["Done"] } },
				{ "id": "after", "class": "/Script/Joint.JN_Foundation" }
			],
			"links": [
				{ "from": "manager", "fromPin": "Start", "to": "sub", "toPin": "In" },
				{ "from": "sub", "fromPin": "Done", "to": "after", "toPin": "In" }
			]
		},
		{
			"id": "Inner",
			"nodes": [
				{ "id": "inner.entry", "kind": "tunnel", "tunnel": "entry" },
				{ "id": "inner.exit", "kind": "tunnel", "tunnel": "exit" }
			]
		},
		{
			"id": "Branch",
			"nodes": [
				{ "id": "branch.entry", "kind": "tunnel", "tunnel": "entry" },
				{ "id": "branch.exit", "kind": "tunnel", "tunnel": "exit" },
				{ "id": "inside", "class": "/Script/Joint.JN_Foundation" },
				{ "id": "deep", "kind": "composite", "graph": "Inner", "pins": { "in": [], "out": [] } }
			],
			"links": [
				{ "from": "branch.entry", "fromPin": "In", "to": "inside", "toPin": "In" },
				{ "from": "inside", "fromPin": "Out", "to": "branch.exit", "toPin": "Done" }
			]
		}
	]
})JSON"), *Asset);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointSubGraphTextTest, "Joint.Editor.Scripting.Apply.SubGraphs", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointSubGraphTextTest::RunTest(const FString& Parameters)
{
	using namespace JointSubGraphTests;

	UJointManager* Manager = CreateManager(TEXT("JM_SubGraphs"));
	const FString Asset = Manager->GetPackage()->GetName();

	//Create: the composite nodes make their graphs and tunnels, nested ones too, and the links go through the tunnels.
	const FJointScriptResult Created = UJointScriptingLibrary::ApplyText(Manager, MakeDocument(Asset), FJointApplyOptions());
	if (!TestTrue(TEXT("The document with sub graphs is applied: ") + Created.Message, Created.bSucceeded))
	{
		for (const FJointScriptMessage& Message : Created.Messages) AddInfo(Message.Message);
		DestroyManager(Manager);
		return false;
	}

	TArray<UJointEdGraphNode_Composite*> Composites = GetComposites(Manager);
	TestEqual(TEXT("Two composite nodes"), Composites.Num(), 2);
	TestEqual(TEXT("Three graphs"), UJointEdGraph::GetAllGraphsFrom(Manager).Num(), 3);

	const TSharedPtr<FJsonObject> Exported = Parse(Export(Manager));
	if (!TestTrue(TEXT("The export is JSON"), Exported.IsValid())) return false;

	const TSharedPtr<FJsonObject> Branch = FindGraph(Exported, TEXT("Branch"));
	if (!TestNotNull(TEXT("The sub graph has the id of the document"), Branch.Get())) return false;
	TestNotNull(TEXT("The nested graph has the id of the document"), FindGraph(Exported, TEXT("Inner")).Get());
	TestEqual(TEXT("The links of the sub graph go through its tunnels"), Branch->GetArrayField(TEXT("links")).Num(), 2);

	const TSharedPtr<FJsonObject> Sub = FindNode(FindGraph(Exported, TEXT("root")), TEXT("sub"));
	if (TestNotNull(TEXT("The composite node keeps its id"), Sub.Get()))
	{
		const TSharedPtr<FJsonObject> Pins = Sub->GetObjectField(TEXT("pins"));
		TestEqual(TEXT("Its input pins"), Strings(Pins, TEXT("in")), FString(TEXT("In")));
		TestEqual(TEXT("Its output pins"), Strings(Pins, TEXT("out")), FString(TEXT("Done")));
	}

	const TSharedPtr<FJsonObject> Entry = FindNode(Branch, TEXT("branch.entry"));
	if (TestNotNull(TEXT("The entry tunnel keeps its id"), Entry.Get()))
	{
		TestEqual(TEXT("The entry tunnel says its side"), Entry->GetStringField(TEXT("tunnel")), FString(TEXT("entry")));
		TestFalse(TEXT("The side is not written in ed"), Entry->HasField(TEXT("ed")) && Entry->GetObjectField(TEXT("ed"))->HasField(TEXT("bCanHaveOutputs")));
	}

	FJointApplyOptions DryRun;
	DryRun.bDryRun = true;
	const FJointScriptResult Again = UJointScriptingLibrary::ApplyText(Manager, Export(Manager), DryRun);
	TestTrue(TEXT("The export applies to itself with no change: ") + Again.Message, Again.bSucceeded && Again.Message.Contains(TEXT(" 0 operation(s) planned")));

	//The pins of the nodes, and links by pin names.
	UJointEdGraphNode_Composite* SubNode = nullptr;
	for (UJointEdGraphNode_Composite* Composite : Composites)
	{
		if (Composite->BoundGraph && Composite->BoundGraph->GetName() == TEXT("Branch")) SubNode = Composite;
	}

	if (TestNotNull(TEXT("The composite node of Branch"), SubNode))
	{
		const TArray<FJointScriptPin> Pins = UJointScriptingLibrary::GetNodePins(SubNode);
		TestEqual(TEXT("The composite node has two pins"), Pins.Num(), 2);

		UEdGraphNode* After = nullptr;
		for (const FJointScriptPin& Pin : Pins)
		{
			if (Pin.Name == TEXT("Done") && Pin.bIsOutput && Pin.Links.Num() == 1)
			{
				After = Pin.Links[0].Node;
				TestEqual(TEXT("Done is linked to the input of after"), Pin.Links[0].Pin, FString(TEXT("In")));
			}
		}

		if (TestNotNull(TEXT("The linked node"), After))
		{
			TestTrue(TEXT("Unlink"), UJointScriptingLibrary::UnlinkNodes(SubNode, TEXT("Done"), After, TEXT("In")).bSucceeded);
			TestEqual(TEXT("The link is gone"), SubNode->FindPin(TEXT("Done"), EGPD_Output)->LinkedTo.Num(), 0);
			TestTrue(TEXT("Unlinking again is a success"), UJointScriptingLibrary::UnlinkNodes(SubNode, TEXT("Done"), After, TEXT("In")).bSucceeded);
			TestTrue(TEXT("Link"), UJointScriptingLibrary::LinkNodes(SubNode, TEXT("Done"), After, TEXT("In")).bSucceeded);
			TestEqual(TEXT("The link is back"), SubNode->FindPin(TEXT("Done"), EGPD_Output)->LinkedTo.Num(), 1);

			const FJointScriptResult WrongPin = UJointScriptingLibrary::LinkNodes(SubNode, TEXT("Nope"), After, TEXT("In"));
			TestFalse(TEXT("An unknown pin fails"), WrongPin.bSucceeded);
			TestTrue(TEXT("It lists the pins: ") + WrongPin.Message, WrongPin.Message.Contains(TEXT("Done")));

			UEdGraphNode* Inside = nullptr;
			for (UEdGraphNode* Node : SubNode->BoundGraph->Nodes)
			{
				if (Node && !Node->IsA<UJointEdGraphNode_Tunnel>()) Inside = Node;
			}
			TestFalse(TEXT("A link across graphs fails"), UJointScriptingLibrary::LinkNodes(SubNode, TEXT("Done"), Inside, TEXT("In")).bSucceeded);
		}
	}

	//Rename a graph and change the pins: the composite node and the nodes of the graph are kept.
	const FString Edited = EditExport(Manager, [](const TSharedPtr<FJsonObject>& Document)
	{
		FindGraph(Document, TEXT("Branch"))->SetStringField(TEXT("id"), TEXT("Story"));

		const TSharedPtr<FJsonObject> Sub = FindNode(FindGraph(Document, TEXT("root")), TEXT("sub"));
		Sub->SetStringField(TEXT("graph"), TEXT("Story"));
		Sub->GetObjectField(TEXT("pins"))->SetArrayField(TEXT("out"), {MakeShared<FJsonValueString>(TEXT("Done")), MakeShared<FJsonValueString>(TEXT("Fail"))});
	});
	const FJointScriptResult Renamed = UJointScriptingLibrary::ApplyText(Manager, Edited, FJointApplyOptions());
	TestTrue(TEXT("A graph is renamed and the pins changed: ") + Renamed.Message, Renamed.bSucceeded);
	for (const FJointScriptMessage& Message : Renamed.Messages) AddInfo(Message.Message);

	if (SubNode && SubNode->BoundGraph)
	{
		TestEqual(TEXT("The same composite node has the renamed graph"), SubNode->BoundGraph->GetName(), FString(TEXT("Story")));

		int32 Outputs = 0;
		for (const UEdGraphPin* Pin : SubNode->Pins) Outputs += Pin && Pin->Direction == EGPD_Output;
		TestEqual(TEXT("The composite node has the new output pin"), Outputs, 2);

		int32 ExitInputs = 0;
		if (UJointEdGraphNode_Tunnel* Exit = SubNode->GetOutputSource())
		{
			for (const UEdGraphPin* Pin : Exit->Pins) ExitInputs += Pin && Pin->Direction == EGPD_Input;
		}
		TestEqual(TEXT("Its exit tunnel follows"), ExitInputs, 2);
		TestEqual(TEXT("The links of the kept pins are kept"), SubNode->FindPin(TEXT("Done"), EGPD_Output) ? SubNode->FindPin(TEXT("Done"), EGPD_Output)->LinkedTo.Num() : 0, 1);
	}

	//Mistakes: a tunnel added to an existing graph, a graph that no composite node refers to.
	const FString Current = Export(Manager);
	const FString StrayTunnel = EditExport(Manager, [](const TSharedPtr<FJsonObject>& Document)
	{
		TSharedRef<FJsonObject> Tunnel = MakeShared<FJsonObject>();
		Tunnel->SetStringField(TEXT("id"), TEXT("stray"));
		Tunnel->SetStringField(TEXT("kind"), TEXT("tunnel"));
		Tunnel->SetStringField(TEXT("tunnel"), TEXT("entry"));

		TArray<TSharedPtr<FJsonValue>> Nodes = FindGraph(Document, TEXT("root"))->GetArrayField(TEXT("nodes"));
		Nodes.Add(MakeShared<FJsonValueObject>(Tunnel));
		FindGraph(Document, TEXT("root"))->SetArrayField(TEXT("nodes"), Nodes);
	});
	const FJointScriptResult Stray = UJointScriptingLibrary::ApplyText(Manager, StrayTunnel, FJointApplyOptions());
	TestFalse(TEXT("A tunnel can't be added to an existing graph"), Stray.bSucceeded);

	const FString Orphan = EditExport(Manager, [](const TSharedPtr<FJsonObject>& Document)
	{
		FindNode(FindGraph(Document, TEXT("root")), TEXT("sub"))->SetStringField(TEXT("graph"), TEXT("Elsewhere"));
	});
	TestFalse(TEXT("A graph without a composite node is refused"), UJointScriptingLibrary::ApplyText(Manager, Orphan, FJointApplyOptions()).bSucceeded);
	TestEqual(TEXT("The mistakes changed nothing"), Export(Manager), Current);

	//Remove: a composite node the document doesn't have goes with its graph and everything in it.
	const FString Removed = FString::Printf(TEXT(R"JSON({ "format": "joint-text", "version": 1, "asset": "%s", "graphs": [ { "id": "root", "nodes": [
		{ "id": "manager", "kind": "manager" }, { "id": "after", "class": "/Script/Joint.JN_Foundation" } ],
		"links": [ { "from": "manager", "fromPin": "Start", "to": "after", "toPin": "In" } ] } ] })JSON"), *Asset);
	const FJointScriptResult RemoveResult = UJointScriptingLibrary::ApplyText(Manager, Removed, FJointApplyOptions());
	TestTrue(TEXT("The composite node is removed: ") + RemoveResult.Message, RemoveResult.bSucceeded);
	for (const FJointScriptMessage& Message : RemoveResult.Messages) AddInfo(Message.Message);
	TestEqual(TEXT("No composite node is left"), GetComposites(Manager).Num(), 0);
	TestEqual(TEXT("Only the root graph is left"), UJointEdGraph::GetAllGraphsFrom(Manager).Num(), 1);

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointNodeClassScriptingTest, "Joint.Editor.Scripting.NodeClasses", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointNodeClassScriptingTest::RunTest(const FString& Parameters)
{
	using namespace JointSubGraphTests;

	UJointManager* Manager = CreateManager(TEXT("JM_NodeClasses"));
	UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();

	UJointEdGraphNode* Base = UJointEditorFunctionLibrary::AddBaseNode(Manager, Graph, UJN_Foundation::StaticClass(), FVector2D(300, 0));
	UJointEdGraphNode* Fragment = UJointEditorFunctionLibrary::AddFragment(Manager, Base, UJointScriptingTestFragment::StaticClass());
	if (!TestNotNull(TEXT("A node with a fragment"), Fragment)) return false;

	const FGuid Guid = Fragment->GetCastedNodeInstance()->GetNodeGuid();

	//Replace a class: the node keeps its guid and its place.
	const FJointScriptResult Replaced = UJointScriptingLibrary::ReplaceNodeClass(Manager, TEXT("JointScriptingTestFragment"), UJointScriptingTestFragment_Properties::StaticClass());
	TestTrue(TEXT("The fragment class is replaced: ") + Replaced.Message, Replaced.bSucceeded);
	TestTrue(TEXT("It has the new class"), Fragment->GetCastedNodeInstance() && Fragment->GetCastedNodeInstance()->IsA<UJointScriptingTestFragment_Properties>());
	TestEqual(TEXT("It keeps its guid"), Fragment->GetCastedNodeInstance() ? Fragment->GetCastedNodeInstance()->GetNodeGuid() : FGuid(), Guid);
	TestTrue(TEXT("It stays under its node"), Fragment->ParentNode == Base);

	TestTrue(TEXT("No node of a class is a success"), UJointScriptingLibrary::ReplaceNodeClass(Manager, TEXT("JointScriptingTestFragment_Branch"), UJointScriptingTestFragment::StaticClass()).bSucceeded);
	TestFalse(TEXT("A fragment can't take a base node class"), UJointScriptingLibrary::ReplaceNodeClass(Manager, TEXT("JointScriptingTestFragment_Properties"), UJN_Foundation::StaticClass()).bSucceeded);
	TestTrue(TEXT("Nothing changed"), Fragment->GetCastedNodeInstance()->IsA<UJointScriptingTestFragment_Properties>());

	//A class that can't be loaded: listed, and replaced by its name.
	TestEqual(TEXT("No missing class yet"), UJointScriptingLibrary::GetMissingNodeClasses(Manager).Num(), 0);

	Fragment->NodeInstance = nullptr;
	Fragment->NodeClassData = FJointGraphNodeClassData(TEXT("JN_RemovedForTest"), TEXT("/Script/JointRemovedForTest"), TEXT("JN_RemovedForTest"), nullptr);

	const TArray<FJointMissingNodeClass> Missing = UJointScriptingLibrary::GetMissingNodeClasses(Manager);
	if (TestEqual(TEXT("The missing class is listed"), Missing.Num(), 1))
	{
		TestEqual(TEXT("By its name"), Missing[0].ClassName, FString(TEXT("JN_RemovedForTest")));
		TestEqual(TEXT("With its node count"), Missing[0].NodeCount, 1);
		TestEqual(TEXT("And its Joint manager"), Missing[0].Managers.Num(), 1);
	}

	const FJointScriptResult Repaired = UJointScriptingLibrary::ReplaceNodeClass(Manager, TEXT("JN_RemovedForTest"), UJointScriptingTestFragment::StaticClass());
	TestTrue(TEXT("The node of the missing class gets a class: ") + Repaired.Message, Repaired.bSucceeded);
	TestTrue(TEXT("It has a node instance"), Fragment->GetCastedNodeInstance() && Fragment->GetCastedNodeInstance()->IsA<UJointScriptingTestFragment>());
	TestTrue(TEXT("With a guid"), Fragment->GetCastedNodeInstance() && Fragment->GetCastedNodeInstance()->GetNodeGuid().IsValid());
	TestEqual(TEXT("No missing class is left"), UJointScriptingLibrary::GetMissingNodeClasses(Manager).Num(), 0);

	//Redirects: wrong input fails before the settings change.
	TestFalse(TEXT("A redirect needs a class name"), UJointScriptingLibrary::RedirectNodeClass(TEXT(""), UJN_Foundation::StaticClass()).bSucceeded);
	TestFalse(TEXT("A redirect needs the new class"), UJointScriptingLibrary::RedirectNodeClass(TEXT("JN_Old"), nullptr).bSucceeded);
	TestFalse(TEXT("A redirect to itself fails"), UJointScriptingLibrary::RedirectNodeClass(UJN_Foundation::StaticClass()->GetPathName(), UJN_Foundation::StaticClass()).bSucceeded);

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointSubGraphManyPinsTest, "Joint.Editor.Scripting.Apply.SubGraphPins", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * A sub graph with two ways out (and two ways in): each pin of each tunnel keeps its own link, also when the links to the
 * exit are made one after the other.
 */
bool FJointSubGraphManyPinsTest::RunTest(const FString& Parameters)
{
	using namespace JointSubGraphTests;

	UJointManager* Manager = CreateManager(TEXT("JM_SubGraphPins"));
	const FString Asset = Manager->GetPackage()->GetName();

	const FString Document = FString::Printf(TEXT(R"JSON({
	"format": "joint-text",
	"version": 1,
	"asset": "%s",
	"graphs": [
		{
			"id": "root",
			"nodes": [
				{ "id": "manager", "kind": "manager" },
				{ "id": "combat", "kind": "composite", "graph": "Combat", "pins": { "in": ["Start", "Ambush"], "out": ["Won", "Lost"] } },
				{ "id": "reward", "class": "/Script/Joint.JN_Foundation" },
				{ "id": "retry", "class": "/Script/Joint.JN_Foundation" }
			],
			"links": [
				{ "from": "manager", "fromPin": "Start", "to": "combat", "toPin": "Start" },
				{ "from": "combat", "fromPin": "Won", "to": "reward", "toPin": "In" },
				{ "from": "combat", "fromPin": "Lost", "to": "retry", "toPin": "In" }
			]
		},
		{
			"id": "Combat",
			"nodes": [
				{ "id": "combat.entry", "kind": "tunnel", "tunnel": "entry" },
				{ "id": "combat.exit", "kind": "tunnel", "tunnel": "exit" },
				{ "id": "fight", "class": "/Script/Joint.JN_Foundation" },
				{ "id": "hide", "class": "/Script/Joint.JN_Foundation" },
				{ "id": "dodge", "class": "/Script/Joint.JN_Foundation" },
				{ "id": "fall", "class": "/Script/Joint.JN_Foundation" }
			],
			"links": [
				{ "from": "combat.entry", "fromPin": "Start", "to": "fight", "toPin": "In" },
				{ "from": "combat.entry", "fromPin": "Ambush", "to": "hide", "toPin": "In" },
				{ "from": "fight", "fromPin": "Out", "to": "dodge", "toPin": "In" },
				{ "from": "hide", "fromPin": "Out", "to": "fall", "toPin": "In" },
				{ "from": "dodge", "fromPin": "Out", "to": "combat.exit", "toPin": "Won" },
				{ "from": "fall", "fromPin": "Out", "to": "combat.exit", "toPin": "Lost" }
			]
		}
	]
})JSON"), *Asset);

	const FJointScriptResult Created = UJointScriptingLibrary::ApplyText(Manager, Document, FJointApplyOptions());
	if (!TestTrue(TEXT("The document with a sub graph of two ways in and out is applied: ") + Created.Message, Created.bSucceeded))
	{
		for (const FJointScriptMessage& Message : Created.Messages) AddInfo(Message.Message);
		DestroyManager(Manager);
		return false;
	}

	const TSharedPtr<FJsonObject> Exported = Parse(Export(Manager));
	if (TestTrue(TEXT("The export is JSON"), Exported.IsValid()))
	{
		const TSharedPtr<FJsonObject> Combat = FindGraph(Exported, TEXT("Combat"));
		if (TestNotNull(TEXT("The sub graph"), Combat.Get()))
		{
			TestEqual(TEXT("Each link of the sub graph is kept"), Combat->GetArrayField(TEXT("links")).Num(), 6);
		}
		const TSharedPtr<FJsonObject> Root = FindGraph(Exported, TEXT("root"));
		if (TestNotNull(TEXT("The root graph"), Root.Get()))
		{
			TestEqual(TEXT("Each link of the root graph is kept"), Root->GetArrayField(TEXT("links")).Num(), 3);
		}
	}

	FJointApplyOptions DryRun;
	DryRun.bDryRun = true;
	const FJointScriptResult Again = UJointScriptingLibrary::ApplyText(Manager, Export(Manager), DryRun);
	TestTrue(TEXT("The export applies to itself with no change: ") + Again.Message, Again.bSucceeded && Again.Message.Contains(TEXT(" 0 operation(s) planned")));

	DestroyManager(Manager);
	return true;
}

#endif
