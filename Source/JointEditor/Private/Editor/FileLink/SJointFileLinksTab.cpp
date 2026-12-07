//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "SJointFileLinksTab.h"

#include "Editor.h"
#include "JointEditorStyle.h"
#include "JointFileLinkUI.h"
#include "JointManager.h"
#include "SJointFileLinkDialog.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Framework/Docking/TabManager.h"
#include "ToolMenus.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSplitter.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Views/SHeaderRow.h"
#include "Widgets/Views/STableRow.h"

#define LOCTEXT_NAMESPACE "SJointFileLinksTab"

namespace JointFileLinksTabColumns
{
	static const FName Asset("Asset");
	static const FName File("File");
	static const FName Format("Format");
	static const FName State("State");
	static const FName Actions("Actions");
}

namespace JointFileLinksTabHelpers
{
	FString ToProjectRelative(const FString& File)
	{
		FString Relative = File;
		const FString ProjectDirectory = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
		if (Relative.StartsWith(ProjectDirectory)) FPaths::MakePathRelativeTo(Relative, *ProjectDirectory);
		return Relative;
	}

	FText GetStateText(const FJointFileLinkRow& Row)
	{
		if (!Row.bChecked) return LOCTEXT("NotChecked", "-");

		switch (Row.LastResult.State)
		{
		case EJointLinkState::InSync: return LOCTEXT("InSync", "In sync");
		case EJointLinkState::Drift: return LOCTEXT("Drift", "Differs");
		case EJointLinkState::MissingFile: return LOCTEXT("MissingFile", "File missing");
		case EJointLinkState::MissingAsset: return LOCTEXT("MissingAsset", "Asset missing");
		case EJointLinkState::FormatChanged: return LOCTEXT("FormatChanged", "Format changed");
		default: return LOCTEXT("Error", "Error");
		}
	}

	FSlateColor GetStateColor(const FJointFileLinkRow& Row)
	{
		if (!Row.bChecked) return FSlateColor::UseSubduedForeground();

		switch (Row.LastResult.State)
		{
		case EJointLinkState::InSync: return FLinearColor(0.3f, 0.85f, 0.4f);
		case EJointLinkState::Drift:
		case EJointLinkState::FormatChanged: return FLinearColor(1.f, 0.75f, 0.2f);
		default: return FLinearColor(1.f, 0.35f, 0.3f);
		}
	}
}

/**
 * A row of the list: the columns of FJointFileLinkRow.
 */
class SJointFileLinkTableRow : public SMultiColumnTableRow<TSharedPtr<FJointFileLinkRow>>
{
public:

	SLATE_BEGIN_ARGS(SJointFileLinkTableRow) {}
		SLATE_ARGUMENT(TSharedPtr<FJointFileLinkRow>, Row)
		SLATE_ARGUMENT(TWeakPtr<SJointFileLinksTab>, Tab)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, const TSharedRef<STableViewBase>& OwnerTable)
	{
		Row = InArgs._Row;
		Tab = InArgs._Tab;
		SMultiColumnTableRow::Construct(FSuperRowType::FArguments().Padding(2), OwnerTable);
	}

	virtual TSharedRef<SWidget> GenerateWidgetForColumn(const FName& ColumnName) override
	{
		using namespace JointFileLinksTabHelpers;

		const FJointLinkedManager& Linked = Row->Linked;

		if (ColumnName == JointFileLinksTabColumns::Asset)
		{
			return SNew(STextBlock).Text(FText::FromString(FPackageName::GetShortName(Linked.Asset))).ToolTipText(FText::FromString(Linked.Asset));
		}

		if (ColumnName == JointFileLinksTabColumns::File)
		{
			return SNew(STextBlock).Text(FText::FromString(ToProjectRelative(Linked.File))).ToolTipText(FText::FromString(Linked.File));
		}

		if (ColumnName == JointFileLinksTabColumns::Format)
		{
			UClass* FormatClass = Linked.Format.Get();
			return SNew(STextBlock)
				.Text(FormatClass ? FJointFileLinkUI::GetFormatName(FormatClass) : FText::FromString(Linked.Format.GetAssetName()))
				.ToolTipText(FText::FromString(Linked.Format.ToString()));
		}

		if (ColumnName == JointFileLinksTabColumns::State)
		{
			const TSharedPtr<FJointFileLinkRow> RowPtr = Row;
			return SNew(STextBlock)
				.Text_Lambda([RowPtr]() { return GetStateText(*RowPtr); })
				.ColorAndOpacity_Lambda([RowPtr]() { return GetStateColor(*RowPtr); });
		}

		return MakeActions();
	}

