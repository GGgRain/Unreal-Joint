//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "SJointFileLinksTab.h"

#include "Editor.h"
#include "JointAdvancedWidgets.h"
#include "JointEditorStyle.h"
#include "JointFileLinkUI.h"
#include "JointManager.h"
#include "SJointFileLinkDialog.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor/FileLink/JointFileLinkActions.h"
#include "Editor/FileLink/JointFileRoots.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Framework/Docking/TabManager.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Docking/SDockTab.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSplitter.h"
#include "Widgets/Layout/SWrapBox.h"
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

	const FSlateBrush* GetEditorBrush(const FName Name)
	{
		return FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush(Name);
	}

	FText GetStateText(const FJointFileLinkRow& Row)
	{
		if (!Row.bChecked) return LOCTEXT("NotChecked", "Not checked");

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

	const FSlateBrush* GetStateIcon(const FJointFileLinkRow& Row)
	{
		if (!Row.bChecked) return nullptr;

		switch (Row.LastResult.State)
		{
		case EJointLinkState::InSync: return GetEditorBrush("Icons.SuccessWithColor");
		case EJointLinkState::Drift:
		case EJointLinkState::FormatChanged: return GetEditorBrush("Icons.WarningWithColor");
		default: return GetEditorBrush("Icons.ErrorWithColor");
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

	/** A Joint button with an icon and a label: the header and the actions bar. */
	TSharedRef<SWidget> MakeLabeledButton(const FSlateBrush* Icon, const FText& Label, const FText& ToolTip, FOnClicked OnClicked, const TAttribute<bool>& IsEnabled = true)
	{
		return SNew(SJointOutlineButton)
			.ContentPadding(FJointEditorStyle::Margin_Normal)
			.ToolTipText(ToolTip)
			.IsEnabled(IsEnabled)
			.OnClicked(OnClicked)
			[
				SNew(SHorizontalBox)
				.Visibility(EVisibility::HitTestInvisible)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FJointEditorStyle::Margin_Tiny)
				[
					SNew(SImage)
					.Image(Icon)
					.DesiredSizeOverride(FVector2D(16, 16))
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FJointEditorStyle::Margin_Tiny)
				[
					SNew(STextBlock)
					.Text(Label)
					.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Regular.h4")
				]
			];
	}

	/** A small Joint icon button, as the buttons on the graph nodes: the actions of a row. */
	TSharedRef<SWidget> MakeIconButton(const FSlateBrush* Icon, const FText& ToolTip, FOnClicked OnClicked, const TAttribute<bool>& IsEnabled = true)
	{
		return SNew(SJointOutlineButton)
			.NormalColor(FLinearColor::Transparent)
			.HoverColor(FLinearColor(0.06f, 0.06f, 0.1f, 1))
			.OutlineNormalColor(FLinearColor::Transparent)
			.ContentPadding(FJointEditorStyle::Margin_Tiny)
			.ToolTipText(ToolTip)
			.IsEnabled(IsEnabled)
			.OnClicked(OnClicked)
			[
				SNew(SImage)
				.Image(Icon)
				.DesiredSizeOverride(FVector2D(16, 16))
			];
	}

	/** The name of a root for the filter: Project, {Name}, or Absolute for a path under no root. */
	FText GetRootFilterName(const FString& Root)
	{
		if (Root.IsEmpty()) return LOCTEXT("AllRoots", "All roots");
		if (Root == TEXT("/")) return LOCTEXT("AbsoluteRoot", "Absolute paths");
		if (Root.Equals(FJointFileRoots::ProjectRoot, ESearchCase::IgnoreCase)) return LOCTEXT("ProjectRoot", "Project");
		return FText::FromString(TEXT("{") + Root + TEXT("}"));
	}

	/** The key of the root of a row for the filter: "/" for an absolute path. */
	FString GetRootKey(const FJointLinkedManager& Linked)
	{
		return Linked.Root.IsEmpty() ? FString(TEXT("/")) : Linked.Root;
	}

	/** The tooltip of a plugin action: its tooltip, and which plugin added it. */
	FText GetActionToolTip(const FJointFileLinkAction& Action)
	{
		return FText::Format(LOCTEXT("ActionToolTip", "{0}\n\nAdded by {1}."), Action.ToolTip.IsEmpty() ? Action.Label : Action.ToolTip, FText::FromName(Action.Owner));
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
		SMultiColumnTableRow::Construct(FSuperRowType::FArguments().Padding(FJointEditorStyle::Margin_Tiny), OwnerTable);
	}

	virtual TSharedRef<SWidget> GenerateWidgetForColumn(const FName& ColumnName) override
	{
		using namespace JointFileLinksTabHelpers;

		const FJointLinkedManager& Linked = Row->Linked;

		if (ColumnName == JointFileLinksTabColumns::Asset)
		{
			return MakeCell(SNew(STextBlock)
				.Text(FText::FromString(FPackageName::GetShortName(Linked.Asset)))
				.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Regular.h4")
				.ToolTipText(FText::FromString(Linked.Asset)));
		}

		if (ColumnName == JointFileLinksTabColumns::File)
		{
			//The path as the link stores it, with its root as a tag; the tooltip is the file on this machine, or why it can't be found.
			const FText ToolTip = FText::FromString(Linked.File.IsEmpty() ? FJointFileRoots::DescribeUnresolved(Linked.StoredFile) : Linked.File);
			const FString Stored = Linked.StoredFile.IsEmpty() ? ToProjectRelative(Linked.File) : Linked.StoredFile;

			FString Root;
			FString Rest;
			if (!FJointFileRoots::SplitStoredPath(Stored, Root, Rest))
			{
				return MakeCell(SNew(STextBlock).Text(FText::FromString(Stored)).ToolTipText(ToolTip));
			}

			const bool bResolved = Linked.RootState == EJointFileRootState::Ok;
			return MakeCell(SNew(SHorizontalBox)
				.ToolTipText(ToolTip)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(0, 0, 4, 0)
				[
					SNew(SBorder)
					.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Border.Round"))
					.BorderBackgroundColor(bResolved ? FLinearColor(0.08f, 0.12f, 0.2f) : FLinearColor(0.3f, 0.08f, 0.05f))
					.Padding(FMargin(6, 1))
					[
						SNew(STextBlock)
						.Text(FText::FromString(Root))
						.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Black.h5")
					]
				]
				+ SHorizontalBox::Slot()
				.FillWidth(1)
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(Rest))
					.ColorAndOpacity(bResolved ? FSlateColor::UseForeground() : FSlateColor::UseSubduedForeground())
				]);
		}

		if (ColumnName == JointFileLinksTabColumns::Format)
		{
			UClass* FormatClass = Linked.Format.Get();
			return MakeCell(SNew(STextBlock)
				.Text(FormatClass ? FJointFileLinkUI::GetFormatName(FormatClass) : FText::FromString(Linked.Format.GetAssetName()))
				.ToolTipText(FText::FromString(Linked.Format.ToString())));
		}

		if (ColumnName == JointFileLinksTabColumns::State && Linked.RootState != EJointFileRootState::Ok)
		{
			//The root can't be used on this machine: the file is never read or written, until the root is fixed here.
			const FString Root = Linked.Root;
			return MakeCell(SNew(SHorizontalBox)
				.ToolTipText(FText::FromString(FJointFileRoots::DescribeUnresolved(Linked.StoredFile)))
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(0, 0, 4, 0)
				[
					SNew(SImage)
					.Image(GetEditorBrush("Icons.WarningWithColor"))
					.DesiredSizeOverride(FVector2D(14, 14))
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(0, 0, 4, 0)
				[
					SNew(STextBlock)
					.Text(FJointFileLinkUI::GetRootStateText(Linked.RootState))
					.ColorAndOpacity(FLinearColor(1.f, 0.75f, 0.2f))
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					MakeIconButton(GetEditorBrush("Icons.FolderOpen"),
						Linked.RootState == EJointFileRootState::Unknown
							? LOCTEXT("DeclareRootTooltip", "Declare Root...: add the root to the project settings with a folder of this machine.")
							: LOCTEXT("SetRootFolderTooltip", "Set Folder...: where the root is on this machine (editor preferences)."),
						FOnClicked::CreateLambda([Root]() { FJointFileLinkUI::FixRoot(Root); return FReply::Handled(); }))
				]);
		}

		if (ColumnName == JointFileLinksTabColumns::State)
		{
			const TSharedPtr<FJointFileLinkRow> RowPtr = Row;
			return MakeCell(SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(0, 0, 4, 0)
				[
					SNew(SImage)
					.Image_Lambda([RowPtr]() { return GetStateIcon(*RowPtr); })
					.Visibility_Lambda([RowPtr]() { return RowPtr->bChecked ? EVisibility::Visible : EVisibility::Collapsed; })
					.DesiredSizeOverride(FVector2D(14, 14))
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text_Lambda([RowPtr]() { return GetStateText(*RowPtr); })
					.ColorAndOpacity_Lambda([RowPtr]() { return GetStateColor(*RowPtr); })
				]);
		}

		return MakeActions();
	}

private:

	static TSharedRef<SWidget> MakeCell(const TSharedRef<SWidget>& Content)
	{
		return SNew(SBox).VAlign(VAlign_Center).Padding(FJointEditorStyle::Margin_Tiny)[Content];
	}

	/** A button that loads the Joint manager of the row, runs the action and checks the row again. */
	TSharedRef<SWidget> MakeButton(const FSlateBrush* Icon, const FText& ToolTip, TFunction<void(UJointManager*)> Action)
	{
		const TSharedPtr<FJointFileLinkRow> RowPtr = Row;
		const TWeakPtr<SJointFileLinksTab> WeakTab = Tab;

		return JointFileLinksTabHelpers::MakeIconButton(Icon, ToolTip, FOnClicked::CreateLambda([RowPtr, WeakTab, Action]()
		{
			UJointManager* Manager = SJointFileLinksTab::LoadManager(RowPtr);
			if (!Manager) return FReply::Handled();

			Action(Manager);

			//The operation may have changed the state: check the row again.
			if (const TSharedPtr<SJointFileLinksTab> PinnedTab = WeakTab.Pin()) PinnedTab->Check(RowPtr);
			return FReply::Handled();
		}));
	}

	TSharedRef<SWidget> MakeActions()
	{
		using namespace JointFileLinksTabHelpers;

		const TSharedPtr<FJointFileLinkRow> RowPtr = Row;

		const TSharedRef<SHorizontalBox> ButtonsBox = SNew(SHorizontalBox);

		const auto Add = [&ButtonsBox](const TSharedRef<SWidget>& Widget)
		{
			ButtonsBox->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(1, 0)[Widget];
		};

		Add(MakeButton(GetEditorBrush("Icons.Refresh"), LOCTEXT("CheckTooltip", "Check: compare the Joint manager with its file (Status). Loads the Joint manager."), [](UJointManager*) {}));
		Add(MakeButton(GetEditorBrush("Icons.Import"), LOCTEXT("ApplyTooltip", "Apply...: apply the file to the Joint manager after a dry run that shows what changes. Not saved."),
			[](UJointManager* Manager) { FJointFileLinkUI::ApplyWithPreview(Manager); }));
		Add(MakeButton(GetEditorBrush("Icons.Export"), LOCTEXT("ExportTooltip", "Export: write the Joint manager to its file, when the link can be written."),
			[](UJointManager* Manager) { FJointFileLinkUI::ExportLinkedFile(Manager); }));
		Add(MakeButton(GetEditorBrush("Icons.Link"), LOCTEXT("RelinkTooltip", "Link...: link the Joint manager to another file or format."),
			[](UJointManager* Manager) { SJointFileLinkDialog::Open(SJointFileLinkDialog::EMode::Link, Manager); }));
		Add(MakeButton(GetEditorBrush("Icons.Unlink"), LOCTEXT("UnlinkTooltip", "Unlink: remove the link and save the Joint manager. The file is kept."),
			[](UJointManager* Manager) { FJointFileLinkUI::Unlink(Manager); }));

		Add(MakeIconButton(GetEditorBrush("Icons.Edit"), LOCTEXT("OpenTooltip", "Open the file."), FOnClicked::CreateLambda([RowPtr]()
		{
			FJointFileLinkUI::OpenFile(RowPtr->Linked.StoredFile.IsEmpty() ? RowPtr->Linked.File : RowPtr->Linked.StoredFile);
			return FReply::Handled();
		})));

		Add(MakeIconButton(GetEditorBrush("Icons.BrowseContent"), LOCTEXT("BrowseTooltip", "Find the Joint manager in the Content Browser."), FOnClicked::CreateLambda([RowPtr]()
		{
			const FAssetData AssetData = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get()
				.GetAssetByObjectPath(FSoftObjectPath(RowPtr->Linked.Asset + TEXT(".") + FPackageName::GetShortName(RowPtr->Linked.Asset)));
			if (GEditor && AssetData.IsValid()) GEditor->SyncBrowserToObjects(TArray<FAssetData>{AssetData});
			return FReply::Handled();
		})));

		//The actions of plugins for the links of this format, after a separator.
		FJointFileLinkActionContext FilterContext;
		FilterContext.Link.File = RowPtr->Linked.StoredFile;
		FilterContext.Link.Format = RowPtr->Linked.Format;

		const TArray<FJointFileLinkAction> PluginActions = FJointFileLinkActions::GetActions(EJointFileLinkActionPlace::LinkedManager, FilterContext);

		if (PluginActions.Num() > 0)
		{
			ButtonsBox->AddSlot().AutoWidth().VAlign(VAlign_Fill).Padding(4, 2)
			[
				SNew(SBox).WidthOverride(1)[SNew(SImage).Image(FAppStyle::GetBrush("WhiteBrush")).ColorAndOpacity(FLinearColor(1, 1, 1, 0.15f))]
			];

			for (const FJointFileLinkAction& Action : PluginActions)
			{
				const FSlateBrush* Icon = Action.Icon.IsSet() ? Action.Icon.GetIcon() : GetEditorBrush("Icons.Plus");
				Add(MakeButton(Icon, GetActionToolTip(Action), [Action](UJointManager* Manager)
				{
					FJointFileLinkActionContext Context;
					Context.Manager = Manager;
					Context.Link = UJointScriptingLibrary::GetLink(Manager);
					FJointFileLinkActions::Execute(Action, Context);
				}));
			}
		}

		return ButtonsBox;
	}

private:

	TSharedPtr<FJointFileLinkRow> Row;
	TWeakPtr<SJointFileLinksTab> Tab;
};

