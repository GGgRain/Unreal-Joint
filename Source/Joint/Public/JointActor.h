//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "AbilitySystemComponent.h"
#include "GameFramework/Actor.h"
#include "GameplayTagContainer.h"
#include "SharedType/JointSharedTypes.h"
#include "SharedType/JointCatchUpTypes.h"
#include "TimerManager.h"
#include "JointActor.generated.h"


/**
 * An actor class that handles all the Joint actions.
 * Can be replicated through the network to provide a network-wise Joint playback.
 * some of the functionalities that has been marked to be played on the server side only will not be triggered when a client has the ownership of this actor.
 */

/**
 * Note to the SDS 1 users.
 * Joint actor doesn't hold any references to the Joint widget instances.
 * You must iterate the objects to find the widgets with this Joint actor.
 * Some of the Joint events already find the widgets in this way so go and check out how it accesses to the widgets.
 */

/**
 * Initially, this class is not designed to be override-able due to its action over the system. This is designed to be a sort of player for the system and many things work on this class specifically.
 * Since many things related to the action of the Joint can be created in the Joint manager and all the following assets.
 * But due to the GAS and any other modification with subclassing, We decided to open this class as override-able.
 */


class UJointManager;
class APlayerController;

/** A message from a player to a node on the server. See UJointNodeBase::SendMessageToServer. */
struct FJointPlayerMessage
{
	FGuid NodeGuid;
	FGameplayTag Message;
	FGuid ArgumentGuid;
};

UENUM(BlueprintType)
enum class EJointPlaybackState : uint8
{
	Preparing,
	Playing,
	Ended
};

/** Durable authoritative state used to reconstruct playback on every peer. */
USTRUCT(BlueprintType)
struct JOINT_API FJointPlaybackSnapshot
{
	GENERATED_BODY()

	UPROPERTY()
	TObjectPtr<UJointManager> ManagerSource = nullptr;

	UPROPERTY()
	EJointPlaybackState State = EJointPlaybackState::Preparing;

	UPROPERTY()
	FGuid PlayingNodeGuid;

	UPROPERTY()
	double JointServerStartTime = 0.0;

	UPROPERTY()
	double NodeServerStartTime = 0.0;

	UPROPERTY()
	uint32 Revision = 0;

	/**
	 * The recent node transitions, oldest first, at most UJointRuntimeSettings::MaxReplicatedPlaybackSteps of them.
	 * Clients apply each transition they haven't applied, in order, so nodes that begin and end within one server frame play on clients too.
	 */
	UPROPERTY()
	TArray<FJointPlaybackStep> Steps;

	/** The transitions of a restore from a save, all of them. They are applied before Steps. */
	UPROPERTY()
	TArray<FJointPlaybackStep> RestoredSteps;
};

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnJointStarted, AJointActor*, JointInstance);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FOnJointBaseNodePlayed, AJointActor*, JointInstance,
                                             UJointNodeBase*, Node);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_OneParam(FOnJointEnded, AJointActor*, JointInstance);

DECLARE_DYNAMIC_MULTICAST_DELEGATE_TwoParams(FJointNodePlaybackEvent, AJointActor*, JointInstance,
                                             UJointNodeBase*, Node);


class UJointSubsystem;
class UJointNodeBase;


UCLASS()
class JOINT_API AJointActor : public AActor
{
	GENERATED_BODY()

public:
	// Sets default values for this actor's properties
	AJointActor();

public:
	/**
	 * A component for the GAS implementation.
	 * A Joint instance actor can have gameplay ability by itself, and it can be used in multiple situations.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category="GAS")
	TObjectPtr<UAbilitySystemComponent> AbilitySystemComponent;

public:
	UFUNCTION(BlueprintPure, Category="GAS")
	UAbilitySystemComponent* GetAbilitySystemComponent() const;

	/**
	 * Actual code where the node instance use to implement a default AbilitySystemComponent sub object.
	 * Override this function to implement the AbilitySystemComponent with the subclass you desire.
	 */
	virtual void ImplementAbilitySystemComponent();

public:
	/**
	 * The Guid of the Joint instance. Used to identify the instance on the world.
	 */
	UPROPERTY(BlueprintReadOnly, EditAnywhere, Category = "Joint")
	FGuid JointGuid;

