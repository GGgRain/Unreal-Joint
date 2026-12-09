//Copyright 2022~2024 DevGrain. All Rights Reserved.


#include "JointActor.h"

#include "Node/JointFragment.h"
#include "JointManager.h"
#include "Node/JointNodeBase.h"
#include "Joint.h"
#include "JointLogChannels.h"
#include "SubSystem/JointSubsystem.h"
#include "Settings/JointRuntimeSettings.h"

#include "Engine/ActorChannel.h"
#include "Misc/PackageName.h"
#include "Net/DataBunch.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPath.h"
#include "Engine/World.h"
#include "Engine/GameInstance.h"

#include "Kismet/GameplayStatics.h"
#include "Net/Core/PushModel/PushModel.h"
#include "Net/UnrealNetwork.h"
#include "TimerManager.h"

#include "Misc/EngineVersionComparison.h"

//Debug related macro.
#define DEBUG_ShowNodeEvent 0 && WITH_EDITOR
#define DEBUG_ShowNodeEvent_BeginPlay 1 && DEBUG_ShowNodeEvent
#define DEBUG_ShowNodeEvent_EndPlay 1 && DEBUG_ShowNodeEvent
#define DEBUG_ShowNodeEvent_Pending 1 && DEBUG_ShowNodeEvent

#define DEBUG_ShowJointEvent 0 && WITH_EDITOR
#define DEBUG_ShowJointEvent_SetJoint 1 && DEBUG_ShowJointEvent
#define DEBUG_ShowJointEvent_StartJoint 1 && DEBUG_ShowJointEvent
#define DEBUG_ShowJointEvent_EndJoint 1 && DEBUG_ShowJointEvent
#define DEBUG_ShowJointEvent_DiscardJoint 0 && DEBUG_ShowJointEvent
#define DEBUG_ShowJointEvent_DestroyJoint 0 && DEBUG_ShowJointEvent
#define DEBUG_ShowJointEvent_PlayNextNode 1 && DEBUG_ShowJointEvent
#define DEBUG_ShowJointEvent_SetPlayingNode 1 && DEBUG_ShowJointEvent
#define DEBUG_ShowJointEvent_PopExecutionQueue 1 && DEBUG_ShowJointEvent


#define DEBUG_ShowReplication 0 && WITH_EDITOR

// Define to use new replication system introduced in UE 5.1.0.
#define USE_NEW_REPLICATION !UE_VERSION_OLDER_THAN(5, 1, 0) && true

#define JOINT_NET_CONTEXT(Object) \
	(UKismetSystemLibrary::IsStandalone(Object) ? TEXT("Standalone") : \
	UKismetSystemLibrary::IsDedicatedServer(Object) ? TEXT("Dedicated Server") : \
	UKismetSystemLibrary::IsServer(Object) ? TEXT("Listen Server (Client_Host)") : \
	TEXT("Client"))

#define JOINT_DEBUG_LOG(Object, Color, Format, ...) \
	do { \
		if (UWorld* World = (Object)->GetWorld()) { \
			if (APlayerController* PC = UGameplayStatics::GetPlayerController(World, 0)) { \
				const FString Msg = FString::Printf( \
					Format, \
					JOINT_NET_CONTEXT(Object), \
					*PC->GetName(), \
					*(Object)->GetName(), \
					##__VA_ARGS__ \
				); \
				if (GEngine) { \
					GEngine->AddOnScreenDebugMessage(-1, 15.0f, Color, Msg); \
				} \
				UE_LOG(LogJoint, Log, TEXT("%s"), *Msg); \
			} \
		} \
	} while (0)


// Sets default values
AJointActor::AJointActor()
{
	//Joint Actor can not tick.
	PrimaryActorTick.bCanEverTick = false;

	bReplicates = true;

#if USE_NEW_REPLICATION

	bReplicateUsingRegisteredSubObjectList = true;

#endif

	bAlwaysRelevant = true;

	ImplementAbilitySystemComponent();

	JointGuid = FGuid::NewGuid();
}

UAbilitySystemComponent* AJointActor::GetAbilitySystemComponent() const
{
	return AbilitySystemComponent;
}

void AJointActor::ImplementAbilitySystemComponent()
{
	AbilitySystemComponent = CreateDefaultSubobject<UAbilitySystemComponent>(TEXT("AbilitySystemComponent"));
	AbilitySystemComponent->SetIsReplicated(true);
}

void AJointActor::OnRep_PlaybackSnapshot()
{
#if DEBUG_ShowReplication
	JOINT_DEBUG_LOG(this, FColor::Orange, TEXT("%s, %s, %s: OnRep_PlaybackSnapshot, Revision : %u"),
	               PlaybackSnapshot.Revision);

#endif
	PrepareRuntimeJointManager(PlaybackSnapshot.ManagerSource);
	TryApplyPlaybackSnapshot();
}

void AJointActor::ProcessExecutionQueue(bool bForceTakeHandle)
{
	// if bForceTakeHandle is true, we allow re-entrance into this function. This is useful when we want to process the queue right now even if it is already being processed.
	// set bIsProcessingExecutionQueue to false if we have to force take the handle.
	bIsProcessingExecutionQueue = !bForceTakeHandle && bIsProcessingExecutionQueue;
	 
	if ( bIsProcessingExecutionQueue ) return;
	
	bIsProcessingExecutionQueue = true;
	
	// check bIsProcessingExecutionQueue here to let it stop 
	while (ExecutionQueue.Num() > 0 && bIsProcessingExecutionQueue )
	{
		PopExecutionQueue();
	}

	bIsProcessingExecutionQueue = false;

	// Transitions that arrived while the queue was busy (or halted by the debugger) are applied once it has drained.
	if (!bExecutionHalted) AdvancePendingSteps();
}

void AJointActor::EnqueueExecutionElement(const FJointActorExecutionElement& NewElement)
{
	// Queued by the element being processed: it runs before the elements that were waiting, the way a call made in that element would have.
	if (ExecutionInsertIndex != INDEX_NONE && ExecutionInsertIndex <= ExecutionQueue.Num())
	{
		ExecutionQueue.Insert(NewElement, ExecutionInsertIndex);
		++ExecutionInsertIndex;
		return;
	}

	ExecutionQueue.Add(NewElement);
}

