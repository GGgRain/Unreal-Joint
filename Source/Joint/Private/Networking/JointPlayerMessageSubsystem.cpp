//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Networking/JointPlayerMessageSubsystem.h"

#include "JointActor.h"
#include "JointLogChannels.h"
#include "Networking/JointPlayerComponent.h"
#include "Networking/JointPlayerMessageReceiver.h"

#include "Engine/World.h"
#include "EngineUtils.h"
#include "GameFramework/PlayerController.h"

bool UJointPlayerMessageSubsystem::ShouldCreateSubsystem(UObject* Outer) const
{
	const UWorld* World = Cast<UWorld>(Outer);
	return World && World->IsGameWorld();
}

void UJointPlayerMessageSubsystem::OnWorldBeginPlay(UWorld& InWorld)
{
	Super::OnWorldBeginPlay(InWorld);

	if (InWorld.GetNetMode() == NM_Standalone || InWorld.GetNetMode() == NM_Client) return;

	// A networked server: every player gets the component its messages go through.
	for (FConstPlayerControllerIterator It = InWorld.GetPlayerControllerIterator(); It; ++It)
	{
		UJointPlayerComponent::AddTo(It->Get());
	}
	ActorSpawnedHandle = InWorld.AddOnActorSpawnedHandler(FOnActorSpawned::FDelegate::CreateWeakLambda(this, [](AActor* Actor)
	{
		if (APlayerController* Player = Cast<APlayerController>(Actor)) UJointPlayerComponent::AddTo(Player);
	}));
}

void UJointPlayerMessageSubsystem::Deinitialize()
{
	if (UWorld* World = GetWorld()) World->RemoveOnActorSpawnedHandler(ActorSpawnedHandle);
	PendingMessages.Empty();

	Super::Deinitialize();
}

APlayerController* UJointPlayerMessageSubsystem::GetLocalPlayer(const UWorld* World)
{
	if (!World) return nullptr;
	for (FConstPlayerControllerIterator It = World->GetPlayerControllerIterator(); It; ++It)
	{
		if (It->IsValid() && It->Get()->IsLocalController()) return It->Get();
	}
	return nullptr;
}

void UJointPlayerMessageSubsystem::SendPlayerMessageToServer(UObject* Receiver, const FGameplayTag Message, UObject* Argument)
{
	UWorld* World = Receiver ? Receiver->GetWorld() : nullptr;
	if (!World) return;

	if (!Receiver->GetClass()->ImplementsInterface(UJointPlayerMessageReceiver::StaticClass()))
	{
		UE_LOG(LogJoint, Warning, TEXT("SendPlayerMessageToServer: %s doesn't implement IJointPlayerMessageReceiver; the message is not sent."), *GetNameSafe(Receiver));
		return;
	}

	APlayerController* Player = GetLocalPlayer(World);

	if (World->GetNetMode() != NM_Client)
	{
		// No player here on a dedicated server.
		if (Player) DeliverPlayerMessage(Player, Receiver, Message, Argument);
		return;
	}

	if (UJointPlayerComponent* Component = UJointPlayerComponent::Find(Player))
	{
		Component->ServerSendObjectMessage(Receiver, Message, Argument);
	}
	else if (UJointPlayerMessageSubsystem* Subsystem = World->GetSubsystem<UJointPlayerMessageSubsystem>())
	{
		Subsystem->PendingMessages.Add(FPendingMessage{Receiver, Message, Argument});
	}
}

void UJointPlayerMessageSubsystem::DeliverPlayerMessage(APlayerController* Player, UObject* Receiver, const FGameplayTag& Message, UObject* Argument)
{
	if (!Player || !IsValid(Receiver) || !Receiver->GetClass()->ImplementsInterface(UJointPlayerMessageReceiver::StaticClass()))
	{
		UE_LOG(LogJoint, Verbose, TEXT("A player message from %s is dropped: %s is no receiver."), *GetNameSafe(Player), *GetNameSafe(Receiver));
		return;
	}

	if (!IJointPlayerMessageReceiver::Execute_CanReceivePlayerMessage(Receiver, Player, Message))
	{
		UE_LOG(LogJoint, Verbose, TEXT("A player message from %s is refused by %s."), *GetNameSafe(Player), *GetNameSafe(Receiver));
		return;
	}

	IJointPlayerMessageReceiver::Execute_ReceivePlayerMessage(Receiver, Player, Message, Argument);
}

void UJointPlayerMessageSubsystem::SendPendingMessages(UJointPlayerComponent* Component)
{
	if (!Component) return;

	for (const FPendingMessage& Pending : PendingMessages)
	{
		if (Pending.Receiver.IsValid()) Component->ServerSendObjectMessage(Pending.Receiver.Get(), Pending.Message, Pending.Argument.Get());
	}
	PendingMessages.Empty();
}