	/**
	 * The Joint manager this Joint actor plays.
	 * It holds the copy of the original Joint manager.
	 * This actor has the Joint manager's ownership on runtime.
	 */
	//UPROPERTY(BlueprintReadOnly, EditAnywhere, Category = "Joint", ReplicatedUsing = OnRep_JointManager)
	UPROPERTY(BlueprintReadOnly, EditAnywhere, Category = "Joint")
	TObjectPtr<UJointManager> JointManager;

	/**
	 * Authoritative source asset used to construct the local runtime manager copy.
	 * Unlike JointManager, this pointer represents replicated desired state and lets
	 * late or delayed clients prepare the same runtime graph without relying solely
	 * on the original multicast RPC.
	 */
	UPROPERTY(ReplicatedUsing=OnRep_PlaybackSnapshot)
	FJointPlaybackSnapshot PlaybackSnapshot;

	UFUNCTION()
	void OnRep_PlaybackSnapshot();

	
private:
#if WITH_EDITORONLY_DATA

	/**
	 * The original Joint manager of Joint manager this instance uses.
	 */
	UPROPERTY()
	TObjectPtr<UJointManager> OriginalJointManager;

	//Only debugger class in the editor module can access this value.
	friend class UJointDebugger;
	friend class FJointEdUtils;
	friend class FJointEditorToolkit;

#endif

private:
	/**
	 * The Joint node that this Joint actor is currently playing.
	 */
	UPROPERTY(VisibleAnywhere, Category = "Joint")
	TObjectPtr<UJointNodeBase> PlayingJointNode;
	
public:

	/**
	 * The execution queue for the Joint playback. It holds the list of nodes with corresponding execution data (begin play, end play, pending, etc).
	 * Joint 2.12.0f : now it uses queues for the playback. 
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint", Transient)
	TArray<FJointActorExecutionElement> ExecutionQueue;
	
	
private:
	
	/**
	 * ExecutionQueue handling - uses a semaphore to prevent re-entrance
	 * Simple bool flag will do the job here (no multi-threading expected)
	 */
	UPROPERTY(Transient)
	bool bIsProcessingExecutionQueue = false;

	/**
	 * Where EnqueueExecutionElement puts an element while an element of the queue is processed: right after the elements that one has
	 * queued already, ahead of the elements that were waiting before it. INDEX_NONE (no element is processed): at the end.
	 * This keeps the order of the calls the queue stands for: a node's sub nodes begin (and end) depth first, as a call of each would,
	 * ex) b[f1[f1a, f1b], f2[f2a]] begins b f1 f1a f1b f2 f2a.
	 */
	int32 ExecutionInsertIndex = INDEX_NONE;
	
private:
	
	/**
	 * Pop the queued execution elements and process it until the queue gets empty.
	 */
	void ProcessExecutionQueue(bool bForceTakeHandle = false);
	
	void EnqueueExecutionElement(const FJointActorExecutionElement& NewElement);
	
	/**
	 * Pop the queued execution elements and process it.
	 */
	void PopExecutionQueue();
	
	/**
	 * Clear the execution queue.
	 */
	void ClearExecutionQueue();

public:

	/**
	 * List of known active nodes under the instance.
	 * It will be used on the clean-up action.
	 * This value is not replicated.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint", Transient)
	TArray<TObjectPtr<UJointNodeBase>> KnownActiveNodes;

public:
	
	virtual void BeginPlay() override;

	virtual void EndPlay(const EEndPlayReason::Type EndPlayReason) override;

public:

	/** Send a message of this peer's player to a node on the server. Nodes use UJointNodeBase::SendMessageToServer. */
	void SendPlayerMessage(const UJointNodeBase* Node, const FGameplayTag& Message, const UJointNodeBase* Argument);

	/** Client: send the messages that had to wait for the player's component. */
	void SendPendingPlayerMessages();

	/** Authority: give a player's message to its node. Dropped when the node isn't active. */
	void HandlePlayerMessage(APlayerController* Player, const FJointPlayerMessage& PlayerMessage);

private:

	TArray<FJointPlayerMessage> PendingPlayerMessages;

	/** Server: every player gets the component its messages go through. */
	void AddPlayerComponents() const;

public:
	