private:

	TSharedRef<SWidget> MakeButton(const FText& Text, const FText& ToolTip, TFunction<void(UJointManager*)> Action, const bool bNeedsManager = true)
	{
		const TSharedPtr<FJointFileLinkRow> RowPtr = Row;
		const TWeakPtr<SJointFileLinksTab> WeakTab = Tab;

		return SNew(SButton)
			.Text(Text)
			.ToolTipText(ToolTip)
			.ContentPadding(FMargin(4, 1))
			.OnClicked_Lambda([RowPtr, WeakTab, Action, bNeedsManager]()
			{
				UJointManager* Manager = bNeedsManager ? SJointFileLinksTab::LoadManager(RowPtr) : nullptr;
				if (bNeedsManager && !Manager) return FReply::Handled();

				Action(Manager);

				//The operation may have changed the state: check the row again.
				if (const TSharedPtr<SJointFileLinksTab> PinnedTab = WeakTab.Pin()) PinnedTab->Check(RowPtr);
				return FReply::Handled();
			});
	}

	TSharedRef<SWidget> MakeActions()
	{
		const TSharedPtr<FJointFileLinkRow> RowPtr = Row;

		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().Padding(1, 0)
			[
				MakeButton(LOCTEXT("Check", "Check"), LOCTEXT("CheckTooltip", "Compare the Joint manager with its file (Status). Loads the Joint manager."), [](UJointManager*) {})
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(1, 0)
			[
				MakeButton(LOCTEXT("Apply", "Apply..."), LOCTEXT("ApplyTooltip", "Apply the file to the Joint manager after a dry run that shows what changes. Not saved."),
					[](UJointManager* Manager) { FJointFileLinkUI::ApplyWithPreview(Manager); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(1, 0)
			[
				MakeButton(LOCTEXT("Export", "Export"), LOCTEXT("ExportTooltip", "Write the Joint manager to its file, when the link can be written."),
					[](UJointManager* Manager) { FJointFileLinkUI::ExportLinkedFile(Manager); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(1, 0)
			[
				MakeButton(LOCTEXT("Relink", "Link..."), LOCTEXT("RelinkTooltip", "Link the Joint manager to another file or format."),
					[](UJointManager* Manager) { SJointFileLinkDialog::Open(SJointFileLinkDialog::EMode::Link, Manager); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(1, 0)
			[
				MakeButton(LOCTEXT("Unlink", "Unlink"), LOCTEXT("UnlinkTooltip", "Remove the link and save the Joint manager. The file is kept."),
					[](UJointManager* Manager) { FJointFileLinkUI::Unlink(Manager); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(1, 0)
			[
				SNew(SButton)
				.Text(LOCTEXT("Open", "Open"))
				.ToolTipText(LOCTEXT("OpenTooltip", "Open the file."))
				.ContentPadding(FMargin(4, 1))
				.OnClicked_Lambda([RowPtr]() { FJointFileLinkUI::OpenFile(RowPtr->Linked.File); return FReply::Handled(); })
			]
			+ SHorizontalBox::Slot().AutoWidth().Padding(1, 0)
			[
				SNew(SButton)
				.Text(LOCTEXT("Browse", "Find"))
				.ToolTipText(LOCTEXT("BrowseTooltip", "Find the Joint manager in the Content Browser."))
				.ContentPadding(FMargin(4, 1))
				.OnClicked_Lambda([RowPtr]()
				{
					const FAssetData AssetData = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get()
						.GetAssetByObjectPath(FSoftObjectPath(RowPtr->Linked.Asset + TEXT(".") + FPackageName::GetShortName(RowPtr->Linked.Asset)));
					if (GEditor && AssetData.IsValid()) GEditor->SyncBrowserToObjects(TArray<FAssetData>{AssetData});
					return FReply::Handled();
				})
			];
	}

private:

	TSharedPtr<FJointFileLinkRow> Row;
	TWeakPtr<SJointFileLinksTab> Tab;
};

const FName SJointFileLinksTab::ToolbarMenuName(TEXT("JointEditor.FileLinks.Toolbar"));

void SJointFileLinksTab::Construct(const FArguments& InArgs)
{
	UToolMenus* ToolMenus = UToolMenus::Get();
	if (!ToolMenus->IsMenuRegistered(ToolbarMenuName)) ToolMenus->RegisterMenu(ToolbarMenuName, NAME_None, EMultiBoxType::SlimHorizontalToolBar);

	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	AssetAddedHandle = AssetRegistry.OnAssetAdded().AddSP(this, &SJointFileLinksTab::OnAssetChanged);
	AssetRemovedHandle = AssetRegistry.OnAssetRemoved().AddSP(this, &SJointFileLinksTab::OnAssetChanged);
	AssetUpdatedHandle = AssetRegistry.OnAssetUpdated().AddSP(this, &SJointFileLinksTab::OnAssetChanged);
	AssetRenamedHandle = AssetRegistry.OnAssetRenamed().AddSP(this, &SJointFileLinksTab::OnAssetRenamed);

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Image.GraphBackground"))
		.BorderBackgroundColor(FJointEditorStyle::Color_Node_TabBackground)
		.Padding(FJointEditorStyle::Margin_Normal)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight().Padding(0, 0, 0, 4)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(LOCTEXT("Explanation", "Joint managers linked to files. The editor applies a changed file to its Joint manager, and writes a saved Joint manager to its file when the link can be written."))
					.AutoWrapText(true)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(4, 0).VAlign(VAlign_Center)
				[
					//Buttons of other plugins.
					ToolMenus->GenerateWidget(ToolbarMenuName, FToolMenuContext())
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(4, 0)
				[
					SNew(SButton)
					.Text(LOCTEXT("Import", "Import File..."))
					.ToolTipText(LOCTEXT("ImportTooltip", "Apply a file to the Joint manager its document names (created when missing), and link them."))
					.OnClicked_Lambda([]() { SJointFileLinkDialog::Open(SJointFileLinkDialog::EMode::Import, nullptr); return FReply::Handled(); })
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(4, 0)
				[
					SNew(SButton)
					.Text(LOCTEXT("CheckAll", "Check All"))
					.ToolTipText(LOCTEXT("CheckAllTooltip", "Compare every Joint manager with its file. Loads the Joint managers."))
					.OnClicked(this, &SJointFileLinksTab::CheckAll)
				]
				+ SHorizontalBox::Slot().AutoWidth().Padding(4, 0)
				[
					SNew(SButton)
					.Text(LOCTEXT("Refresh", "Refresh"))
					.OnClicked_Lambda([this]() { Refresh(); return FReply::Handled(); })
				]
			]
			+ SVerticalBox::Slot().FillHeight(1)
			[
				SNew(SSplitter)
				.Orientation(Orient_Vertical)
				+ SSplitter::Slot().Value(0.7f)
				[
					SAssignNew(ListView, SListView<TSharedPtr<FJointFileLinkRow>>)
					.ListItemsSource(&Rows)
					.SelectionMode(ESelectionMode::Single)
					.OnGenerateRow(this, &SJointFileLinksTab::OnGenerateRow)
					.OnSelectionChanged(this, &SJointFileLinksTab::OnSelectionChanged)
					.HeaderRow
					(
						SNew(SHeaderRow)
						+ SHeaderRow::Column(JointFileLinksTabColumns::Asset).DefaultLabel(LOCTEXT("AssetColumn", "Joint Manager")).FillWidth(0.2f)
						+ SHeaderRow::Column(JointFileLinksTabColumns::File).DefaultLabel(LOCTEXT("FileColumn", "File")).FillWidth(0.4f)
						+ SHeaderRow::Column(JointFileLinksTabColumns::Format).DefaultLabel(LOCTEXT("FormatColumn", "Format")).FillWidth(0.15f)
						+ SHeaderRow::Column(JointFileLinksTabColumns::State).DefaultLabel(LOCTEXT("StateColumn", "State")).FillWidth(0.1f)
						+ SHeaderRow::Column(JointFileLinksTabColumns::Actions).DefaultLabel(LOCTEXT("ActionsColumn", "")).FixedWidth(380)
					)
				]
				+ SSplitter::Slot().Value(0.3f)
				[
					SNew(SScrollBox)
					+ SScrollBox::Slot().Padding(4)
					[
						SNew(STextBlock).Text(this, &SJointFileLinksTab::GetDetailsText).AutoWrapText(true)
					]
				]
			]
		]
	];

	Refresh();
}

SJointFileLinksTab::~SJointFileLinksTab()
{
	if (FAssetRegistryModule* Module = FModuleManager::GetModulePtr<FAssetRegistryModule>("AssetRegistry"))
	{
		IAssetRegistry& AssetRegistry = Module->Get();
		AssetRegistry.OnAssetAdded().Remove(AssetAddedHandle);
		AssetRegistry.OnAssetRemoved().Remove(AssetRemovedHandle);
		AssetRegistry.OnAssetUpdated().Remove(AssetUpdatedHandle);
		AssetRegistry.OnAssetRenamed().Remove(AssetRenamedHandle);
	}
}

TArray<TSharedPtr<FJointFileLinkRow>> SJointFileLinksTab::GatherRows()
{
	TArray<TSharedPtr<FJointFileLinkRow>> Gathered;

	for (const FJointLinkedManager& Linked : UJointScriptingLibrary::FindLinkedManagers(FString()))
	{
		const TSharedPtr<FJointFileLinkRow> Row = MakeShared<FJointFileLinkRow>();
		Row->Linked = Linked;
		Gathered.Add(Row);
	}

	return Gathered;
}

TSharedRef<ITableRow> SJointFileLinksTab::OnGenerateRow(TSharedPtr<FJointFileLinkRow> Row, const TSharedRef<STableViewBase>& OwnerTable)
{
	return SNew(SJointFileLinkTableRow, OwnerTable).Row(Row).Tab(SharedThis(this));
}

void SJointFileLinksTab::OnSelectionChanged(const TSharedPtr<FJointFileLinkRow> Row, ESelectInfo::Type SelectInfo)
{
	SelectedRow = Row;
}

void SJointFileLinksTab::Refresh()
{
	bRefreshRequested = false;

	TArray<TSharedPtr<FJointFileLinkRow>> NewRows = GatherRows();

	//A row keeps its result while its link is the same.
	for (TSharedPtr<FJointFileLinkRow>& NewRow : NewRows)
	{
		const TSharedPtr<FJointFileLinkRow>* Old = Rows.FindByPredicate([&NewRow](const TSharedPtr<FJointFileLinkRow>& Row)
		{
			return Row->Linked.Asset == NewRow->Linked.Asset && Row->Linked.File == NewRow->Linked.File && Row->Linked.Format == NewRow->Linked.Format;
		});

		if (Old) NewRow = *Old;
	}

	Rows = MoveTemp(NewRows);
	if (SelectedRow.IsValid() && !Rows.Contains(SelectedRow)) SelectedRow.Reset();
	if (ListView.IsValid()) ListView->RequestListRefresh();
}

void SJointFileLinksTab::RequestRefresh()
{
	if (bRefreshRequested) return;
	bRefreshRequested = true;

	RegisterActiveTimer(0.f, FWidgetActiveTimerDelegate::CreateLambda([this](double, float)
	{
		Refresh();
		return EActiveTimerReturnType::Stop;
	}));
}

void SJointFileLinksTab::OnAssetChanged(const FAssetData& AssetData)
{
	if (AssetData.IsInstanceOf(UJointManager::StaticClass())) RequestRefresh();
}

void SJointFileLinksTab::OnAssetRenamed(const FAssetData& AssetData, const FString& OldObjectPath)
{
	OnAssetChanged(AssetData);
}

void SJointFileLinksTab::Check(const TSharedPtr<FJointFileLinkRow>& Row)
{
	if (!Row.IsValid()) return;

	UJointManager* Manager = LoadManager(Row);
	Row->bChecked = true;
	Row->LastResult = Manager
		? UJointScriptingLibrary::Status(Manager, FString())
		: FJointScriptResult::Failure(EJointScriptErrorCode::Environment, FString::Printf(TEXT("Failed to load [%s]."), *Row->Linked.Asset));

	SelectedRow = Row;
	if (ListView.IsValid()) ListView->SetSelection(Row, ESelectInfo::Direct);
}

FReply SJointFileLinksTab::CheckAll()
{
	for (const TSharedPtr<FJointFileLinkRow>& Row : Rows) Check(Row);
	return FReply::Handled();
}

UJointManager* SJointFileLinksTab::LoadManager(const TSharedPtr<FJointFileLinkRow>& Row)
{
	if (!Row.IsValid()) return nullptr;

	const FString& Package = Row->Linked.Asset;
	return LoadObject<UJointManager>(nullptr, *(Package + TEXT(".") + FPackageName::GetShortName(Package)));
}

FText SJointFileLinksTab::GetDetailsText() const
{
	if (!SelectedRow.IsValid()) return LOCTEXT("NoSelection", "Select a row, or Check it, to see its state and messages.");

	FString Text = SelectedRow->Linked.Asset + TEXT("\n") + SelectedRow->Linked.File + TEXT("\n") + SelectedRow->Linked.Format.ToString();

	if (SelectedRow->bChecked)
	{
		Text += TEXT("\n\n") + FJointFileLinkUI::Describe(SelectedRow->LastResult, 50);
		const FString Plan = FJointFileLinkUI::DescribePlan(SelectedRow->LastResult.Plan, 50);
		if (!Plan.IsEmpty()) Text += TEXT("\n\n") + Plan;
		if (SelectedRow->LastResult.Dependencies.Num() > 0) Text += TEXT("\n\nDependencies:\n") + FString::Join(SelectedRow->LastResult.Dependencies, TEXT("\n"));
	}

	return FText::FromString(Text);
}

TSharedRef<IJointManagementSubTab> FJointManagementTab_FileLinks::MakeInstance()
{
	return MakeShareable(new FJointManagementTab_FileLinks);
}

void FJointManagementTab_FileLinks::RegisterTabSpawner(const TSharedPtr<FTabManager>& TabManager)
{
	TSharedPtr<FWorkspaceItem> JointEditorGroup = GetParentTabHandler().Pin()->GetActiveGroupFor("JointEditor");

	if (!JointEditorGroup)
	{
		JointEditorGroup = TabManager->AddLocalWorkspaceMenuCategory(LOCTEXT("JointEditorGroupName", "Joint Editor"));
		GetParentTabHandler().Pin()->AddActiveGroup("JointEditor", JointEditorGroup);
	}

	TabManager->RegisterTabSpawner(GetTabId(), FOnSpawnTab::CreateLambda([](const FSpawnTabArgs&)
		{
			return SNew(SDockTab)
				.TabRole(ETabRole::PanelTab)
				.Label(LOCTEXT("TabTitle", "File Links"))
				[
					SNew(SJointFileLinksTab)
				];
		}))
		.SetDisplayName(LOCTEXT("TabTitle", "File Links"))
		.SetTooltipText(LOCTEXT("TabTooltip", "The Joint managers linked to files, their state, and the operations on them."))
		.SetGroup(JointEditorGroup.ToSharedRef())
		.SetIcon(FSlateIcon(FJointEditorStyle::GetUEEditorSlateStyleSetName(), "Icons.Link"));
}

const FName FJointManagementTab_FileLinks::GetTabId()
{
	return "TAB_JointFileLinks";
}

const ETabState::Type FJointManagementTab_FileLinks::GetInitialTabState()
{
	return IJointManagementSubTab::GetInitialTabState();
}

#undef LOCTEXT_NAMESPACE
