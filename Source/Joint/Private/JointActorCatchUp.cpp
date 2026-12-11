//Copyright 2022~2024 DevGrain. All Rights Reserved.

// AJointActor: applying node transitions late (catch-up), and save / restore of a playback.
// See Docs/JointPlaybackCatchUpPlan.md.

#include "JointActor.h"

#include "Joint.h"
#include "JointLogChannels.h"
#include "JointManager.h"
#include "Node/JointNodeBase.h"
#include "Settings/JointRuntimeSettings.h"

#include "Engine/World.h"
#include "GameFramework/GameStateBase.h"
#include "Net/Core/PushModel/PushModel.h"
#include "Serialization/MemoryReader.h"
#include "Serialization/MemoryWriter.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"
#include "UObject/UnrealType.h"

namespace JointCatchUp
{
	/** The node and its sub nodes, parents first, in the order they begin. */
	void ForEachNode(UJointNodeBase* Node, const TFunctionRef<void(UJointNodeBase*, UJointNodeBase* Parent)>& Visit, UJointNodeBase* Parent = nullptr)
	{
		if (!Node) return;

		Visit(Node, Parent);

		for (UJointNodeBase* SubNode : Node->SubNodes)
		{
			ForEachNode(SubNode, Visit, Node);
		}
	}

	bool HasSaveGameProperties(const UObject* Object)
	{
		for (TFieldIterator<FProperty> It(Object->GetClass()); It; ++It)
		{
			if (It->HasAnyPropertyFlags(CPF_SaveGame)) return true;
		}
		return false;
	}

	struct FChannelKey
	{
		FGameplayTag Channel;
		TWeakObjectPtr<UObject> Target;

		bool operator==(const FChannelKey& Other) const { return Channel == Other.Channel && Target == Other.Target; }

		friend uint32 GetTypeHash(const FChannelKey& Key) { return HashCombine(GetTypeHash(Key.Channel), GetTypeHash(Key.Target)); }
	};
}

bool AJointActor::IsCatchingUp() const
{
	return CurrentCatchUpContext.IsCatchingUp();
}

FJointCatchUpContext AJointActor::GetCatchUpContext() const
{
	return CurrentCatchUpContext;
}

EJointCatchUpDecision AJointActor::GetCatchUpDecision(const UJointNodeBase* Node) const
{
	if (!IsCatchingUp() || !Node) return EJointCatchUpDecision::None;

	const EJointCatchUpDecision* Decision = CurrentCatchUpDecisions.Find(Node);
	return Decision ? *Decision : EJointCatchUpDecision::None;
}

FJointCatchUpRule AJointActor::AdjustCatchUpRule_Implementation(UJointNodeBase* Node, const FJointCatchUpContext& Context, const FJointCatchUpRule& Rule) const
{
	return Rule;
}

TArray<int32> AJointActor::SelectCatchUpChannelWinners_Implementation(FGameplayTag Channel, UObject* Target, const TArray<UJointNodeBase*>& Candidates) const
{
	return Candidates.IsEmpty() ? TArray<int32>() : TArray<int32>{Candidates.Num() - 1};
}

double AJointActor::GetEstimatedServerTime() const
{
	const UWorld* World = GetWorld();
	if (!World) return 0.0;
	if (HasAuthority()) return World->GetTimeSeconds();

	// The game state keeps the server's time corrected; one offset taken when the actor arrived drifts with the two worlds' frame times.
	// The world begins play on a client when the game state's first update arrives, so before that its time isn't set yet.
	const AGameStateBase* GameState = World->GetGameState();
	if (GameState && World->HasBegunPlay()) return GameState->GetServerWorldTimeSeconds();

	return World->GetTimeSeconds() + (bHasServerTimeOffset ? ServerTimeOffset : 0.0);
}

