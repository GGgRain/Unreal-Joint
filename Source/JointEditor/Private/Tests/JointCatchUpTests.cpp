//Copyright 2022~2024 DevGrain. All Rights Reserved.

// Catch-up policies, save and restore of a playback. See Docs/JointPlaybackCatchUpPlan.md.

#include "Tests/JointScriptingTestTypes.h"

#include "JointActor.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "GameplayTagsManager.h"
#include "NativeGameplayTags.h"
#include "Dom/JsonObject.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Engine/Engine.h"
#include "Engine/GameInstance.h"
#include "Engine/World.h"
#include "Misc/AutomationTest.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "SubSystem/JointSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace JointCatchUpTests
{
	//Registered when a test runs: native tags of an editor module are refused at startup (client and server tags must match).
	/**
	 * A tag for the tests, made when first used. A native tag object can be added at any time (AddNativeGameplayTag(Name) can't after startup
	 * before 5.1); it is filed under the runtime module, as native tags of editor modules are refused by the tag validation before 5.1.
	 */
	FGameplayTag TestTag(const TCHAR* Name)
	{
		static TMap<FString, TUniquePtr<FNativeGameplayTag>> Tags;
		TUniquePtr<FNativeGameplayTag>& Tag = Tags.FindOrAdd(Name);
		if (!Tag) Tag = MakeUnique<FNativeGameplayTag>(TEXT("Joint"), TEXT("Joint"), Name, TEXT("Joint catch-up tests"), ENativeGameplayTagToken::PRIVATE_USE_MACRO_INSTEAD);
		return Tag->GetTag();
	}

	FGameplayTag ChannelText() { return TestTag(TEXT("Joint.Test.CatchUp.Text")); }

	FGameplayTag ChannelCamera() { return TestTag(TEXT("Joint.Test.CatchUp.Camera")); }

	UJointManager* CreateManager(const FString& Name)
	{
		UPackage* Package = CreatePackage(*(TEXT("/Game/JointCatchUpTests/") + Name));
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
	 * manager -> a -> b -> c -> w. w waits (w.wait never completes). The fragments get their catch-up rules in Configure.
	 */
	FString MakeDocument(const FString& Asset)
	{
		const FString Fragment = UJointScriptingTestFragment::StaticClass()->GetPathName();
		const FString Wait = UJointScriptingTestFragment_Wait::StaticClass()->GetPathName();

		FString Text = TEXT(R"JSON({
	"format": "joint-text",
	"version": 1,
	"asset": "{Asset}",
	"graphs": [
		{
			"id": "root",
			"nodes": [
				{ "id": "manager", "kind": "manager" },
				{ "id": "a", "class": "/Script/Joint.JN_Foundation", "fragments": [
					{ "id": "a.keep", "class": "{F}" },
					{ "id": "a.reward", "class": "{F}" },
					{ "id": "a.recent", "class": "{F}" },
					{ "id": "a.skip", "class": "{F}", "fragments": [ { "id": "a.skip.child", "class": "{F}" } ] },
					{ "id": "a.text", "class": "{F}" }
				] },
				{ "id": "b", "class": "/Script/Joint.JN_Foundation", "fragments": [
					{ "id": "b.text", "class": "{F}" },
					{ "id": "b.restore", "class": "{F}" }
				] },
				{ "id": "c", "class": "/Script/Joint.JN_Foundation", "fragments": [
					{ "id": "c.cam", "class": "{F}" }
				] },
				{ "id": "w", "class": "/Script/Joint.JN_Foundation", "fragments": [
					{ "id": "w.wait", "class": "{W}" },
					{ "id": "w.cam", "class": "{F}" }
				] }
			],
			"links": [
				{ "from": "manager", "fromPin": "Start", "to": "a", "toPin": "In" },
				{ "from": "a", "fromPin": "Out", "to": "b", "toPin": "In" },
				{ "from": "b", "fromPin": "Out", "to": "c", "toPin": "In" },
				{ "from": "c", "fromPin": "Out", "to": "w", "toPin": "In" }
			]
		}
	]
})JSON");
		Text.ReplaceInline(TEXT("{Asset}"), *Asset);
		Text.ReplaceInline(TEXT("{F}"), *Fragment);
		Text.ReplaceInline(TEXT("{W}"), *Wait);
		return Text;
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

	FGuid GuidOf(const TMap<FString, FString>& Ids, const FString& Id)
	{
		for (const TPair<FString, FString>& Pair : Ids)
		{
			FGuid Guid;
			if (Pair.Value == Id && FGuid::Parse(Pair.Key, Guid)) return Guid;
		}
		return FGuid();
	}

	UJointNodeBase* FindNode(UJointManager* Manager, const TMap<FString, FString>& Ids, const FString& Id)
	{
		if (!Manager) return nullptr;

		const FGuid Guid = GuidOf(Ids, Id);
		if (UJointNodeBase* Base = Manager->FindBaseNodeWithGuid(Guid)) return Base;
		return Manager->FindFragmentWithGuid(Guid);
	}

	FJointCatchUpRule Rule(const EJointCatchUpPolicy Policy, const FGameplayTag Channel = FGameplayTag())
	{
		FJointCatchUpRule Result;
		Result.Policy = Policy;
		Result.Channel = Channel;
		return Result;
	}

	/** The rules of the fragments, as node overrides (this node in the graph). */
	void Configure(UJointManager* Manager, const TMap<FString, FString>& Ids)
	{
		auto Override = [&](const TCHAR* Id, const FJointCatchUpRule& InRule)
		{
			if (UJointNodeBase* Node = FindNode(Manager, Ids, Id))
			{
				Node->bOverrideCatchUpRule = true;
				Node->CatchUpRuleOverride = InRule;
				Node->bOverrideRestoreRule = true;
				Node->RestoreRuleOverride = InRule;
			}
		};

		Override(TEXT("a.keep"), Rule(EJointCatchUpPolicy::Play));
		Override(TEXT("a.skip.child"), Rule(EJointCatchUpPolicy::Play));

		//a.reward: its class says nothing about restores. Playing when missed must not make it play on a restore.
		if (UJointNodeBase* Node = FindNode(Manager, Ids, TEXT("a.reward")))
		{
			Node->bOverrideCatchUpRule = true;
			Node->CatchUpRuleOverride = Rule(EJointCatchUpPolicy::Play);
		}

		Override(TEXT("a.recent"), Rule(EJointCatchUpPolicy::PlayIfRecent));
		Override(TEXT("a.skip"), Rule(EJointCatchUpPolicy::Skip));
		Override(TEXT("a.text"), Rule(EJointCatchUpPolicy::Play, ChannelText()));
		Override(TEXT("b.text"), Rule(EJointCatchUpPolicy::Play, ChannelText()));
		Override(TEXT("b.restore"), Rule(EJointCatchUpPolicy::Skip));
		Override(TEXT("c.cam"), Rule(EJointCatchUpPolicy::Play, ChannelCamera()));
		Override(TEXT("w.cam"), Rule(EJointCatchUpPolicy::Play, ChannelCamera()));

		//b.restore: skipped when missed, but its restore rule plays it.
		if (UJointNodeBase* Node = FindNode(Manager, Ids, TEXT("b.restore")))
		{
			Node->bOverrideRestoreRule = true;
			Node->RestoreRuleOverride = Rule(EJointCatchUpPolicy::Play);
		}
	}

	UJointManager* CreateFlow(FAutomationTestBase& Test, const FString& Name, TMap<FString, FString>& OutIds)
	{
		UJointManager* Manager = CreateManager(Name);
		const FJointScriptResult Applied = UJointScriptingLibrary::ApplyText(Manager, MakeDocument(Manager->GetPackage()->GetName()), FJointApplyOptions());
		if (!Test.TestTrue(TEXT("The document is applied: ") + Applied.Message, Applied.bSucceeded))
		{
			for (const FJointScriptMessage& Message : Applied.Messages) Test.AddInfo(Message.Message);
			DestroyManager(Manager);
			return nullptr;
		}

		OutIds = GetIds(Manager);
		Configure(Manager, OutIds);
		return Manager;
	}

	/** A game world that is not a PIE world. */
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
	};

	UJointDebuggerTestTrace* MakeTrace(const TMap<FString, FString>& Ids, AJointActor* Actor)
	{
		UJointDebuggerTestTrace* Trace = NewObject<UJointDebuggerTestTrace>();
		Trace->AddToRoot();
		Trace->Ids = Ids;
		Trace->Watch(Actor);
		return Trace;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointCatchUpRestorePoliciesTest, "Joint.Runtime.CatchUp.RestorePolicies", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointCatchUpRestorePoliciesTest::RunTest(const FString& Parameters)
{
	using namespace JointCatchUpTests;

	TMap<FString, FString> Ids;
	UJointManager* Manager = CreateFlow(*this, TEXT("JM_CatchUpRestore"), Ids);
	if (!Manager) return false;

	{
		FStandaloneWorld World;
		AJointActor* Actor = UJointSubsystem::CreateJoint(World.World, Manager, nullptr);
		if (!TestNotNull(TEXT("A Joint actor"), Actor)) return false;
		UJointDebuggerTestTrace* Trace = MakeTrace(Ids, Actor);

		//A save made at w, by hand: a, b and c were played.
		FJointPlaybackSave Save;
		Save.Manager = Manager;
		Save.Path = {GuidOf(Ids, TEXT("a")), GuidOf(Ids, TEXT("b")), GuidOf(Ids, TEXT("c"))};
		Save.PlayingNode = GuidOf(Ids, TEXT("w"));

		FString Error;
		TestTrue(TEXT("The save is restored: ") + Error, Actor->RestorePlayback(Save, FJointRestoreOptions(), Error));
		AddInfo(TEXT("Events: ") + Trace->Joined());
		AddInfo(TEXT("Caught up: ") + FString::Join(Trace->CaughtUp, TEXT(" ")));

		auto CaughtUp = [Trace](const TCHAR* Id) { return Trace->CaughtUp.Contains(Id); };

		TestTrue(TEXT("a, b and c play as a restore catch-up"), CaughtUp(TEXT("a")) && CaughtUp(TEXT("b")) && CaughtUp(TEXT("c")));
		TestTrue(TEXT("The reason is Restore"), Trace->Reasons.FindRef(TEXT("a")) == EJointCatchUpReason::Restore);
		TestTrue(TEXT("Play: a.keep plays"), CaughtUp(TEXT("a.keep")));
		TestFalse(TEXT("No restore rule: a.reward doesn't play again, even with a catch-up rule that plays it"), Trace->Has(TEXT("begin:a.reward")));
		TestFalse(TEXT("PlayIfRecent: a.recent doesn't play on a restore"), Trace->Has(TEXT("begin:a.recent")));
		TestFalse(TEXT("Skip: a.skip doesn't play"), Trace->Has(TEXT("begin:a.skip")));
		TestFalse(TEXT("Skip takes the sub nodes: a.skip.child doesn't play"), Trace->Has(TEXT("begin:a.skip.child")));
		TestFalse(TEXT("Channel: a.text is replaced by the later b.text"), Trace->Has(TEXT("begin:a.text")));
		TestTrue(TEXT("Channel: b.text, the last of its channel, plays"), CaughtUp(TEXT("b.text")));
		TestTrue(TEXT("Restore override: b.restore (Skip when missed) plays on a restore"), CaughtUp(TEXT("b.restore")));
		TestFalse(TEXT("Channel: c.cam is replaced by the live w.cam"), Trace->Has(TEXT("begin:c.cam")));

		TestTrue(TEXT("w plays live"), Trace->Has(TEXT("begin:w")) && !CaughtUp(TEXT("w")));
		TestTrue(TEXT("w.wait and w.cam play live"), Trace->Has(TEXT("begin:w.wait")) && Trace->Has(TEXT("begin:w.cam")) && !CaughtUp(TEXT("w.cam")));
		TestTrue(TEXT("The catch-up completes each node before the next one (a ends before b begins)"), Trace->IndexOf(TEXT("end:a")) >= 0 && Trace->IndexOf(TEXT("end:a")) < Trace->IndexOf(TEXT("begin:b")));
		TestTrue(TEXT("In order: a, b, c, w"), Trace->IndexOf(TEXT("begin:a")) < Trace->IndexOf(TEXT("begin:b")) && Trace->IndexOf(TEXT("begin:b")) < Trace->IndexOf(TEXT("begin:c")) && Trace->IndexOf(TEXT("begin:c")) < Trace->IndexOf(TEXT("begin:w")));
		TestFalse(TEXT("The Joint keeps playing w"), Trace->bEnded);
		TestEqual(TEXT("w is the playing node"), Trace->Describe(Actor->GetPlayingJointNode()), FString(TEXT("w")));
		TestFalse(TEXT("Nothing is catching up any more"), Actor->IsCatchingUp());

		Trace->RemoveFromRoot();
	}

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointCatchUpSaveRestoreTest, "Joint.Runtime.CatchUp.SaveRestore", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointCatchUpSaveRestoreTest::RunTest(const FString& Parameters)
{
	using namespace JointCatchUpTests;

	TMap<FString, FString> Ids;
	UJointManager* Manager = CreateFlow(*this, TEXT("JM_CatchUpSave"), Ids);
	if (!Manager) return false;

	FJointPlaybackSave Save;
	{
		FStandaloneWorld World;
		AJointActor* Actor = UJointSubsystem::CreateJoint(World.World, Manager, nullptr);
		if (!TestNotNull(TEXT("A Joint actor"), Actor)) return false;

		TestFalse(TEXT("Nothing to save before it starts"), UJointSubsystem::CanSaveJoint(Actor));
		Actor->StartJoint();
		TestTrue(TEXT("It plays up to w, which waits"), FindNode(Actor->GetJointManager(), Ids, TEXT("w")) == Actor->GetPlayingJointNode());

		UJointScriptingTestFragment_Wait* Wait = Cast<UJointScriptingTestFragment_Wait>(FindNode(Actor->GetJointManager(), Ids, TEXT("w.wait")));
		if (!TestNotNull(TEXT("The runtime w.wait"), Wait)) return false;
		Wait->Counter = 7;

		Wait->bBlocksSave = true;
		TestFalse(TEXT("An active node with bBlocksSave blocks saving"), UJointSubsystem::CanSaveJoint(Actor));
		Wait->bBlocksSave = false;

		TestTrue(TEXT("It can be saved"), UJointSubsystem::CanSaveJoint(Actor));
		TestTrue(TEXT("It is captured"), UJointSubsystem::CaptureJoint(Actor, Save));

		TestEqual(TEXT("The path is a, b, c"), Save.Path.Num(), 3);
		if (Save.Path.Num() == 3)
		{
			TestTrue(TEXT("In order"), Save.Path[0] == GuidOf(Ids, TEXT("a")) && Save.Path[1] == GuidOf(Ids, TEXT("b")) && Save.Path[2] == GuidOf(Ids, TEXT("c")));
		}
		TestTrue(TEXT("The playing node is w"), Save.PlayingNode == GuidOf(Ids, TEXT("w")));
		TestTrue(TEXT("w.wait's SaveGame properties are saved"), Save.Nodes.ContainsByPredicate([&](const FJointNodeSaveData& Data) { return Data.NodeGuid == GuidOf(Ids, TEXT("w.wait")); }));
		TestTrue(TEXT("The source manager is saved"), Save.Manager.Get() == Manager);
	}

	{
		FStandaloneWorld World;
		AJointActor* Restored = UJointSubsystem::RestoreJoint(World.World, Save, FJointRestoreOptions(), nullptr);
		if (TestNotNull(TEXT("RestoreJoint makes a Joint actor"), Restored))
		{
			TestTrue(TEXT("It plays w again"), Restored->GetPlayingJointNode() == FindNode(Restored->GetJointManager(), Ids, TEXT("w")));
			const UJointScriptingTestFragment_Wait* Wait = Cast<UJointScriptingTestFragment_Wait>(FindNode(Restored->GetJointManager(), Ids, TEXT("w.wait")));
			TestTrue(TEXT("w.wait is playing"), Wait && Wait->IsNodeBegunPlay());
			TestEqual(TEXT("w.wait's SaveGame property is restored"), Wait ? Wait->Counter : -1, 7);
			TestTrue(TEXT("a played as part of the restore"), FindNode(Restored->GetJointManager(), Ids, TEXT("a"))->IsNodeEndedPlay());
			TestTrue(TEXT("The restored playback can be saved again"), UJointSubsystem::CanSaveJoint(Restored));

			FJointPlaybackSave Again;
			UJointSubsystem::CaptureJoint(Restored, Again);
			TestTrue(TEXT("Saving it again gives the same path"), Again.Path == Save.Path);
		}
	}

	{
		//A save of a graph that changed since: a node of the path and the playing node are gone.
		FJointPlaybackSave Changed = Save;
		Changed.Path.Insert(FGuid::NewGuid(), 1);
		Changed.PlayingNode = FGuid::NewGuid();
		FJointRestoreOptions Options;
		Options.FallbackNode = GuidOf(Ids, TEXT("c"));

		FStandaloneWorld World;
		AJointActor* Restored = UJointSubsystem::RestoreJoint(World.World, Changed, Options, nullptr);
		if (TestNotNull(TEXT("A changed save is restored"), Restored))
		{
			//c is the fallback: it plays live, then w.
			TestTrue(TEXT("It goes on from the fallback node to w"), Restored->GetPlayingJointNode() == FindNode(Restored->GetJointManager(), Ids, TEXT("w")));
		}
	}

	DestroyManager(Manager);
	return true;
}

#endif