void AJointActor::PopExecutionQueue()
{
	const FJointActorExecutionElement Item = ExecutionQueue[0];
	
#if WITH_EDITOR
	
	if (CheckDebuggerWantToHaltExecution(Item))
	{
		//If the debugger has breakpoint for this node, stop the execution here.
		bIsProcessingExecutionQueue = false;
		bExecutionHalted = true;

		return;
	}
#endif

	bExecutionHalted = false;
	
#if DEBUG_ShowJointEvent_PopExecutionQueue
	
	FString LeftInQueue;
	for (int32 i = 1; i < ExecutionQueue.Num(); i++)
	{
		LeftInQueue += FString::Printf(TEXT("%s ( %s ), "), 
			ExecutionQueue[i].TargetNode.IsValid() ? *ExecutionQueue[i].TargetNode->GetName() : *FString("None"),
			*UEnum::GetValueAsString(ExecutionQueue[i].ExecutionType));
	}
	
	JOINT_DEBUG_LOG(this, FColor::Silver, TEXT("%s, %s, %s: PopExecutionQueue - Begin, Node : %s, Execution Type : %s, Left in Queue : ( %s )"),
	               Item.TargetNode.IsValid() ? *Item.TargetNode->GetName() : *FString("None"),
	               *UEnum::GetValueAsString(Item.ExecutionType),
	               *LeftInQueue);

#endif
	
	// What this element queues goes to the front, in the order it is queued (see ExecutionInsertIndex).
	TGuardValue<int32> InsertIndexGuard(ExecutionInsertIndex, 0);

	switch (Item.ExecutionType)
	{
	case EJointActorExecutionType::PreBeginPlay:
		ExecutionQueue.RemoveAt(0);
		ProcessPreNodeBeginPlay(Item.TargetNode.Get());
		break;
	case EJointActorExecutionType::PostBeginPlay:
		ExecutionQueue.RemoveAt(0);
		ProcessPostNodeBeginPlay(Item.TargetNode.Get());
		break;
	case EJointActorExecutionType::PrePending:
		ExecutionQueue.RemoveAt(0);
		ProcessPreMarkNodeAsPending(Item.TargetNode.Get());
		break;
	case EJointActorExecutionType::PostPending:
		ExecutionQueue.RemoveAt(0);
		ProcessPostMarkNodeAsPending(Item.TargetNode.Get());
		break;
	case EJointActorExecutionType::PreEndPlay:
		ExecutionQueue.RemoveAt(0);
		ProcessPreNodeEndPlay(Item.TargetNode.Get());
		break;
	case EJointActorExecutionType::PostEndPlay:
		ExecutionQueue.RemoveAt(0);
		ProcessPostNodeEndPlay(Item.TargetNode.Get());
		break;
	case EJointActorExecutionType::None:
		// Nothing to do, but it must leave the queue: the loop would take it again forever.
		ExecutionQueue.RemoveAt(0);
		break;
	}
	
#if DEBUG_ShowJointEvent_PopExecutionQueue
	
	FString LeftInQueue_After;
	for (int32 i = 0; i < ExecutionQueue.Num(); i++)
	{
		LeftInQueue_After += FString::Printf(TEXT("%s ( %s ), "), 
			ExecutionQueue[i].TargetNode.IsValid() ? *ExecutionQueue[i].TargetNode->GetName() : *FString("None"),
			*UEnum::GetValueAsString(ExecutionQueue[i].ExecutionType));
	}
	
	JOINT_DEBUG_LOG(this, FColor::Silver, TEXT("%s, %s, %s: PopExecutionQueue - End, Node : %s, Execution Type : %s, Left in Queue : ( %s )"),
	               Item.TargetNode.IsValid() ? *Item.TargetNode->GetName() : *FString("None"),
	               *UEnum::GetValueAsString(Item.ExecutionType),
	               *LeftInQueue_After);
	
#endif
	
	
}

void AJointActor::ClearExecutionQueue()
{
	ExecutionQueue.Empty();
}

void AJointActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(StartReadinessRetryHandle);
		GetWorld()->GetTimerManager().ClearTimer(DeferredEndJointHandle);
		GetWorld()->GetTimerManager().ClearTimer(DestroyAfterEndHandle);
	}
	ApplyLocalEnd();
	
	Super::EndPlay(EndPlayReason);
}

UJointNodeBase* AJointActor::GetPlayingJointNode()
{
	return PlayingJointNode;
}

void AJointActor::OnRep_CachedNodesForNetworking(
	const TArray<UJointNodeBase*>& PreviousCachedNodesForNetworking)
{
	// ATM, CachedNodesForNetworking is already updated with the new value when this function is called - so we can compare it with the previous value.
	
#if USE_NEW_REPLICATION
	
	if (IsUsingRegisteredSubObjectList())
	{
		// Find the attributes that got removed
		for (UJointNodeBase* PreviousNode : PreviousCachedNodesForNetworking)
		{
			if (PreviousNode)
			{
				const bool bWasRemoved = CachedNodesForNetworking.Find(PreviousNode) == INDEX_NONE;
				
				if (bWasRemoved)
				{
					RemoveReplicatedSubObject(PreviousNode);
				}
			}
		}

		// Find the attributes that got added
		for (UJointNodeBase* CurNodes : CachedNodesForNetworking)
		{
			if (IsValid(CurNodes))
			{
				//Check whether it is added newly.
				const bool bIsAdded = PreviousCachedNodesForNetworking.Find(CurNodes) == INDEX_NONE;
				
				//If it is added newly, register it.
				if (bIsAdded)
				{
					AddReplicatedSubObject(CurNodes);
				}
			}
		}
	}
	
#endif

	/* Clean Up code for removed nodes.
	for (UJointNodeBase* PreviousNode : PreviousCachedNodesForNetworking)
	{
		if (PreviousNode && CachedNodesForNetworking.Find(PreviousNode) == INDEX_NONE)
		{

		}
	}
	*/
}