	/**
	 * Get the node this Joint instance is currently playing.
	 * The reference to the PlayingJointNode itself will be replicated so it will not point different object from the server,
	 * but notice only particial data of this node will be replicated with the server.
	 * @return the node this Joint instance is currently playing.
	 */
	UFUNCTION(BlueprintPure, Category = "Joint")
	class UJointNodeBase* GetPlayingJointNode();

protected:
	
	/**
	 * Whether this Joint has been started or not.
	 * This value is not replicated.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint", Transient)
	bool bIsJointStarted = false;

	/**
	 * Whether this Joint has been ended or not.
	 * This value is not replicated.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint", Transient)
	bool bIsJointEnded = false;

private:
	/**
	 * Cached Joint nodes for the replication.
	 */
	UPROPERTY(Transient, Replicated, ReplicatedUsing = OnRep_CachedNodesForNetworking)
	TArray<TObjectPtr<UJointNodeBase>> CachedNodesForNetworking;

	UFUNCTION()
	void OnRep_CachedNodesForNetworking(const TArray<UJointNodeBase*>& PreviousCachedNodesForNetworking);


public:
	/**
	 * Set a new Joint manager this instance will use on its action.
	 * @param NewJointManager The new Joint manager to use.
	 */
	UFUNCTION(NetMulticast, Reliable, BlueprintCallable, Category="Joint Playback")
	void RequestSetJointManager(UJointManager* NewJointManager);

	virtual void RequestSetJointManager_Implementation(UJointManager* NewJointManager);
	
public:
	UFUNCTION(BlueprintPure, BlueprintCallable, Category="Joint Playback")
	virtual UJointManager* GetJointManager();

protected:
	/** Called after a new local runtime manager copy has been constructed. */
	virtual void OnRuntimeJointManagerPrepared();

	/**
	 * Override for replicated gameplay context required by manager fragments.
	 * Returning false defers local Joint startup and retries it safely.
	 */
	virtual bool IsExternalRuntimeContextReady() const;

	/** Applies host-local references to the runtime graph immediately before it begins. */
	virtual bool ApplyExternalRuntimeContext();

	/** Notify the readiness gate after an external RepNotify or component-init event. */
	void NotifyRuntimeContextChanged();

private:
	void PrepareRuntimeJointManager(UJointManager* SourceManager);
	void TryApplyPlaybackSnapshot();
	void ScheduleStartReadinessRetry();
	void ApplyLocalEnd();
	void CompleteEndJoint();
	void DestroyAfterEndReplicationGrace();

	UPROPERTY(Transient)
	TObjectPtr<UJointManager> PreparedManagerSource = nullptr;

	uint32 LocallyAppliedPlaybackRevision = 0;

public:

	//Catch-up: applying node transitions late (missed transitions, a late join, a restore). See Docs/JointPlaybackCatchUpPlan.md.

	/** The base node playing now was applied late: its nodes play as a catch-up. */
	UFUNCTION(BlueprintPure, Category = "Joint Playback|Catch Up")
	bool IsCatchingUp() const;

	/** The context of the catch-up playing now. Reason None when the playing node is live. */
	UFUNCTION(BlueprintPure, Category = "Joint Playback|Catch Up")
	FJointCatchUpContext GetCatchUpContext() const;

	/** What became of a node in the catch-up playing now. None when nothing is catching up. */
	UFUNCTION(BlueprintPure, Category = "Joint Playback|Catch Up")
	EJointCatchUpDecision GetCatchUpDecision(const UJointNodeBase* Node) const;

	/**
	 * Project-wide hook: adjust the rule a node resolved for a catch-up (its own override, else its class's). Default: the rule as it is.
	 * Override it in a Joint actor class to apply rules of your own, ex) no sounds on restores.
	 */
	UFUNCTION(BlueprintNativeEvent, Category = "Joint Playback|Catch Up")
	FJointCatchUpRule AdjustCatchUpRule(UJointNodeBase* Node, const FJointCatchUpContext& Context, const FJointCatchUpRule& Rule) const;

	virtual FJointCatchUpRule AdjustCatchUpRule_Implementation(UJointNodeBase* Node, const FJointCatchUpContext& Context, const FJointCatchUpRule& Rule) const;