void AJointActor::AddPlaybackStep(const UJointNodeBase* Node)
{
	if (!Node) return;

	FJointPlaybackStep Step;
	Step.Index = NextStepIndex++;
	Step.NodeGuid = Node->GetNodeGuid();
	Step.ServerStartTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;

	PlayedSteps.Add(Step);
	PlaybackSnapshot.Steps.Add(Step);

	const UJointRuntimeSettings* Settings = UJointRuntimeSettings::Get();
	const int32 MaxSteps = FMath::Max(1, Settings ? Settings->MaxReplicatedPlaybackSteps : 32);
	if (PlaybackSnapshot.Steps.Num() > MaxSteps)
	{
		PlaybackSnapshot.Steps.RemoveAt(0, PlaybackSnapshot.Steps.Num() - MaxSteps);
	}
	MARK_PROPERTY_DIRTY_FROM_NAME(ThisClass, PlaybackSnapshot, this);
}

void AJointActor::QueueNewSteps()
{
	auto Queue = [this](const FJointPlaybackStep& Step)
	{
		if (Step.Index <= LastQueuedStepIndex) return;

		if (Step.Index > LastQueuedStepIndex + 1)
		{
			const int32 Missing = Step.Index - LastQueuedStepIndex - 1;
			if (LastQueuedStepIndex != INDEX_NONE)
			{
				UE_LOG(LogJoint, Warning, TEXT("%s: %d node transition(s) were replaced in the replicated history before this client applied them; they don't play here. Raise Project Settings > Plugins > Joint Runtime > Max Replicated Playback Steps."),
					*GetName(), Missing);
			}
			else
			{
				UE_LOG(LogJoint, Log, TEXT("%s: received after %d node transition(s) that are no longer in the replicated history."), *GetName(), Missing);
			}
		}

		FPendingPlaybackStep Pending;
		Pending.Step = Step;
		PendingSteps.Add(MoveTemp(Pending));
		LastQueuedStepIndex = Step.Index;
	};

	for (const FJointPlaybackStep& Step : PlaybackSnapshot.RestoredSteps) Queue(Step);
	for (const FJointPlaybackStep& Step : PlaybackSnapshot.Steps) Queue(Step);
}

void AJointActor::AdvancePendingSteps()
{
	if (bAdvancingSteps || bIsProcessingExecutionQueue || bExecutionHalted) return;
	if (PendingSteps.IsEmpty() && !bPendingLocalEnd) return;
	if (!JointManager) return;

	TGuardValue<bool> Guard(bAdvancingSteps, true);

	if (!bIsJointStarted)
	{
		MarkAsStarted();
		NotifyStartJoint();
		OnJointStartedDelegate.Broadcast(this);
		BeginManagerFragments();
	}

	while (!PendingSteps.IsEmpty())
	{
		// Transitions can arrive while one is applied (the server moves on within the same frame): plan again when an unplanned one is next.
		if (!PendingSteps[0].bPlanned) PlanPendingSteps();

		FPendingPlaybackStep Step = MoveTemp(PendingSteps[0]);
		PendingSteps.RemoveAt(0);

		ApplyPendingStep(Step);

		// A breakpoint halted the queue: the rest waits for the resume (ProcessExecutionQueue advances again once it drains).
		if (bExecutionHalted) return;
	}

	if (bPendingLocalEnd)
	{
		bPendingLocalEnd = false;
		ApplyLocalEnd();
		CurrentCatchUpContext = FJointCatchUpContext();
		CurrentCatchUpDecisions.Reset();
	}
}