void AJointActor::RequestSetJointManager_Implementation(UJointManager* NewJointManager)
{
	if (HasAuthority())
	{
		PlaybackSnapshot.ManagerSource = NewJointManager;
		PlaybackSnapshot.State = EJointPlaybackState::Preparing;
		MARK_PROPERTY_DIRTY_FROM_NAME(ThisClass, PlaybackSnapshot, this);
		PlaybackSnapshot.PlayingNodeGuid.Invalidate();
		PlaybackSnapshot.JointServerStartTime = 0.0;
		PlaybackSnapshot.NodeServerStartTime = 0.0;
		MARK_PROPERTY_DIRTY_FROM_NAME(ThisClass, PlaybackSnapshot, this);
		++PlaybackSnapshot.Revision;
		ForceNetUpdate();
	}

	PrepareRuntimeJointManager(NewJointManager);
}

void AJointActor::PrepareRuntimeJointManager(UJointManager* SourceManager)
{
	if (!SourceManager)
	{
		return;
	}

	// The multicast and replicated source can arrive in either order. Construct only
	// one runtime copy per source so a late RepNotify cannot reset live graph state.
	if (JointManager && PreparedManagerSource == SourceManager)
	{
		TryApplyPlaybackSnapshot();
		return;
	}

	UJointManager* DuplicatedJointManager = DuplicateObject<UJointManager>(SourceManager, this);
	if (!DuplicatedJointManager)
	{
		return;
	}

#if WITH_EDITOR
	OriginalJointManager = SourceManager;
#endif

	JointManager = DuplicatedJointManager;
	PreparedManagerSource = SourceManager;

	// Replicated fragments may carry context needed by the readiness gate.
	// CacheNodesForNetworking is authority-only internally.
	CacheNodesForNetworking();
	OnRuntimeJointManagerPrepared();

#if DEBUG_ShowJointEvent_SetJoint
	JOINT_DEBUG_LOG(this, FColor::Emerald, TEXT("%s, %s, %s: Joint Set, Joint Manager : %s"), *JointManager->GetName());
#endif

	TryApplyPlaybackSnapshot();
}

UJointManager* AJointActor::GetJointManager()
{
	return JointManager;
}

void AJointActor::OnRuntimeJointManagerPrepared()
{
}

bool AJointActor::IsExternalRuntimeContextReady() const
{
	return true;
}

bool AJointActor::ApplyExternalRuntimeContext()
{
	return true;
}

void AJointActor::NotifyRuntimeContextChanged()
{
	TryApplyPlaybackSnapshot();
}

void AJointActor::ScheduleStartReadinessRetry()
{
	if (!GetWorld() || StartReadinessRetryHandle.IsValid())
	{
		return;
	}

	GetWorld()->GetTimerManager().SetTimer(
		StartReadinessRetryHandle, this, &AJointActor::TryApplyPlaybackSnapshot, 0.05f, true);
}

void AJointActor::TryApplyPlaybackSnapshot()
{
	if (PlaybackSnapshot.State == EJointPlaybackState::Preparing ||
		PlaybackSnapshot.Revision <= LocallyAppliedPlaybackRevision)
	{
		return;
	}

	if (PlaybackSnapshot.State == EJointPlaybackState::Ended && !JointManager)
	{
		// Nothing can be played without the runtime graph.
		ApplyLocalEnd();
		LocallyAppliedPlaybackRevision = PlaybackSnapshot.Revision;
		return;
	}

	if (!JointManager || !IsExternalRuntimeContextReady() || !ApplyExternalRuntimeContext())
	{
		ScheduleStartReadinessRetry();
		return;
	}

	if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(StartReadinessRetryHandle);
	}

	QueueNewSteps();
	if (PlaybackSnapshot.State == EJointPlaybackState::Ended) bPendingLocalEnd = true;
	LocallyAppliedPlaybackRevision = PlaybackSnapshot.Revision;

	AdvancePendingSteps();
}

void AJointActor::ApplyLocalEnd()
{
	if (bIsJointEnded)
	{
		return;
	}

	if (GetWorld())
	{
		GetWorld()->GetTimerManager().ClearTimer(StartReadinessRetryHandle);
	}

	// The end isn't a resume: transitions not applied yet, and nodes stopped by the debugger before they begin, must not begin now
	// (ending the active nodes below runs the queue).
	PendingSteps.Reset();
	bPendingLocalEnd = false;
	if (bExecutionHalted)
	{
		ExecutionQueue.RemoveAll([](const FJointActorExecutionElement& Element) { return Element.ExecutionType == EJointActorExecutionType::PreBeginPlay; });
		bExecutionHalted = false;
	}

	ReleaseEventsFromPlayingJointNode_Implementation();
	EndPlayPlayingJointNode_Implementation();
	EndManagerFragments();
	ForceEndAllKnownActiveNodes();
	MarkAsEnded();
	NotifyEndJoint();
	OnJointEndedDelegate.Broadcast(this);
}

void AJointActor::OnNotifiedCurrentNodePending(UJointNodeBase* Node)
{
#if DEBUG_ShowNodeEvent_Pending
	
	JOINT_DEBUG_LOG(this, FColor::Yellow, TEXT("%s, %s, %s: OnNotifiedCurrentNodePending, Node : %s "),
	               Node ? *Node->GetName() : *FString("None"));

#endif

	//On Client side, stop the current playing Joint.
	RequestNodeEndPlay(PlayingJointNode);

	//Let it move only when this client has the authority over the actor.
	//This little shit does work like freaking flip flop every time when try to do it from scratch.
	//This is because setting off the Joint manager and actor properly takes a deeper understanding of replication and networking.
	//Maybe I have to mention about it on the tutorial or other stuffs.
}

void AJointActor::OnNotifiedCurrentNodeEnded(UJointNodeBase* Node)
{
	// A node played as a catch-up (a restore on the server) completes at once; the next transition is already known.
	if (HasAuthority() && !IsCatchingUp())
	{
		PlayNextNode();
	}
}

void AJointActor::ReleaseEventsFromPlayingJointNode_Implementation()
{
	//Remove old delegate
	if (PlayingJointNode == nullptr) return;

	PlayingJointNode->OnJointNodeMarkedAsPendingDelegate.RemoveAll(this);

	PlayingJointNode->OnJointNodeEndDelegate.RemoveAll(this);
}