	/**
	 * Project-wide hook: which of the nodes of one channel and target play in a catch-up, as indices into Candidates (in play order).
	 * Not called when the live node has the channel (none plays then). Default: the last one.
	 */
	UFUNCTION(BlueprintNativeEvent, Category = "Joint Playback|Catch Up")
	TArray<int32> SelectCatchUpChannelWinners(FGameplayTag Channel, UObject* Target, const TArray<UJointNodeBase*>& Candidates) const;

	virtual TArray<int32> SelectCatchUpChannelWinners_Implementation(FGameplayTag Channel, UObject* Target, const TArray<UJointNodeBase*>& Candidates) const;

public:

	//Save and restore. UJointSubsystem::CaptureJoint / RestoreJoint call these.

	/** The playback can be saved now: authority, playing, not catching up, and no active node blocks saving (bBlocksSave). */
	bool CanSavePlayback(FString* OutReason = nullptr) const;

	/** Capture the playback: the transitions played so far, the playing node and the SaveGame properties of the nodes. */
	bool CapturePlayback(FJointPlaybackSave& OutSave, FString& OutError) const;

	/**
	 * Restore a captured playback on this actor, whose Joint manager is set and not started: the saved transitions are applied as a catch-up
	 * (EJointCatchUpReason::Restore), then the saved node plays from its beginning. Authority only.
	 */
	bool RestorePlayback(const FJointPlaybackSave& Save, const FJointRestoreOptions& Options, FString& OutError);

private:

	struct FPendingPlaybackStep
	{
		FJointPlaybackStep Step;
		bool bLive = false;
		bool bPlanned = false;
		FJointCatchUpContext Context;
		TMap<const UJointNodeBase*, EJointCatchUpDecision> Decisions;
	};

	/** Transitions received and not applied yet, oldest first. */
	TArray<FPendingPlaybackStep> PendingSteps;

	int32 LastQueuedStepIndex = INDEX_NONE;

	/** This peer applied a transition already: a later catch-up is Missed, not LateJoin. */
	bool bHasAppliedStep = false;

	bool bPendingLocalEnd = false;

	bool bAdvancingSteps = false;

	/** The debugger halted the execution queue; transitions wait until it runs again. */
	bool bExecutionHalted = false;

	/** The context and the decisions of the step playing now. */
	FJointCatchUpContext CurrentCatchUpContext;

	TMap<const UJointNodeBase*, EJointCatchUpDecision> CurrentCatchUpDecisions;

	/** Authority: every transition of this playback, for saves. */
	TArray<FJointPlaybackStep> PlayedSteps;

	int32 NextStepIndex = 0;

	/** Client: the server's world time minus ours, from the actor's creation data. */
	double ServerTimeOffset = 0.0;

	bool bHasServerTimeOffset = false;

	void AddPlaybackStep(const UJointNodeBase* Node);
	void QueueNewSteps();
	void AdvancePendingSteps();
	void PlanPendingSteps();
	void ApplyPendingStep(FPendingPlaybackStep& Step);
	double GetEstimatedServerTime() const;
	void CollectPlaybackNodes(TArray<UJointNodeBase*>& OutNodes) const;

	FTimerHandle StartReadinessRetryHandle;
	FTimerHandle DeferredEndJointHandle;
	FTimerHandle DestroyAfterEndHandle;
	bool bJointEndRequested = false;

private:

	/**
	 * Callback event where we get the last node end to become pending. This will make the node to end.
	 */
	UFUNCTION()
	void OnNotifiedCurrentNodePending(UJointNodeBase* Node);

	
	/**
	 * Callback event where we get the last node end to end. This will provoke PlayNextNode event.
	 */
	UFUNCTION()
	void OnNotifiedCurrentNodeEnded(UJointNodeBase* Node);

private:

	/**
	 * Release current node's reference and possible delegate binding with the node.
	 */
	UFUNCTION(NetMulticast, Reliable)
	void ReleaseEventsFromPlayingJointNode();

	void ReleaseEventsFromPlayingJointNode_Implementation();
	
	UFUNCTION(NetMulticast, Reliable)
	void BindEventsOnPlayingJointNode();

	void BindEventsOnPlayingJointNode_Implementation();