void SJointFileLinksTab::Construct(const FArguments& InArgs)
{
	using namespace JointFileLinksTabHelpers;

	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	AssetAddedHandle = AssetRegistry.OnAssetAdded().AddSP(this, &SJointFileLinksTab::OnAssetChanged);
	AssetRemovedHandle = AssetRegistry.OnAssetRemoved().AddSP(this, &SJointFileLinksTab::OnAssetChanged);
	AssetUpdatedHandle = AssetRegistry.OnAssetUpdated().AddSP(this, &SJointFileLinksTab::OnAssetChanged);
	AssetRenamedHandle = AssetRegistry.OnAssetRenamed().AddSP(this, &SJointFileLinksTab::OnAssetRenamed);
	ActionsChangedHandle = FJointFileLinkActions::OnActionsChanged().AddSP(this, &SJointFileLinksTab::OnActionsChanged);
	//A root that gets a folder (or loses it) changes where the links point: list them again.
	RootsChangedHandle = FJointFileRoots::OnRootsChanged().AddSP(this, &SJointFileLinksTab::RequestRefresh);

	RootFilter = MakeShared<FString>();
	RootFilterOptions.Add(RootFilter);

	ChildSlot
	[
		SNew(SBorder)
		.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Image.GraphBackground"))
		.BorderBackgroundColor(FJointEditorStyle::Color_Node_TabBackground)
		.Padding(FJointEditorStyle::Margin_Normal)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FJointEditorStyle::Margin_Normal)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1)
				.VAlign(VAlign_Center)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot()
					.AutoHeight()
					[
						SNew(STextBlock)
						.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Regular.h2")
						.Text(LOCTEXT("Title", "File Links"))
					]
					+ SVerticalBox::Slot()
					.AutoHeight()
					.Padding(0, 4, 0, 0)
					[
						SNew(STextBlock)
						.Text(LOCTEXT("Explanation", "Joint managers linked to files. The editor applies a changed file to its Joint manager, and writes a saved Joint manager to its file when the link can be written."))
						.ColorAndOpacity(FSlateColor::UseSubduedForeground())
						.AutoWrapText(true)
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FJointEditorStyle::Margin_Normal)
				[
					//Show the links under one root.
					SAssignNew(RootFilterCombo, SComboBox<TSharedPtr<FString>>)
					.OptionsSource(&RootFilterOptions)
					.InitiallySelectedItem(RootFilter)
					.ToolTipText(LOCTEXT("RootFilterTooltip", "Show the links under one root."))
					.OnGenerateWidget_Lambda([](const TSharedPtr<FString>& Item) { return SNew(STextBlock).Text(GetRootFilterName(*Item)); })
					.OnSelectionChanged_Lambda([this](const TSharedPtr<FString>& Item, ESelectInfo::Type)
					{
						if (!Item.IsValid() || Item == RootFilter) return;
						RootFilter = Item;
						ApplyRootFilter();
					})
					[
						SNew(STextBlock).Text_Lambda([this]() { return GetRootFilterName(RootFilter.IsValid() ? *RootFilter : FString()); })
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FJointEditorStyle::Margin_Normal)
				[
					MakeLabeledButton(GetEditorBrush("Icons.FolderOpen"), LOCTEXT("FileRoots", "File Roots..."),
						LOCTEXT("FileRootsTooltip", "The folders outside the project that links point into, and where they are on this machine."),
						FOnClicked::CreateLambda([]() { FJointFileLinkUI::OpenRootsPanel(); return FReply::Handled(); }))
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FJointEditorStyle::Margin_Normal)
				[
					MakeLabeledButton(GetEditorBrush("Icons.Refresh"), LOCTEXT("CheckAll", "Check All"),
						LOCTEXT("CheckAllTooltip", "Compare every Joint manager with its file. Loads the Joint managers."),
						FOnClicked::CreateSP(this, &SJointFileLinksTab::CheckAll))
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FJointEditorStyle::Margin_Normal)
				[
					MakeLabeledButton(GetEditorBrush("Icons.Search"), LOCTEXT("Refresh", "Refresh"),
						LOCTEXT("RefreshTooltip", "List the linked Joint managers again from the asset registry."),
						FOnClicked::CreateLambda([this]() { Refresh(); return FReply::Handled(); }))
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FJointEditorStyle::Margin_Normal)
			[
				//The actions of Joint and of the plugins (FJointFileLinkActions, FileLinksTab), one group per owner.
				SAssignNew(ActionsBar, SWrapBox)
				.UseAllottedSize(true)
				.InnerSlotPadding(FVector2D(4, 4))
			]
			+ SVerticalBox::Slot()
			.FillHeight(1)
			.Padding(FJointEditorStyle::Margin_Normal)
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
						+ SHeaderRow::Column(JointFileLinksTabColumns::State).DefaultLabel(LOCTEXT("StateColumn", "State")).FillWidth(0.12f)
						+ SHeaderRow::Column(JointFileLinksTabColumns::Actions).DefaultLabel(LOCTEXT("ActionsColumn", "Actions")).FixedWidth(260)
					)
				]
				+ SSplitter::Slot().Value(0.3f)
				[
					SNew(SBorder)
					.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Border.Round"))
					.BorderBackgroundColor(FLinearColor(0.015f, 0.015f, 0.015f))
					.Padding(FJointEditorStyle::Margin_Normal)
					[
						SNew(SScrollBox)
						+ SScrollBox::Slot().Padding(FJointEditorStyle::Margin_Normal)
						[
							SNew(STextBlock).Text(this, &SJointFileLinksTab::GetDetailsText).AutoWrapText(true)
						]
					]
				]
			]
		]
	];

	RebuildActionsBar();
	Refresh();
}