void AJointActor::BindEventsOnPlayingJointNode_Implementation()
{
	if (PlayingJointNode == nullptr) return;

	//Bind delegate
	PlayingJointNode->OnJointNodeMarkedAsPendingDelegate.RemoveAll(this);

	PlayingJointNode->OnJointNodeEndDelegate.RemoveAll(this);


	PlayingJointNode->OnJointNodeMarkedAsPendingDelegate.AddDynamic(
		this, &AJointActor::OnNotifiedCurrentNodePending);

	PlayingJointNode->OnJointNodeEndDelegate.AddDynamic(
		this, &AJointActor::OnNotifiedCurrentNodeEnded);
}

void AJointActor::ResolvePlayingJointNode(FGuid NewPlayingJointNodeGuid)
{
	// Every peer independently duplicates the graph. A raw UObject RPC parameter can
	// be unmapped or can identify the server subobject instead of the local graph node.
	PlayingJointNode = JointManager && NewPlayingJointNodeGuid.IsValid()
		? JointManager->FindBaseNodeWithGuid(NewPlayingJointNodeGuid) : nullptr;
	if (NewPlayingJointNodeGuid.IsValid() && !PlayingJointNode)
	{
		UE_LOG(LogJoint, Error,
			TEXT("Joint %s could not resolve playing node Guid %s in local runtime manager %s."),
			*GetNameSafe(this), *NewPlayingJointNodeGuid.ToString(), *GetNameSafe(JointManager));
	}

	//Reload the node's activity related flags.
	if (PlayingJointNode) RequestReloadNode(PlayingJointNode, true);

#if DEBUG_ShowJointEvent_SetPlayingNode
	
	JOINT_DEBUG_LOG(this, FColor::Emerald, TEXT("%s, %s, %s: Joint Set PlayingNode, New Node : %s"),
	               PlayingJointNode ? *PlayingJointNode->GetName() : *FString("Null"));

#endif
}

void AJointActor::BeginPlayPlayingJointNode_Implementation()
{
	if (PlayingJointNode)
	{
		if (OnJointBaseNodePlayedDelegate.IsBound())
		{
			OnJointBaseNodePlayedDelegate.Broadcast(this, PlayingJointNode);
		}
		RequestNodeBeginPlay(PlayingJointNode);
	}
}

void AJointActor::EndPlayPlayingJointNode_Implementation()
{
	if (PlayingJointNode)
	{
		RequestNodeEndPlay(PlayingJointNode);
	}
}

UJointNodeBase* AJointActor::PickUpNewNodeFrom(const TArray<UJointNodeBase*>& TestTargetNodes)
{
	for (UJointNodeBase* TargetNode : TestTargetNodes)
	{
		if (!TargetNode) continue;

		return TargetNode;
	}

	return nullptr;
}

bool AJointActor::IsJointStarted()
{
	return bIsJointStarted;
}

bool AJointActor::IsJointEnded()
{
	return bIsJointEnded;
}

void AJointActor::StartJoint_Implementation()
{
	if (IsJointStarted() || PlaybackSnapshot.State != EJointPlaybackState::Preparing) return;

	if (JointManager == nullptr) return;

	UJointNodeBase* InitialNode = PickUpNewNodeFrom(JointManager->StartNodes);
	if (InitialNode) AddPlaybackStep(InitialNode);
	PlaybackSnapshot.State = EJointPlaybackState::Playing;
	PlaybackSnapshot.PlayingNodeGuid = InitialNode ? InitialNode->GetNodeGuid() : FGuid();
	PlaybackSnapshot.JointServerStartTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
	PlaybackSnapshot.NodeServerStartTime = PlaybackSnapshot.JointServerStartTime;
	MARK_PROPERTY_DIRTY_FROM_NAME(ThisClass, PlaybackSnapshot, this);
	++PlaybackSnapshot.Revision;
	ForceNetUpdate();

#if DEBUG_ShowJointEvent_StartJoint

	JOINT_DEBUG_LOG(this, FColor::Emerald, TEXT("%s, %s, %s: JointStarted, Joint Manager : %s"), *JointManager->GetName());

#endif

#if WITH_EDITOR

	if (FJointModule* Module = &FModuleManager::GetModuleChecked<FJointModule>("Joint"); Module != nullptr && Module->JointDebuggerJointBeginPlayNotification.IsBound())
	{
		Module->JointDebuggerJointBeginPlayNotification.ExecuteIfBound(this, this->JointGuid);
	}

#endif
	
	CacheNodesForNetworking();
	TryApplyPlaybackSnapshot();

	// Low-latency nudge. The replicated snapshot remains the durable contract.
	ProcessStartJoint();

	if (!InitialNode)
	{
		EndJoint();
	}
}

void AJointActor::EndJoint_Implementation()
{
	if (IsJointEnded() || bJointEndRequested) return;

	if (JointManager == nullptr) return;

	// A one-shot Joint can otherwise be spawned, started, ended and destroyed before
	// its actor channel is opened on clients. Delay the semantic end (not only Destroy)
	// so readiness-gated clients can observe the ordered Start/Node/End commands.
	const UJointRuntimeSettings* RuntimeSettings = UJointRuntimeSettings::Get();
	const float MinimumReplicatedLifetime = RuntimeSettings
		? RuntimeSettings->MinimumReplicatedPlaybackLifetime : 0.0f;
	if (HasAuthority() && GetNetMode() != NM_Standalone && GetWorld() &&
		MinimumReplicatedLifetime > 0.0f)
	{
		const double Elapsed = GetWorld()->GetTimeSeconds() - PlaybackSnapshot.JointServerStartTime;
		const double Remaining = MinimumReplicatedLifetime - Elapsed;
		if (Remaining > 0.0)
		{
			const FString GuardMessage = FString::Printf(
				TEXT("Joint replication lifetime guard hit for '%s': EndJoint arrived %.3fs after StartJoint, below the configured %.3fs minimum; delaying End by %.3fs. Reason: a one-shot Joint can otherwise finish Spawn/Start/End/Destroy before clients open its actor channel, causing missed nodes, dialogue, and widgets. Change it at Project Settings > Plugins > Joint Runtime > Networking > Minimum Replicated Playback Lifetime."),
				*GetNameSafe(this), Elapsed, MinimumReplicatedLifetime, Remaining);
			UE_LOG(LogJoint, Warning, TEXT("%s"), *GuardMessage);

#if WITH_EDITOR
			if (GEngine)
			{
				GEngine->AddOnScreenDebugMessage(-1, 12.0f, FColor::Yellow, GuardMessage);
			}
#endif

			bJointEndRequested = true;
			GetWorld()->GetTimerManager().SetTimer(
				DeferredEndJointHandle, this, &AJointActor::CompleteEndJoint,
				static_cast<float>(Remaining), false);
			ForceNetUpdate();
			return;
		}
	}

	CompleteEndJoint();
}

