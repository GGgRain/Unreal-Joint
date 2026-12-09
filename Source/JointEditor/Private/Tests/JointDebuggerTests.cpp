//Copyright 2022~2024 DevGrain. All Rights Reserved.

// Checks of the execution breakpoint debugger's mechanism after the playback replication rework.
// See Docs/JointDebuggerVerificationPlan.md. These tests describe the current behavior: a test of a known problem asserts the
// problem, and is turned around by the change that fixes it.

#include "Tests/JointScriptingTestTypes.h"

#include "Joint.h"
#include "JointActor.h"
#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointEditorSettings.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "Debug/JointDebugger.h"
#include "Debug/JointNodeDebugData.h"
#include "Dom/JsonObject.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/NetDriver.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/IConsoleManager.h"
#include "Misc/AutomationTest.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SubSystem/JointSubsystem.h"
#include "Networking/JointPlayerMessageSubsystem.h"
#if __has_include("Tests/NetTestHelpers.h")
#include "Tests/NetTestHelpers.h" // FTestWorlds: not in 5.0, where the networked cases aren't compiled
#define JOINT_WITH_NET_TEST_WORLDS 1
#else
#define JOINT_WITH_NET_TEST_WORLDS 0
#endif

#if WITH_DEV_AUTOMATION_TESTS

namespace JointDebuggerTests
{
	UJointManager* CreateManager(const FString& Name)
	{
		UPackage* Package = CreatePackage(*(TEXT("/Game/JointDebuggerTests/") + Name));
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

	/** manager -> a -> b (b.frag -> b.frag.inner) -> c. Nothing waits, so the graph plays through at once unless something halts it. */
	FString MakeDocument(const FString& Asset)
	{
		const FString Fragment = UJointScriptingTestFragment::StaticClass()->GetPathName();

		return FString::Printf(TEXT(R"JSON({
	"format": "joint-text",
	"version": 1,
	"asset": "%s",
	"graphs": [
		{
			"id": "root",
			"nodes": [
				{ "id": "manager", "kind": "manager" },
				{ "id": "a", "class": "/Script/Joint.JN_Foundation" },
				{ "id": "b", "class": "/Script/Joint.JN_Foundation", "fragments": [
					{ "id": "b.frag", "class": "%s", "fragments": [
						{ "id": "b.frag.inner", "class": "%s" }
					] }
				] },
				{ "id": "c", "class": "/Script/Joint.JN_Foundation" }
			],
			"links": [
				{ "from": "manager", "fromPin": "Start", "to": "a", "toPin": "In" },
				{ "from": "a", "fromPin": "Out", "to": "b", "toPin": "In" },
				{ "from": "b", "fromPin": "Out", "to": "c", "toPin": "In" }
			]
		}
	]
})JSON"), *Asset, *Fragment, *Fragment);
	}

	void CollectIds(const TArray<TSharedPtr<FJsonValue>>& Nodes, TMap<FString, FString>& OutIds)
	{
		for (const TSharedPtr<FJsonValue>& Value : Nodes)
		{
			const TSharedPtr<FJsonObject> Node = Value->AsObject();
			if (!Node.IsValid()) continue;

			FString Guid;
			if (Node->TryGetStringField(TEXT("guid"), Guid)) OutIds.Add(Guid.ToLower(), Node->GetStringField(TEXT("id")));

			const TArray<TSharedPtr<FJsonValue>>* Fragments = nullptr;
			if (Node->TryGetArrayField(TEXT("fragments"), Fragments)) CollectIds(*Fragments, OutIds);
		}
	}

	/** Node guid -> node id, from the export of the manager. */
	TMap<FString, FString> GetIds(UJointManager* Manager)
	{
		TMap<FString, FString> Ids;

		FString Text;
		UJointScriptingLibrary::ExportText(Manager, FJointExportOptions(), Text);

		TSharedPtr<FJsonObject> Document;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Document) || !Document.IsValid()) return Ids;

		for (const TSharedPtr<FJsonValue>& Graph : Document->GetArrayField(TEXT("graphs")))
		{
			CollectIds(Graph->AsObject()->GetArrayField(TEXT("nodes")), Ids);
		}