void AJointActor::PlanPendingSteps()
{
	using namespace JointCatchUp;

	if (PendingSteps.IsEmpty() || !JointManager) return;

	// The last transition plays live when it is the node the server is playing now. When the Joint has ended, or a restore has no node to play,
	// every transition is a catch-up.
	const FJointPlaybackStep& Last = PendingSteps.Last().Step;
	const bool bLastIsLive = !bPendingLocalEnd && PlaybackSnapshot.State == EJointPlaybackState::Playing && !Last.bRestored
		&& Last.NodeGuid == PlaybackSnapshot.PlayingNodeGuid;
	const double Now = GetEstimatedServerTime();
	const double NewestStart = PendingSteps.Last().Step.ServerStartTime;

	TMap<FChannelKey, TArray<TPair<int32, UJointNodeBase*>>> Channels;
	TSet<FChannelKey> LiveChannels;

	for (int32 StepIndex = 0; StepIndex < PendingSteps.Num(); ++StepIndex)
	{
		FPendingPlaybackStep& Pending = PendingSteps[StepIndex];
		Pending.Decisions.Reset();
		Pending.bPlanned = true;
		Pending.bLive = bLastIsLive && StepIndex == PendingSteps.Num() - 1;

		UJointNodeBase* Base = JointManager->FindBaseNodeWithGuid(Pending.Step.NodeGuid);
		if (!Base) continue;

		if (Pending.bLive)
		{
			Pending.Context = FJointCatchUpContext();

			// The live node's channels win over every node of the catch-up.
			ForEachNode(Base, [&](UJointNodeBase* Node, UJointNodeBase*)
			{
				const FJointCatchUpRule Rule = AdjustCatchUpRule(Node, FJointCatchUpContext(), Node->ResolveCatchUpRule(FJointCatchUpContext()));
				if (Rule.Channel.IsValid()) LiveChannels.Add({Rule.Channel, Node->GetCatchUpChannelTarget()});
			});
			continue;
		}

		if (Pending.Step.bRestored)
		{
			Pending.Context.Reason = EJointCatchUpReason::Restore;
			Pending.Context.Age = TNumericLimits<double>::Max();
		}
		else
		{
			Pending.Context.Reason = bHasAppliedStep ? EJointCatchUpReason::Missed : EJointCatchUpReason::LateJoin;
			// Without the server's time (no game state, no creation data), the newest transition stands in for now.
			const bool bKnowsServerTime = HasAuthority() || bHasServerTimeOffset || (GetWorld() && GetWorld()->GetGameState() && GetWorld()->HasBegunPlay());
			const double Reference = bKnowsServerTime ? FMath::Max(Now, NewestStart) : NewestStart;
			Pending.Context.Age = FMath::Max(0.0, Reference - Pending.Step.ServerStartTime);
		}

		ForEachNode(Base, [&](UJointNodeBase* Node, UJointNodeBase* Parent)
		{
			if (Parent && Pending.Decisions.FindRef(Parent) != EJointCatchUpDecision::Played)
			{
				Pending.Decisions.Add(Node, EJointCatchUpDecision::Skipped);
				return;
			}

			const FJointCatchUpRule Rule = AdjustCatchUpRule(Node, Pending.Context, Node->ResolveCatchUpRule(Pending.Context));

			bool bPlays = true;
			switch (Rule.Policy)
			{
			case EJointCatchUpPolicy::Skip:
				bPlays = false;
				break;
			case EJointCatchUpPolicy::PlayIfRecent:
				bPlays = Pending.Context.Reason != EJointCatchUpReason::Restore && Pending.Context.Age <= Rule.MaxAge;
				break;
			default:
				break;
			}

			Pending.Decisions.Add(Node, bPlays ? EJointCatchUpDecision::Played : EJointCatchUpDecision::Skipped);

			if (bPlays && Rule.Channel.IsValid())
			{
				Channels.FindOrAdd({Rule.Channel, Node->GetCatchUpChannelTarget()}).Add({StepIndex, Node});
			}
		});
	}

	// Of each channel, only the winners play; none when the live node has the channel.
	for (TPair<FChannelKey, TArray<TPair<int32, UJointNodeBase*>>>& Pair : Channels)
	{
		TSet<int32> Winners;
		if (!LiveChannels.Contains(Pair.Key))
		{
			TArray<UJointNodeBase*> Candidates;
			for (const TPair<int32, UJointNodeBase*>& Candidate : Pair.Value) Candidates.Add(Candidate.Value);

			for (const int32 Winner : SelectCatchUpChannelWinners(Pair.Key.Channel, Pair.Key.Target.Get(), Candidates)) Winners.Add(Winner);
		}

		for (int32 Index = 0; Index < Pair.Value.Num(); ++Index)
		{
			if (Winners.Contains(Index)) continue;

			PendingSteps[Pair.Value[Index].Key].Decisions.Add(Pair.Value[Index].Value, EJointCatchUpDecision::Superseded);
		}
	}

	// A node that doesn't play takes its sub nodes with it.
	for (FPendingPlaybackStep& Pending : PendingSteps)
	{
		if (Pending.bLive) continue;

		UJointNodeBase* Base = JointManager->FindBaseNodeWithGuid(Pending.Step.NodeGuid);
		ForEachNode(Base, [&](UJointNodeBase* Node, UJointNodeBase* Parent)
		{
			if (Parent && Pending.Decisions.FindRef(Parent) != EJointCatchUpDecision::Played && Pending.Decisions.FindRef(Node) == EJointCatchUpDecision::Played)
			{
				Pending.Decisions.Add(Node, EJointCatchUpDecision::Skipped);
			}
		});
	}
}

