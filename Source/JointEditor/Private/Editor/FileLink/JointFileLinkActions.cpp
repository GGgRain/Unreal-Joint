//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/FileLink/JointFileLinkActions.h"

#include "ContentBrowserMenuContexts.h"
#include "Editor/JointEngineCompat.h"
#include "JointEditorStyle.h"
#include "JointFileLinkUI.h"
#include "JointManager.h"
#include "SJointFileLinkDialog.h"
#include "ToolMenus.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointTextSync.h"

#define LOCTEXT_NAMESPACE "JointFileLinkActions"

namespace JointFileLinkActionsHelpers
{
	TArray<FJointFileLinkAction>& GetRegistry()
	{
		static TArray<FJointFileLinkAction> Actions;
		return Actions;
	}

	bool MatchesFormat(const FJointFileLinkAction& Action, const FJointFileLink& Link)
	{
		if (Action.Format.IsNull()) return true;

		const UClass* ActionFormat = Action.Format.LoadSynchronous();
		const UClass* LinkFormat = Link.Format.LoadSynchronous();
		return ActionFormat && LinkFormat && LinkFormat->IsChildOf(ActionFormat);
	}

	const FName MenuOwner(TEXT("JointFileLinkActions"));
	const FName FolderSection(TEXT("JointFiles"));
	const FName AssetSection(TEXT("JointFileLink"));
	FDelegateHandle StartupCallbackHandle;

	/** The link of a selected Joint manager: its current link when it is loaded (it may be unsaved), else the one of its asset registry tag. */
	FJointFileLink GetCurrentLink(const FAssetData& AssetData)
	{
		if (const UJointManager* Manager = Cast<UJointManager>(AssetData.FastGetAsset(false))) return UJointScriptingLibrary::GetLink(Manager);
		return FJointTextSync::GetLink(AssetData);
	}

	/** Load the selected Joint managers when an entry runs (the menu itself loads nothing). */
	TArray<UJointManager*> LoadManagers(const TArray<FAssetData>& Assets)
	{
		TArray<UJointManager*> Managers;
		for (const FAssetData& AssetData : Assets)
		{
			if (UJointManager* Manager = Cast<UJointManager>(AssetData.GetAsset())) Managers.Add(Manager);
		}
		return Managers;
	}