		return Ids;
	}

	UJointManager* CreateFlow(FAutomationTestBase& Test, const FString& Name)
	{
		UJointManager* Manager = CreateManager(Name);
		const FJointScriptResult Applied = UJointScriptingLibrary::ApplyText(Manager, MakeDocument(Manager->GetPackage()->GetName()), FJointApplyOptions());
		if (!Test.TestTrue(TEXT("The flow document is applied: ") + Applied.Message, Applied.bSucceeded))
		{
			for (const FJointScriptMessage& Message : Applied.Messages) Test.AddInfo(Message.Message);
			DestroyManager(Manager);
			return nullptr;
		}
		return Manager;
	}

	UJointDebuggerTestTrace* MakeTrace(UJointManager* Manager, AJointActor* Actor)
	{
		UJointDebuggerTestTrace* Trace = NewObject<UJointDebuggerTestTrace>();
		Trace->AddToRoot();
		Trace->Ids = GetIds(Manager);
		Trace->Watch(Actor);
		return Trace;
	}

	void ReleaseTrace(UJointDebuggerTestTrace* Trace)
	{
		if (Trace) Trace->RemoveFromRoot();
	}

	/** The runtime node of an actor with the given id. */
	UJointNodeBase* FindRuntimeNode(AJointActor* Actor, const UJointDebuggerTestTrace* Trace, const FString& Id)
	{
		if (!Actor || !Actor->GetJointManager() || !Trace) return nullptr;

		for (const TPair<FString, FString>& Pair : Trace->Ids)
		{
			if (Pair.Value != Id) continue;

			FGuid Guid;
			if (!FGuid::Parse(Pair.Key, Guid)) return nullptr;

			if (UJointNodeBase* Base = Actor->GetJointManager()->FindBaseNodeWithGuid(Guid)) return Base;
			return Actor->GetJointManager()->FindFragmentWithGuid(Guid);
		}

		return nullptr;
	}

	bool HasPlayed(AJointActor* Actor, const UJointDebuggerTestTrace* Trace, const FString& Id)
	{
		const UJointNodeBase* Node = FindRuntimeNode(Actor, Trace, Id);
		return Node && (Node->IsNodeBegunPlay() || Node->IsNodeEndedPlay());
	}

	/**
	 * A test gate in place of the debugger's: it halts the PreBeginPlay of the nodes ShouldHalt picks, once per element, the way the debugger
	 * halts at a breakpoint and lets the same element run on resume. Restores the debugger's binding when it goes out of scope.
	 */
	struct FTestGate
	{
		FJointModule& Module;
		FJointModule::FCheckJointExecutionException Saved;
		TFunction<bool(AJointActor*, UJointNodeBase*)> ShouldHalt;
		TMap<TWeakObjectPtr<AJointActor>, FGuid> LastHalted;
		TArray<FString> Halts;
		const UJointDebuggerTestTrace* Names = nullptr;

		explicit FTestGate(TFunction<bool(AJointActor*, UJointNodeBase*)> InShouldHalt)
			: Module(FModuleManager::GetModuleChecked<FJointModule>("Joint"))
			, Saved(Module.OnJointExecutionExceptionDelegate)
			, ShouldHalt(MoveTemp(InShouldHalt))
		{
			Module.OnJointExecutionExceptionDelegate.BindLambda([this](AJointActor* Actor, const FJointActorExecutionElement& Element)
			{
				if (Element.ExecutionType != EJointActorExecutionType::PreBeginPlay) return false;

				UJointNodeBase* Node = Element.TargetNode.Get();
				if (!Actor || !Node || !ShouldHalt(Actor, Node)) return false;

				if (const FGuid* Last = LastHalted.Find(Actor); Last && *Last == Element.ExecutionElementGuid) return false;

				LastHalted.Add(Actor, Element.ExecutionElementGuid);
				Halts.Add(FString::Printf(TEXT("%s:%s"), Actor->HasAuthority() ? TEXT("server") : TEXT("client"), Names ? *Names->Describe(Node) : *GetNameSafe(Node)));
				return true;
			});
		}

		~FTestGate()
		{
			Module.OnJointExecutionExceptionDelegate = Saved;
		}
	};

	/** Resume a halted actor the way the debugger's Resume does. */
	void Resume(AJointActor* Actor)
	{
		UJointDebugger* Debugger = UJointDebugger::Get();
		if (!Debugger || !Actor) return;

		const bool bWasDebugging = Debugger->DebuggingJointInstances.Contains(Actor);
		Debugger->DebuggingJointInstances.Add(Actor);
		Debugger->RestartExecutionOfPausedJointActors();
		if (!bWasDebugging) Debugger->DebuggingJointInstances.Remove(Actor);
	}

	/** A game world that is not a PIE world, as a commandlet or a test would have. */
	struct FStandaloneWorld
	{
		UGameInstance* GameInstance = nullptr;
		UWorld* World = nullptr;

		FStandaloneWorld()
		{
			GameInstance = NewObject<UGameInstance>(GEngine);
			GameInstance->AddToRoot();
			GameInstance->InitializeStandalone();
			World = GameInstance->GetWorld();
			if (World)
			{
				//Actors run their functions (and RPCs) only once the world's actors are initialized.
				World->InitializeActorsForPlay(FURL());
				World->BeginPlay();
			}
		}

		~FStandaloneWorld()
		{
			if (GameInstance)
			{
				GameInstance->Shutdown();
				GameInstance->RemoveFromRoot();
			}
			if (World)
			{
				GEngine->DestroyWorldContext(World);
				World->DestroyWorld(false);
			}
		}

		AJointActor* Play(UJointManager* Manager) const
		{
			return World ? UJointSubsystem::CreateJoint(World, Manager, nullptr) : nullptr;
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointDebuggerGateTest, "Joint.Editor.Debugger.Gate", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointDebuggerGateTest::RunTest(const FString& Parameters)
{
	using namespace JointDebuggerTests;

	UJointManager* Manager = CreateFlow(*this, TEXT("JM_DebuggerGate"));
	if (!Manager) return false;

	FJointModule& Module = FModuleManager::GetModuleChecked<FJointModule>("Joint");
	UJointDebugger* Debugger = UJointDebugger::Get();
	TestTrue(TEXT("The debugger owns the execution gate"), Debugger && Module.OnJointExecutionExceptionDelegate.IsBoundToObject(Debugger));

	FStandaloneWorld World;
	if (!TestNotNull(TEXT("A standalone game world"), World.World)) return false;
	TestFalse(TEXT("It is not a PIE world"), World.World->WorldType == EWorldType::PIE);

	{
		//V1: halt before b begins, and run it once on resume.
		FTestGate Gate([](AJointActor*, UJointNodeBase*) { return true; });
		Gate.ShouldHalt = [&Gate](AJointActor*, UJointNodeBase* Node) { return Gate.Names && Gate.Names->Describe(Node) == TEXT("b"); };

		//P3: the gate takes one listener; a second one replaces the debugger.
		TestFalse(TEXT("P3 (current): a second listener replaces the debugger on the gate"), Module.OnJointExecutionExceptionDelegate.IsBoundToObject(Debugger));

		AJointActor* Actor = World.Play(Manager);
		if (!TestNotNull(TEXT("A Joint actor"), Actor)) return false;
		UJointDebuggerTestTrace* Trace = MakeTrace(Manager, Actor);
		Gate.Names = Trace;

		AddInfo(FString::Printf(TEXT("Before start: net mode %d, runtime manager %s, start nodes %d, started %d"), (int32)World.World->GetNetMode(),
			*GetNameSafe(Actor->GetJointManager()), Actor->GetJointManager() ? Actor->GetJointManager()->StartNodes.Num() : -1, Actor->IsJointStarted()));
		Actor->StartJoint();
		AddInfo(FString::Printf(TEXT("After start: started %d, ended %d, playing %s"), Actor->IsJointStarted(), Actor->IsJointEnded(), *GetNameSafe(Actor->GetPlayingJointNode())));

		TestEqual(TEXT("One halt"), Gate.Halts.Num(), 1);
		TestTrue(TEXT("a played before the halt"), Trace->Has(TEXT("begin:a")) && Trace->Has(TEXT("end:a")));
		TestFalse(TEXT("b doesn't begin while halted"), Trace->Has(TEXT("begin:b")));
		TestFalse(TEXT("c doesn't begin while halted"), Trace->Has(TEXT("begin:c")));
		TestFalse(TEXT("The Joint doesn't end while halted"), Trace->bEnded);
		TestEqual(TEXT("The snapshot already names b as the playing node"), Trace->Describe(Actor->GetPlayingJointNode()), FString(TEXT("b")));
		AddInfo(TEXT("Halted: ") + Trace->Joined());

		Resume(Actor);

		AddInfo(TEXT("Resumed: ") + Trace->Joined());
		TestEqual(TEXT("Still one halt: the halted element runs once"), Gate.Halts.Num(), 1);
		TestEqual(TEXT("b begins once"), Trace->Events.FilterByPredicate([](const FString& Event) { return Event == TEXT("begin:b"); }).Num(), 1);
		TestTrue(TEXT("Its fragments begin"), Trace->Has(TEXT("begin:b.frag")) && Trace->Has(TEXT("begin:b.frag.inner")));
		TestTrue(TEXT("b begins before c"), Trace->IndexOf(TEXT("begin:b")) >= 0 && Trace->IndexOf(TEXT("begin:b")) < Trace->IndexOf(TEXT("begin:c")));
		TestTrue(TEXT("The Joint ends"), Trace->bEnded);

		ReleaseTrace(Trace);
	}

	TestTrue(TEXT("The debugger owns the gate again"), Module.OnJointExecutionExceptionDelegate.IsBoundToObject(Debugger));

	{
		//Step into, at the gate: halt before every begin, and resume one at a time.
		FTestGate Gate([](AJointActor*, UJointNodeBase*) { return true; });

		AJointActor* Actor = World.Play(Manager);
		if (!TestNotNull(TEXT("A second Joint actor"), Actor)) return false;
		UJointDebuggerTestTrace* Trace = MakeTrace(Manager, Actor);
		Gate.Names = Trace;

		Actor->StartJoint();
		for (int32 Step = 0; Step < 20 && !Trace->bEnded; ++Step)
		{
			Resume(Actor);
		}

		const FString Order = FString::Join(Gate.Halts, TEXT(" "));
		AddInfo(TEXT("Halts: ") + Order);
		TestEqual(TEXT("A halt before each begin, in order"), Order, FString(TEXT("server:a server:b server:b.frag server:b.frag.inner server:c")));
		TestTrue(TEXT("The Joint ends"), Trace->bEnded);

		ReleaseTrace(Trace);
	}

	{
		//The actor goes away while halted (PIE is stopped at a breakpoint): what was halted must not begin then.
		FTestGate Gate([](AJointActor*, UJointNodeBase*) { return true; });
		Gate.ShouldHalt = [&Gate](AJointActor*, UJointNodeBase* Node) { return Gate.Names && Gate.Names->Describe(Node) == TEXT("b.frag"); };

		AJointActor* Actor = World.Play(Manager);
		if (!TestNotNull(TEXT("A third Joint actor"), Actor)) return false;
		if (!Actor->HasActorBegunPlay()) Actor->DispatchBeginPlay(); // an actor that hasn't begun play doesn't end play
		UJointDebuggerTestTrace* Trace = MakeTrace(Manager, Actor);
		Gate.Names = Trace;

		Actor->StartJoint();
		TestTrue(TEXT("Halted in b"), Trace->Has(TEXT("begin:b")) && Gate.Halts.Num() == 1);
		Actor->Destroy();

		AddInfo(TEXT("Destroyed while halted: ") + Trace->Joined());
		TestFalse(TEXT("b.frag doesn't begin when the actor is destroyed"), Trace->Has(TEXT("begin:b.frag")));
		TestFalse(TEXT("c doesn't begin when the actor is destroyed"), Trace->Has(TEXT("begin:c")));
		TestTrue(TEXT("b ends"), Trace->Has(TEXT("end:b")));
		TestTrue(TEXT("The Joint ends"), Trace->bEnded);

		ReleaseTrace(Trace);
	}

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointDebuggerOutsidePIETest, "Joint.Editor.Debugger.OutsidePIE", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointDebuggerOutsidePIETest::RunTest(const FString& Parameters)
{
	using namespace JointDebuggerTests;

	UJointManager* Manager = CreateFlow(*this, TEXT("JM_DebuggerOutsidePIE"));
	if (!Manager) return false;

	UJointDebugger* Debugger = UJointDebugger::Get();
	if (!TestNotNull(TEXT("The debugger"), Debugger)) return false;

	UJointEditorSettings* Settings = UJointEditorSettings::Get();
	const bool bWasEnabled = Settings->bDebuggerEnabled;
	Settings->bDebuggerEnabled = true;
	Debugger->ClearStepActionRequest();

	//P1: a breakpoint saved in the asset, on b, as the editor sets it.
	const TMap<FString, FString> Ids = GetIds(Manager);
	UJointEdGraph* RootGraph = nullptr;
	for (UJointEdGraph* Graph : UJointEdGraph::GetAllGraphsFrom(Manager))
	{
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			UJointEdGraphNode* EdNode = Cast<UJointEdGraphNode>(Node);
			UJointNodeBase* Instance = EdNode ? EdNode->GetCastedNodeInstance() : nullptr;
			if (!Instance) continue;

			const FString* Id = Ids.Find(Instance->GetNodeGuid().ToString(EGuidFormats::DigitsWithHyphens).ToLower());
			if (!Id || *Id != TEXT("b")) continue;

			FJointNodeDebugData Data;
			Data.Node = EdNode;
			Data.bHasBreakpoint = true;
			Data.bIsBreakpointEnabled = true;
			Graph->DebugData.Add(Data);
			RootGraph = Graph;
		}
	}
	if (!TestNotNull(TEXT("b's graph has a breakpoint"), RootGraph))
	{
		Settings->bDebuggerEnabled = bWasEnabled;
		DestroyManager(Manager);
		return false;
	}

	{
		//Outside PIE the debugger doesn't stop: before the fix, this halted for good and pausing failed a check (a crash).
		FStandaloneWorld World;
		AJointActor* Actor = World.Play(Manager);
		if (TestNotNull(TEXT("A Joint actor"), Actor))
		{
			UJointDebuggerTestTrace* Trace = MakeTrace(Manager, Actor);
			Actor->StartJoint();
			AddInfo(TEXT("Played: ") + Trace->Joined());

			TestTrue(TEXT("b plays: no halt outside PIE"), Trace->Has(TEXT("begin:b")));
			TestTrue(TEXT("The Joint ends"), Trace->bEnded);
			TestFalse(TEXT("The debugger doesn't take the actor as paused"), Debugger->DebuggingJointInstances.Contains(Actor));
			TestFalse(TEXT("The world isn't paused"), World.World->bDebugPauseExecution);

			ReleaseTrace(Trace);
		}
	}

	RootGraph->DebugData.Empty();
	Settings->bDebuggerEnabled = bWasEnabled;
	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointPlaybackBeginOrderTest, "Joint.Editor.Playback.FragmentBeginOrder", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The order in which the fragments of a base node begin by default, without a fragment that sequences its fragments:
 * depth first, as in 2.11 where each begin was a call. The begin requests go through the actor's execution queue, and what an element
 * queues runs before the elements that were waiting (AJointActor::ExecutionInsertIndex), so the queue keeps that order.
 */
bool FJointPlaybackBeginOrderTest::RunTest(const FString& Parameters)
{
	using namespace JointDebuggerTests;

	const FString Fragment = UJointScriptingTestFragment::StaticClass()->GetPathName();
	UJointManager* Manager = CreateManager(TEXT("JM_FragmentBeginOrder"));
	const FString Document = FString::Printf(TEXT(R"JSON({ "format": "joint-text", "version": 1, "asset": "%s", "graphs": [{ "id": "root", "nodes": [
		{ "id": "manager", "kind": "manager" },
		{ "id": "b", "class": "/Script/Joint.JN_Foundation", "fragments": [
			{ "id": "f1", "class": "%s", "fragments": [ { "id": "f1a", "class": "%s" }, { "id": "f1b", "class": "%s" } ] },
			{ "id": "f2", "class": "%s", "fragments": [ { "id": "f2a", "class": "%s" } ] }
		] }
	], "links": [ { "from": "manager", "fromPin": "Start", "to": "b", "toPin": "In" } ] }] })JSON"),
		*Manager->GetPackage()->GetName(), *Fragment, *Fragment, *Fragment, *Fragment, *Fragment);

	const FJointScriptResult Applied = UJointScriptingLibrary::ApplyText(Manager, Document, FJointApplyOptions());
	if (!TestTrue(TEXT("The document is applied: ") + Applied.Message, Applied.bSucceeded)) { DestroyManager(Manager); return false; }

	{
		FStandaloneWorld World;
		AJointActor* Actor = World.Play(Manager);
		if (!TestNotNull(TEXT("A Joint actor"), Actor)) { DestroyManager(Manager); return false; }

		UJointDebuggerTestTrace* Trace = MakeTrace(Manager, Actor);
		Actor->StartJoint();

		TArray<FString> Begins;
		for (const FString& Event : Trace->Events) if (Event.StartsWith(TEXT("begin:"))) Begins.Add(Event.RightChop(6));

		const FString Order = FString::Join(Begins, TEXT(" "));
		AddInfo(TEXT("Begin order: ") + Order);
		AddInfo(TEXT("Events: ") + FString::Join(Trace->Events, TEXT(" ")));
		TestEqual(TEXT("Depth first: a fragment's own fragments begin before its next sibling"), Order, FString(TEXT("b f1 f1a f1b f2 f2a")));

		ReleaseTrace(Trace);
	}

	DestroyManager(Manager);
	return true;
}

