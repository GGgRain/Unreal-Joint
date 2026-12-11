//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Node/JointNodeBase.h"
#include "JN_Foundation.generated.h"

/**
 * A base node to place on the graph. Attach fragments to it to give it content and behavior.
 *
 * Playback: begins all its fragments (depth first, in their order) and becomes pending when all of them are pending. Then it ends and the Joint moves to the next node.
 * Next nodes: asks its fragments that began, in order, and takes the first answer; when none answers, the nodes linked to its Out pin.
 * Pins: Out is hidden when a fragment provides output pins (ex, DF_Select). Set bMakeOutputPinAlways on the editor node to keep it.
 */
UCLASS(Category = "Base Node")
class JOINT_API UJN_Foundation : public UJointNodeBase
{
	GENERATED_BODY()

public:

	UJN_Foundation();
	
public:

	UPROPERTY(AdvancedDisplay, BlueprintReadWrite, VisibleAnywhere, Category = "Nodes")
	TArray<TObjectPtr<UJointNodeBase>> NextNode;
	
public:

	virtual TArray<UJointNodeBase*> SelectNextNodes_Implementation(AJointActor* InHostingJointInstance) override;

public:

	virtual bool IsSupportedForNetworking() const override;
	
public:
	
#if WITH_EDITOR
	
	virtual void PostPlacedNewNode_Implementation() override;
	
#endif
};