void AJointActor::CompleteEndJoint()
{
	if (PlaybackSnapshot.State == EJointPlaybackState::Ended || !JointManager)
	{
		return;
	}

	bJointEndRequested = false;
	PlaybackSnapshot.State = EJointPlaybackState::Ended;
	MARK_PROPERTY_DIRTY_FROM_NAME(ThisClass, PlaybackSnapshot, this);
	PlaybackSnapshot.PlayingNodeGuid.Invalidate();
	++PlaybackSnapshot.Revision;
	ForceNetUpdate();

#if DEBUG_ShowJointEvent_EndJoint

	JOINT_DEBUG_LOG(this, FColor::Emerald, TEXT("%s, %s, %s: JointEnded"));

#endif

	ApplyLocalEnd();

#if WITH_EDITOR

	if (FJointModule* Module = &FModuleManager::GetModuleChecked<FJointModule>("Joint"); Module != nullptr && Module->JointDebuggerJointEndPlayNotification.IsBound())
	{
		Module->JointDebuggerJointEndPlayNotification.ExecuteIfBound(this, this->JointGuid);
	}

#endif
	
	if (!IsActorBeingDestroyed())
	{
		const UJointRuntimeSettings* RuntimeSettings = UJointRuntimeSettings::Get();
		const float GracePeriod = RuntimeSettings
			? RuntimeSettings->EndStateReplicationGracePeriod : 0.25f;
		if (GetNetMode() == NM_Standalone || GracePeriod <= 0.0f)
		{
			if (GetWorld())
			{
				GetWorld()->GetTimerManager().SetTimerForNextTick(
					this, &AJointActor::DestroyAfterEndReplicationGrace);
			}
		}
		else if (GetWorld())
		{
			GetWorld()->GetTimerManager().SetTimer(
				DestroyAfterEndHandle, this, &AJointActor::DestroyAfterEndReplicationGrace,
				GracePeriod, false);
		}
	}
}

void AJointActor::DestroyAfterEndReplicationGrace()
{
	if (HasAuthority() && !IsActorBeingDestroyed())
	{
		Destroy();
	}
}


void AJointActor::ForceEndAllKnownActiveNodes()
{
	TArray<UJointNodeBase*> CopiedKnownActiveNodes = KnownActiveNodes;

	for (int i = CopiedKnownActiveNodes.Num() - 1; i > INDEX_NONE; --i)
	{
		if (UJointNodeBase* NodeBase = CopiedKnownActiveNodes[i]; NodeBase && NodeBase->IsValidLowLevel())
			RequestNodeEndPlay(NodeBase);
	}

	KnownActiveNodes.Empty();
}

void AJointActor::DiscardJoint_Implementation()
{
#if DEBUG_ShowJointEvent_DiscardJoint
	
	JOINT_DEBUG_LOG(this, FColor::Emerald, TEXT("%s, %s, %s: DiscardJoint"));

#endif

	ReleaseEventsFromPlayingJointNode();

	ForceEndAllKnownActiveNodes();
}


void AJointActor::DestroyJoint_Implementation()
{
#if DEBUG_ShowJointEvent_DestroyJoint
	
	JOINT_DEBUG_LOG(this, FColor::Emerald, TEXT("%s, %s, %s: DestroyJoint"));
	
#endif
	
	if (IsValidLowLevel() && GetWorld())
	{
		//Destroy on the next tick for additional clean up.
		GetWorld()->GetTimerManager().SetTimerForNextTick(this, &AJointActor::DestroyInstance);
	}
}

void AJointActor::DestroyInstance()
{
	Destroy();
}

void AJointActor::ProcessStartJoint_Implementation()
{
	TryApplyPlaybackSnapshot();
}

void AJointActor::ProcessEndJoint_Implementation()
{
	ApplyLocalEnd();
}

void AJointActor::MarkAsStarted()
{
	bIsJointStarted = true;
}

void AJointActor::MarkAsEnded()
{
	bIsJointEnded = true;
}


void AJointActor::NotifyStartJoint()
{
	if (UJointSubsystem* SubSystem = UJointSubsystem::Get(this)) SubSystem->OnJointStarted(this);
}

void AJointActor::NotifyEndJoint()
{
	if (UJointSubsystem* SubSystem = UJointSubsystem::Get(this)) SubSystem->OnJointEnded(this);
}

void AJointActor::PlayNextNode_Implementation()
{
	if (JointManager == nullptr) return;

#if DEBUG_ShowJointEvent_PlayNextNode

	JOINT_DEBUG_LOG(this, FColor::Emerald, TEXT("%s, %s, %s: PlayNextNode - Begin"));
	
#endif

	// Preserve the original transition order: finish the old node before evaluating
	// its outgoing selection, while suppressing its end delegate from re-entering us.
	UJointNodeBase* NextNode = nullptr;
	if (PlayingJointNode)
	{
		UJointNodeBase* PreviousNode = PlayingJointNode;
		ReleaseEventsFromPlayingJointNode_Implementation();
		EndPlayPlayingJointNode_Implementation();
		NextNode = PickUpNewNodeFrom(PreviousNode->SelectNextNodes(this));
		PlayingJointNode = nullptr;
	}
	
	// Clear the execution queue to avoid any pending actions on the previous node.
	//ClearExecutionQueue();

	if (NextNode == nullptr)
	{
		EndJoint();
	}else
	{
		AddPlayerComponents(); // players who came with a seamless travel weren't spawned here
		AddPlaybackStep(NextNode);
		PlaybackSnapshot.PlayingNodeGuid = NextNode->GetNodeGuid();
		PlaybackSnapshot.NodeServerStartTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
		MARK_PROPERTY_DIRTY_FROM_NAME(ThisClass, PlaybackSnapshot, this);
		++PlaybackSnapshot.Revision;
		ForceNetUpdate();
		TryApplyPlaybackSnapshot();
	}
	
#if DEBUG_ShowJointEvent_PlayNextNode
	
	JOINT_DEBUG_LOG(this, FColor::Emerald, TEXT("%s, %s, %s: PlayNextNode - End"));	
	
#endif
}