	/**
	 * The "Joint File Link" section of the asset menu of Joint managers. A tool menu section of its own: the legacy GetActions of the asset type
	 * runs inside the section of the asset actions, where no section can begin.
	 */
	void ExtendAssetMenu()
	{
		FToolMenuOwnerScoped Owner(MenuOwner);

		UToolMenu* AssetMenu = JointEngineCompat::ExtendAssetContextMenu(UJointManager::StaticClass());
		if (!AssetMenu) return;

		AssetMenu->AddDynamicSection(AssetSection, FNewToolMenuDelegate::CreateLambda([](UToolMenu* Menu)
		{
			const UContentBrowserAssetContextMenuContext* Context = Menu ? Menu->FindContext<UContentBrowserAssetContextMenuContext>() : nullptr;
			if (!Context) return;

			TArray<FAssetData> Assets;
			TArray<FAssetData> LinkedAssets;
			for (const FAssetData& AssetData : JointEngineCompat::GetSelectedAssets(Context))
			{
				if (!AssetData.IsInstanceOf(UJointManager::StaticClass())) continue;
				Assets.Add(AssetData);
				if (GetCurrentLink(AssetData).IsLinked()) LinkedAssets.Add(AssetData);
			}
			if (Assets.Num() == 0) return;

			FToolMenuSection& Section = JointEngineCompat::FindOrAddSection(Menu, AssetSection, LOCTEXT("AssetSection", "Joint File Link"));
			const FName EditorStyle = FJointEditorStyle::GetUEEditorSlateStyleSetName();

			const auto AddEntry = [&Section](const FName Name, const FText& Label, const FText& ToolTip, const FSlateIcon& Icon, const TArray<FAssetData>& Targets, TFunction<void(UJointManager*)> Action)
			{
				Section.AddMenuEntry(Name, Label, ToolTip, Icon, FUIAction(FExecuteAction::CreateLambda([Targets, Action]()
				{
					for (UJointManager* Manager : LoadManagers(Targets)) Action(Manager);
				})));
			};

			if (Assets.Num() == 1)
			{
				AddEntry("JointLinkToFile", LOCTEXT("LinkToFile", "Link to File..."),
					LOCTEXT("LinkToFileTooltip", "Link the Joint manager to a file with the format that reads it. The editor then keeps them in sync."),
					FSlateIcon(EditorStyle, "Icons.Link"), Assets,
					[](UJointManager* Manager) { SJointFileLinkDialog::Open(SJointFileLinkDialog::EMode::Link, Manager); });

				AddEntry("JointExportToFile", LOCTEXT("ExportToFile", "Export to File..."),
					LOCTEXT("ExportToFileTooltip", "Write the Joint manager to a file with a format (ex, a new .jdsl file), without linking it."),
					FSlateIcon(EditorStyle, "Icons.Save"), Assets,
					[](UJointManager* Manager) { SJointFileLinkDialog::Open(SJointFileLinkDialog::EMode::Export, Manager); });
			}

			if (LinkedAssets.Num() == 0) return;

			AddEntry("JointApplyLinkedFile", LOCTEXT("ApplyLinkedFile", "Apply Linked File..."),
				LOCTEXT("ApplyLinkedFileTooltip", "Apply the linked file after a dry run that shows what changes. Not saved."),
				FSlateIcon(EditorStyle, "Icons.Import"), LinkedAssets,
				[](UJointManager* Manager) { FJointFileLinkUI::ApplyWithPreview(Manager); });

			AddEntry("JointOpenLinkedFile", LOCTEXT("OpenLinkedFile", "Open Linked File"),
				LOCTEXT("OpenLinkedFileTooltip", "Open the linked file."),
				FSlateIcon(EditorStyle, "Icons.Edit"), LinkedAssets,
				[](UJointManager* Manager) { FJointFileLinkUI::OpenLinkedFile(Manager); });

			AddEntry("JointUnlinkFile", LOCTEXT("UnlinkFile", "Unlink File"),
				LOCTEXT("UnlinkFileTooltip", "Remove the link and save the Joint manager. The file is kept."),
				FSlateIcon(EditorStyle, "Icons.Unlink"), LinkedAssets,
				[](UJointManager* Manager) { FJointFileLinkUI::Unlink(Manager); });

			//The actions of other plugins for one linked Joint manager (LinkedManager), filtered by the format of its link.
			if (Assets.Num() != 1 || LinkedAssets.Num() != 1) return;

			FJointFileLinkActionContext FilterContext;
			FilterContext.Link = GetCurrentLink(LinkedAssets[0]);

			for (const FJointFileLinkAction& Action : FJointFileLinkActions::GetActions(EJointFileLinkActionPlace::LinkedManager, FilterContext))
			{
				const FAssetData Target = LinkedAssets[0];
				Section.AddMenuEntry(
					FName(*(Action.Owner.ToString() + TEXT(".") + Action.Name.ToString())),
					Action.Label,
					FText::Format(LOCTEXT("PluginActionTooltip", "{0}\n\nAdded by {1}."), Action.ToolTip.IsEmpty() ? Action.Label : Action.ToolTip, FText::FromName(Action.Owner)),
					Action.Icon,
					FUIAction(FExecuteAction::CreateLambda([Action, Target]()
					{
						FJointFileLinkActionContext Current;
						Current.Manager = Cast<UJointManager>(Target.GetAsset());
						if (!Current.Manager) return;
						Current.Link = UJointScriptingLibrary::GetLink(Current.Manager);
						FJointFileLinkActions::Execute(Action, Current);
					})));
			}
		}));
	}

	void ExtendFolderMenu()
	{
		FToolMenuOwnerScoped Owner(MenuOwner);

		UToolMenu* FolderMenu = UToolMenus::Get()->ExtendMenu("ContentBrowser.FolderContextMenu");
		if (!FolderMenu) return;

		//Built when the menu opens, from the actions registered then.
		FolderMenu->AddDynamicSection(FolderSection, FNewToolMenuDelegate::CreateLambda([](UToolMenu* Menu)
		{
			const UContentBrowserFolderContext* FolderContext = Menu ? Menu->FindContext<UContentBrowserFolderContext>() : nullptr;
			const TArray<FString> Paths = JointEngineCompat::GetSelectedPackagePaths(FolderContext);

			FJointFileLinkActionContext Context;
			Context.PackagePath = Paths.Num() > 0 ? Paths[0] : FString(TEXT("/Game"));

			const TArray<FJointFileLinkAction> Actions = FJointFileLinkActions::GetActions(EJointFileLinkActionPlace::ContentBrowserFolder, Context);
			if (Actions.Num() == 0) return;

			FToolMenuSection& Section = JointEngineCompat::FindOrAddSection(Menu, FolderSection, LOCTEXT("FolderSection", "Joint Files"));

			for (const FJointFileLinkAction& Action : Actions)
			{
				Section.AddMenuEntry(
					FName(*(Action.Owner.ToString() + TEXT(".") + Action.Name.ToString())),
					Action.Label,
					Action.ToolTip,
					Action.Icon,
					FUIAction(
						FExecuteAction::CreateLambda([Action, Context]() { FJointFileLinkActions::Execute(Action, Context); }),
						FCanExecuteAction::CreateLambda([Action, Context]() { return FJointFileLinkActions::CanExecute(Action, Context); })));
			}
		}));
	}
}

