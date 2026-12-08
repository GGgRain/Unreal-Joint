//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "Subsystems/WorldSubsystem.h"
#include "JointPlayerMessageSubsystem.generated.h"

class APlayerController;
class UJointPlayerComponent;

/**
 * Player messages of a world: messages from a player to an object on the server (IJointPlayerMessageReceiver, Joint nodes).
 *
 * On a networked server, every player controller gets a UJointPlayerComponent, which the messages of that player go through: a client can only call the
 * server through something it owns. On a client, the messages sent before the component arrived wait here.
 */
UCLASS()
class JOINT_API UJointPlayerMessageSubsystem : public UWorldSubsystem
{
	GENERATED_BODY()

public:

	/**
	 * Send a message of this peer's player to the server's copy of Receiver (an IJointPlayerMessageReceiver), which receives it with the player.
	 * On the server itself (a listen server's own player, standalone) it is received at once. Dropped when the receiver refuses it.
	 * @param Receiver An object both the server and this client can address over the network (see IJointPlayerMessageReceiver).
	 * @param Argument Another object the message is about. The same rule applies; it can be empty.
	 */
	UFUNCTION(BlueprintCallable, Category = "Networking", meta = (DefaultToSelf = "Receiver", AdvancedDisplay = "Argument"))
	static void SendPlayerMessageToServer(UObject* Receiver, FGameplayTag Message, UObject* Argument = nullptr);

	/** Server: give a player's message to its receiver, if it accepts it. */
	static void DeliverPlayerMessage(APlayerController* Player, UObject* Receiver, const FGameplayTag& Message, UObject* Argument);

	/** The player controller of this peer that sends its messages (the first local one). */
	static APlayerController* GetLocalPlayer(const UWorld* World);

	/** Client: the player's component arrived, send what waited. */
	void SendPendingMessages(UJointPlayerComponent* Component);

	virtual bool ShouldCreateSubsystem(UObject* Outer) const override;
	virtual void OnWorldBeginPlay(UWorld& InWorld) override;
	virtual void Deinitialize() override;

private:

	struct FPendingMessage
	{
		TWeakObjectPtr<UObject> Receiver;
		FGameplayTag Message;
		TWeakObjectPtr<UObject> Argument;
	};

	TArray<FPendingMessage> PendingMessages;

	FDelegateHandle ActorSpawnedHandle;
};