void AJointActor::ProcessPlayNextNode_Implementation()
{
}


void AJointActor::RequestNodeBeginPlay(UJointNodeBase* InNode)
{
	//check if the node can be begun play.
	if (!InNode) return;

	if (InNode->IsNodeBegunPlay()) return;

	if (IsCatchingUp())
	{
		const EJointCatchUpDecision Decision = GetCatchUpDecision(InNode);
		if (Decision == EJointCatchUpDecision::Skipped || Decision == EJointCatchUpDecision::Superseded)
		{
			// It doesn't play, but the nodes waiting for it (a sequence) go on.
			InNode->MarkSkippedByCatchUp();
			return;
		}
	}
	
	EnqueueExecutionElement(
		FJointActorExecutionElement(
			EJointActorExecutionType::PreBeginPlay,
			InNode)
	);
	
	ProcessExecutionQueue(false);
}

void AJointActor::RequestNodeEndPlay(UJointNodeBase* InNode)
{
	//check if the node can be ended play.
	if (!InNode) return;
	
	if (!InNode->IsNodeBegunPlay() || InNode->IsNodeEndedPlay()) return;
	
	EnqueueExecutionElement(
		FJointActorExecutionElement(
			EJointActorExecutionType::PreEndPlay,
			InNode)
	);
	
	ProcessExecutionQueue(false);
}

void AJointActor::RequestMarkNodeAsPending(UJointNodeBase* InNode)
{
	//check if the node can be ended play.
	if (!InNode) return;
	
	if (!InNode->IsNodeBegunPlay() || InNode->IsNodePending()) return;
	
	EnqueueExecutionElement(
		FJointActorExecutionElement(
			EJointActorExecutionType::PrePending,
			InNode)
	);
	
	ProcessExecutionQueue(false);
}

void AJointActor::RequestReloadNode(UJointNodeBase* InNode, const bool bPropagateToSubNodes, const bool bAllowPropagationEvenParentFails)
{
	if (!InNode) return;

	const bool& bCanReloadNode = InNode->CanReloadNode();
	
	if (bCanReloadNode) InNode->ReloadNode();
	
	if (bPropagateToSubNodes && (bCanReloadNode || bAllowPropagationEvenParentFails)) {
		
		for (UJointNodeBase* SubNode : InNode->SubNodes)
		{
			RequestReloadNode(SubNode, bPropagateToSubNodes);
		}
	}
}

void AJointActor::RequestPostNodeBeginPlay(UJointNodeBase* InNode)
{
	EnqueueExecutionElement(
		FJointActorExecutionElement(
			EJointActorExecutionType::PostBeginPlay,
			InNode)
	);
	
	ProcessExecutionQueue(false);
}

void AJointActor::RequestPostNodeEndPlay(UJointNodeBase* InNode)
{
	EnqueueExecutionElement(
		FJointActorExecutionElement(
			EJointActorExecutionType::PostEndPlay,
			InNode)
	);
	
	ProcessExecutionQueue(false);
}

void AJointActor::RequestPostMarkNodeAsPending(UJointNodeBase* InNode)
{
	EnqueueExecutionElement(
		FJointActorExecutionElement(
			EJointActorExecutionType::PostPending,
			InNode)
	);
	
	ProcessExecutionQueue(false);
}

void AJointActor::ProcessPreNodeBeginPlay(UJointNodeBase* InNode)
{
	if (!InNode) return;

	if (InNode->IsNodeBegunPlay()) return;


#if DEBUG_ShowNodeEvent_BeginPlay
	
	JOINT_DEBUG_LOG(this, FColor::Yellow, TEXT("%s, %s, %s: RequestNodeBeginPlay, Node : %s"), *InNode->GetName());

#endif
	
	if (InNode->GetParentNode())
	{
		//Check if the node has parent node and parent node is active. otherwise, don't start it.

		if (!InNode->GetParentNode()->IsNodeBegunPlay() || InNode->GetParentNode()->IsNodeEndedPlay()) return;
	}
	else
	{
		//If it is a base node, then check whether we are actually playing it, while this node is not a manager fragment.
		if (this->PlayingJointNode != InNode && !GetJointManager()->ManagerFragments.Contains(InNode)) return;
	}

	InNode->SetHostingJointInstance(this);

#if WITH_EDITOR

	if (FJointModule* Module = &FModuleManager::GetModuleChecked<FJointModule>("Joint"); Module != nullptr && Module->
	                                                                                                          JointDebuggerNodeBeginPlayNotification.IsBound())
	{
		Module->JointDebuggerNodeBeginPlayNotification.ExecuteIfBound(this, InNode);
	}

#endif

	KnownActiveNodes.Add(InNode);

	InNode->ProcessPreNodeBeginPlay();
}

void AJointActor::ProcessPostNodeBeginPlay(UJointNodeBase* InNode)
{
	if (!InNode) return;

	if (!InNode->IsNodeBegunPlay()) return;

	InNode->ProcessPostNodeBeginPlay();

	// A node played as a catch-up doesn't wait for anything: a leaf completes at once, and its parents complete when their children have.
	if (IsCatchingUp() && GetCatchUpDecision(InNode) == EJointCatchUpDecision::Played && InNode->SubNodes.IsEmpty())
	{
		RequestMarkNodeAsPending(InNode);
	}
}

void AJointActor::ProcessPreNodeEndPlay(UJointNodeBase* InNode)
{
	if (!InNode) return;

	if (InNode->IsNodeEndedPlay()) return;

#if DEBUG_ShowNodeEvent_EndPlay
	
	JOINT_DEBUG_LOG(this, FColor::Yellow, TEXT("%s, %s, %s: RequestNodeEndPlay, Node : %s"), *InNode->GetName());
		
#endif

	KnownActiveNodes.Remove(InNode);

	InNode->ProcessPreNodeEndPlay();

#if WITH_EDITOR

	if (FJointModule* Module = &FModuleManager::GetModuleChecked<FJointModule>("Joint"); Module != nullptr && Module->
	                                                                                                          JointDebuggerNodeEndPlayNotification.IsBound())
	{
		Module->JointDebuggerNodeEndPlayNotification.ExecuteIfBound(this, InNode);
	}

#endif
}