	/** Resolves replicated state against this peer's local runtime manager copy. */
	void ResolvePlayingJointNode(FGuid NewPlayingJointNodeGuid);

private:

	/**
	 * Release current node's reference and possible delegate binding with the node.
	 */
	UFUNCTION(NetMulticast, Reliable)
	void BeginPlayPlayingJointNode();

	void BeginPlayPlayingJointNode_Implementation();
	
	UFUNCTION(NetMulticast, Reliable)
	void EndPlayPlayingJointNode();

	void EndPlayPlayingJointNode_Implementation();

private:
	
	UFUNCTION()
	UJointNodeBase* PickUpNewNodeFrom(const TArray<UJointNodeBase*>& TestTargetNodes);

public:
	UFUNCTION(BlueprintPure, Category="Joint Playback")
	bool IsJointStarted();

	UFUNCTION(BlueprintPure, Category="Joint Playback")
	bool IsJointEnded();

	/** Server-world timestamp committed when the current base node was selected. */
	UFUNCTION(BlueprintPure, Category="Joint Playback")
	double GetPlayingNodeServerStartTime() const { return PlaybackSnapshot.NodeServerStartTime; }

public:
	/**
	 * Start the Joint.
	 * Prepare the variables that must be handled with the authority and replicate the variables if we need.
	 * After that, actually node related action will begin at ProcessStartJoint().
	 */
	UFUNCTION(Server, Reliable, BlueprintCallable, Category="Joint Playback")
	void StartJoint();

	void StartJoint_Implementation();

	/**
	 * End the Joint.
	 * Prepare the variables that must be handled with the authority and replicate the variables if we need.
	 * After that, actually node related action will begin at ProcessEndJoint().
	 */
	UFUNCTION(Server, Reliable, BlueprintCallable, Category="Joint Playback")
	void EndJoint();

	void EndJoint_Implementation();
	
	void ForceEndAllKnownActiveNodes();

	/**
	 * Discard the Joint actor instance with needed actions along with it.
	 * Before it gets destroyed, it will simultaneously end all the nodes that are still active. (not ended)
	 */
	UFUNCTION(NetMulticast, Reliable, BlueprintCallable, Category="Joint Playback")
	void DiscardJoint();

	void DiscardJoint_Implementation();

	/**
	 * Destroy the Joint actor instance.
	 */
	UFUNCTION(NetMulticast, Reliable, BlueprintCallable, Category="Joint Playback")
	void DestroyJoint();

	void DestroyJoint_Implementation();
	
	void DestroyInstance();

private:
	/**
	 * Multicasted implementation of StartJoint().
	 * Handle the replicated variables and actually start off the Joint 
	 */
	UFUNCTION(NetMulticast, Reliable, Category="Joint Playback")
	void ProcessStartJoint();

	void ProcessStartJoint_Implementation();

	/**
	 * Multicasted implementation of EndJoint().
	 * Handle the replicated variables and actually end the Joint 
	 */
	UFUNCTION(NetMulticast, Reliable, Category="Joint Playback")
	void ProcessEndJoint();

	void ProcessEndJoint_Implementation();

	UFUNCTION()
	void MarkAsStarted();

	UFUNCTION()
	void MarkAsEnded();


	/**
	 * Notify the beginning of the Joint.
	 */
	void NotifyStartJoint();

	/**
	 * Notify the end of the Joint.
	 */
	void NotifyEndJoint();

	friend UJointSubsystem;

public:
	
	UFUNCTION(Server, Reliable, BlueprintCallable, Category="Joint Playback")
	void PlayNextNode();

	void PlayNextNode_Implementation();

	UFUNCTION(NetMulticast, Reliable)
	void ProcessPlayNextNode();

	void ProcessPlayNextNode_Implementation();

public:
	
	UFUNCTION(BlueprintCallable, Category="Joint Playback")
	void RequestNodeBeginPlay(UJointNodeBase* InNode);
	
	UFUNCTION(BlueprintCallable, Category="Joint Playback")
	void RequestNodeEndPlay(UJointNodeBase* InNode);

	UFUNCTION(BlueprintCallable, Category="Joint Playback")
	void RequestMarkNodeAsPending(UJointNodeBase* InNode);

