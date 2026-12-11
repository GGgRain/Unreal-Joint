//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "UObject/Interface.h"
#include "JointPlayerMessageReceiver.generated.h"

class APlayerController;

UINTERFACE(BlueprintType, MinimalAPI)
class UJointPlayerMessageReceiver : public UInterface
{
	GENERATED_BODY()
};

/**
 * An object that players can send messages to: a client calls UJointPlayerMessageSubsystem::SendPlayerMessageToServer on its copy, and the server's copy
 * receives the message with the player who sent it. Joint nodes have their own route (UJointNodeBase::SendMessageToServer).
 *
 * The receiver must be an object that both the server and the client can address over the network: a replicated actor, component or subobject, or an object
 * with a name that is stable for networking (placed in a level, a default subobject). Works with the generic replication system and with Iris.
 */
class JOINT_API IJointPlayerMessageReceiver
{
	GENERATED_BODY()

public:

	/** Server: whether this message of this player is accepted now. A refused message is dropped. Default: accepted. */
	UFUNCTION(BlueprintNativeEvent, Category = "Networking")
	bool CanReceivePlayerMessage(APlayerController* Player, FGameplayTag Message) const;

	virtual bool CanReceivePlayerMessage_Implementation(APlayerController* Player, FGameplayTag Message) const { return true; }

	/** Server: a player sent this object a message. */
	UFUNCTION(BlueprintNativeEvent, Category = "Networking")
	void ReceivePlayerMessage(APlayerController* Player, FGameplayTag Message, UObject* Argument);

	virtual void ReceivePlayerMessage_Implementation(APlayerController* Player, FGameplayTag Message, UObject* Argument) {}
};
