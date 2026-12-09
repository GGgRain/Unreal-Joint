//Copyright 2022~2024 DevGrain. All Rights Reserved.


#include "JointEditorSettings.h"

#include "HAL/PlatformFileManager.h"
#include "JointEdGraph.h"
#include "Node/JointEdGraphNode.h"
#include "UObject/UObjectIterator.h"

UJointEditorSettings::UJointEditorSettings(): bUseGrid(false), SmallestGridSize(0)
{
}

#if WITH_EDITOR
float UJointEditorSettings::GetPinConnectionThickness(const bool bHighlighted) const
{
	if (NodeVisualStyle == EJointNodeVisualStyle::Tree) return bHighlighted ? TreeHighlightedPinConnectionThickness : TreePinConnectionThickness;

	return bHighlighted ? HighlightedPinConnectionThickness : PinConnectionThickness;
}

void UJointEditorSettings::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);

	if (PropertyChangedEvent.GetPropertyName() == GET_MEMBER_NAME_CHECKED(UJointEditorSettings, NodeVisualStyle))
	{
		RebuildOpenGraphNodeWidgets();
	}
}
#endif

void UJointEditorSettings::RebuildOpenGraphNodeWidgets()
{
	for (TObjectIterator<UJointEdGraph> It; It; ++It)
	{
		UJointEdGraph* Graph = *It;

		if (!IsValid(Graph) || Graph->HasAnyFlags(RF_ClassDefaultObject | RF_ArchetypeObject)) continue;

		//The factory makes a widget of the new style for each node: the ones it kept for the panels are of the old one.
		Graph->GetCachedJointGraphNodes(true);
		Graph->ResetGraphNodeSlates();
		Graph->NotifyGraphChanged();
	}
}

void UJointEditorSettings::AddCoreRedirect(const FJointCoreRedirect& Redirect)
{
	JointCoreRedirects.AddUnique(Redirect);
	Save();
}

void UJointEditorSettings::RemoveCoreRedirect(const FJointCoreRedirect& Redirect)
{
	JointCoreRedirects.Remove(Redirect);
	Save();
}

const float UJointEditorSettings::GetJointGridSnapSize()
{
	const float& Size = Get()->GridSnapSize;
	
	const float MinSize = 1;
	
	return Size > MinSize ? Size : MinSize;
}

UJointEditorSettings* UJointEditorSettings::Get()
{
	return GetMutableDefault<UJointEditorSettings>();
}

void UJointEditorSettings::Save()
{
	Get()->SaveConfig(CPF_Config, *Get()->GetDefaultConfigFilename());
}