SJointFileLinksTab::~SJointFileLinksTab()
{
	FJointFileLinkActions::OnActionsChanged().Remove(ActionsChangedHandle);
	FJointFileRoots::OnRootsChanged().Remove(RootsChangedHandle);

	if (FAssetRegistryModule* Module = FModuleManager::GetModulePtr<FAssetRegistryModule>("AssetRegistry"))
	{
		IAssetRegistry& AssetRegistry = Module->Get();
		AssetRegistry.OnAssetAdded().Remove(AssetAddedHandle);
		AssetRegistry.OnAssetRemoved().Remove(AssetRemovedHandle);
		AssetRegistry.OnAssetUpdated().Remove(AssetUpdatedHandle);
		AssetRegistry.OnAssetRenamed().Remove(AssetRenamedHandle);
	}
}

void SJointFileLinksTab::OnActionsChanged()
{
	RebuildActionsBar();
	if (ListView.IsValid()) ListView->RebuildList();
}

void SJointFileLinksTab::RebuildActionsBar()
{
	using namespace JointFileLinksTabHelpers;

	if (!ActionsBar.IsValid()) return;
	ActionsBar->ClearChildren();

	FJointFileLinkActionContext Context;
	Context.PackagePath = TEXT("/Game");

	FName CurrentOwner;
	for (const FJointFileLinkAction& Action : FJointFileLinkActions::GetActions(EJointFileLinkActionPlace::FileLinksTab, Context))
	{
		//A caption at the start of the group of each owner.
		if (Action.Owner != CurrentOwner)
		{
			CurrentOwner = Action.Owner;

			ActionsBar->AddSlot()
			.VAlign(VAlign_Center)
			.Padding(CurrentOwner == FJointFileLinkActions::JointOwner ? FMargin(0, 0, 4, 0) : FMargin(12, 0, 4, 0))
			[
				SNew(STextBlock)
				.Text(FText::FromName(CurrentOwner))
				.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Black.h5")
				.ColorAndOpacity(FSlateColor::UseSubduedForeground())
			];
		}

		ActionsBar->AddSlot()
		.VAlign(VAlign_Center)
		[
			MakeLabeledButton(
				Action.Icon.IsSet() ? Action.Icon.GetIcon() : GetEditorBrush("Icons.Plus"),
				Action.Label,
				Action.Owner == FJointFileLinkActions::JointOwner ? Action.ToolTip : GetActionToolTip(Action),
				FOnClicked::CreateLambda([Action, Context]() { FJointFileLinkActions::Execute(Action, Context); return FReply::Handled(); }),
				TAttribute<bool>::CreateLambda([Action, Context]() { return FJointFileLinkActions::CanExecute(Action, Context); }))
		];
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

	//A row keeps its result while its link is the same, and resolves the same.
	for (TSharedPtr<FJointFileLinkRow>& NewRow : NewRows)
	{
		const TSharedPtr<FJointFileLinkRow>* Old = AllRows.FindByPredicate([&NewRow](const TSharedPtr<FJointFileLinkRow>& Row)
		{
			return Row->Linked.Asset == NewRow->Linked.Asset && Row->Linked.File == NewRow->Linked.File && Row->Linked.StoredFile == NewRow->Linked.StoredFile
				&& Row->Linked.RootState == NewRow->Linked.RootState && Row->Linked.Format == NewRow->Linked.Format;
		});

		if (Old) NewRow = *Old;
	}

	AllRows = MoveTemp(NewRows);
	ApplyRootFilter();
}

void SJointFileLinksTab::ApplyRootFilter()
{
	using namespace JointFileLinksTabHelpers;

	//The choices: every root, then the roots the links use, in the order of their first link.
	TArray<FString> UsedRoots;
	for (const TSharedPtr<FJointFileLinkRow>& Row : AllRows) UsedRoots.AddUnique(GetRootKey(Row->Linked));
	UsedRoots.Sort([](const FString& A, const FString& B)
	{
		//Project first, absolute paths last.
		const auto Rank = [](const FString& Root) { return Root.Equals(FJointFileRoots::ProjectRoot, ESearchCase::IgnoreCase) ? 0 : Root == TEXT("/") ? 2 : 1; };
		return Rank(A) != Rank(B) ? Rank(A) < Rank(B) : A < B;
	});

	const FString Selected = RootFilter.IsValid() ? *RootFilter : FString();
	if (!Selected.IsEmpty() && !UsedRoots.Contains(Selected)) UsedRoots.Add(Selected);

	RootFilterOptions.Reset();
	RootFilterOptions.Add(MakeShared<FString>());
	RootFilter = RootFilterOptions[0];
	for (const FString& Root : UsedRoots)
	{
		RootFilterOptions.Add(MakeShared<FString>(Root));
		if (Root == Selected) RootFilter = RootFilterOptions.Last();
	}

	if (RootFilterCombo.IsValid())
	{
		RootFilterCombo->RefreshOptions();
		RootFilterCombo->SetSelectedItem(RootFilter);
	}

	Rows.Reset();
	for (const TSharedPtr<FJointFileLinkRow>& Row : AllRows)
	{
		if (Selected.IsEmpty() || GetRootKey(Row->Linked) == Selected) Rows.Add(Row);
	}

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
