//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Tests/JointScriptingTestTypes.h"

#include "EdGraphNode_Comment.h"
#include "Editor.h"
#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointEdGraphSchemaActions.h"
#include "JointEditorFunctionLibrary.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "Dom/JsonObject.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointTextApplier.h"
#include "Editor/Text/JointCatalogExporter.h"
#include "Editor/Text/JointPropertyCodec.h"
#include "Editor/Text/JointTextReader.h"
#include "Editor/TransBuffer.h"
#include "Misc/AutomationTest.h"
#include "Node/Derived/JN_Foundation.h"
#include "ScopedTransaction.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/StrongObjectPtr.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace JointTextApplyTests
{
	/**
	 * Managers live in real (never saved) packages, so the text ids get a package namespace like the managers of the project.
	 */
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

	/**
	 * Apply a document through the public ApplyText. A setup that skips the compile uses the applier directly: the public operations always compile.
	 */
	FJointScriptResult ApplyText(UJointManager* Manager, const FString& Text, const FJointTextApplyOptions& Options, FString& OutPlan)
	{
		FJointScriptResult Result;

		if (Options.bCompile)
		{
			FJointApplyOptions PublicOptions;
			PublicOptions.bDryRun = Options.bDryRun;
			PublicOptions.bAllowAssetMismatch = Options.bAllowAssetMismatch;
			Result = UJointScriptingLibrary::ApplyText(Manager, Text, PublicOptions);
		}
		else
		{
			FJointTextDocument Document;
			TArray<FJointScriptMessage> ReadMessages;

			if (!FJointTextReader::Read(Text, Document, ReadMessages))
			{
				Result = FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("The text is not a valid Joint text document."));
				Result.Messages = MoveTemp(ReadMessages);
			}
			else
			{
				FString Plan;
				Result = FJointTextApplier::Apply(Manager, Document, Options, Plan);
				Result.Plan = Plan;
			}
		}

		OutPlan = Result.Plan;
		return Result;
	}

	FString Export(UJointManager* Manager)
	{
		FString Text;
		UJointScriptingLibrary::ExportText(Manager, FJointExportOptions(), Text);
		return Text;
	}

	TSharedPtr<FJsonObject> ParseJson(const FString& Text)
	{
		TSharedPtr<FJsonObject> Object;
		FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object);
		return Object;
	}

	int32 CountOperations(const FString& Plan, const FString& Operation)
	{
		int32 Count = 0;
		const TSharedPtr<FJsonObject> PlanObject = ParseJson(Plan);
		if (!PlanObject.IsValid()) return 0;

		for (const TSharedPtr<FJsonValue>& Value : PlanObject->GetArrayField(TEXT("operations")))
		{
			if (Value->AsObject()->GetStringField(TEXT("op")) == Operation) ++Count;
		}

		return Count;
	}

	int32 CountGraphNodes(const UJointManager* Manager)
	{
		const UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();
		return Graph ? Graph->Nodes.Num() : 0;
	}

	FString DescribeMessages(const FJointScriptResult& Result)
	{
		FString Description = Result.Message;
		for (const FJointScriptMessage& Message : Result.Messages) Description += TEXT("\n  ") + Message.Message;
		return Description;
	}

	/**
	 * Source graph: two base nodes, a fragment with every main property encoding, a link and a comment.
	 */
	UJointManager* CreateSourceManager(const FString& Name)
	{
		UJointManager* Manager = CreateManager(Name);
		UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();

		UJointEdGraphNode* First = UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJN_Foundation::StaticClass(), FVector2D(0, 0));
		UJointEdGraphNode* Second = UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJN_Foundation::StaticClass(), FVector2D(700, 100));
		UJointEdGraphNode* FragmentNode = UJointEditorFunctionLibrary::AddFragment(Manager, First, UJointScriptingTestFragment_Properties::StaticClass());
		UJointEditorFunctionLibrary::AddFragment(Manager, First, UJointScriptingTestFragment::StaticClass());

		UJointScriptingTestFragment_Properties* Fragment = FragmentNode->GetCastedNodeInstance<UJointScriptingTestFragment_Properties>();
		Fragment->IntValue = 7;
		Fragment->FloatValue = 0.2f;
		Fragment->LocalizedText = FText::ChangeKey(FTextKey(TEXT("TestNamespace")), FTextKey(TEXT("TestKey")), FText::FromString(TEXT("Hello")));
		Fragment->InvariantText = FText::AsCultureInvariant(TEXT("Invariant"));
		Fragment->EnumValue = EJointScriptingTestEnum::Second;
		Fragment->Structs.Add(FJointScriptingTestStruct{3, TEXT("Label")});
		Fragment->Instanced = NewObject<UJointScriptingTestInstancedObject>(Fragment);
		Fragment->Instanced->Value = 3;
		Fragment->Pointer.Node = Second->GetCastedNodeInstance();

		UJointEditorFunctionLibrary::ConnectToRootNode(First, UJointEditorFunctionLibrary::GetInputPin(First));
		UJointEditorFunctionLibrary::ConnectPins(First, UJointEditorFunctionLibrary::GetOutputPin(First), Second, UJointEditorFunctionLibrary::GetInputPin(Second));

		UEdGraphNode_Comment* Comment = FEdGraphSchemaAction_NewNode::SpawnNodeFromTemplate<UEdGraphNode_Comment>(Graph, NewObject<UEdGraphNode_Comment>(), FVector2D(-400, -300), false);
		Comment->NodeComment = TEXT("Greeting");

		return Manager;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyRoundTripTest, "Joint.Editor.Scripting.Apply.RoundTripToEmptyManager", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextApplyRoundTripTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	UJointManager* Source = CreateSourceManager(TEXT("JM_RoundTripSource"));
	UJointManager* Copy = CreateManager(TEXT("JM_RoundTripCopy"));

	const FString SourceText = Export(Source);

	FJointTextApplyOptions Options;
	Options.bAllowAssetMismatch = true;

	FString Plan;
	const FJointScriptResult Result = ApplyText(Copy, SourceText, Options, Plan);
	TestTrue(TEXT("Apply succeeds: ") + DescribeMessages(Result), Result.bSucceeded);

	//The copy must export exactly the same document, except the asset it is for.
	const FString ExpectedText = SourceText.Replace(*Source->GetPackage()->GetName(), *Copy->GetPackage()->GetName());
	const FString CopyText = Export(Copy);
	TestEqual(TEXT("Exported copy equals the source document"), CopyText, ExpectedText);

	if (CopyText != ExpectedText)
	{
		AddInfo(TEXT("Source:\n") + ExpectedText);
		AddInfo(TEXT("Copy:\n") + CopyText);
	}

	//Applying the same document again changes nothing.
	FString SecondPlan;
	const FJointScriptResult SecondResult = ApplyText(Copy, CopyText, FJointTextApplyOptions(), SecondPlan);
	TestTrue(TEXT("Re-apply succeeds"), SecondResult.bSucceeded);
	TestEqual(TEXT("Re-apply has no operation"), CountOperations(SecondPlan, TEXT("create")) + CountOperations(SecondPlan, TEXT("remove")) + CountOperations(SecondPlan, TEXT("update")) + CountOperations(SecondPlan, TEXT("link")) + CountOperations(SecondPlan, TEXT("unlink")), 0);

	//Applying the source's own export to the source changes nothing either.
	FString SourcePlan;
	ApplyText(Source, SourceText, FJointTextApplyOptions(), SourcePlan);
	TestEqual(TEXT("Source re-apply plan is empty"), ParseJson(SourcePlan)->GetArrayField(TEXT("operations")).Num(), 0);

	DestroyManager(Source);
	DestroyManager(Copy);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyAuthoringTest, "Joint.Editor.Scripting.Apply.AuthoredDocument", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextApplyAuthoringTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	UJointManager* Manager = CreateManager(TEXT("JM_Authored"));
	const FString Asset = Manager->GetPackage()->GetName();
	const FString FragmentClass = UJointScriptingTestFragment_Properties::StaticClass()->GetPathName();
	const FString PlainFragmentClass = UJointScriptingTestFragment::StaticClass()->GetPathName();
	const FString FoundationClass = UJN_Foundation::StaticClass()->GetPathName();

	//What an agent writes: author ids, no guids, no layout, a plain string for a text.
	const FString Authored = FString::Printf(TEXT(R"JSON({
		"format": "joint-text", "version": 1, "asset": "%s",
		"graphs": [{
			"id": "root",
			"nodes": [
				{ "id": "manager", "kind": "manager" },
				{ "id": "greet", "class": "%s", "fragments": [
					{ "id": "greet.line", "class": "%s", "props": { "IntValue": 5, "LocalizedText": "Hello there", "Pointer": { "Node": { "$node": "reply" } } } },
					{ "id": "greet.extra", "class": "%s" }
				] },
				{ "id": "reply", "class": "%s" }
			],
			"links": [
				{ "from": "manager", "fromPin": "Start", "to": "greet", "toPin": "In" },
				{ "from": "greet", "fromPin": "Out", "to": "reply", "toPin": "In" }
			]
		}]
	})JSON"), *Asset, *FoundationClass, *FragmentClass, *PlainFragmentClass, *FoundationClass);

	FString Plan;
	const FJointScriptResult Result = ApplyText(Manager, Authored, FJointTextApplyOptions(), Plan);

	if (!TestTrue(TEXT("Apply succeeds: ") + DescribeMessages(Result), Result.bSucceeded)) { DestroyManager(Manager); return false; }

	TestEqual(TEXT("Creates the four nodes"), CountOperations(Plan, TEXT("create")), 4);
	TestEqual(TEXT("Creates the two links"), CountOperations(Plan, TEXT("link")), 2);

	const FString Exported = Export(Manager);
	const TSharedPtr<FJsonObject> Document = ParseJson(Exported);
	const TArray<TSharedPtr<FJsonValue>>& Nodes = Document->GetArrayField(TEXT("graphs"))[0]->AsObject()->GetArrayField(TEXT("nodes"));

	TSharedPtr<FJsonObject> Greet;
	TSharedPtr<FJsonObject> Reply;
	for (const TSharedPtr<FJsonValue>& Value : Nodes)
	{
		if (Value->AsObject()->GetStringField(TEXT("id")) == TEXT("greet")) Greet = Value->AsObject();
		if (Value->AsObject()->GetStringField(TEXT("id")) == TEXT("reply")) Reply = Value->AsObject();
	}

	if (!TestNotNull(TEXT("Author id [greet] is kept"), Greet.Get()) || !TestNotNull(TEXT("Author id [reply] is kept"), Reply.Get())) { DestroyManager(Manager); return false; }

	TestEqual(TEXT("Guid is derived from the asset and the id"), Greet->GetStringField(TEXT("guid")),
		FJointPropertyCodec::MakeDeterministicGuid(Asset + TEXT("|greet")).ToString(EGuidFormats::DigitsWithHyphens));
	TestTrue(TEXT("Nodes without a layout are placed"), Greet->HasField(TEXT("layout")) && Reply->HasField(TEXT("layout")));
	TestTrue(TEXT("The linked node is placed right of its predecessor"),
		Reply->GetObjectField(TEXT("layout"))->GetNumberField(TEXT("x")) > Greet->GetObjectField(TEXT("layout"))->GetNumberField(TEXT("x")));

	const TArray<TSharedPtr<FJsonValue>>& Fragments = Greet->GetArrayField(TEXT("fragments"));
	if (TestEqual(TEXT("Fragments"), Fragments.Num(), 2))
	{
		const TSharedPtr<FJsonObject> Line = Fragments[0]->AsObject();
		TestEqual(TEXT("Fragment order is kept"), Line->GetStringField(TEXT("id")), FString(TEXT("greet.line")));

		const TSharedPtr<FJsonObject> Props = Line->GetObjectField(TEXT("props"));
		TestEqual(TEXT("Int"), Props->GetNumberField(TEXT("IntValue")), 5.0);
		TestEqual(TEXT("Node reference"), Props->GetObjectField(TEXT("Pointer"))->GetObjectField(TEXT("Node"))->GetStringField(TEXT("$node")), FString(TEXT("reply")));

		const TSharedPtr<FJsonObject> Text = Props->GetObjectField(TEXT("LocalizedText"));
		TestEqual(TEXT("Text source"), Text->GetStringField(TEXT("$text")), FString(TEXT("Hello there")));
		TestEqual(TEXT("New text gets the deterministic key"), Text->GetStringField(TEXT("key")),
			FJointPropertyCodec::MakeDeterministicGuid(Asset + TEXT("|greet.line|LocalizedText")).ToString(EGuidFormats::Digits));

		//Tools outside the engine derive the same key (joint_text.py deterministic_guid_digits; Joint DSL writes it into the source).
		TestEqual(TEXT("The derived key is the one of the tools"),
			FJointPropertyCodec::MakeDeterministicGuid(TEXT("/Game/JointScriptingTests/JM_Keys|greet.line|LocalizedText")).ToString(EGuidFormats::Digits),
			FString(TEXT("01725E1732F8C71ADE9AD404561DAFF2")));
	}

	//Change the source only: the existing key must stay.
	FString Edited = Exported.Replace(TEXT("\"$text\": \"Hello there\""), TEXT("\"$text\": \"Hi!\""));
	const FString KeyBefore = Fragments[0]->AsObject()->GetObjectField(TEXT("props"))->GetObjectField(TEXT("LocalizedText"))->GetStringField(TEXT("key"));

	//Remove the second fragment and reorder nothing else.
	const TSharedPtr<FJsonObject> EditedDocument = ParseJson(Edited);
	TArray<TSharedPtr<FJsonValue>> EditedNodes = EditedDocument->GetArrayField(TEXT("graphs"))[0]->AsObject()->GetArrayField(TEXT("nodes"));
	for (const TSharedPtr<FJsonValue>& Value : EditedNodes)
	{
		if (Value->AsObject()->GetStringField(TEXT("id")) != TEXT("greet")) continue;
		TArray<TSharedPtr<FJsonValue>> EditedFragments = Value->AsObject()->GetArrayField(TEXT("fragments"));
		EditedFragments.RemoveAt(1);

		//Drop the key too: the property's current key must be kept when only the source changes.
		EditedFragments[0]->AsObject()->GetObjectField(TEXT("props"))->GetObjectField(TEXT("LocalizedText"))->RemoveField(TEXT("key"));
		Value->AsObject()->SetArrayField(TEXT("fragments"), EditedFragments);
	}

	FString EditedText;
	FJsonSerializer::Serialize(EditedDocument.ToSharedRef(), TJsonWriterFactory<>::Create(&EditedText));

	FString EditPlan;
	const FJointScriptResult EditResult = ApplyText(Manager, EditedText, FJointTextApplyOptions(), EditPlan);
	TestTrue(TEXT("Edit apply succeeds: ") + DescribeMessages(EditResult), EditResult.bSucceeded);
	TestEqual(TEXT("Removes the fragment"), CountOperations(EditPlan, TEXT("remove")), 1);

	const TSharedPtr<FJsonObject> AfterEdit = ParseJson(Export(Manager));
	for (const TSharedPtr<FJsonValue>& Value : AfterEdit->GetArrayField(TEXT("graphs"))[0]->AsObject()->GetArrayField(TEXT("nodes")))
	{
		if (Value->AsObject()->GetStringField(TEXT("id")) != TEXT("greet")) continue;

		const TArray<TSharedPtr<FJsonValue>>& AfterFragments = Value->AsObject()->GetArrayField(TEXT("fragments"));
		TestEqual(TEXT("One fragment left"), AfterFragments.Num(), 1);

		const TSharedPtr<FJsonObject> Text = AfterFragments[0]->AsObject()->GetObjectField(TEXT("props"))->GetObjectField(TEXT("LocalizedText"));
		TestEqual(TEXT("Changed source"), Text->GetStringField(TEXT("$text")), FString(TEXT("Hi!")));
		TestEqual(TEXT("Key stays when only the source changes"), Text->GetStringField(TEXT("key")), KeyBefore);
	}

	//Writing the key the text has, without its namespace, keeps the namespace.
	const auto ApplyLineText = [&](const FString& TextJson) -> TSharedPtr<FJsonObject>
	{
		const FString Current = Export(Manager);
		const TSharedPtr<FJsonObject> Changed = ParseJson(Current);
		for (const TSharedPtr<FJsonValue>& Value : Changed->GetArrayField(TEXT("graphs"))[0]->AsObject()->GetArrayField(TEXT("nodes")))
		{
			if (Value->AsObject()->GetStringField(TEXT("id")) != TEXT("greet")) continue;
			Value->AsObject()->GetArrayField(TEXT("fragments"))[0]->AsObject()->GetObjectField(TEXT("props"))->SetObjectField(TEXT("LocalizedText"), ParseJson(TextJson));
		}

		FString ChangedText;
		FJsonSerializer::Serialize(Changed.ToSharedRef(), TJsonWriterFactory<>::Create(&ChangedText));

		FString ChangedPlan;
		const FJointScriptResult ChangedResult = ApplyText(Manager, ChangedText, FJointTextApplyOptions(), ChangedPlan);
		TestTrue(TEXT("Apply succeeds: ") + DescribeMessages(ChangedResult), ChangedResult.bSucceeded);

		const TSharedPtr<FJsonObject> After = ParseJson(Export(Manager));
		for (const TSharedPtr<FJsonValue>& Value : After->GetArrayField(TEXT("graphs"))[0]->AsObject()->GetArrayField(TEXT("nodes")))
		{
			if (Value->AsObject()->GetStringField(TEXT("id")) != TEXT("greet")) continue;
			return Value->AsObject()->GetArrayField(TEXT("fragments"))[0]->AsObject()->GetObjectField(TEXT("props"))->GetObjectField(TEXT("LocalizedText"));
		}
		return nullptr;
	};

	const TSharedPtr<FJsonObject> WithNamespace = ApplyLineText(FString::Printf(TEXT("{ \"$text\": \"Hi!\", \"ns\": \"Dialogue\", \"key\": \"%s\" }"), *KeyBefore));
	if (TestNotNull(TEXT("The text with a namespace"), WithNamespace.Get()))
	{
		TestEqual(TEXT("The namespace of the document"), WithNamespace->GetStringField(TEXT("ns")), FString(TEXT("Dialogue")));
	}

	const TSharedPtr<FJsonObject> KeyOnly = ApplyLineText(FString::Printf(TEXT("{ \"$text\": \"Hi!\", \"key\": \"%s\" }"), *KeyBefore));
	if (TestNotNull(TEXT("The text with its key only"), KeyOnly.Get()))
	{
		FString Namespace;
		KeyOnly->TryGetStringField(TEXT("ns"), Namespace);
		TestEqual(TEXT("Its key without a namespace keeps the namespace"), Namespace, FString(TEXT("Dialogue")));
		TestEqual(TEXT("And the key"), KeyOnly->GetStringField(TEXT("key")), KeyBefore);
	}

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplySpecialNodesTest, "Joint.Editor.Scripting.Apply.SpecialNodes", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextApplySpecialNodesTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	UJointManager* Manager = CreateManager(TEXT("JM_SpecialNodes"));

	const FString Authored = FString::Printf(TEXT(R"JSON({
		"format": "joint-text", "version": 1, "asset": "%s",
		"graphs": [{ "id": "root", "nodes": [
			{ "id": "manager", "kind": "manager" },
			{ "id": "note", "kind": "comment", "comment": "Section", "layout": { "x": -500, "y": -500, "w": 600, "h": 300 } },
			{ "id": "hop", "kind": "reroute", "layout": { "x": 300, "y": 0 } },
			{ "id": "gate", "kind": "connector", "layout": { "x": 600, "y": 0 } }
		] }]
	})JSON"), *Manager->GetPackage()->GetName());

	FString Plan;
	const FJointScriptResult Result = ApplyText(Manager, Authored, FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Apply succeeds: ") + DescribeMessages(Result), Result.bSucceeded);
	TestEqual(TEXT("Creates the three nodes"), CountOperations(Plan, TEXT("create")), 3);

	const FString Exported = Export(Manager);
	TestTrue(TEXT("Comment keeps its id and text"), Exported.Contains(TEXT("\"id\": \"note\"")) && Exported.Contains(TEXT("\"comment\": \"Section\"")));
	TestTrue(TEXT("Reroute keeps its id"), Exported.Contains(TEXT("\"id\": \"hop\"")));
	TestTrue(TEXT("Connector keeps its id"), Exported.Contains(TEXT("\"id\": \"gate\"")));

	FString SecondPlan;
	ApplyText(Manager, Exported, FJointTextApplyOptions(), SecondPlan);
	TestEqual(TEXT("Re-applying the export plans nothing"), ParseJson(SecondPlan)->GetArrayField(TEXT("operations")).Num(), 0);

	//Removing them from the text removes them from the graph.
	FString RemovePlan;
	const FString OnlyManager = FString::Printf(TEXT(R"JSON({ "format": "joint-text", "version": 1, "asset": "%s", "graphs": [{ "id": "root", "nodes": [ { "id": "manager", "kind": "manager" } ] }] })JSON"), *Manager->GetPackage()->GetName());
	const FJointScriptResult RemoveResult = ApplyText(Manager, OnlyManager, FJointTextApplyOptions(), RemovePlan);
	TestTrue(TEXT("Remove apply succeeds: ") + DescribeMessages(RemoveResult), RemoveResult.bSucceeded);
	TestEqual(TEXT("Removes the three nodes"), CountOperations(RemovePlan, TEXT("remove")), 3);
	TestEqual(TEXT("Only the manager node is left"), CountGraphNodes(Manager), 1);

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyFailureTest, "Joint.Editor.Scripting.Apply.FailuresChangeNothing", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextApplyFailureTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	UJointManager* Manager = CreateManager(TEXT("JM_Failures"));
	const FString Asset = Manager->GetPackage()->GetName();
	const FString FoundationClass = UJN_Foundation::StaticClass()->GetPathName();
	const int32 InitialNodeCount = CountGraphNodes(Manager);

	auto MakeDocument = [&Asset](const FString& Nodes)
	{
		return FString::Printf(TEXT(R"JSON({ "format": "joint-text", "version": 1, "asset": "%s", "graphs": [{ "id": "root", "nodes": [ { "id": "manager", "kind": "manager" }, %s ] }] })JSON"), *Asset, *Nodes);
	};

	FString Plan;

	//Errors found before the execution: nothing is touched.
	FJointScriptResult Result = ApplyText(Manager,
		MakeDocument(TEXT(R"({ "id": "a", "class": "/Script/Joint.NoSuchNode" })")), FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Unknown class is an invalid text"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);

	Result = ApplyText(Manager,
		MakeDocument(TEXT(R"({ "id": "a", "kind": "composite", "graph": "root" })")), FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Creating a composite is reported as unsupported"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);

	Result = ApplyText(Manager,
		MakeDocument(TEXT(R"({ "id": "a", "clas": "typo" })")), FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Unknown field is an invalid text"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);

	//Value and attachment errors are found by the validation, before the manager is touched.
	Result = ApplyText(Manager,
		MakeDocument(FString::Printf(TEXT(R"({ "id": "a", "class": "%s", "props": { "NoSuchProperty": 1 } })"), *FoundationClass)), FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Unknown property is an invalid text"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);
	TestEqual(TEXT("Invalid text leaves no node behind"), CountGraphNodes(Manager), InitialNodeCount);

	Result = ApplyText(Manager,
		MakeDocument(FString::Printf(TEXT(R"({ "id": "a", "class": "%s", "fragments": [ { "id": "a.f", "class": "%s" } ] })"),
			*FoundationClass, *UJointScriptingTestFragment_RejectParent::StaticClass()->GetPathName())), FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Attachment rule violation is an invalid text"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);
	TestEqual(TEXT("Invalid text leaves no node behind"), CountGraphNodes(Manager), InitialNodeCount);

	//Errors found during the execution (here, a pin that does not exist): the apply is undone.
	Result = ApplyText(Manager,
		FString::Printf(TEXT(R"JSON({ "format": "joint-text", "version": 1, "asset": "%s", "graphs": [{ "id": "root",
			"nodes": [ { "id": "manager", "kind": "manager" }, { "id": "a", "class": "%s" } ],
			"links": [ { "from": "manager", "fromPin": "Start", "to": "a", "toPin": "NoSuchPin" } ] }] })JSON"), *Asset, *FoundationClass),
		FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Missing pin fails the apply"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::ApplyFailed);
	TestEqual(TEXT("Failed apply is undone"), CountGraphNodes(Manager), InitialNodeCount);

	//Dry run plans without changing anything.
	FJointTextApplyOptions DryRun;
	DryRun.bDryRun = true;
	Result = ApplyText(Manager,
		MakeDocument(FString::Printf(TEXT(R"({ "id": "a", "class": "%s" })"), *FoundationClass)), DryRun, Plan);
	TestTrue(TEXT("Dry run succeeds"), Result.bSucceeded);
	TestEqual(TEXT("Dry run plans the creation"), CountOperations(Plan, TEXT("create")), 1);
	TestEqual(TEXT("Dry run changes nothing"), CountGraphNodes(Manager), InitialNodeCount);

	//A document for another asset is refused unless allowed.
	Result = ApplyText(Manager,
		MakeDocument(TEXT("{ \"id\": \"x\", \"kind\": \"comment\" }")).Replace(*Asset, TEXT("/Game/Other/JM_Other")), FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Asset mismatch is refused"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);

	const FString CompileErrorDocument = MakeDocument(FString::Printf(TEXT(R"({ "id": "a", "class": "%s", "fragments": [ { "id": "broken", "class": "%s" } ] })"),
		*FoundationClass, *UJointScriptingTestFragment_CompileError::StaticClass()->GetPathName()));
	Manager->GetPackage()->SetDirtyFlag(false);
	const FString InitialText = Export(Manager);
	Result = ApplyText(Manager, CompileErrorDocument, FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Compile error fails the apply"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::CompileFailed);
	TestEqual(TEXT("Compile failure restores the graph"), Export(Manager), InitialText);
	TestFalse(TEXT("Compile failure restores package dirty state"), Manager->GetPackage()->IsDirty());

	FJointTextApplyOptions SkipCompile;
	SkipCompile.bCompile = false;
	Result = ApplyText(Manager, CompileErrorDocument, SkipCompile, Plan);
	TestTrue(TEXT("Compiler failures do not block apply when compile is disabled"), Result.bSucceeded);
	Result = ApplyText(Manager, Export(Manager), FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("A matching document still reports a requested compile failure"),
		!Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::CompileFailed);

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyCompileValidationTest, "Joint.Editor.Scripting.Apply.CompileValidationPreservesHistory", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextApplyCompileValidationTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	if (!TestTrue(TEXT("The editor has no active transaction"), GEditor && !GEditor->IsTransactionActive())) return false;

	const TStrongObjectPtr<UTransactor> EditorTransactor(GEditor->Trans);
	TGuardValue<decltype(GEditor->Trans)> RestoreTransactor(GEditor->Trans, GEditor->Trans);
	UTransBuffer* TestTransactor = NewObject<UTransBuffer>();
	TestTransactor->Initialize(1024 * 1024);
	GEditor->Trans = TestTransactor;

	UJointManager* Manager = CreateManager(TEXT("JM_CompileValidation"));
	const FString InitialText = Export(Manager);
	Manager->GetPackage()->SetDirtyFlag(false);

	UJointScriptingTestInstancedObject* History = NewObject<UJointScriptingTestInstancedObject>(GetTransientPackage(), NAME_None, RF_Transactional);
	History->Value = 0;
	{
		const FScopedTransaction Transaction(INVTEXT("First unrelated edit"));
		History->Modify();
		History->Value = 1;
	}
	{
		const FScopedTransaction Transaction(INVTEXT("Second unrelated edit"));
		History->Modify();
		History->Value = 2;
	}
	TestTrue(TEXT("An unrelated edit can be undone"), GEditor->UndoTransaction());
	const FGuid UndoId = TestTransactor->GetUndoContext().TransactionId;
	const FGuid RedoId = TestTransactor->GetRedoContext().TransactionId;
	TestTrue(TEXT("Both history entries exist"), UndoId.IsValid() && RedoId.IsValid());

	FString Plan;
	auto Validate = [this, Manager, &Plan](const FString& Text)
	{
		FJointTextDocument Document;
		TArray<FJointScriptMessage> ParseMessages;
		TestTrue(TEXT("Validation document parses"), FJointTextReader::Read(Text, Document, ParseMessages));
		return FJointTextApplier::Apply(Manager, Document, FJointTextApplyOptions(), Plan, true);
	};

	const FJointScriptResult MatchingResult = Validate(InitialText);
	TestTrue(TEXT("Compile validation succeeds on a matching document: ") + DescribeMessages(MatchingResult), MatchingResult.bSucceeded);
	TestEqual(TEXT("Matching document has no planned operations"), ParseJson(Plan)->GetArrayField(TEXT("operations")).Num(), 0);
	TestFalse(TEXT("Matching validation preserves a clean package"), Manager->GetPackage()->IsDirty());

	const FString BrokenText = FString::Printf(TEXT(R"JSON({ "format": "joint-text", "version": 1, "asset": "%s", "graphs": [{ "id": "root", "nodes": [
		{ "id": "manager", "kind": "manager" }, { "id": "line", "class": "%s", "fragments": [{ "id": "line.broken", "class": "%s" }] }
	] }] })JSON"), *Manager->GetPackage()->GetName(), *UJN_Foundation::StaticClass()->GetPathName(), *UJointScriptingTestFragment_CompileError::StaticClass()->GetPathName());
	const FJointScriptResult ChangedResult = Validate(BrokenText);
	TestTrue(TEXT("Validation compiles the proposed graph"), ChangedResult.ErrorCode == EJointScriptErrorCode::CompileFailed);
	TestEqual(TEXT("Validation restores the original graph"), Export(Manager), InitialText);
	TestFalse(TEXT("Validation restores a clean package after changes"), Manager->GetPackage()->IsDirty());

	TestTrue(TEXT("Validation restores the editor transactor"), GEditor->Trans == TestTransactor);
	TestTrue(TEXT("Validation preserves the unrelated undo entry"), TestTransactor->GetUndoContext().TransactionId == UndoId);
	TestTrue(TEXT("Validation preserves the unrelated redo entry"), TestTransactor->GetRedoContext().TransactionId == RedoId);
	TestEqual(TEXT("Validation leaves the unrelated edit in place"), History->Value, 1);
	TestTrue(TEXT("Redo still replays the second unrelated edit"), GEditor->RedoTransaction());
	TestEqual(TEXT("Redo restores the unrelated value"), History->Value, 2);

	FJointTextApplyOptions SkipCompile;
	SkipCompile.bCompile = false;
	const FJointScriptResult BrokenApply = ApplyText(Manager, BrokenText, SkipCompile, Plan);
	TestTrue(TEXT("Set up an unchanged graph with a compile error"), BrokenApply.bSucceeded);
	const FString BrokenExport = Export(Manager);
	const FJointScriptResult BrokenMatchingResult = Validate(BrokenExport);
	TestTrue(TEXT("Validation also compiles an unchanged graph"), BrokenMatchingResult.ErrorCode == EJointScriptErrorCode::CompileFailed);
	TestEqual(TEXT("The unchanged graph still exports as before"), Export(Manager), BrokenExport);

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyFragmentPinsTest, "Joint.Editor.Scripting.Apply.FragmentPins", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The branch fragment supports text authoring: its pins are in the catalog,
 * links to its pins fill its connection properties, they are not written as props, and a fragment without links reports a compile warning.
 */
bool FJointTextApplyFragmentPinsTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	FString PinNames;
	for (const TSharedPtr<FJsonValue>& Pin : FJointCatalogExporter::DescribeDefaultPins(UJointScriptingTestFragment_Branch::StaticClass()))
	{
		PinNames += Pin->AsObject()->GetStringField(TEXT("name")) + TEXT(",");
	}
	TestEqual(TEXT("Catalog pins of the template"), PinNames, FString(TEXT("Pass,Fail,")));

	UJointManager* Manager = CreateManager(TEXT("JM_GuideTemplate"));
	const FString Foundation = UJN_Foundation::StaticClass()->GetPathName();
	const FString Branch = UJointScriptingTestFragment_Branch::StaticClass()->GetPathName();

	const FString Authored = FString::Printf(TEXT(R"JSON({
		"format": "joint-text", "version": 1, "asset": "%s",
		"graphs": [{
			"id": "root",
			"nodes": [
				{ "id": "manager", "kind": "manager" },
				{ "id": "roll", "class": "%s", "fragments": [ { "id": "roll.branch", "class": "%s", "props": { "PassChance": 0.25 } } ] },
				{ "id": "lucky", "class": "%s" },
				{ "id": "unlucky", "class": "%s" },
				{ "id": "lonely", "class": "%s", "fragments": [ { "id": "lonely.branch", "class": "%s" } ] }
			],
			"links": [
				{ "from": "manager", "fromPin": "Start", "to": "roll", "toPin": "In" },
				{ "from": "roll.branch", "fromPin": "Pass", "to": "lucky", "toPin": "In" },
				{ "from": "roll.branch", "fromPin": "Fail", "to": "unlucky", "toPin": "In" }
			]
		}]
	})JSON"), *Manager->GetPackage()->GetName(), *Foundation, *Branch, *Foundation, *Foundation, *Foundation, *Branch);

	FString Plan;
	const FJointScriptResult Result = ApplyText(Manager, Authored, FJointTextApplyOptions(), Plan);

	//The lonely branch has nothing linked, so the compile reports its warning. Warnings don't fail the apply.
	if (!TestTrue(TEXT("Apply succeeds: ") + DescribeMessages(Result), Result.bSucceeded)) { DestroyManager(Manager); return false; }

	TestTrue(TEXT("Compile warning of the template"), Result.Messages.ContainsByPredicate([](const FJointScriptMessage& Message)
	{
		return Message.Severity == EJointScriptMessageSeverity::Warning && Message.Message.Contains(TEXT("nothing is linked to Pass or Fail"));
	}));

	UJointScriptingTestFragment_Branch* RollBranch = nullptr;
	for (UJointNodeBase* Node : Manager->Nodes)
	{
		for (UJointNodeBase* SubNode : Node ? Node->SubNodes : TArray<TObjectPtr<UJointNodeBase>>())
		{
			UJointScriptingTestFragment_Branch* Candidate = Cast<UJointScriptingTestFragment_Branch>(SubNode);
			if (Candidate && Candidate->PassChance == 0.25f) RollBranch = Candidate;
		}
	}

	if (TestNotNull(TEXT("Branch fragment"), RollBranch))
	{
		TestEqual(TEXT("Pass link fills PassNodes"), RollBranch->PassNodes.Nodes.Num(), 1);
		TestEqual(TEXT("Fail link fills FailNodes"), RollBranch->FailNodes.Nodes.Num(), 1);
		TestTrue(TEXT("Pass and Fail lead to different nodes"),
			RollBranch->PassNodes.Nodes.Num() == 1 && RollBranch->FailNodes.Nodes.Num() == 1 && RollBranch->PassNodes.Nodes[0] != RollBranch->FailNodes.Nodes[0]);
	}

	const FString Exported = Export(Manager);
	TestFalse(TEXT("Connection properties are not written as props"), Exported.Contains(TEXT("PassNodes")) || Exported.Contains(TEXT("FailNodes")));
	TestTrue(TEXT("Links name the fragment pins"), Exported.Contains(TEXT("\"fromPin\": \"Pass\"")) && Exported.Contains(TEXT("\"fromPin\": \"Fail\"")));

	FJointTextApplyOptions DryRun;
	DryRun.bDryRun = true;
	FString SecondPlan;
	ApplyText(Manager, Exported, DryRun, SecondPlan);
	TestEqual(TEXT("Applying the export again plans nothing"), CountOperations(SecondPlan, TEXT("update")) + CountOperations(SecondPlan, TEXT("link"))
		+ CountOperations(SecondPlan, TEXT("unlink")) + CountOperations(SecondPlan, TEXT("create")), 0);

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyHierarchyRulesTest, "Joint.Editor.Scripting.Apply.HierarchyAttachRules", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Attachment rules that look up the fragment's own parent hierarchy are judged on the structure of the document.
 */
bool FJointTextApplyHierarchyRulesTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	const FString Foundation = UJN_Foundation::StaticClass()->GetPathName();
	const FString Marker = UJointScriptingTestFragment::StaticClass()->GetPathName();
	const FString Requires = UJointScriptingTestFragment_RequiresAncestor::StaticClass()->GetPathName();

	UJointManager* Manager = CreateManager(TEXT("JM_HierarchyRules"));
	const FString Asset = Manager->GetPackage()->GetName();

	const FString Allowed = FString::Printf(TEXT(R"JSON({ "format": "joint-text", "version": 1, "asset": "%s", "graphs": [{ "id": "root", "nodes": [
		{ "id": "manager", "kind": "manager" },
		{ "id": "a", "class": "%s", "fragments": [ { "id": "a.marker", "class": "%s", "fragments": [ { "id": "a.requires", "class": "%s" } ] } ] } ] }] })JSON"),
		*Asset, *Foundation, *Marker, *Requires);

	FString Plan;
	const FJointScriptResult AllowedResult = ApplyText(Manager, Allowed, FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("A fragment whose required ancestor is in the document is created: ") + DescribeMessages(AllowedResult), AllowedResult.bSucceeded);
	TestEqual(TEXT("Creates the node and its two fragments"), CountOperations(Plan, TEXT("create")), 3);

	FJointTextApplyOptions DryRun;
	DryRun.bDryRun = true;
	FString SecondPlan;
	TestTrue(TEXT("The applied document validates against the asset"), ApplyText(Manager, Export(Manager), DryRun, SecondPlan).bSucceeded);

	UJointManager* Other = CreateManager(TEXT("JM_HierarchyRulesDenied"));
	const FString Denied = FString::Printf(TEXT(R"JSON({ "format": "joint-text", "version": 1, "asset": "%s", "graphs": [{ "id": "root", "nodes": [
		{ "id": "manager", "kind": "manager" },
		{ "id": "b", "class": "%s", "fragments": [ { "id": "b.requires", "class": "%s" } ] } ] }] })JSON"),
		*Other->GetPackage()->GetName(), *Foundation, *Requires);

	FString DeniedPlan;
	const FJointScriptResult DeniedResult = ApplyText(Other, Denied, FJointTextApplyOptions(), DeniedPlan);
	TestFalse(TEXT("Without the ancestor, the rule still refuses"), DeniedResult.bSucceeded);
	TestEqual(TEXT("Nothing was created"), CountGraphNodes(Other), 1);

	DestroyManager(Manager);
	DestroyManager(Other);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyDefaultValuesTest, "Joint.Editor.Scripting.Apply.WrittenDefaultValues", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextApplyDefaultValuesTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	UJointManager* Manager = CreateManager(TEXT("JM_DefaultValues"));
	const FString Asset = Manager->GetPackage()->GetName();
	const FString FragmentClass = UJointScriptingTestFragment_Properties::StaticClass()->GetPathName();
	const FString FoundationClass = UJN_Foundation::StaticClass()->GetPathName();

	auto MakeDocument = [&](const FString& Props)
	{
		return FString::Printf(TEXT(R"JSON({
			"format": "joint-text", "version": 1, "asset": "%s",
			"graphs": [{ "id": "root", "nodes": [
				{ "id": "manager", "kind": "manager" },
				{ "id": "greet", "class": "%s", "fragments": [ { "id": "greet.line", "class": "%s", "props": %s } ] }
			] }]
		})JSON"), *Asset, *FoundationClass, *FragmentClass, *Props);
	};

	FString Plan;
	const FJointScriptResult Result = ApplyText(Manager, MakeDocument(TEXT(R"({ "IntValue": 5 })")), FJointTextApplyOptions(), Plan);
	if (!TestTrue(TEXT("Apply succeeds: ") + DescribeMessages(Result), Result.bSucceeded)) { DestroyManager(Manager); return false; }

	FJointTextApplyOptions DryRun;
	DryRun.bDryRun = true;

	//An explicitly written class default is equivalent to an omitted property.
	ApplyText(Manager, MakeDocument(TEXT(R"({ "IntValue": 5, "FloatValue": 0, "EnumValue": "First" })")), DryRun, Plan);
	TestEqual(TEXT("Written class defaults change nothing"), CountOperations(Plan, TEXT("update")), 0);

	ApplyText(Manager, MakeDocument(TEXT(R"({ "IntValue": 5, "FloatValue": 0.5 })")), DryRun, Plan);
	TestEqual(TEXT("Another value is an update"), CountOperations(Plan, TEXT("update")), 1);

	ApplyText(Manager, MakeDocument(TEXT(R"({ "IntValue": 0 })")), DryRun, Plan);
	TestEqual(TEXT("Going back to the default value is an update"), CountOperations(Plan, TEXT("update")), 1);

	const FString BeforeInvalidValues = Export(Manager);
	const FJointScriptResult InvalidValues = ApplyText(Manager,
		MakeDocument(TEXT(R"({ "FloatValue": "garbage", "ByteValue": 256, "LargeValue": "9223372036854775808", "IntValue": 2147483648 })")),
		FJointTextApplyOptions(), Plan);
	TestFalse(TEXT("Invalid numeric properties fail validation"), InvalidValues.bSucceeded);
	TestEqual(TEXT("Each invalid numeric property is diagnosed"), InvalidValues.CountMessages(EJointScriptMessageSeverity::Error), 4);
	TestEqual(TEXT("Rejected numbers leave the asset unchanged"), Export(Manager), BeforeInvalidValues);

	const FJointScriptResult ValidValues = ApplyText(Manager,
		MakeDocument(TEXT(R"({ "FloatValue": 0.125, "ByteValue": 255, "LargeValue": "-9223372036854775808" })")),
		FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Numeric boundary values are accepted: ") + DescribeMessages(ValidValues), ValidValues.bSucceeded);
	TestTrue(TEXT("Large integers round-trip exactly"), Export(Manager).Contains(TEXT("-9223372036854775808")));

	DestroyManager(Manager);
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyLinkIntegrityTest, "Joint.Editor.Scripting.Apply.LinkIntegrity", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextApplyLinkIntegrityTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	UJointManager* Manager = CreateManager(TEXT("JM_LinkIntegrity"));
	const FString InitialText = Export(Manager);
	const FString Asset = Manager->GetPackage()->GetName();
	const FString NodeClass = UJN_Foundation::StaticClass()->GetPathName();
	auto MakeDocument = [&](const TCHAR* Links)
	{
		return FString::Printf(TEXT(R"JSON({ "format": "joint-text", "version": 1, "asset": "%s", "graphs": [{ "id": "root",
			"nodes": [{ "id": "manager", "kind": "manager" }, { "id": "a|start", "class": "%s" }, { "id": "b", "class": "%s" }],
			"links": [%s] }] })JSON"), *Asset, *NodeClass, *NodeClass, Links);
	};

	FString Plan;
	const FJointScriptResult FanOut = ApplyText(Manager,
		MakeDocument(TEXT(R"({ "from": "manager", "fromPin": "Start", "to": "a|start", "toPin": "In" },
			{ "from": "manager", "fromPin": "Start", "to": "b", "toPin": "In" })")), FJointTextApplyOptions(), Plan);
	TestFalse(TEXT("Schema-rejected fan-out cannot partially apply"), FanOut.bSucceeded);
	TestEqual(TEXT("A failed link transaction restores the graph"), Export(Manager), InitialText);

	const FJointScriptResult SingleLink = ApplyText(Manager,
		MakeDocument(TEXT(R"({ "from": "manager", "fromPin": "Start", "to": "a|start", "toPin": "In" })")),
		FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("A link whose node id contains a pipe applies: ") + DescribeMessages(SingleLink), SingleLink.bSucceeded);
	const TSharedPtr<FJsonObject> Document = ParseJson(Export(Manager));
	const auto& Links = Document->GetArrayField(TEXT("graphs"))[0]->AsObject()->GetArrayField(TEXT("links"));
	if (TestEqual(TEXT("Exactly one link is preserved"), Links.Num(), 1))
	{
		TestEqual(TEXT("The complete target id is exported"), Links[0]->AsObject()->GetStringField(TEXT("to")), FString(TEXT("a|start")));
	}

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyReferenceReplacementTest, "Joint.Editor.Scripting.Apply.ReferenceReplacement", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextApplyReferenceReplacementTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	UJointManager* Manager = CreateManager(TEXT("JM_ReferenceReplacement"));
	const FString Asset = Manager->GetPackage()->GetName();
	const FString Foundation = UJN_Foundation::StaticClass()->GetPathName();
	const FString HolderClass = UJointScriptingTestFragment_Properties::StaticClass()->GetPathName();
	auto MakeDocument = [&](const UClass* TargetClass)
	{
		return FString::Printf(TEXT(R"JSON({ "format": "joint-text", "version": 1, "asset": "%s", "graphs": [{ "id": "root",
			"nodes": [{ "id": "manager", "kind": "manager" }, { "id": "a", "class": "%s", "fragments": [
				{ "id": "holder", "class": "%s", "props": { "Pointer": { "Node": { "$node": "target" } } } },
				{ "id": "target", "class": "%s" }
			] }] }] })JSON"), *Asset, *Foundation, *HolderClass, *TargetClass->GetPathName());
	};

	FString Plan;
	FJointTextApplyOptions Options;
	Options.bCompile = false;
	const FJointScriptResult Initial = ApplyText(Manager,
		MakeDocument(UJointScriptingTestFragment::StaticClass()), Options, Plan);
	TestTrue(TEXT("Initial node reference applies: ") + DescribeMessages(Initial), Initial.bSucceeded);

	UJointScriptingTestFragment_Properties* Holder = nullptr;
	for (UJointNodeBase* Node : Manager->Nodes)
	{
		if (!Node) continue;
		for (UJointNodeBase* Fragment : Node->SubNodes)
		{
			if (auto* Candidate = Cast<UJointScriptingTestFragment_Properties>(Fragment)) Holder = Candidate;
		}
	}
	const UJointNodeBase* InitialTarget = Holder ? Holder->Pointer.Node.Get() : nullptr;
	TestNotNull(TEXT("Initial node target is resolved"), InitialTarget);

	const FJointScriptResult Replacement = ApplyText(Manager,
		MakeDocument(UJointScriptingTestFragment_DedicatedEd::StaticClass()), Options, Plan);
	TestTrue(TEXT("Class replacement applies: ") + DescribeMessages(Replacement), Replacement.bSucceeded);
	const UJointNodeBase* NewTarget = Holder ? Holder->Pointer.Node.Get() : nullptr;
	TestTrue(TEXT("The unchanged reference now resolves to the new instance"),
		NewTarget && NewTarget != InitialTarget && NewTarget->IsA<UJointScriptingTestFragment_DedicatedEd>());

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyClassDefaultOnlyTest, "Joint.Editor.Scripting.Apply.ClassDefaultOnlyProperties", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Properties edited on the class only (EditDefaultsOnly, Blueprint variables that are not Instance Editable) are not part of the text, as the details panel
 * of a node hides them. An older document that sets one applies with a warning, and the value is not applied.
 */
bool FJointTextApplyClassDefaultOnlyTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	const FProperty* DefaultsOnly = UJointScriptingTestFragment_Properties::StaticClass()->FindPropertyByName(TEXT("DefaultsOnlyValue"));
	TestFalse(TEXT("Not an editable instance property"), FJointPropertyCodec::IsEditableInstanceProperty(DefaultsOnly));
	TestTrue(TEXT("A class default only property"), FJointPropertyCodec::IsClassDefaultOnlyProperty(DefaultsOnly));
	TestFalse(TEXT("An EditAnywhere property is not class default only"),
		FJointPropertyCodec::IsClassDefaultOnlyProperty(UJointScriptingTestFragment_Properties::StaticClass()->FindPropertyByName(TEXT("IntValue"))));

	UJointManager* Manager = CreateManager(TEXT("JM_ClassDefaultOnly"));
	const FString Document = FString::Printf(TEXT(R"JSON({
		"format": "joint-text", "version": 1, "asset": "%s",
		"graphs": [{ "id": "root", "nodes": [
			{ "id": "manager", "kind": "manager" },
			{ "id": "greet", "class": "%s", "fragments": [ { "id": "greet.line", "class": "%s", "props": { "IntValue": 3, "DefaultsOnlyValue": 9 } } ] }
		] }]
	})JSON"), *Manager->GetPackage()->GetName(), *UJN_Foundation::StaticClass()->GetPathName(), *UJointScriptingTestFragment_Properties::StaticClass()->GetPathName());

	FString Plan;
	const FJointScriptResult Result = ApplyText(Manager, Document, FJointTextApplyOptions(), Plan);
	if (!TestTrue(TEXT("Apply succeeds: ") + DescribeMessages(Result), Result.bSucceeded)) { DestroyManager(Manager); return false; }

	TestEqual(TEXT("One warning names the property"), Result.Messages.FilterByPredicate([](const FJointScriptMessage& Message)
	{
		return Message.Severity == EJointScriptMessageSeverity::Warning && Message.Message.Contains(TEXT("DefaultsOnlyValue"));
	}).Num(), 1);

	for (UJointNodeBase* Node : Manager->Nodes)
	{
		for (UJointNodeBase* SubNode : Node ? Node->SubNodes : TArray<TObjectPtr<UJointNodeBase>>())
		{
			if (const UJointScriptingTestFragment_Properties* Fragment = Cast<UJointScriptingTestFragment_Properties>(SubNode))
			{
				TestEqual(TEXT("The editable value is applied"), Fragment->IntValue, 3);
				TestEqual(TEXT("The class default only value is not applied"), Fragment->DefaultsOnlyValue, 0);
			}
		}
	}

	TestFalse(TEXT("Exports don't write it"), Export(Manager).Contains(TEXT("DefaultsOnlyValue")));

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyLinkDerivedPropertiesTest, "Joint.Editor.Scripting.Apply.LinkDerivedProperties", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * A node that fills an editable property from its links: the links win over the value in the document, and the apply warns about it,
 * both when the document writes a different value and when it writes only the links (exports would write the value again).
 */
