//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Editor/Management/JointManagement.h"
#include "Editor/Script/JointScriptingTypes.h"
#include "Widgets/SCompoundWidget.h"
#include "Widgets/Input/SComboBox.h"
#include "Widgets/Views/SListView.h"

class SWrapBox;
class UJointManager;
struct FAssetData;

/**
 * A row of the File Links tab: a linked Joint manager from the asset registry, and the result of its last check.
 */
struct FJointFileLinkRow
{
	FJointLinkedManager Linked;

	/** Status was run for the row. */
	bool bChecked = false;
	FJointScriptResult LastResult;
};

/**
 * The File Links tab of the Joint Management window: every saved Joint manager linked to a file, with its format,
 * and the operations on it: Check (Status), Apply (with a dry run preview), Export, Unlink, Open, and Import of a new file.
 * The list comes from the asset registry and loads no asset; Check and the operations load the Joint manager of their row.
 * The actions bar and the rows also show the actions that plugins register with FJointFileLinkActions (ex, JointDSL: "New Joint DSL File..."),
 * grouped by the plugin that registered them.
 */
class SJointFileLinksTab : public SCompoundWidget
{
public:

	SLATE_BEGIN_ARGS(SJointFileLinksTab) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual ~SJointFileLinksTab() override;

	/** The rows of the linked Joint managers, from the asset registry, without loading them. */
	static TArray<TSharedPtr<FJointFileLinkRow>> GatherRows();

private:

	TSharedRef<ITableRow> OnGenerateRow(TSharedPtr<FJointFileLinkRow> Row, const TSharedRef<STableViewBase>& OwnerTable);
	void OnSelectionChanged(TSharedPtr<FJointFileLinkRow> Row, ESelectInfo::Type SelectInfo);

	/** Rebuild the rows, keeping the results of the rows that are still there. */
	void Refresh();

	/** The rows shown: every row, or those under the root of the filter. Also rebuilds the choices of the filter. */
	void ApplyRootFilter();

	/** Refresh on the next tick: asset registry events come in bursts. */
	void RequestRefresh();
	void OnAssetChanged(const FAssetData& AssetData);
	void OnAssetRenamed(const FAssetData& AssetData, const FString& OldObjectPath);

	void Check(const TSharedPtr<FJointFileLinkRow>& Row);
	FReply CheckAll();

	static UJointManager* LoadManager(const TSharedPtr<FJointFileLinkRow>& Row);

	FText GetDetailsText() const;

	/** Rebuild the actions bar and the rows from the registered actions. */
	void OnActionsChanged();
	void RebuildActionsBar();

private:

	/** Every linked Joint manager; Rows holds those the root filter shows. */
	TArray<TSharedPtr<FJointFileLinkRow>> AllRows;
	TArray<TSharedPtr<FJointFileLinkRow>> Rows;

	/** The roots that the links use, for the filter. An empty string is every root. */
	TArray<TSharedPtr<FString>> RootFilterOptions;
	TSharedPtr<FString> RootFilter;
	TSharedPtr<SComboBox<TSharedPtr<FString>>> RootFilterCombo;

	TSharedPtr<SListView<TSharedPtr<FJointFileLinkRow>>> ListView;
	TSharedPtr<FJointFileLinkRow> SelectedRow;
	TSharedPtr<SWrapBox> ActionsBar;

	bool bRefreshRequested = false;
	FDelegateHandle AssetAddedHandle;
	FDelegateHandle AssetRemovedHandle;
	FDelegateHandle AssetUpdatedHandle;
	FDelegateHandle AssetRenamedHandle;
	FDelegateHandle ActionsChangedHandle;
	FDelegateHandle RootsChangedHandle;

	friend class SJointFileLinkTableRow;
};

/**
 * The sub tab of the Joint Management window that holds the File Roots panel (the roots of the project, and their folders on this machine).
 * Implemented in JointFileRootUI.cpp.
 */
class FJointManagementTab_FileRoots : public IJointManagementSubTab
{
public:

	static const FName TabId;

	static TSharedRef<IJointManagementSubTab> MakeInstance();

	virtual void RegisterTabSpawner(const TSharedPtr<FTabManager>& TabManager) override;
	virtual const FName GetTabId() override;
};

/**
 * The sub tab of the Joint Management window that holds SJointFileLinksTab.
 */
class FJointManagementTab_FileLinks : public IJointManagementSubTab
{
public:

	static TSharedRef<IJointManagementSubTab> MakeInstance();

	virtual void RegisterTabSpawner(const TSharedPtr<FTabManager>& TabManager) override;
	virtual const FName GetTabId() override;
	virtual const ETabState::Type GetInitialTabState() override;
};
