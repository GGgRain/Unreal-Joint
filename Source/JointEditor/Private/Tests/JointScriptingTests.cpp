//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Tests/JointScriptingTestTypes.h"

#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointEditor.h"
#include "JointEditorFunctionLibrary.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointCatalogExporter.h"
#include "Editor/Text/JointTextSync.h"
#include "GraphNode/JointTreeNodeStyle.h"
#include "Misc/AutomationTest.h"
#include "Node/Derived/JN_Foundation.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace JointScriptingTests
{
	UJointManager* CreateTransientJointManager()
	{
		UJointManager* Manager = NewObject<UJointManager>(GetTransientPackage(), NAME_None, RF_Transactional);
		UJointManagerFactory::CreateDefaultRootGraphForJointManager(Manager);
		return Manager;
	}

	UJointEdGraph* GetRootGraph(const UJointManager* Manager)
	{
		return Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingAddBaseNodeTest, "Joint.Editor.Scripting.AddBaseNode", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptingAddBaseNodeTest::RunTest(const FString& Parameters)
{
	UJointManager* Manager = JointScriptingTests::CreateTransientJointManager();
	UJointEdGraph* RootGraph = JointScriptingTests::GetRootGraph(Manager);

	if (!TestNotNull(TEXT("Root graph"), RootGraph)) return false;

	const int32 InitialGraphNodeCount = RootGraph->Nodes.Num();

	//Abstract classes and fragment classes can't be base nodes, and must not leave a node behind.
	AddExpectedError(TEXT("Invalid Joint Node Class"), EAutomationExpectedErrorFlags::Contains, 2);

	TestNull(TEXT("Abstract class is rejected"),
		UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJointFragment::StaticClass(), FVector2D::ZeroVector));
	TestNull(TEXT("Fragment class is rejected"),
		UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJointScriptingTestFragment::StaticClass(), FVector2D::ZeroVector));
	TestEqual(TEXT("Rejected classes add no graph node"), RootGraph->Nodes.Num(), InitialGraphNodeCount);

	UJointEdGraphNode* BaseNode = UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJN_Foundation::StaticClass(), FVector2D(100, 200));

	if (!TestNotNull(TEXT("Foundation node is created"), BaseNode)) return false;

	TestTrue(TEXT("Node is added to the root graph"), RootGraph->Nodes.Contains(BaseNode));
	TestTrue(TEXT("Node instance is allocated to the manager"), Manager->Nodes.Contains(BaseNode->GetCastedNodeInstance()));
	TestTrue(TEXT("Node position"), UJointEditorFunctionLibrary::GetNodePosition(BaseNode).Equals(FVector2D(100, 200)));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingAddFragmentTest, "Joint.Editor.Scripting.AddFragment", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptingAddFragmentTest::RunTest(const FString& Parameters)
{
	UJointManager* Manager = JointScriptingTests::CreateTransientJointManager();
	UJointEdGraphNode* BaseNode = UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJN_Foundation::StaticClass(), FVector2D::ZeroVector);

	if (!TestNotNull(TEXT("Foundation node is created"), BaseNode)) return false;

	UJointEdGraphNode* Fragment = UJointEditorFunctionLibrary::AddFragment(Manager, BaseNode, UJointScriptingTestFragment::StaticClass());

	if (!TestNotNull(TEXT("Allowed fragment is created"), Fragment)) return false;

	TestTrue(TEXT("Allowed fragment is attached"), BaseNode->SubNodes.Contains(Fragment));

	//The attachment rule rejection must be reported as a failure, not as an unattached node.
	AddExpectedError(TEXT("can not be attached"), EAutomationExpectedErrorFlags::Contains, 1);

	TestNull(TEXT("Rejected fragment is not returned"),
		UJointEditorFunctionLibrary::AddFragment(Manager, BaseNode, UJointScriptingTestFragment_RejectParent::StaticClass()));
	TestEqual(TEXT("Rejected fragment is not attached"), BaseNode->SubNodes.Num(), 1);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingDedicatedEdClassTest, "Joint.Editor.Scripting.AddFragmentUsesDedicatedEdClassWithoutEditor", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptingDedicatedEdClassTest::RunTest(const FString& Parameters)
{
	//The class caches used to exist only after a Joint editor had been opened. Start from that state.
	FModuleManager::GetModuleChecked<FJointEditorModule>(TEXT("JointEditor")).FlushClassCaches();

	UJointManager* Manager = JointScriptingTests::CreateTransientJointManager();
	UJointEdGraphNode* BaseNode = UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJN_Foundation::StaticClass(), FVector2D::ZeroVector);

	if (!TestNotNull(TEXT("Foundation node is created"), BaseNode)) return false;

	const UJointEdGraphNode* Fragment = UJointEditorFunctionLibrary::AddFragment(Manager, BaseNode, UJointScriptingTestFragment_DedicatedEd::StaticClass());

	if (!TestNotNull(TEXT("Fragment is created"), Fragment)) return false;

	TestTrue(TEXT("Fragment uses its dedicated editor node class"), Fragment->IsA<UJointScriptingTestEdFragment>());

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingCompileTest, "Joint.Editor.Scripting.CompileJointManager", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptingCompileTest::RunTest(const FString& Parameters)
{
	const FJointScriptResult NullResult = UJointScriptingLibrary::Compile(nullptr);
	TestFalse(TEXT("Null manager fails"), NullResult.bSucceeded);
	TestTrue(TEXT("Null manager error code"), NullResult.ErrorCode == EJointScriptErrorCode::InvalidInput);

	UJointManager* ManagerWithoutGraph = NewObject<UJointManager>(GetTransientPackage());
	TestTrue(TEXT("Manager without graph error code"),
		UJointScriptingLibrary::Compile(ManagerWithoutGraph).ErrorCode == EJointScriptErrorCode::InvalidInput);

	UJointManager* Manager = JointScriptingTests::CreateTransientJointManager();
	UJointEdGraphNode* BaseNode = UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJN_Foundation::StaticClass(), FVector2D::ZeroVector);

	if (!TestNotNull(TEXT("Foundation node is created"), BaseNode)) return false;

	const FJointScriptResult CleanResult = UJointScriptingLibrary::Compile(Manager);
	TestTrue(TEXT("Graph without errors compiles"), CleanResult.bSucceeded);
	TestEqual(TEXT("No error messages"), CleanResult.CountMessages(EJointScriptMessageSeverity::Error), 0);

	UJointEdGraphNode* ErrorFragment = UJointEditorFunctionLibrary::AddFragment(Manager, BaseNode, UJointScriptingTestFragment_CompileError::StaticClass());

	if (!TestNotNull(TEXT("Error fragment is created"), ErrorFragment)) return false;

	const FJointScriptResult ErrorResult = UJointScriptingLibrary::Compile(Manager);
	TestFalse(TEXT("Graph with an error fails"), ErrorResult.bSucceeded);
	TestTrue(TEXT("Compile failure error code"), ErrorResult.ErrorCode == EJointScriptErrorCode::CompileFailed);

	const FGuid ErrorNodeGuid = ErrorFragment->GetCastedNodeInstance()->GetNodeGuid();
	TestTrue(TEXT("Error message points the reporting node"), ErrorResult.Messages.ContainsByPredicate([&ErrorNodeGuid](const FJointScriptMessage& Msg)
	{
		return Msg.Severity == EJointScriptMessageSeverity::Error && Msg.NodeGuid == ErrorNodeGuid;
	}));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingSaveTest, "Joint.Editor.Scripting.SaveJointManager", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptingSaveTest::RunTest(const FString& Parameters)
{
	TestTrue(TEXT("Null manager error code"),
		UJointScriptingLibrary::Save(nullptr).ErrorCode == EJointScriptErrorCode::InvalidInput);

	UJointManager* Manager = JointScriptingTests::CreateTransientJointManager();
	TestTrue(TEXT("Transient manager is not saved"),
		UJointScriptingLibrary::Save(Manager).ErrorCode == EJointScriptErrorCode::InvalidInput);

	return true;
}