void AJointActor::ProcessPostNodeEndPlay(UJointNodeBase* InNode)
{
	if (!InNode) return;

	if (!InNode->IsNodeEndedPlay()) return;

	InNode->ProcessPostNodeEndPlay();
}

void AJointActor::ProcessPreMarkNodeAsPending(UJointNodeBase* InNode)
{
	if (!InNode) return;

	if (InNode->IsNodePending()) return;

#if WITH_EDITOR
	
	if (FJointModule* Module = &FModuleManager::GetModuleChecked<FJointModule>("Joint"); Module != nullptr && Module->JointDebuggerNodePendingNotification.IsBound())
	{
		Module->JointDebuggerNodePendingNotification.ExecuteIfBound(this, InNode);
	}

#endif

#if DEBUG_ShowNodeEvent_Pending

	JOINT_DEBUG_LOG(this, FColor::Yellow, TEXT("%s, %s, %s: RequestMarkNodeAsPending, Node : %s"), *InNode->GetName());

#endif

	InNode->ProcessPreMarkNodePending();
}

void AJointActor::ProcessPostMarkNodeAsPending(UJointNodeBase* InNode)
{
	if (!InNode) return;

	if (!InNode->IsNodePending()) return;

	InNode->ProcessPostMarkNodePending();
}

void AJointActor::NotifyNodeBeginPlay(UJointNodeBase* InNode)
{
	if (IsValidLowLevel() && OnJointNodeBeginPlayDelegate.IsBound()) OnJointNodeBeginPlayDelegate.Broadcast(this, InNode);
}

void AJointActor::NotifyNodeEndPlay(UJointNodeBase* InNode)
{
	if (IsValidLowLevel() && OnJointNodeEndPlayDelegate.IsBound()) OnJointNodeEndPlayDelegate.Broadcast(this, InNode);
}

void AJointActor::NotifyNodeMarkedAsPending(UJointNodeBase* InNode)
{
	if (IsValidLowLevel() && OnJointNodeMarkedAsPendingDelegate.IsBound()) OnJointNodeMarkedAsPendingDelegate.Broadcast(this, InNode);
}


void AJointActor::BeginManagerFragments()
{
	if (!JointManager) return;

	for (UJointNodeBase* ManagerFragment : JointManager->ManagerFragments)
	{
		if (ManagerFragment == nullptr) continue;
		
		ManagerFragment->RequestNodeBeginPlay(this);
	}
}

void AJointActor::EndManagerFragments()
{
	if (!JointManager) return;

	for (UJointNodeBase* ManagerFragment : JointManager->ManagerFragments)
	{
		if (ManagerFragment == nullptr) continue;

		ManagerFragment->RequestNodeEndPlay();
	}
}

#if WITH_EDITOR

bool AJointActor::CheckDebuggerWantToHaltExecution(const FJointActorExecutionElement& NodeExecutionElement)
{
	if (FJointModule* Module = &FModuleManager::GetModuleChecked<FJointModule>("Joint"); Module != nullptr && Module->OnJointExecutionExceptionDelegate.IsBound())
	{
		return Module->OnJointExecutionExceptionDelegate.Execute(this, NodeExecutionElement);
	}

	return false;
}

#endif

void AJointActor::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	FDoRepLifetimeParams Params;
	Params.bIsPushBased = true;

	Params.Condition = COND_None;
	DOREPLIFETIME_WITH_PARAMS_FAST(AJointActor, CachedNodesForNetworking, Params);
	FDoRepLifetimeParams PushParams;
	PushParams.bIsPushBased = true;
	DOREPLIFETIME_WITH_PARAMS_FAST(AJointActor, PlaybackSnapshot, PushParams);
}

bool AJointActor::ReplicateSubobjects(UActorChannel* Channel, FOutBunch* Bunch, FReplicationFlags* RepFlags)
{
#if USE_NEW_REPLICATION
	
	return Super::ReplicateSubobjects(Channel,Bunch,RepFlags);

#else


	check(Channel);
	check(Bunch);
	check(RepFlags);

	bool WroteSomething = false;


	for (UJointNodeBase* NodeForNetworking : CachedNodesForNetworking)
	{
		if (IsValid(NodeForNetworking))
		{
			WroteSomething |= Channel->ReplicateSubobject(NodeForNetworking, *Bunch, *RepFlags);
		}
	}
	
	for (UActorComponent* ActorComp : ReplicatedComponents)
	{
		if (ActorComp && ActorComp->GetIsReplicated())
		{
			WroteSomething |= ActorComp->ReplicateSubobjects(Channel, Bunch, RepFlags);
			// Lets the component add subobjects before replicating its own properties.
			WroteSomething |= Channel->ReplicateSubobject(ActorComp, *Bunch, *RepFlags);
			// (this makes those subobjects 'supported', and from here on those objects may have reference replicated)		
		}
	}

#if DEBUG_ShowReplication

	if (WroteSomething) UE_LOG(LogJoint, Log, TEXT("%s: Replicated subobjects"), *this->GetName());

#endif

	return WroteSomething;

#endif
}


void AJointActor::OnSerializeNewActor(FOutBunch& OutBunch)
{
	Super::OnSerializeNewActor(OutBunch);

	// A name, not an object reference: Iris gives this bunch no package map.
	FString SourcePackage;
	const UJointManager* Source = PlaybackSnapshot.ManagerSource;
	if (Source && Source->IsFullNameStableForNetworking() && Source->GetOuter() == Source->GetPackage() &&
		Source->GetName() == FPackageName::GetShortName(Source->GetPackage()))
	{
		SourcePackage = Source->GetPackage()->GetName();
	}

	// Iris caps this data (net.Iris.SerializeNewActorMaxBunchSize). Flag, length, and at most two bytes per character; then the server's time.
	const int64 RequiredBits = 1 + 32 + (SourcePackage.Len() + 1) * (FCString::IsPureAnsi(*SourcePackage) ? 8 : 16) + 1 + 64;
	const bool bFits = RequiredBits <= OutBunch.GetMaxBits() - OutBunch.GetNumBits();
	if (!SourcePackage.IsEmpty() && !bFits)
	{
		UE_LOG(LogJoint, Warning, TEXT("%s: manager path %s does not fit in the actor creation data; its replicated nodes may fail to resolve on clients."),
			*GetName(), *SourcePackage);
	}

	uint8 bHasSource = !SourcePackage.IsEmpty() && bFits ? 1 : 0;
	OutBunch.SerializeBits(&bHasSource, 1);
	if (bHasSource)
	{
		OutBunch << SourcePackage;
	}

	// The server's time when the client receives the actor: clients tell how old each transition is (catch-up age) without a synchronized clock.
	uint8 bHasServerTime = OutBunch.GetMaxBits() - OutBunch.GetNumBits() >= 65 ? 1 : 0;
	OutBunch.SerializeBits(&bHasServerTime, 1);
	if (bHasServerTime)
	{
		double ServerTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.0;
		OutBunch << ServerTime;
	}
}