const FName FJointFileLinkActions::JointOwner(TEXT("Joint"));

void FJointFileLinkActions::Register(const FJointFileLinkAction& Action)
{
	TArray<FJointFileLinkAction>& Registry = JointFileLinkActionsHelpers::GetRegistry();

	if (FJointFileLinkAction* Existing = Registry.FindByPredicate([&Action](const FJointFileLinkAction& Other) { return Other.Owner == Action.Owner && Other.Name == Action.Name; }))
	{
		*Existing = Action;
	}
	else
	{
		Registry.Add(Action);
	}

	OnActionsChanged().Broadcast();
}

void FJointFileLinkActions::UnregisterOwner(const FName Owner)
{
	if (JointFileLinkActionsHelpers::GetRegistry().RemoveAll([Owner](const FJointFileLinkAction& Action) { return Action.Owner == Owner; }) > 0)
	{
		OnActionsChanged().Broadcast();
	}
}

TArray<FJointFileLinkAction> FJointFileLinkActions::GetActions(const EJointFileLinkActionPlace Place, const FJointFileLinkActionContext& Context)
{
	TArray<FJointFileLinkAction> Actions;

	for (const FJointFileLinkAction& Action : JointFileLinkActionsHelpers::GetRegistry())
	{
		if (!EnumHasAnyFlags(Action.Places, Place)) continue;
		if (Place == EJointFileLinkActionPlace::LinkedManager && !JointFileLinkActionsHelpers::MatchesFormat(Action, Context.Link)) continue;

		Actions.Add(Action);
	}

	//Joint's actions first; the others keep their registration order.
	Actions.StableSort([](const FJointFileLinkAction& A, const FJointFileLinkAction& B) { return A.Owner == JointOwner && B.Owner != JointOwner; });
	return Actions;
}

bool FJointFileLinkActions::CanExecute(const FJointFileLinkAction& Action, const FJointFileLinkActionContext& Context)
{
	return Action.Execute && (!Action.CanExecute || Action.CanExecute(Context));
}

void FJointFileLinkActions::Execute(const FJointFileLinkAction& Action, const FJointFileLinkActionContext& Context)
{
	if (CanExecute(Action, Context)) Action.Execute(Context);
}

FSimpleMulticastDelegate& FJointFileLinkActions::OnActionsChanged()
{
	static FSimpleMulticastDelegate Delegate;
	return Delegate;
}

void FJointFileLinkUI::RegisterActions()
{
	FJointFileLinkAction Import;
	Import.Name = TEXT("ImportFile");
	Import.Owner = FJointFileLinkActions::JointOwner;
	Import.Label = LOCTEXT("ImportFile", "Import File...");
	Import.ToolTip = LOCTEXT("ImportFileTooltip", "Apply a file to the Joint manager its document names (created when missing), and link them.");
	Import.Icon = FSlateIcon(FJointEditorStyle::GetUEEditorSlateStyleSetName(), "Icons.Import");
	Import.Places = EJointFileLinkActionPlace::FileLinksTab | EJointFileLinkActionPlace::ContentBrowserFolder;
	Import.Execute = [](const FJointFileLinkActionContext&) { SJointFileLinkDialog::Open(SJointFileLinkDialog::EMode::Import, nullptr); };
	FJointFileLinkActions::Register(Import);

	JointFileLinkActionsHelpers::StartupCallbackHandle = UToolMenus::RegisterStartupCallback(FSimpleMulticastDelegate::FDelegate::CreateLambda([]()
	{
		JointFileLinkActionsHelpers::ExtendFolderMenu();
		JointFileLinkActionsHelpers::ExtendAssetMenu();
	}));
}

void FJointFileLinkUI::UnregisterActions()
{
	FJointFileLinkActions::UnregisterOwner(FJointFileLinkActions::JointOwner);

	if (UObjectInitialized())
	{
		UToolMenus::UnRegisterStartupCallback(JointFileLinkActionsHelpers::StartupCallbackHandle);
		UToolMenus::UnregisterOwner(JointFileLinkActionsHelpers::MenuOwner);
	}
}

#undef LOCTEXT_NAMESPACE
