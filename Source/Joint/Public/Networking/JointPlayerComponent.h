//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "GameplayTagContainer.h"
#include "JointPlayerComponent.generated.h"

class AJointActor;
class APlayerController;

/**
 * Carries a player's messages to the server: to Joint nodes (UJointNodeBase::SendMessageToServer) and to other receivers
 * (UJointPlayerMessageSubsystem::SendPlayerMessageToServer).
 *
 * A client can only call the server through something it owns. It doesn't own the Joint actor, its nodes or an NPC, so the server gives every player
 * controller one of these (UJointPlayerMessageSubsystem). It is an ordinary owned component: it works with the generic replication system and with Iris.
 */
UCLASS(NotBlueprintable, NotBlueprintType, Transient, HideDropdown)
class JOINT_API UJointPlayerComponent : public UActorComponent
{
	GENERATED_BODY()

public:

	UJointPlayerComponent();

	static UJointPlayerComponent* Find(const APlayerController* Player);

	/** Server: add it to a player that has none. */
	static void AddTo(APlayerController* Player);

	virtual void BeginPlay() override;

	/** The nodes are sent by guid: they need no network reference of their own. */
	UFUNCTION(Server, Reliable)
	void ServerSendMessage(AJointActor* JointActor, FGuid NodeGuid, FGameplayTag Message, FGuid ArgumentGuid);

	/** A message to an IJointPlayerMessageReceiver. The server checks the receiver; the sender is the owner of this component. */
	UFUNCTION(Server, Reliable)
	void ServerSendObjectMessage(UObject* Receiver, FGameplayTag Message, UObject* Argument);
};
