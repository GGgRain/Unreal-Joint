//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "JointManagerActions.h"

#include "ContentBrowserModule.h"
#include "FileHelpers.h"

#include "IContentBrowserSingleton.h"
#include "JointEditorStyle.h"
#include "JointManager.h"
#include "JointEditorToolkit.h"
#include "JointEdUtils.h"
#include "ObjectTools.h"

#include "Markdown/SJointMDSlate_Admonitions.h"
#include "Asset/Thumbnail/JointManagerThumbnail.h"
#include "Editor/Text/JointTextSync.h"


FJointManagerActions::FJointManagerActions(EAssetTypeCategories::Type InAssetCategory) :
	Category(InAssetCategory)
{
}

bool FJointManagerActions::CanFilter()
{
	return true;
}


void FJointManagerActions::GetActions(const TArray<UObject*>& InObjects, FMenuBuilder& MenuBuilder)
{
	FAssetTypeActions_Base::GetActions(InObjects, MenuBuilder);

	//auto Assets = GetTypedWeakObjectPtrs<UJointManager>(InObjects);
	
	const TArray<TWeakObjectPtr<UJointManager>> Managers = GetTypedWeakObjectPtrs<UJointManager>(InObjects);

	//The thumbnail is drawn when the package is saved (FJointManagerThumbnail): this draws it now, for one saved before.
	MenuBuilder.AddMenuEntry(
		NSLOCTEXT("AssetTypeActions", "JointManager_RefreshThumbnail", "Refresh Thumbnail"),
		NSLOCTEXT("AssetTypeActions", "JointManager_RefreshThumbnailTooltip", "Draw the thumbnail of the graph again now, and mark the asset dirty to save it. Saving the asset after a change does this too."),
		FSlateIcon(FJointEditorStyle::GetUEEditorSlateStyleSetName(), "Icons.Refresh"),
		FUIAction(FExecuteAction::CreateLambda([Managers]()
		{
			for (const TWeakObjectPtr<UJointManager>& Manager : Managers)
			{
				if (Manager.IsValid()) FJointManagerThumbnail::Refresh(Manager.Get());
			}
		})));

	//The "Joint File Link" section is a tool menu section of ContentBrowser.AssetContextMenu.JointManager (JointFileLinkActions.cpp):
	//this legacy menu is built inside the section of the asset actions, where no section can begin.
}


uint32 FJointManagerActions::GetCategories()
{
	return Category;
}


FText FJointManagerActions::GetName() const
{
	return NSLOCTEXT("AssetTypeActions", "AssetTypeActions_JointManager", "Joint Manager");
}


UClass* FJointManagerActions::GetSupportedClass() const
{
	return UJointManager::StaticClass();
}


FColor FJointManagerActions::GetTypeColor() const
{
	return FColor::Turquoise;
}


bool FJointManagerActions::HasActions(const TArray<UObject*>& InObjects) const
{
	return true;
}


void FJointManagerActions::OpenAssetEditor(const TArray<UObject*>& InObjects, TSharedPtr<IToolkitHost> EditWithinLevelEditor)
{
	const EToolkitMode::Type Mode = EditWithinLevelEditor.IsValid() ? EToolkitMode::WorldCentric: EToolkitMode::Standalone;

	//Store the editor's class caches here. This is due to the synchronization issue.
	//It's a little confusing but don't change the location where we call this function at. It's kinda traditional thing for the UE's editor modules.
	//Joint 2.3.0 : made it store the caches prior to the editor initialization.
	FJointEdUtils::StoreEditorModuleClassCache();
	
	for (auto ObjIt = InObjects.CreateConstIterator(); ObjIt; ++ObjIt)
	{
		const auto Asset = Cast<UJointManager>(*ObjIt);

		if (Asset == nullptr) continue;
		
		const TSharedRef<FJointEditorToolkit> EditorToolkit = MakeShareable(new FJointEditorToolkit());
		EditorToolkit->InitJointEditor(Mode, EditWithinLevelEditor, Asset);
	}

}

TSharedPtr<class SWidget> FJointManagerActions::GetThumbnailOverlay(const FAssetData& AssetData) const
{
	//Only the asset registry tags: the thumbnails of a folder must not load its assets.
	const FJointFileLink Link = FJointTextSync::GetLink(AssetData);

	TSharedPtr<SVerticalBox> VerticalBox;

	TSharedPtr<SOverlay> Overlay = SNew(SOverlay)
		+ SOverlay::Slot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Bottom)
		.Padding(FJointEditorStyle::Margin_Tiny)
		[
			SAssignNew(VerticalBox, SVerticalBox)
		];

	if (Link.IsLinked())
	{
		VerticalBox->AddSlot()
		.HAlign(HAlign_Right)
		.VAlign(VAlign_Bottom)
		.Padding(FJointEditorStyle::Margin_Tiny)
		[
			SNew(SImage)
			.Image(FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush("Icons.Link"))
			.DesiredSizeOverride(FVector2D(24, 24))
			.ToolTipText(FText::Format(
				NSLOCTEXT("AssetTypeActions", "JointManager_LinkedFileTooltip", "Linked to [{0}] ({1}).\nThe editor keeps the Joint manager and the file in sync."),
				FText::FromString(Link.File), FText::FromString(Link.Format.GetAssetName())))
		];
	}

	VerticalBox->AddSlot()
	.HAlign(HAlign_Right)
	.VAlign(VAlign_Bottom)
	.Padding(FJointEditorStyle::Margin_Tiny)
	[
		SNew(SImage)
			.Image(FJointEditorStyle::Get().GetBrush("ClassThumbnail.JointManager"))
			.DesiredSizeOverride(FVector2D(32, 32))
	];

	return Overlay;
}