	UFUNCTION(BlueprintCallable, Category="Joint Playback")
	void RequestReloadNode(UJointNodeBase* InNode, const bool bPropagateToSubNodes = true, const bool bAllowPropagationEvenParentFails = true);

private:
	
	void RequestPostNodeBeginPlay(UJointNodeBase* InNode);
	void RequestPostNodeEndPlay(UJointNodeBase* InNode);
	void RequestPostMarkNodeAsPending(UJointNodeBase* InNode);
	
	friend UJointNodeBase;

public:
	
	void ProcessPreNodeBeginPlay(UJointNodeBase* InNode);
	void ProcessPreNodeEndPlay(UJointNodeBase* InNode);
	void ProcessPreMarkNodeAsPending(UJointNodeBase* InNode);

	void ProcessPostNodeBeginPlay(UJointNodeBase* InNode);
	void ProcessPostNodeEndPlay(UJointNodeBase* InNode);
	void ProcessPostMarkNodeAsPending(UJointNodeBase* InNode);
	
public:

	void NotifyNodeBeginPlay(UJointNodeBase* InNode);
	void NotifyNodeEndPlay(UJointNodeBase* InNode);
	void NotifyNodeMarkedAsPending(UJointNodeBase* InNode);
	
public:
	void BeginManagerFragments();

	void EndManagerFragments();
public:
	
	/**
	 * Networking of the Joint instance actor.
	 */

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override;

	virtual bool ReplicateSubobjects(UActorChannel* Channel, FOutBunch* Bunch, FReplicationFlags* RepFlags) override;

	/**
	 * The creation data carries the source manager, so a client builds its runtime copy before the replicated nodes are
	 * resolved. The nodes of the copy keep RF_WasLoaded and are therefore replicated by name: the receiver looks them up
	 * under this actor and never spawns them. Properties and RPCs arrive after that lookup, which is too late (Iris then
	 * refuses the whole actor). Writer and reader must change together, along with the host game's network version.
	 */
	virtual void OnSerializeNewActor(FOutBunch& OutBunch) override;

	virtual void OnActorChannelOpen(FInBunch& InBunch, UNetConnection* Connection) override;

private:

	//Don't call this in out of initialization.
	void CacheNodesForNetworking();

public:

	void AddNodeForNetworking(class UJointNodeBase* InNode);
	
	void RemoveNodeForNetworking(class UJointNodeBase* InNode);

private:
#if WITH_EDITOR

	/**
	 * Check whether the debugger must stop the process on the begin play of certain node.
	 * This will also return false when there is already an active debugging session for the instance.
	 * 
	 * The debugger will store all the nodes that has been checked with this function (requested to be played while the debugging was activated), and trigger it again when the debugging session has been released and the simulation has been resumed.
	 * 
	 * @param InNode Node to provide and check whether the debugger must start debugging with.
	 * @return Whether the debugging has been started.
	 */
	bool CheckDebuggerWantToHaltExecution(const FJointActorExecutionElement& NodeExecutionElement);

#endif

public:
	UPROPERTY(BlueprintAssignable, Category = "Joint", DisplayName="On Joint Started")
	FOnJointStarted OnJointStartedDelegate;

	UPROPERTY(BlueprintAssignable, Category = "Joint", DisplayName="On Joint Ended")
	FOnJointEnded OnJointEndedDelegate;

	//Executed when a new base node is played. Doesn't be executed on the sub node's play action.
	UPROPERTY(BlueprintAssignable, Category = "Joint", DisplayName="On Joint Base Node Played")
	FOnJointBaseNodePlayed OnJointBaseNodePlayedDelegate;

public:
	
	UPROPERTY(BlueprintAssignable, Category = "Joint", DisplayName="On Joint Node Pre Begin Played")
	FJointNodePlaybackEvent OnJointNodeBeginPlayDelegate;

	UPROPERTY(BlueprintAssignable, Category = "Joint", DisplayName="On Joint Node Pre End Play")
	FJointNodePlaybackEvent OnJointNodeEndPlayDelegate;

	UPROPERTY(BlueprintAssignable, Category = "Joint", DisplayName="On Joint Node Pre Marked As Pending")
	FJointNodePlaybackEvent OnJointNodeMarkedAsPendingDelegate;
	
};
