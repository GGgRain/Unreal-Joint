//Copyright 2022~2024 DevGrain. All Rights Reserved.


#include "SubSystem/JointSubsystem.h"

#include "JointActor.h"
#include "JointManager.h"
#include "JointLogChannels.h"
#include "Runtime/Launch/Resources/Version.h"
#include "Engine/Blueprint.h"
#include "UObject/UObjectIterator.h"
#include "Engine/GameInstance.h"

#include "EngineUtils.h"
#include "TimerManager.h"

AJointActor* UJointSubsystem::CreateJoint(
	UObject* WorldContextObject,
	UJointManager* JointAssetToPlay,
	TSubclassOf<AJointActor> OptionalJointInstanceSubclass)
{
	if (!WorldContextObject || !WorldContextObject->GetWorld() || JointAssetToPlay == nullptr || !JointAssetToPlay->IsValidLowLevel())
		return nullptr;

	if(AJointActor* JointActor = WorldContextObject->GetWorld()->SpawnActor<AJointActor>(OptionalJointInstanceSubclass.Get() ? OptionalJointInstanceSubclass.Get() : AJointActor::StaticClass()))
	{
		JointActor->RequestSetJointManager(JointAssetToPlay);
		
		return JointActor;
	}

	return nullptr;
}

bool UJointSubsystem::CanSaveJoint(AJointActor* JointActor)
{
	return JointActor && JointActor->CanSavePlayback();
}

bool UJointSubsystem::CaptureJoint(AJointActor* JointActor, FJointPlaybackSave& OutSave)
{
	OutSave = FJointPlaybackSave();
	if (!JointActor) return false;

	FString Error;
	if (!JointActor->CapturePlayback(OutSave, Error))
	{
		UE_LOG(LogJoint, Warning, TEXT("CaptureJoint: %s can't be saved now: %s"), *JointActor->GetName(), *Error);
		return false;
	}
	return true;
}

AJointActor* UJointSubsystem::RestoreJoint(UObject* WorldContextObject, const FJointPlaybackSave& Save, const FJointRestoreOptions& Options,
	TSubclassOf<AJointActor> OptionalJointInstanceSubclass)
{
	UJointManager* Manager = Save.Manager.LoadSynchronous();
	if (!Manager)
	{
		UE_LOG(LogJoint, Warning, TEXT("RestoreJoint: the saved Joint manager %s can't be loaded."), *Save.Manager.ToString());
		return nullptr;
	}

	AJointActor* JointActor = CreateJoint(WorldContextObject, Manager, OptionalJointInstanceSubclass);
	if (!JointActor) return nullptr;

	FString Error;
	if (!JointActor->RestorePlayback(Save, Options, Error))
	{
		UE_LOG(LogJoint, Warning, TEXT("RestoreJoint: %s"), *Error);
		JointActor->Destroy();
		return nullptr;
	}
	return JointActor;
}

AJointActor* UJointSubsystem::FindJoint(UObject* WorldContextObject, FGuid JointGuid)
{
	if (WorldContextObject != nullptr && WorldContextObject->GetWorld())
	{
		for (TActorIterator<AJointActor> ActorItr(WorldContextObject->GetWorld()); ActorItr; ++ActorItr)
		{
			if (!(*ActorItr)->IsValidLowLevel()) { continue; }

			if ((*ActorItr)->JointGuid == JointGuid) return *ActorItr;
		}
	}

	return nullptr;
}

TArray<class AJointActor*> UJointSubsystem::GetAllJoints(UObject* WorldContextObject)
{
	TArray<AJointActor*> Array;

	if (WorldContextObject != nullptr && WorldContextObject->GetWorld())
	{
		for (TActorIterator<AJointActor> ActorItr(WorldContextObject->GetWorld()); ActorItr; ++ActorItr)
		{
			if (!(*ActorItr)->IsValidLowLevel()) { continue; }

			Array.Add(*ActorItr);
		}
	}
	return Array;
}


