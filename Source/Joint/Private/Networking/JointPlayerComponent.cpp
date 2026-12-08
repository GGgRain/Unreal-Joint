//Copyright 2022~2024 DevGrain. All Rights Reserved.

// Messages from a player to a node on the server: UJointPlayerComponent, and AJointActor's side of it.

#include "Networking/JointPlayerComponent.h"

#include "JointActor.h"
#include "JointLogChannels.h"
#include "Node/JointNodeBase.h"
#include "Networking/JointPlayerMessageSubsystem.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"

UJointPlayerComponent::UJointPlayerComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
	SetIsReplicatedByDefault(true);
}

UJointPlayerComponent* UJointPlayerComponent::Find(const APlayerController* Player)
{
	return Player ? Player->FindComponentByClass<UJointPlayerComponent>() : nullptr;
}

void UJointPlayerComponent::AddTo(APlayerController* Player)
{
	if (!IsValid(Player) || !Player->HasAuthority() || Find(Player)) return;

	NewObject<UJointPlayerComponent>(Player, TEXT("JointPlayerComponent"))->RegisterComponent();
}

void UJointPlayerComponent::BeginPlay()
{
	Super::BeginPlay();

	// On the client that owns it: send what nodes wanted to send before it arrived.
	const APlayerController* Player = Cast<APlayerController>(GetOwner());
	if (!Player || Player->HasAuthority()) return;

	for (TActorIterator<AJointActor> It(GetWorld()); It; ++It)
	{
		It->SendPendingPlayerMessages();
	}
	if (UJointPlayerMessageSubsystem* Subsystem = GetWorld()->GetSubsystem<UJointPlayerMessageSubsystem>()) Subsystem->SendPendingMessages(this);
}

void UJointPlayerComponent::ServerSendObjectMessage_Implementation(UObject* Receiver, FGameplayTag Message, UObject* Argument)
{
	// The sender is who owns this component: a client can't speak for another player.
	UJointPlayerMessageSubsystem::DeliverPlayerMessage(Cast<APlayerController>(GetOwner()), Receiver, Message, Argument);
}

void UJointPlayerComponent::ServerSendMessage_Implementation(AJointActor* JointActor, FGuid NodeGuid, FGameplayTag Message, FGuid ArgumentGuid)
{
	// The sender is who owns this component: a client can't speak for another player.
	if (JointActor) JointActor->HandlePlayerMessage(Cast<APlayerController>(GetOwner()), FJointPlayerMessage{NodeGuid, Message, ArgumentGuid});
}

// ---------------------------------------------------------------------------------------------------------------------
// AJointActor

void AJointActor::BeginPlay()
{
	Super::BeginPlay();

	if (!HasAuthority() || GetNetMode() == NM_Standalone) return;

	// The world's UJointPlayerMessageSubsystem gives the players their component; a Joint actor spawned before the world began play catches up here.
	AddPlayerComponents();
}

void AJointActor::AddPlayerComponents() const
{
	if (!HasAuthority() || GetNetMode() == NM_Standalone) return;

	for (FConstPlayerControllerIterator It = GetWorld()->GetPlayerControllerIterator(); It; ++It)
	{
		UJointPlayerComponent::AddTo(It->Get());
	}
}

void AJointActor::SendPlayerMessage(const UJointNodeBase* Node, const FGameplayTag& Message, const UJointNodeBase* Argument)
{
	if (!Node || !GetWorld()) return;

	APlayerController* Player = UJointPlayerMessageSubsystem::GetLocalPlayer(GetWorld());

	const FJointPlayerMessage PlayerMessage{Node->GetNodeGuid(), Message, Argument ? Argument->GetNodeGuid() : FGuid()};

	if (HasAuthority())
	{
		// No player here on a dedicated server.
		if (Player) HandlePlayerMessage(Player, PlayerMessage);
		return;
	}

	if (UJointPlayerComponent* Component = UJointPlayerComponent::Find(Player))
	{
		Component->ServerSendMessage(this, PlayerMessage.NodeGuid, PlayerMessage.Message, PlayerMessage.ArgumentGuid);
	}
	else
	{
		PendingPlayerMessages.Add(PlayerMessage);
	}
}

void AJointActor::SendPendingPlayerMessages()
{
	if (HasAuthority() || !GetWorld()) return;

	UJointPlayerComponent* Component = UJointPlayerComponent::Find(GetWorld()->GetFirstPlayerController());
	if (!Component) return;

	for (const FJointPlayerMessage& PlayerMessage : PendingPlayerMessages)
	{
		Component->ServerSendMessage(this, PlayerMessage.NodeGuid, PlayerMessage.Message, PlayerMessage.ArgumentGuid);
	}
	PendingPlayerMessages.Empty();
}

void AJointActor::HandlePlayerMessage(APlayerController* Player, const FJointPlayerMessage& PlayerMessage)
{
	if (!HasAuthority() || !Player) return;

	TArray<UJointNodeBase*> PlaybackNodes;
	CollectPlaybackNodes(PlaybackNodes);

	UJointNodeBase* Node = nullptr;
	UJointNodeBase* Argument = nullptr;
	for (UJointNodeBase* Each : PlaybackNodes)
	{
		if (Each && Each->GetNodeGuid() == PlayerMessage.NodeGuid) Node = Each;
		if (Each && PlayerMessage.ArgumentGuid.IsValid() && Each->GetNodeGuid() == PlayerMessage.ArgumentGuid) Argument = Each;
	}

	// A client is always a little behind: what it answers to can be over on the server.
	if (!Node || !Node->IsNodeActive())
	{
		UE_LOG(LogJoint, Verbose, TEXT("%s: a message from %s is dropped, its node isn't active (%s)."), *GetName(), *GetNameSafe(Player), *GetNameSafe(Node));
		return;
	}

	Node->OnPlayerMessage(Player, PlayerMessage.Message, Argument);
}
