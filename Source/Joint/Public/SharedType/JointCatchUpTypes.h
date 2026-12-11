//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "GameplayTagContainer.h"
#include "JointCatchUpTypes.generated.h"

class UJointNodeBase;
class UJointManager;

/**
 * What a node does when a peer applies it late: a client that missed it (it began and ended on the server before the client saw it), a client that
 * received the Joint after it started, or a restore from a save. The node the server is playing now always plays normally.
 * See Docs/JointPlaybackCatchUpPlan.md.
 */
UENUM(BlueprintType)
enum class EJointCatchUpPolicy : uint8
{
	/** Play it: it begins, and completes at once (it doesn't wait for anything) so that the nodes after it can play. */
	Play UMETA(DisplayName = "Play"),
	/** Play it only when the server began it at most MaxAge seconds ago. Never on a restore. For things that only matter when they happen: a sound, a montage. */
	PlayIfRecent UMETA(DisplayName = "Play If Recent"),
	/** Don't play it, nor its sub nodes. For choices that were made and commands that the server already carried out. */
	Skip UMETA(DisplayName = "Skip"),
};

/** Why a node is applied late. */
UENUM(BlueprintType)
enum class EJointCatchUpReason : uint8
{
	/** Not catching up: the node plays live. */
	None UMETA(DisplayName = "None"),
	/** A client that was watching missed it: the server began and ended it before the client applied it. */
	Missed UMETA(DisplayName = "Missed"),
	/** A client that received the Joint after it had started. */
	LateJoin UMETA(DisplayName = "Late Join"),
	/** A restore from a save (FJointPlaybackSave). The node is infinitely old. */
	Restore UMETA(DisplayName = "Restore"),
};

/** What became of a node in a catch-up. */
UENUM(BlueprintType)
enum class EJointCatchUpDecision : uint8
{
	/** Not part of a catch-up: it plays live, or it didn't play. */
	None UMETA(DisplayName = "None"),
	/** It played while catching up. */
	Played UMETA(DisplayName = "Played"),
	/** It didn't play: its policy (or an ancestor's) said so. */
	Skipped UMETA(DisplayName = "Skipped"),
	/** It didn't play: a later node of its channel (or the live node) set the same thing. */
	Superseded UMETA(DisplayName = "Superseded"),
};

/**
 * How a node plays when it is applied late.
 */
USTRUCT(BlueprintType)
struct JOINT_API FJointCatchUpRule
{
	GENERATED_BODY()

public:

	/** Play it, play it only if it is recent, or skip it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Catch Up")
	EJointCatchUpPolicy Policy = EJointCatchUpPolicy::Play;

	/** Play If Recent: the oldest a node can be, in seconds since the server began it, and still play. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Catch Up", meta = (EditCondition = "Policy == EJointCatchUpPolicy::PlayIfRecent", ClampMin = "0.0", Units = "s"))
	float MaxAge = 1.f;

	/**
	 * Optional. Of the nodes of a catch-up with the same channel (and the same channel target, GetCatchUpChannelTarget), only the last one plays;
	 * none of them plays when the live node has one. For nodes that set a state where only the last value matters: a text, a camera, a view target.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Catch Up")
	FGameplayTag Channel;
};

/**
 * The context of a node applied late.
 */
USTRUCT(BlueprintType)
struct JOINT_API FJointCatchUpContext
{
	GENERATED_BODY()

public:

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Catch Up")
	EJointCatchUpReason Reason = EJointCatchUpReason::None;

	/**
	 * Seconds since the server began the base node of this step, as well as this peer can tell. Very large on a restore.
	 * Use it to start late: a sound or a sequence at this time, a blend that snaps.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Catch Up")
	double Age = 0.0;

	bool IsCatchingUp() const { return Reason != EJointCatchUpReason::None; }
};

/**
 * One node transition of the playback: the server began this base node.
 */
USTRUCT()
struct JOINT_API FJointPlaybackStep
{
	GENERATED_BODY()

public:

	/** The order of the transition in this playback, from 0. */
	UPROPERTY()
	int32 Index = INDEX_NONE;

	UPROPERTY()
	FGuid NodeGuid;

	/** The server's world time when it began the node. */
	UPROPERTY()
	double ServerStartTime = 0.0;

	/** The transition comes from a save: it is applied as a restore. */
	UPROPERTY()
	bool bRestored = false;
};

/**
 * The SaveGame properties of one node of a saved playback.
 */
USTRUCT(BlueprintType)
struct JOINT_API FJointNodeSaveData
{
	GENERATED_BODY()

public:

	UPROPERTY(SaveGame, VisibleAnywhere, BlueprintReadOnly, Category = "Joint")
	FGuid NodeGuid;

	/** The node's UPROPERTY(SaveGame) properties, serialized by name. */
	UPROPERTY(SaveGame)
	TArray<uint8> Data;
};

/**
 * A saved playback of a Joint: put it in your own USaveGame. Made by UJointSubsystem::CaptureJoint, played again by UJointSubsystem::RestoreJoint, which
 * rebuilds the scene of the save by applying the saved transitions as a catch-up (EJointCatchUpReason::Restore), then plays the saved node from its beginning.
 * Gameplay results of nodes (items, quest flags) belong to the game's own save.
 */
USTRUCT(BlueprintType)
struct JOINT_API FJointPlaybackSave
{
	GENERATED_BODY()

public:

	/** The Joint manager that was played (the asset, not its runtime copy). */
	UPROPERTY(SaveGame, VisibleAnywhere, BlueprintReadOnly, Category = "Joint")
	TSoftObjectPtr<UJointManager> Manager;

	/** The base nodes played before the playing one, oldest first. */
	UPROPERTY(SaveGame, VisibleAnywhere, BlueprintReadOnly, Category = "Joint")
	TArray<FGuid> Path;

	/** The base node playing at the save. A restore begins it again. */
	UPROPERTY(SaveGame, VisibleAnywhere, BlueprintReadOnly, Category = "Joint")
	FGuid PlayingNode;

	/** The SaveGame properties of the nodes that have some. */
	UPROPERTY(SaveGame, VisibleAnywhere, BlueprintReadOnly, Category = "Joint")
	TArray<FJointNodeSaveData> Nodes;

	UPROPERTY(SaveGame)
	int32 Version = 1;

	bool IsValid() const { return !Manager.IsNull(); }
};

/**
 * Options of UJointSubsystem::RestoreJoint.
 */
USTRUCT(BlueprintType)
struct JOINT_API FJointRestoreOptions
{
	GENERATED_BODY()

public:

	/** Played when the saved playing node no longer exists in the Joint manager (the graph changed since the save). Unset: the Joint ends after the catch-up. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint")
	FGuid FallbackNode;
};