UJointSubsystem* UJointSubsystem::Get(UObject* WorldContextObject)
{
	if (WorldContextObject != nullptr)
		if (UWorld* WorldRef = WorldContextObject->GetWorld())
			if (UGameInstance* GI = WorldRef->GetGameInstance())
				if (UJointSubsystem* SS = GI->GetSubsystem<UJointSubsystem>())
					return SS;

	return nullptr;
}

TArray<FGuid> UJointSubsystem::GetJointsGuidStartedOnThisFrame(UObject* WorldContextObject)
{
	if (UJointSubsystem* Subsystem = Get(WorldContextObject)){
		return Subsystem->CachedJointBeginOnFrame;
	}
	
	TArray<FGuid> Array;
	return Array;
}

TArray<FGuid> UJointSubsystem::GetJointsGuidEndedOnThisFrame(UObject* WorldContextObject)
{
	if (UJointSubsystem* Subsystem = Get(WorldContextObject)){
		return Subsystem->CachedJointEndOnFrame;
	}
	
	TArray<FGuid> Array;
	return Array;
}


void UJointSubsystem::OnJointStarted(AJointActor* Actor)
{
	if (Actor == nullptr && !Actor->IsValidLowLevel()) return;
	
	AddStartedJointToCaches(Actor);

	BroadcastOnJointStarted(Actor, Actor->JointGuid);

	RequestFrameCachesClearOnNextFrame();

	CachedTime = GetWorld()->GetTimeSeconds();
}

void UJointSubsystem::OnJointEnded(AJointActor* Actor)
{
	if (Actor == nullptr && !Actor->IsValidLowLevel()) return;
	
	AddEndedJointToCaches(Actor);

	BroadcastOnJointEnded(Actor, Actor->JointGuid);

	RequestFrameCachesClearOnNextFrame();

	CachedTime = GetWorld()->GetTimeSeconds();
}

void UJointSubsystem::AddStartedJointToCaches(AJointActor* Actor)
{
	if (GetWorld() == nullptr) return;

	//Clear cache immediately since we see the cache has been stored in the previous frame.
	if (CachedTime != GetWorld()->GetTimeSeconds()) ClearCachedJointFrameData();

	if (Actor == nullptr) return;

	CachedJointBeginOnFrame.Add(Actor->JointGuid);

	CachedTime = GetWorld()->GetTimeSeconds();
}

void UJointSubsystem::AddEndedJointToCaches(AJointActor* Actor)
{
	if (GetWorld() == nullptr) return;

	//Clear cache immediately since we see the cache has been stored in the previous frame.
	if (CachedTime != GetWorld()->GetTimeSeconds()) ClearCachedJointFrameData();

	if (Actor == nullptr) return;

	CachedJointEndOnFrame.Add(Actor->JointGuid);

	CachedTime = GetWorld()->GetTimeSeconds();
}


void UJointSubsystem::RequestFrameCachesClearOnNextFrame()
{
	if (bCacheClearRequested) return;

	GetWorld()->GetTimerManager().SetTimerForNextTick([this]()
	{
		this->ClearCachedJointFrameData();
	});

	bCacheClearRequested = true;
}


void UJointSubsystem::ClearCachedJointFrameData()
{
	if (!CachedJointBeginOnFrame.IsEmpty()) CachedJointBeginOnFrame.Empty();
	if (!CachedJointEndOnFrame.IsEmpty()) CachedJointEndOnFrame.Empty();

	bCacheClearRequested = false;
}

void UJointSubsystem::BroadcastOnJointStarted(AJointActor* Actor, FGuid JointGuid)
{
	if (OnJointBeginDelegate.IsBound()) OnJointBeginDelegate.Broadcast(Actor, JointGuid);
}

void UJointSubsystem::BroadcastOnJointEnded(AJointActor* Actor, FGuid JointGuid)
{
	if (OnJointEndDelegate.IsBound()) OnJointEndDelegate.Broadcast(Actor, JointGuid);
}

UWorld* UJointSubsystem::GetWorld() const { return GetGameInstance()->GetWorld(); }