#if JOINT_WITH_NET_TEST_WORLDS
namespace JointDebuggerTests
{
	AJointActor* WaitForClientActor(UE::Net::FTestWorlds& Worlds, AJointActor* ServerActor, const uint32 ClientIndex)
	{
		AJointActor* ClientActor = nullptr;
		Worlds.TickAllUntil([&]()
		{
			if (!Worlds.DoesReplicatedObjectExistOnClient(ServerActor, ClientIndex)) return false;
			ClientActor = Worlds.FindReplicatedObjectOnClient(ServerActor, ClientIndex);
			return ClientActor && ClientActor->GetJointManager() != nullptr;
		}, 0.0166f, 180);
		return ClientActor && ClientActor->GetJointManager() ? ClientActor : nullptr;
	}

	FString BaseOrder(const UJointDebuggerTestTrace* Trace)
	{
		TArray<FString> Order;
		for (const FString& Event : Trace->Events)
		{
			if (Event == TEXT("begin:a") || Event == TEXT("begin:b") || Event == TEXT("begin:c")) Order.Add(Event.RightChop(6));
		}
		return FString::Join(Order, TEXT(" "));
	}

	/** A client's node sends a message to the server (UJointNodeBase::SendMessageToServer): the same with the generic system and with Iris. */
	void CheckPlayerMessages(FAutomationTestBase& Test, UE::Net::FTestWorlds& Worlds, const TCHAR* SystemName)
	{
		UJointManager* Manager = CreateManager(FString::Printf(TEXT("JM_PlayerMessage%s"), SystemName));
		const FString Document = FString::Printf(TEXT(R"JSON({ "format": "joint-text", "version": 1, "asset": "%s", "graphs": [ { "id": "root",
			"nodes": [ { "id": "manager", "kind": "manager" },
				{ "id": "a", "class": "/Script/Joint.JN_Foundation", "fragments": [ { "id": "a.message", "class": "%s" } ] } ],
			"links": [ { "from": "manager", "fromPin": "Start", "to": "a", "toPin": "In" } ] } ] })JSON"),
			*Manager->GetPackage()->GetName(), *UJointScriptingTestFragment_Message::StaticClass()->GetPathName());
		const FJointScriptResult Applied = UJointScriptingLibrary::ApplyText(Manager, Document, FJointApplyOptions());
		if (!Test.TestTrue(TEXT("Message: the document is applied: ") + Applied.Message, Applied.bSucceeded)) return;
		Manager->SetFlags(RF_WasLoaded);
		Manager->GetPackage()->SetFlags(RF_WasLoaded);

		AJointActor* ServerActor = UJointSubsystem::CreateJoint(Worlds.Server.GetWorld(), Manager, nullptr);
		AJointActor* ClientActor = WaitForClientActor(Worlds, ServerActor, 0);
		if (!Test.TestNotNull(TEXT("Message: the client has the Joint actor"), ClientActor)) return;

		UJointDebuggerTestTrace* Trace = MakeTrace(Manager, ServerActor);
		ServerActor->StartJoint();
		UJointScriptingTestFragment_Message* ServerNode = Cast<UJointScriptingTestFragment_Message>(FindRuntimeNode(ServerActor, Trace, TEXT("a.message")));
		UJointScriptingTestFragment_Message* ClientNode = Cast<UJointScriptingTestFragment_Message>(FindRuntimeNode(ClientActor, Trace, TEXT("a.message")));
		if (Test.TestTrue(TEXT("Message: both peers have the node"), ServerNode && ClientNode))
		{
			Worlds.TickAllUntil([&]() { return ClientNode->IsNodeActive(); }, 0.0166f, 120);
			Test.TestTrue(TEXT("Message: both peers play the node"), ServerNode->IsNodeActive() && ClientNode->IsNodeActive());

			ClientNode->SendMessageToServer(FGameplayTag(), ClientActor->GetPlayingJointNode());
			Worlds.TickAllUntil([&]() { return !ServerNode->Senders.IsEmpty(); }, 0.0166f, 120);

			Test.TestEqual(TEXT("Message: the server receives it once"), ServerNode->Senders.Num(), 1);
			Test.TestEqual(TEXT("Message: the client's copy receives nothing"), ClientNode->Senders.Num(), 0);
			if (ServerNode->Senders.Num() == 1)
			{
				const APlayerController* Sender = ServerNode->Senders[0].Get();
				Test.TestTrue(TEXT("Message: the sender is the client's player on the server"), Sender && Sender->GetWorld() == Worlds.Server.GetWorld() && Sender->GetNetConnection());
				Test.TestTrue(TEXT("Message: the argument is the server's node"), ServerNode->Arguments[0].Get() == ServerActor->GetPlayingJointNode());
			}

			ServerActor->RequestNodeEndPlay(ServerNode);
			ClientNode->SendMessageToServer(FGameplayTag());
			Worlds.TickAll(20);
			Test.TestEqual(TEXT("Message: a node that has ended receives nothing"), ServerNode->Senders.Num(), 1);
		}

		//Any receiver: a replicated component of the server's actor, which the client addresses by its own copy.
		UJointPlayerMessageTestComponent* ServerReceiver = NewObject<UJointPlayerMessageTestComponent>(ServerActor, TEXT("MessageReceiver"));
		ServerReceiver->RegisterComponent();
		UJointPlayerMessageTestComponent* ClientReceiver = nullptr;
		Worlds.TickAllUntil([&]() { return (ClientReceiver = ClientActor->FindComponentByClass<UJointPlayerMessageTestComponent>()) != nullptr; }, 0.0166f, 120);
		if (Test.TestNotNull(TEXT("Receiver: the client has the replicated receiver"), ClientReceiver))
		{
			UJointPlayerMessageSubsystem::SendPlayerMessageToServer(ClientReceiver, FGameplayTag(), ClientActor);
			Worlds.TickAllUntil([&]() { return !ServerReceiver->Senders.IsEmpty(); }, 0.0166f, 120);

			Test.TestEqual(TEXT("Receiver: the server's receiver gets it once"), ServerReceiver->Senders.Num(), 1);
			Test.TestEqual(TEXT("Receiver: the client's copy gets nothing"), ClientReceiver->Senders.Num(), 0);
			if (ServerReceiver->Senders.Num() == 1)
			{
				const APlayerController* Sender = ServerReceiver->Senders[0].Get();
				Test.TestTrue(TEXT("Receiver: the sender is the client's player on the server"), Sender && Sender->GetWorld() == Worlds.Server.GetWorld() && Sender->GetNetConnection());
				Test.TestTrue(TEXT("Receiver: the argument is the server's object"), ServerReceiver->Arguments[0].Get() == ServerActor);
			}

			ServerReceiver->bRefuse = true;
			UJointPlayerMessageSubsystem::SendPlayerMessageToServer(ClientReceiver, FGameplayTag(), nullptr);
			Worlds.TickAll(20);
			Test.TestEqual(TEXT("Receiver: a refused message is dropped"), ServerReceiver->Senders.Num(), 1);

			Test.AddExpectedError(TEXT("doesn't implement IJointPlayerMessageReceiver"), EAutomationExpectedErrorFlags::Contains, 1);
			UJointPlayerMessageSubsystem::SendPlayerMessageToServer(ClientActor, FGameplayTag(), nullptr);
		}

		ReleaseTrace(Trace);
		ServerActor->Destroy();
		Worlds.TickAll(10);
		DestroyManager(Manager);
	}

	bool RunNetworked(FAutomationTestBase& Test, const EReplicationSystem System)
	{
		const TCHAR* SystemName = System == EReplicationSystem::Iris ? TEXT("Iris") : TEXT("Generic");

		if (System == EReplicationSystem::Iris && !FModuleManager::Get().IsModuleLoaded("IrisCore"))
		{
			Test.AddWarning(TEXT("The IrisCore module isn't loaded (Iris plugin disabled): the Iris case is skipped."));
			return true;
		}

		if (System == EReplicationSystem::Iris)
		{
			const IConsoleVariable* SubObjectLists = IConsoleManager::Get().FindConsoleVariable(TEXT("net.SubObjects.DefaultUseSubObjectReplicationList"));
			if (!SubObjectLists || !SubObjectLists->GetBool())
			{
				Test.AddWarning(TEXT("Iris needs net.SubObjects.DefaultUseSubObjectReplicationList=1 in [SystemSettings]: the Iris case is skipped."));
				return true;
			}
		}

		//The host project's CommonUI complains about the test worlds' viewport; not a Joint matter.
		Test.AddExpectedError(TEXT("Using CommonUI without a CommonGameViewportClient"), EAutomationExpectedErrorFlags::Contains, -1);

		UE::Net::FTestWorlds Worlds(System);
		UWorld* ServerWorld = Worlds.Server.GetWorld();
		if (!Test.TestNotNull(TEXT("A server world"), ServerWorld) || !ServerWorld->GetNetDriver()) return false;

		const bool bIris = ServerWorld->GetNetDriver()->IsUsingIrisReplication();
		Test.AddInfo(FString::Printf(TEXT("Requested %s; the server's net driver uses %s."), SystemName, bIris ? TEXT("Iris") : TEXT("Generic")));
		if (bIris != (System == EReplicationSystem::Iris))
		{
			Test.AddWarning(FString::Printf(TEXT("%s replication isn't available here: skipped."), SystemName));
			return true;
		}

		if (!Test.TestTrue(TEXT("A client connects"), Worlds.CreateAndConnectClient())) return false;
		Test.AddInfo(FString::Printf(TEXT("Client world: %s, net mode %d"), *GetNameSafe(Worlds.GetClientContext(0).World), Worlds.GetClientContext(0).World ? (int32)Worlds.GetClientContext(0).World->GetNetMode() : -1));

		UJointManager* Manager = CreateFlow(Test, FString::Printf(TEXT("JM_DebuggerNet%s"), SystemName));
		if (!Manager) return false;

		//A manager made in memory has no name that is stable for networking, so the server would send no source manager to clients.
		//Real managers are loaded from disk: mark this one as loaded too.
		Manager->SetFlags(RF_WasLoaded);
		Manager->GetPackage()->SetFlags(RF_WasLoaded);
		Test.TestTrue(TEXT("The test manager's name is stable for networking"), Manager->IsFullNameStableForNetworking());

		//V3a: the server halts at b, the client doesn't halt.
		{
			AJointActor* ServerActor = UJointSubsystem::CreateJoint(ServerWorld, Manager, nullptr);
			AJointActor* ClientActor = WaitForClientActor(Worlds, ServerActor, 0);
			Test.AddInfo(FString::Printf(TEXT("V3a: server world actors initialized %d, server runtime manager %s"), ServerWorld->AreActorsInitialized(), *GetNameSafe(ServerActor->GetJointManager())));
			Test.AddInfo(FString::Printf(TEXT("V3a: server actor replicated %d, exists on client %d, client actor %s, its manager %s"),
				Worlds.IsServerObjectReplicated(ServerActor), Worlds.DoesReplicatedObjectExistOnClient(ServerActor, 0),
				*GetNameSafe(Worlds.FindReplicatedObjectOnClient(ServerActor, 0)), *GetNameSafe(Worlds.FindReplicatedObjectOnClient(ServerActor, 0) ? Worlds.FindReplicatedObjectOnClient(ServerActor, 0)->GetJointManager() : nullptr)));
			if (Test.TestNotNull(TEXT("V3a: the client has the Joint actor with its runtime manager"), ClientActor))
			{
				UJointDebuggerTestTrace* ServerTrace = MakeTrace(Manager, ServerActor);
				UJointDebuggerTestTrace* ClientTrace = MakeTrace(Manager, ClientActor);

				FTestGate Gate([](AJointActor*, UJointNodeBase*) { return false; });
				Gate.Names = ServerTrace;
				Gate.ShouldHalt = [ServerActor, ServerTrace](AJointActor* Actor, UJointNodeBase* Node) { return Actor == ServerActor && ServerTrace->Describe(Node) == TEXT("b"); };

				ServerActor->StartJoint();
				Worlds.TickAll(10);

				Test.TestFalse(TEXT("V3a: the server halts before b"), ServerTrace->Has(TEXT("begin:b")));
				Test.AddInfo(FString::Printf(TEXT("V3a while the server is halted: server [%s], client [%s]"), *ServerTrace->Joined(), *ClientTrace->Joined()));
				Test.AddInfo(FString::Printf(TEXT("V3a: the client %s b while the server is halted at it."), ClientTrace->Has(TEXT("begin:b")) ? TEXT("began") : TEXT("did not begin")));
				Test.AddInfo(FString::Printf(TEXT("V3a: the client %s a (the server began and ended it in one frame)."), ClientTrace->Has(TEXT("begin:a")) ? TEXT("played") : TEXT("skipped")));

				Resume(ServerActor);
				Worlds.TickAllUntil([&]() { return ServerTrace->bEnded && ClientTrace->bEnded; }, 0.0166f, 300);

				Test.AddInfo(FString::Printf(TEXT("V3a after resume: server [%s], client [%s]"), *ServerTrace->Joined(), *ClientTrace->Joined()));
				Test.TestTrue(TEXT("V3a: the server ends"), ServerTrace->bEnded);
				Test.TestTrue(TEXT("V3a: the client ends"), ClientTrace->bEnded);
				Test.TestTrue(TEXT("V3a: the client plays c"), ClientTrace->Has(TEXT("begin:c")));
				Test.TestEqual(TEXT("V3a: the server plays a b c"), BaseOrder(ServerTrace), FString(TEXT("a b c")));
				Test.TestEqual(TEXT("V3a: the client plays every node, a included (decision 2)"), BaseOrder(ClientTrace), FString(TEXT("a b c")));
				Test.TestTrue(TEXT("V3a: a plays as a catch-up on the client"), ClientTrace->CaughtUp.Contains(TEXT("a")));
				Test.TestFalse(TEXT("V3a: b plays live on the client"), ClientTrace->CaughtUp.Contains(TEXT("b")));

				ReleaseTrace(ServerTrace);
				ReleaseTrace(ClientTrace);
			}
		}

		//V3b: every peer halts at b (a breakpoint seen by each peer of the process). Only the server is resumed.
		{
			AJointActor* ServerActor = UJointSubsystem::CreateJoint(ServerWorld, Manager, nullptr);
			AJointActor* ClientActor = WaitForClientActor(Worlds, ServerActor, 0);
			if (Test.TestNotNull(TEXT("V3b: the client has the Joint actor"), ClientActor))
			{
				UJointDebuggerTestTrace* ServerTrace = MakeTrace(Manager, ServerActor);
				UJointDebuggerTestTrace* ClientTrace = MakeTrace(Manager, ClientActor);

				FTestGate Gate([](AJointActor*, UJointNodeBase*) { return false; });
				Gate.Names = ServerTrace;
				Gate.ShouldHalt = [ServerTrace](AJointActor*, UJointNodeBase* Node) { return ServerTrace->Describe(Node) == TEXT("b"); };

				ServerActor->StartJoint();
				Worlds.TickAll(10);

				Test.AddInfo(TEXT("V3b halts: ") + FString::Join(Gate.Halts, TEXT(" ")));
				Test.TestTrue(TEXT("V3b: the server halts at b"), Gate.Halts.Contains(TEXT("server:b")));
				Test.AddInfo(FString::Printf(TEXT("V3b: the client %s at b."), Gate.Halts.Contains(TEXT("client:b")) ? TEXT("halted") : TEXT("did not halt")));

				Resume(ServerActor);
				Worlds.TickAllUntil([&]() { return ServerTrace->bEnded; }, 0.0166f, 300);
				Worlds.TickAll(5);

				Test.TestTrue(TEXT("V3b: the server ends"), ServerTrace->bEnded);
				Test.AddInfo(FString::Printf(TEXT("V3b after resuming the server only: client [%s]"), *ClientTrace->Joined()));
				Test.TestFalse(TEXT("V3b: the halted client doesn't move on with the server (decision 3)"), ClientTrace->Has(TEXT("begin:c")) || ClientTrace->bEnded);
				Test.TestFalse(TEXT("V3b: b hasn't begun on the client"), ClientTrace->Has(TEXT("begin:b")));

				if (IsValid(ClientActor))
				{
					Resume(ClientActor);
					Worlds.TickAllUntil([&]() { return ClientTrace->bEnded; }, 0.0166f, 300);
					Test.AddInfo(FString::Printf(TEXT("V3b after resuming the client: client [%s]"), *ClientTrace->Joined()));
				}
				Test.TestTrue(TEXT("V3b: after its resume the client plays b, then catches up with c"),
					ClientTrace->IndexOf(TEXT("begin:b")) >= 0 && ClientTrace->IndexOf(TEXT("begin:b")) < ClientTrace->IndexOf(TEXT("begin:c")));
				Test.TestTrue(TEXT("V3b: the client ends"), ClientTrace->bEnded);

				ReleaseTrace(ServerTrace);
				ReleaseTrace(ClientTrace);
			}
		}

		//V4: a client that joins while the server is halted at c doesn't see a or b.
		{
			AJointActor* ServerActor = UJointSubsystem::CreateJoint(ServerWorld, Manager, nullptr);
			UJointDebuggerTestTrace* ServerTrace = MakeTrace(Manager, ServerActor);

			FTestGate Gate([](AJointActor*, UJointNodeBase*) { return false; });
			Gate.Names = ServerTrace;
			Gate.ShouldHalt = [ServerActor, ServerTrace](AJointActor* Actor, UJointNodeBase* Node) { return Actor == ServerActor && ServerTrace->Describe(Node) == TEXT("c"); };

			ServerActor->StartJoint();
			Worlds.TickAll(5);
			Test.TestTrue(TEXT("V4: the server halts at c"), Gate.Halts.Contains(TEXT("server:c")));

			if (Test.TestTrue(TEXT("V4: a second client connects"), Worlds.CreateAndConnectClient()))
			{
				AJointActor* LateActor = WaitForClientActor(Worlds, ServerActor, 1);
				if (Test.TestNotNull(TEXT("V4: the late client has the Joint actor"), LateActor))
				{
					Worlds.TickAll(5);
					Test.AddInfo(FString::Printf(TEXT("V4 late client: a %s, b %s, c %s"),
						HasPlayed(LateActor, ServerTrace, TEXT("a")) ? TEXT("played") : TEXT("not played"),
						HasPlayed(LateActor, ServerTrace, TEXT("b")) ? TEXT("played") : TEXT("not played"),
						HasPlayed(LateActor, ServerTrace, TEXT("c")) ? TEXT("played") : TEXT("not played")));
					Test.TestTrue(TEXT("V4: the late client catches up with a and b (recent, Play)"), HasPlayed(LateActor, ServerTrace, TEXT("a")) && HasPlayed(LateActor, ServerTrace, TEXT("b")));
					Test.TestTrue(TEXT("V4: the late client plays c"), HasPlayed(LateActor, ServerTrace, TEXT("c")));
				}
			}

			Resume(ServerActor);
			Worlds.TickAllUntil([&]() { return ServerTrace->bEnded; }, 0.0166f, 300);
			Test.TestTrue(TEXT("V4: the server ends"), ServerTrace->bEnded);
			ReleaseTrace(ServerTrace);
		}

		CheckPlayerMessages(Test, Worlds, SystemName);

		Worlds.TickAll(30);
		DestroyManager(Manager);
		return true;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointDebuggerNetGenericTest, "Joint.Editor.Debugger.Net.Generic", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointDebuggerNetGenericTest::RunTest(const FString& Parameters)
{
	return JointDebuggerTests::RunNetworked(*this, EReplicationSystem::Generic);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointDebuggerNetIrisTest, "Joint.Editor.Debugger.Net.Iris", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointDebuggerNetIrisTest::RunTest(const FString& Parameters)
{
	return JointDebuggerTests::RunNetworked(*this, EReplicationSystem::Iris);
}

#endif // JOINT_WITH_NET_TEST_WORLDS
#endif
