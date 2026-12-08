//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "JointRuntimeSettings.generated.h"

/** Project-wide runtime and networking settings for Joint playback. */
UCLASS(Config=Game, DefaultConfig, meta=(DisplayName="Joint Runtime"))
class JOINT_API UJointRuntimeSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:
	UJointRuntimeSettings();

	/** Returns the project-configured Joint runtime settings CDO. */
	static const UJointRuntimeSettings* Get();

	/**
	 * Minimum authority-side lifetime between StartJoint and the actual EndJoint.
	 * This networking grace prevents a one-shot Joint from completing Spawn, Start,
	 * End and Destroy before clients open its actor channel and process playback RPCs.
	 */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="Networking",
		meta=(ClampMin="0.0", Units="s"))
	float MinimumReplicatedPlaybackLifetime = 0.5f;

	/**
	 * Time an ended replicated Joint remains alive so the terminal snapshot can be
	 * delivered before the authority destroys the actor.
	 */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="Networking",
		meta=(ClampMin="0.0", Units="s"))
	float EndStateReplicationGracePeriod = 0.25f;

	/**
	 * How many recent node transitions the playback snapshot carries. A client applies every transition it missed, in order (nodes that begin and end
	 * within one server frame included), as long as they are still in this history. A client that falls further behind, or joins later, starts from the
	 * oldest transition it has.
	 */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category="Networking", meta=(ClampMin="1"))
	int32 MaxReplicatedPlaybackSteps = 32;

	virtual FName GetCategoryName() const override;
	virtual FName GetSectionName() const override;
};
