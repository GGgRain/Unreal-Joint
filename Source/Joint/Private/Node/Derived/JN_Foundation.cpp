//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Node/Derived/JN_Foundation.h"

UJN_Foundation::UJN_Foundation()
{
	// A foundation only holds its fragments: a restore plays it, and each fragment decides for itself.
	bUseRestoreRule = true;

#if WITH_EDITORONLY_DATA
	EdNodeSetting.bDefaultIsNodeResizeable = true;
#endif
}

TArray<UJointNodeBase*> UJN_Foundation::SelectNextNodes_Implementation(AJointActor* InHostingJointInstance)
{
	TArray<UJointNodeBase*> Nodes = Super::SelectNextNodes_Implementation(InHostingJointInstance);

	if(!Nodes.IsEmpty()) return Nodes;
	
	return NextNode;
}

bool UJN_Foundation::IsSupportedForNetworking() const
{
	return true; //For function call spaces, but it should not be used with other functionalities.
}

#if WITH_EDITOR
void UJN_Foundation::PostPlacedNewNode_Implementation()
{
	EdNodeSetting.bDefaultIsNodeResizeable = true;
}
#endif