void AJointActor::ApplyPendingStep(FPendingPlaybackStep& Pending)
{
	if (PlayingJointNode)
	{
		ReleaseEventsFromPlayingJointNode_Implementation();
		EndPlayPlayingJointNode_Implementation();
	}

	CurrentCatchUpContext = Pending.bLive ? FJointCatchUpContext() : Pending.Context;
	CurrentCatchUpDecisions = Pending.bLive ? TMap<const UJointNodeBase*, EJointCatchUpDecision>() : MoveTemp(Pending.Decisions);

	ResolvePlayingJointNode(Pending.Step.NodeGuid);
	bHasAppliedStep = true;

	if (!PlayingJointNode) return;

	// A catch-up base node that doesn't play: nothing of it begins.
	if (!Pending.bLive && GetCatchUpDecision(PlayingJointNode) != EJointCatchUpDecision::Played) return;

	BindEventsOnPlayingJointNode_Implementation();
	BeginPlayPlayingJointNode_Implementation();
}

void AJointActor::CollectPlaybackNodes(TArray<UJointNodeBase*>& OutNodes) const
{
	if (!JointManager) return;

	auto Collect = [&OutNodes](UJointNodeBase* Node, UJointNodeBase*) { OutNodes.AddUnique(Node); };

	for (UJointNodeBase* Node : JointManager->Nodes) JointCatchUp::ForEachNode(Node, Collect);
	for (UJointNodeBase* Node : JointManager->ManagerFragments) JointCatchUp::ForEachNode(Node, Collect);
}

bool AJointActor::CanSavePlayback(FString* OutReason) const
{
	auto Fail = [OutReason](const FString& Reason)
	{
		if (OutReason) *OutReason = Reason;
		return false;
	};

	if (!HasAuthority()) return Fail(TEXT("Only the authority can save a playback."));
	if (!JointManager) return Fail(TEXT("The Joint actor has no Joint manager."));
	if (!bIsJointStarted || bIsJointEnded || PlaybackSnapshot.State != EJointPlaybackState::Playing) return Fail(TEXT("The Joint isn't playing."));
	if (!PlayingJointNode) return Fail(TEXT("No base node is playing."));
	if (IsCatchingUp() || !PendingSteps.IsEmpty()) return Fail(TEXT("The Joint is catching up."));

	for (const UJointNodeBase* Node : KnownActiveNodes)
	{
		if (Node && Node->IsNodeActive() && Node->bBlocksSave)
		{
			return Fail(FString::Printf(TEXT("The active node %s blocks saving (bBlocksSave)."), *Node->GetName()));
		}
	}

	return true;
}

bool AJointActor::CapturePlayback(FJointPlaybackSave& OutSave, FString& OutError) const
{
	if (!CanSavePlayback(&OutError)) return false;

	OutSave = FJointPlaybackSave();
	OutSave.Manager = PlaybackSnapshot.ManagerSource.Get();
	OutSave.PlayingNode = PlayingJointNode->GetNodeGuid();

	// Every transition but the last one, which is the playing node.
	for (int32 Index = 0; Index < PlayedSteps.Num() - 1; ++Index)
	{
		OutSave.Path.Add(PlayedSteps[Index].NodeGuid);
	}

	TArray<UJointNodeBase*> Nodes;
	CollectPlaybackNodes(Nodes);
	for (UJointNodeBase* Node : Nodes)
	{
		if (!Node || !JointCatchUp::HasSaveGameProperties(Node)) continue;

		FJointNodeSaveData& Data = OutSave.Nodes.AddDefaulted_GetRef();
		Data.NodeGuid = Node->GetNodeGuid();

		FMemoryWriter Writer(Data.Data, true);
		FObjectAndNameAsStringProxyArchive Archive(Writer, true);
		Archive.ArIsSaveGame = true;
		Node->Serialize(Archive);
	}

	return true;
}