bool FJointTextApplyLinkDerivedPropertiesTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	const FString Foundation = UJN_Foundation::StaticClass()->GetPathName();
	const FString Fragment = UJointScriptingTestFragment_EditableLinks::StaticClass()->GetPathName();

	auto MakeDocument = [&](UJointManager* Manager, const FString& Props)
	{
		return FString::Printf(TEXT(R"JSON({
			"format": "joint-text", "version": 1, "asset": "%s",
			"graphs": [{ "id": "root", "nodes": [
				{ "id": "manager", "kind": "manager" },
				{ "id": "a", "class": "%s", "fragments": [ { "id": "a.next", "class": "%s"%s } ] },
				{ "id": "b", "class": "%s" },
				{ "id": "c", "class": "%s" }
			], "links": [
				{ "from": "manager", "fromPin": "Start", "to": "a", "toPin": "In" },
				{ "from": "a.next", "fromPin": "Next", "to": "b", "toPin": "In" }
			] }]
		})JSON"), *Manager->GetPackage()->GetName(), *Foundation, *Fragment, *Props, *Foundation, *Foundation);
	};

	auto CountWarnings = [](const FJointScriptResult& Result, const FString& Text)
	{
		return Result.Messages.FilterByPredicate([&Text](const FJointScriptMessage& Message)
		{
			return Message.Severity == EJointScriptMessageSeverity::Warning && Message.Message.Contains(TEXT("NextNodes")) && Message.Message.Contains(Text);
		}).Num();
	};

	auto FindFragment = [](UJointManager* Manager) -> UJointScriptingTestFragment_EditableLinks*
	{
		for (UJointNodeBase* Node : Manager->Nodes)
		{
			for (UJointNodeBase* SubNode : Node ? Node->SubNodes : TArray<TObjectPtr<UJointNodeBase>>())
			{
				if (UJointScriptingTestFragment_EditableLinks* Found = Cast<UJointScriptingTestFragment_EditableLinks>(SubNode)) return Found;
			}
		}
		return nullptr;
	};

	FString Plan;

	//Only the link: the value is filled from it, and the warning asks the class to make it VisibleAnywhere.
	UJointManager* LinksOnly = CreateManager(TEXT("JM_LinkDerivedLinksOnly"));
	const FJointScriptResult LinksOnlyResult = ApplyText(LinksOnly, MakeDocument(LinksOnly, TEXT("")), FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Links only: apply succeeds: ") + DescribeMessages(LinksOnlyResult), LinksOnlyResult.bSucceeded);
	TestEqual(TEXT("Links only: warns once"), CountWarnings(LinksOnlyResult, TEXT("VisibleAnywhere")), 1);
	const UJointScriptingTestFragment_EditableLinks* LinksOnlyFragment = FindFragment(LinksOnly);
	TestTrue(TEXT("Links only: the link fills the value"), LinksOnlyFragment && LinksOnlyFragment->NextNodes.Nodes.Num() == 1);

	//A value that disagrees with the links: the links win.
	UJointManager* Disagrees = CreateManager(TEXT("JM_LinkDerivedDisagrees"));
	const FJointScriptResult DisagreesResult = ApplyText(Disagrees, MakeDocument(Disagrees, TEXT(R"(, "props": { "NextNodes": { "Nodes": [ { "$node": "c" } ] } })")), FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Disagrees: apply succeeds: ") + DescribeMessages(DisagreesResult), DisagreesResult.bSucceeded);
	TestEqual(TEXT("Disagrees: warns once"), CountWarnings(DisagreesResult, TEXT("write the link")), 1);
	const FString DisagreesExport = Export(Disagrees);
	TestTrue(TEXT("Disagrees: the link wins"), DisagreesExport.Contains(TEXT("\"$node\": \"b\"")) && !DisagreesExport.Contains(TEXT("\"$node\": \"c\"")));

	//The value that the links make: nothing to warn about.
	UJointManager* Agrees = CreateManager(TEXT("JM_LinkDerivedAgrees"));
	const FJointScriptResult AgreesResult = ApplyText(Agrees, MakeDocument(Agrees, TEXT(R"(, "props": { "NextNodes": { "Nodes": [ { "$node": "b" } ] } })")), FJointTextApplyOptions(), Plan);
	TestTrue(TEXT("Agrees: apply succeeds: ") + DescribeMessages(AgreesResult), AgreesResult.bSucceeded);
	TestEqual(TEXT("Agrees: no warning"), CountWarnings(AgreesResult, TEXT("")), 0);

	DestroyManager(LinksOnly);
	DestroyManager(Disagrees);
	DestroyManager(Agrees);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextApplyConnectorPairTest, "Joint.Editor.Scripting.Apply.ConnectorPair", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Connectors authored in text: an output connector and the input connectors that share its ConnectorGuid lead to the node the output connector links to.
 */
bool FJointTextApplyConnectorPairTest::RunTest(const FString& Parameters)
{
	using namespace JointTextApplyTests;

	UJointManager* Manager = CreateManager(TEXT("JM_ConnectorPair"));
	const FString Foundation = UJN_Foundation::StaticClass()->GetPathName();
	const FString Document = FString::Printf(TEXT(R"JSON({
		"format": "joint-text", "version": 1, "asset": "%s",
		"graphs": [{ "id": "root", "nodes": [
			{ "id": "manager", "kind": "manager" },
			{ "id": "a", "class": "%s" },
			{ "id": "c", "class": "%s" },
			{ "id": "hub", "class": "%s" },
			{ "id": "hub.target", "kind": "connector", "ed": { "ConnectorGuid": "6A1F2C3D-0000-4000-8000-00000000A001", "ConnectorName": "Hub" } },
			{ "id": "hub.from.a", "kind": "connector", "ed": { "Direction": "EGPD_Input", "ConnectorGuid": "6A1F2C3D-0000-4000-8000-00000000A001" } },
			{ "id": "hub.from.c", "kind": "connector", "ed": { "Direction": "EGPD_Input", "ConnectorGuid": "6A1F2C3D-0000-4000-8000-00000000A001" } }
		], "links": [
			{ "from": "manager", "fromPin": "Start", "to": "a", "toPin": "In" },
			{ "from": "a", "fromPin": "Out", "to": "hub.from.a", "toPin": "In" },
			{ "from": "c", "fromPin": "Out", "to": "hub.from.c", "toPin": "In" },
			{ "from": "hub.target", "fromPin": "Out", "to": "hub", "toPin": "In" }
		] }]
	})JSON"), *Manager->GetPackage()->GetName(), *Foundation, *Foundation, *Foundation);

	FString Plan;
	const FJointScriptResult Result = ApplyText(Manager, Document, FJointTextApplyOptions(), Plan);
	if (!TestTrue(TEXT("Apply succeeds: ") + DescribeMessages(Result), Result.bSucceeded)) { DestroyManager(Manager); return false; }

	const UJN_Foundation* A = nullptr;
	const UJN_Foundation* C = nullptr;
	const UJointNodeBase* Hub = nullptr;
	for (UJointNodeBase* Node : Manager->Nodes)
	{
		const UJN_Foundation* Foundation_ = Cast<UJN_Foundation>(Node);
		if (!Foundation_) continue;
		if (Manager->StartNodes.Contains(Node)) A = Foundation_;
	}

	if (TestNotNull(TEXT("Start node"), A) && TestEqual(TEXT("The start node leads to one node through the connectors"), A->NextNode.Num(), 1))
	{
		Hub = A->NextNode[0];
		for (UJointNodeBase* Node : Manager->Nodes)
		{
			const UJN_Foundation* Foundation_ = Cast<UJN_Foundation>(Node);
			if (Foundation_ && Foundation_ != A && Foundation_ != Hub) C = Foundation_;
		}

		TestTrue(TEXT("The other input connector leads to the same node"), C && C->NextNode.Num() == 1 && C->NextNode[0] == Hub);
	}

	FJointTextApplyOptions DryRun;
	DryRun.bDryRun = true;
	FString SecondPlan;
	ApplyText(Manager, Export(Manager), DryRun, SecondPlan);
	TestEqual(TEXT("Applying the export again plans nothing"), CountOperations(SecondPlan, TEXT("update")) + CountOperations(SecondPlan, TEXT("link"))
		+ CountOperations(SecondPlan, TEXT("unlink")) + CountOperations(SecondPlan, TEXT("create")), 0);

	DestroyManager(Manager);
	return true;
}

#endif