namespace JointScriptingTests
{
	TSharedPtr<FJsonObject> ParseJson(const FString& Text)
	{
		TSharedPtr<FJsonObject> Object;
		FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object);
		return Object;
	}

	FString ExpectedNodeId(const FString& ClassName, const UJointEdGraphNode* EdNode)
	{
		return ClassName + TEXT("_") + EdNode->GetCastedNodeInstance()->GetNodeGuid().ToString(EGuidFormats::Digits).ToLower().Left(8);
	}

	TSharedPtr<FJsonObject> FindNode(const TArray<TSharedPtr<FJsonValue>>& Nodes, const FString& Id)
	{
		for (const TSharedPtr<FJsonValue>& Value : Nodes)
		{
			const TSharedPtr<FJsonObject> Node = Value->AsObject();
			if (Node->GetStringField(TEXT("id")) == Id) return Node;

			const TArray<TSharedPtr<FJsonValue>>* Fragments;
			if (Node->TryGetArrayField(TEXT("fragments"), Fragments))
			{
				if (TSharedPtr<FJsonObject> Found = FindNode(*Fragments, Id)) return Found;
			}
		}

		return nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingExportTextTest, "Joint.Editor.Scripting.ExportJointManagerToText", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptingExportTextTest::RunTest(const FString& Parameters)
{
	UJointManager* Manager = JointScriptingTests::CreateTransientJointManager();
	UJointEdGraphNode* FirstNode = UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJN_Foundation::StaticClass(), FVector2D(0, 0));
	UJointEdGraphNode* SecondNode = UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJN_Foundation::StaticClass(), FVector2D(600, 0));

	if (!TestNotNull(TEXT("Base nodes are created"), FirstNode) || !TestNotNull(TEXT("Base nodes are created"), SecondNode)) return false;

	UJointEdGraphNode* FragmentNode = UJointEditorFunctionLibrary::AddFragment(Manager, FirstNode, UJointScriptingTestFragment_Properties::StaticClass());
	UJointScriptingTestFragment_Properties* Fragment = FragmentNode ? FragmentNode->GetCastedNodeInstance<UJointScriptingTestFragment_Properties>() : nullptr;

	if (!TestNotNull(TEXT("Property fragment is created"), Fragment)) return false;

	Fragment->IntValue = 7;
	Fragment->FloatValue = 0.2f;
	Fragment->LocalizedText = FText::ChangeKey(FTextKey(TEXT("TestNamespace")), FTextKey(TEXT("TestKey")), FText::FromString(TEXT("Hello")));
	Fragment->InvariantText = FText::AsCultureInvariant(TEXT("Invariant"));
	Fragment->EnumValue = EJointScriptingTestEnum::Second;
	Fragment->Structs.Add(FJointScriptingTestStruct{1, TEXT("Label")});
	Fragment->Instanced = NewObject<UJointScriptingTestInstancedObject>(Fragment);
	Fragment->Instanced->Value = 3;
	Fragment->Pointer.Node = SecondNode->GetCastedNodeInstance();
	Fragment->VisibleValue = 5;

	UJointEditorFunctionLibrary::ConnectPins(
		FirstNode, UJointEditorFunctionLibrary::GetOutputPin(FirstNode),
		SecondNode, UJointEditorFunctionLibrary::GetInputPin(SecondNode));

	FString Text;
	const FJointScriptResult Result = UJointScriptingLibrary::ExportText(Manager, FJointExportOptions(), Text);

	if (!TestTrue(TEXT("Export succeeds"), Result.bSucceeded)) return false;

	FString TextAgain;
	UJointScriptingLibrary::ExportText(Manager, FJointExportOptions(), TextAgain);
	TestEqual(TEXT("Export is deterministic"), TextAgain, Text);
	TestFalse(TEXT("Canonical text uses LF only"), Text.Contains(TEXT("\r")));

	const TSharedPtr<FJsonObject> Document = JointScriptingTests::ParseJson(Text);

	if (!TestNotNull(TEXT("Exported text is JSON"), Document.Get())) return false;

	TestEqual(TEXT("Format"), Document->GetStringField(TEXT("format")), FString(TEXT("joint-text")));
	TestEqual(TEXT("Asset"), Document->GetStringField(TEXT("asset")), Manager->GetPackage()->GetName());

	const TArray<TSharedPtr<FJsonValue>>& Graphs = Document->GetArrayField(TEXT("graphs"));

	if (!TestEqual(TEXT("One graph"), Graphs.Num(), 1)) return false;

	const TSharedPtr<FJsonObject> RootGraph = Graphs[0]->AsObject();
	TestEqual(TEXT("Root graph id"), RootGraph->GetStringField(TEXT("id")), FString(TEXT("root")));

	const TArray<TSharedPtr<FJsonValue>>& Nodes = RootGraph->GetArrayField(TEXT("nodes"));
	const FString FirstId = JointScriptingTests::ExpectedNodeId(TEXT("JN_Foundation"), FirstNode);
	const FString SecondId = JointScriptingTests::ExpectedNodeId(TEXT("JN_Foundation"), SecondNode);
	const FString FragmentId = JointScriptingTests::ExpectedNodeId(TEXT("JointScriptingTestFragment_Properties"), FragmentNode);

	TestNotNull(TEXT("Manager node is written"), JointScriptingTests::FindNode(Nodes, TEXT("manager")).Get());

	const TSharedPtr<FJsonObject> FirstJson = JointScriptingTests::FindNode(Nodes, FirstId);
	if (!TestNotNull(TEXT("First node is written"), FirstJson.Get())) return false;

	TestEqual(TEXT("Node class"), FirstJson->GetStringField(TEXT("class")), UJN_Foundation::StaticClass()->GetPathName());
	TestEqual(TEXT("Node guid"), FirstJson->GetStringField(TEXT("guid")),
		FirstNode->GetCastedNodeInstance()->GetNodeGuid().ToString(EGuidFormats::DigitsWithHyphens));
	TestEqual(TEXT("Layout x"), FirstJson->GetObjectField(TEXT("layout"))->GetNumberField(TEXT("x")), 0.0);
	TestEqual(TEXT("Second node layout x"), JointScriptingTests::FindNode(Nodes, SecondId)->GetObjectField(TEXT("layout"))->GetNumberField(TEXT("x")), 600.0);

	const TSharedPtr<FJsonObject> FragmentJson = JointScriptingTests::FindNode(Nodes, FragmentId);
	if (!TestNotNull(TEXT("Fragment is written under its parent"), FragmentJson.Get())) return false;

	TestFalse(TEXT("Fragments have no layout"), FragmentJson->HasField(TEXT("layout")));

	const TSharedPtr<FJsonObject> Props = FragmentJson->GetObjectField(TEXT("props"));
	TestEqual(TEXT("Int"), Props->GetNumberField(TEXT("IntValue")), 7.0);
	TestTrue(TEXT("Float uses the shortest text"), Text.Contains(TEXT("\"FloatValue\": 0.2,")));
	TestEqual(TEXT("Enum by name"), Props->GetStringField(TEXT("EnumValue")), FString(TEXT("Second")));

	const TSharedPtr<FJsonObject> LocalizedText = Props->GetObjectField(TEXT("LocalizedText"));
	TestEqual(TEXT("Text source"), LocalizedText->GetStringField(TEXT("$text")), FString(TEXT("Hello")));
	TestEqual(TEXT("Text namespace"), LocalizedText->GetStringField(TEXT("ns")), FString(TEXT("TestNamespace")));
	TestEqual(TEXT("Text key"), LocalizedText->GetStringField(TEXT("key")), FString(TEXT("TestKey")));
	TestTrue(TEXT("Invariant text"), Props->GetObjectField(TEXT("InvariantText"))->GetBoolField(TEXT("invariant")));

	const TArray<TSharedPtr<FJsonValue>>& Structs = Props->GetArrayField(TEXT("Structs"));
	if (TestEqual(TEXT("Struct array"), Structs.Num(), 1))
	{
		TestFalse(TEXT("Struct default field is omitted"), Structs[0]->AsObject()->HasField(TEXT("Number")));
		TestEqual(TEXT("Struct changed field"), Structs[0]->AsObject()->GetStringField(TEXT("Label")), FString(TEXT("Label")));
	}

	const TSharedPtr<FJsonObject> Instanced = Props->GetObjectField(TEXT("Instanced"));
	TestEqual(TEXT("Instanced class"), Instanced->GetStringField(TEXT("$class")), UJointScriptingTestInstancedObject::StaticClass()->GetPathName());
	TestEqual(TEXT("Instanced value"), Instanced->GetNumberField(TEXT("Value")), 3.0);

	TestEqual(TEXT("Node pointer uses the node id"),
		Props->GetObjectField(TEXT("Pointer"))->GetObjectField(TEXT("Node"))->GetStringField(TEXT("$node")), SecondId);

	TestFalse(TEXT("VisibleAnywhere property is not written"), Props->HasField(TEXT("VisibleValue")));

	bool bFoundLink = false;
	for (const TSharedPtr<FJsonValue>& LinkValue : RootGraph->GetArrayField(TEXT("links")))
	{
		const TSharedPtr<FJsonObject> Link = LinkValue->AsObject();
		bFoundLink |= Link->GetStringField(TEXT("from")) == FirstId && Link->GetStringField(TEXT("to")) == SecondId;
	}
	TestTrue(TEXT("Link between the base nodes is written"), bFoundLink);

	FJointExportOptions NoLayout;
	NoLayout.bIncludeLayout = false;
	FString TextWithoutLayout;
	UJointScriptingLibrary::ExportText(Manager, NoLayout, TextWithoutLayout);
	TestFalse(TEXT("Layout can be excluded"), TextWithoutLayout.Contains(TEXT("\"layout\"")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingExportPathTest, "Joint.Editor.Scripting.DefaultFile", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptingExportPathTest::RunTest(const FString& Parameters)
{
	UPackage* Package = CreatePackage(TEXT("/Game/JointScriptingTests/JM_PathTest"));
	UJointManager* Manager = NewObject<UJointManager>(Package, TEXT("JM_PathTest"), RF_Transient);

	const FString Expected = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("JointScripts/Game/JointScriptingTests/JM_PathTest.joint.json"));
	TestEqual(TEXT("Default path mirrors the package path"), FJointTextSync::GetDefaultFile(Manager->GetPackage()->GetName()), Expected);

	Manager->MarkAsGarbage();
	Package->MarkAsGarbage();

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingCatalogPinsTest, "Joint.Editor.Scripting.CatalogDescribesDefaultPins", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptingCatalogPinsTest::RunTest(const FString& Parameters)
{
	auto PinsToString = [](const TArray<TSharedPtr<FJsonValue>>& Pins)
	{
		TArray<FString> Names;
		for (const TSharedPtr<FJsonValue>& Pin : Pins)
		{
			Names.Add(Pin->AsObject()->GetStringField(TEXT("name")) + TEXT(":") + Pin->AsObject()->GetStringField(TEXT("direction")));
		}
		return FString::Join(Names, TEXT(","));
	};

	TestEqual(TEXT("Foundation node pins"), PinsToString(FJointCatalogExporter::DescribeDefaultPins(UJN_Foundation::StaticClass())), FString(TEXT("In:input,Out:output")));
	TestEqual(TEXT("Fragment without pins"), PinsToString(FJointCatalogExporter::DescribeDefaultPins(UJointScriptingTestFragment::StaticClass())), FString());
	TestEqual(TEXT("Repeated pin names get the link index suffix"),
		PinsToString(FJointCatalogExporter::DescribeDefaultPins(UJointScriptingTestFragment_Pins::StaticClass())), FString(TEXT("Option#0:output,Option#1:output")));

	const TSharedRef<FJsonObject> Kinds = FJointCatalogExporter::DescribeNodeKinds();
	TestEqual(TEXT("Manager pins"), PinsToString(Kinds->GetObjectField(TEXT("manager"))->GetArrayField(TEXT("pins"))), FString(TEXT("Start:output")));
	TestEqual(TEXT("Reroute pins"), PinsToString(Kinds->GetObjectField(TEXT("reroute"))->GetArrayField(TEXT("pins"))), FString(TEXT("Input:input,Output:output")));
	TestEqual(TEXT("Connector pins by direction"), PinsToString(Kinds->GetObjectField(TEXT("connector"))->GetArrayField(TEXT("pins"))), FString(TEXT("In:input,Out:output")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingCatalogDetailsTest, "Joint.Editor.Scripting.CatalogDescribesDetails", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The catalog gives the first line of a class or property comment as "description", and the whole comment as "details" when it has more:
 * what a node does while it plays is often written after the first line, and the editor's node description shows all of it.
 */
bool FJointScriptingCatalogDetailsTest::RunTest(const FString& Parameters)
{
	const TSharedRef<FJsonObject> Entry = FJointCatalogExporter::DescribeNodeClass(UJointScriptingTestFragment_Properties::StaticClass());

	TestEqual(TEXT("Class description: the first line"), Entry->GetStringField(TEXT("description")), FString(TEXT("Holds one property of each main encoding of the text format.")));
	FString Details;
	TestTrue(TEXT("Class details"), Entry->TryGetStringField(TEXT("details"), Details));
	TestTrue(TEXT("Class details: the whole comment"), Details.StartsWith(TEXT("Holds one property")) && Details.EndsWith(TEXT("It is pending as soon as it begins.")));

	const TSharedPtr<FJsonObject>* IntValue = nullptr;
	for (const TSharedPtr<FJsonValue>& Property : Entry->GetArrayField(TEXT("properties")))
	{
		if (Property->AsObject()->GetStringField(TEXT("name")) == TEXT("IntValue")) IntValue = &Property->AsObject();
	}
	if (!TestNotNull(TEXT("IntValue in the catalog"), IntValue)) return false;

	TestEqual(TEXT("Property description: the first line"), (*IntValue)->GetStringField(TEXT("description")), FString(TEXT("A whole number.")));
	FString PropertyDetails;
	TestTrue(TEXT("Property details: the whole comment"), (*IntValue)->TryGetStringField(TEXT("details"), PropertyDetails) && PropertyDetails.EndsWith(TEXT("Read when the node begins.")));

	const TSharedRef<FJsonObject> OneLine = FJointCatalogExporter::DescribeNodeClass(UJointScriptingTestFragment_EditableLinks::StaticClass());
	TestFalse(TEXT("No details when the comment is one line"), OneLine->HasField(TEXT("details")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingCatalogViewTest, "Joint.Editor.Scripting.CatalogDescribesView", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The catalog's "view" of a class carries what the Tree style draws from the class defaults, for the graph views outside the engine:
 * the accent as the editor normalizes it, the class name of the row, and the properties of the simple display.
 */
bool FJointScriptingCatalogViewTest::RunTest(const FString& Parameters)
{
	const TSharedRef<FJsonObject> Entry = FJointCatalogExporter::DescribeNodeClass(UJointScriptingTestSimpleDisplayNode::StaticClass());

	const TSharedPtr<FJsonObject>* View = nullptr;
	if (!TestTrue(TEXT("The class has a view"), Entry->TryGetObjectField(TEXT("view"), View))) return false;

	const UJointNodeBase* Default = GetDefault<UJointScriptingTestSimpleDisplayNode>();
	const FColor Accent = JointTreeNodeStyle::GetAccent(Default->EdNodeSetting, Default->EdTreeNodeSetting).ToFColor(true);
	TestEqual(TEXT("Accent: the editor's, as #RRGGBB"), (*View)->GetStringField(TEXT("accent")), FString::Printf(TEXT("#%02X%02X%02X"), Accent.R, Accent.G, Accent.B));
	TestTrue(TEXT("Class name shown"), (*View)->GetBoolField(TEXT("showClassName")));
	TestFalse(TEXT("Not collapsed"), (*View)->GetBoolField(TEXT("collapsed")));
	TestFalse(TEXT("Class name"), (*View)->GetStringField(TEXT("className")).IsEmpty());

	const TArray<TSharedPtr<FJsonValue>>& Display = (*View)->GetArrayField(TEXT("display"));
	if (!TestEqual(TEXT("Every property of the simple display"), Display.Num(), 12)) return false;
	TestEqual(TEXT("In the order of the class"), Display[0]->AsObject()->GetStringField(TEXT("name")), FString(TEXT("Line")));
	TestFalse(TEXT("Not pinned"), Display[0]->AsObject()->GetBoolField(TEXT("pinned")));

	return true;
}

#endif