bool AJointActor::RestorePlayback(const FJointPlaybackSave& Save, const FJointRestoreOptions& Options, FString& OutError)
{
	if (!HasAuthority())
	{
		OutError = TEXT("Only the authority can restore a playback.");
		return false;
	}
	if (!JointManager)
	{
		OutError = TEXT("The Joint actor has no Joint manager: set it first (UJointSubsystem::CreateJoint).");
		return false;
	}
	if (bIsJointStarted || PlaybackSnapshot.State != EJointPlaybackState::Preparing)
	{
		OutError = TEXT("The Joint has already started.");
		return false;
	}

	// The SaveGame properties, before anything plays.
	TArray<UJointNodeBase*> Nodes;
	CollectPlaybackNodes(Nodes);
	for (const FJointNodeSaveData& Data : Save.Nodes)
	{
		UJointNodeBase* const* Found = Nodes.FindByPredicate([&Data](const UJointNodeBase* Node) { return Node && Node->GetNodeGuid() == Data.NodeGuid; });
		if (!Found)
		{
			UE_LOG(LogJoint, Warning, TEXT("%s: the saved node %s is not in %s anymore; its saved properties are dropped."), *GetName(), *Data.NodeGuid.ToString(), *GetNameSafe(JointManager));
			continue;
		}

		FMemoryReader Reader(Data.Data, true);
		FObjectAndNameAsStringProxyArchive Archive(Reader, true);
		Archive.ArIsSaveGame = true;
		(*Found)->Serialize(Archive);
	}

	const double Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;

	PlayedSteps.Reset();
	NextStepIndex = 0;
	PlaybackSnapshot.Steps.Reset();
	PlaybackSnapshot.RestoredSteps.Reset();

	for (const FGuid& Guid : Save.Path)
	{
		if (!JointManager->FindBaseNodeWithGuid(Guid))
		{
			UE_LOG(LogJoint, Warning, TEXT("%s: the saved base node %s is not in %s anymore; it is left out of the restore."), *GetName(), *Guid.ToString(), *GetNameSafe(JointManager));
			continue;
		}

		FJointPlaybackStep Step;
		Step.Index = NextStepIndex++;
		Step.NodeGuid = Guid;
		Step.ServerStartTime = Now;
		Step.bRestored = true;
		PlayedSteps.Add(Step);
		PlaybackSnapshot.RestoredSteps.Add(Step);
	}

	UJointNodeBase* Live = JointManager->FindBaseNodeWithGuid(Save.PlayingNode);
	if (!Live && Save.PlayingNode.IsValid())
	{
		Live = JointManager->FindBaseNodeWithGuid(Options.FallbackNode);
		UE_LOG(LogJoint, Warning, TEXT("%s: the saved playing node %s is not in %s anymore; %s."), *GetName(), *Save.PlayingNode.ToString(), *GetNameSafe(JointManager),
			Live ? *FString::Printf(TEXT("playing the fallback node %s"), *Live->GetName()) : TEXT("the Joint ends after the restore"));
	}

	PlaybackSnapshot.State = EJointPlaybackState::Playing;
	PlaybackSnapshot.JointServerStartTime = Now;
	PlaybackSnapshot.NodeServerStartTime = Now;
	PlaybackSnapshot.PlayingNodeGuid = Live ? Live->GetNodeGuid() : FGuid();
	if (Live) AddPlaybackStep(Live);
	MARK_PROPERTY_DIRTY_FROM_NAME(ThisClass, PlaybackSnapshot, this);
	++PlaybackSnapshot.Revision;
	ForceNetUpdate();

#if WITH_EDITOR
	if (FJointModule* Module = &FModuleManager::GetModuleChecked<FJointModule>("Joint"); Module != nullptr && Module->JointDebuggerJointBeginPlayNotification.IsBound())
	{
		Module->JointDebuggerJointBeginPlayNotification.ExecuteIfBound(this, this->JointGuid);
	}
#endif

	CacheNodesForNetworking();
	TryApplyPlaybackSnapshot();

	if (!Live) EndJoint();

	return true;
}