void AJointActor::OnActorChannelOpen(FInBunch& InBunch, UNetConnection* Connection)
{
	Super::OnActorChannelOpen(InBunch, Connection);

	uint8 bHasSource = 0;
	InBunch.SerializeBits(&bHasSource, 1);
	if (InBunch.IsError())
	{
		return;
	}
	FString SourcePackage;
	if (bHasSource)
	{
		InBunch << SourcePackage;
	}

	uint8 bHasServerTime = 0;
	InBunch.SerializeBits(&bHasServerTime, 1);
	if (bHasServerTime && !InBunch.IsError())
	{
		double ServerTime = 0.0;
		InBunch << ServerTime;
		if (!InBunch.IsError() && !HasAuthority() && GetWorld())
		{
			ServerTimeOffset = ServerTime - GetWorld()->GetTimeSeconds();
			bHasServerTimeOffset = true;
		}
	}

	if (!bHasSource || InBunch.IsError() || HasAuthority() || !FPackageName::IsValidLongPackageName(SourcePackage))
	{
		return;
	}

	const FSoftObjectPath SourcePath(SourcePackage + TEXT(".") + FPackageName::GetShortName(SourcePackage));
	UObject* Source = SourcePath.ResolveObject();
	if (!Source)
	{
		// The nodes are resolved right after this call, so the load cannot be deferred.
		Source = SourcePath.TryLoad();
	}
	if (UJointManager* Manager = Cast<UJointManager>(Source))
	{
		PrepareRuntimeJointManager(Manager);
	}
	else
	{
		UE_LOG(LogJoint, Warning, TEXT("%s: could not load the source manager %s from the actor creation data."),
			*GetName(), *SourcePackage);
	}
}

void AJointActor::CacheNodesForNetworking()
{
	if (HasAuthority())
	{
		if (JointManager == nullptr) return;

#if USE_NEW_REPLICATION
		
		// RemoveNodeForNetworking also removes from CachedNodesForNetworking. Iterating the
		// live array here invalidates TCheckedPointerIterator as soon as the first replicated
		// fragment is removed (for example, a root dialogue participant fragment).
		const TArray<TObjectPtr<UJointNodeBase>> PreviouslyCachedNodes = CachedNodesForNetworking;
		for (UJointNodeBase* NodesForNetworking : PreviouslyCachedNodes)
		{
			if(IsValid(NodesForNetworking))
			{
				RemoveNodeForNetworking(NodesForNetworking);
			}
		}
		
#endif


		CachedNodesForNetworking.Empty();

		TArray<UJointNodeBase*> Nodes;

		for (UJointFragment* Fragment : JointManager->GetAllManagerFragmentsOnLowerHierarchy())
		{
			if (IsValid(Fragment))
			{
				if (Fragment->bReplicates)
				{
					Nodes.Add(Fragment);
				}
			}
		}

		for (UJointNodeBase* Node : JointManager->Nodes)
		{
			if (IsValid(Node))
			{
				if (Node->bReplicates)
				{
					Nodes.Add(Node);
				}

				for (UJointNodeBase* SubNodes : Node->GetAllFragmentsOnLowerHierarchy())
				{
					if (IsValid(SubNodes))
					{
						if (SubNodes->bReplicates)
						{
							Nodes.Add(SubNodes);
						}
					}
				}
			}
		}

		CachedNodesForNetworking = Nodes;
		
#if USE_NEW_REPLICATION
		
		// This must be called after the caching
		
		for (UJointNodeBase* AllNodesForNetworking : CachedNodesForNetworking)
		{
			if(IsValid(AllNodesForNetworking))
			{
				AddReplicatedSubObject(AllNodesForNetworking);
			}
		}

#endif
		
	}
}

void AJointActor::AddNodeForNetworking(UJointNodeBase* InNode)
{
	if (HasAuthority())
	{
		if (JointManager == nullptr) return;

		if (InNode->GetHostingJointInstance() != this || InNode->GetJointManager() != this->GetJointManager())
			return;

		if (CachedNodesForNetworking.Contains(InNode)) return;

#if USE_NEW_REPLICATION
	
		AddReplicatedSubObject(InNode);

#endif

		CachedNodesForNetworking.Add(InNode);
	}
}

void AJointActor::RemoveNodeForNetworking(UJointNodeBase* InNode)
{
	if (HasAuthority())
	{
		if (JointManager == nullptr) return;

		if (InNode->GetHostingJointInstance() != this || InNode->GetJointManager() != this->GetJointManager())
			return;

		if (!CachedNodesForNetworking.Contains(InNode)) return;

#if USE_NEW_REPLICATION
	
		RemoveReplicatedSubObject(InNode);

#endif

		CachedNodesForNetworking.Remove(InNode);
	}
}

#undef DEBUG_ShowNodeEvent
#undef DEBUG_ShowNodeEvent_BeginPlay
#undef DEBUG_ShowNodeEvent_EndPlay
#undef DEBUG_ShowNodeEvent_Pending

#undef DEBUG_ShowJointEvent
#undef DEBUG_ShowJointEvent_SetJoint
#undef DEBUG_ShowJointEvent_StartJoint
#undef DEBUG_ShowJointEvent_EndJoint
#undef DEBUG_ShowJointEvent_PlayNextNode
#undef DEBUG_ShowJointEvent_SetPlayingNode

#undef DEBUG_ShowReplication

#undef USE_NEW_REPLICATION
