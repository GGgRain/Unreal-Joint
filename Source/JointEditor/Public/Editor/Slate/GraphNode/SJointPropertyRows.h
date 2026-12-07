//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "IDetailTreeNode.h"
#include "VoltAnimationManager.h"
#include "SharedType/JointSharedTypes.h"
#include "Widgets/SCompoundWidget.h"

class IPropertyHandle;
class IPropertyRowGenerator;
class SBorder;
class SVerticalBox;
class SJointGraphNodeBase;
class UJointEdGraphNode;
class UJointNodeBase;
struct FPropertyChangedEvent;
class FTransactionObjectEvent;

/**
 * The state of one property row of SJointPropertyRows, shared by its cells (name, value): its editing actions and its color.
 * The color changes on events only (hover, a copy / paste / reset flash), not in every frame.
 */
struct JOINTEDITOR_API FJointPropertyRowState : public TSharedFromThis<FJointPropertyRowState>
{
	TSharedPtr<IPropertyHandle> Handle;

	/** The row's own actions (from a customization), used instead of the default copy and paste when bound. */
	FNodeWidgetActions Actions;

	TArray<TWeakPtr<SBorder>> Cells;

	/** A white layer over each cell, transparent but in a pulse. */
	TArray<TWeakPtr<SWidget>> Flashes;
	TWeakPtr<SWidget> ResetButton;

	void Copy();
	bool CanPaste() const;
	void Paste();
	bool CanReset() const;
	void Reset();

	/** Show the reset button when the value differs from the default (called on a change of the object's properties). */
	void UpdateResetButton();

	void SetHovered(bool bInHovered);

	/** Turn the row white at once, then fade the white out (Volt). */
	void Pulse();

	TSharedRef<SWidget> MakeContextMenu();

private:

	FLinearColor GetRestColor() const;
	void ApplyRestColor();

	int32 HoveredCells = 0;
	TArray<FVoltAnimationTrack> PulseTracks;
};

/**
 * The simple display of a node's properties on its graph node (UJointNodeBase::PropertyDataForSimpleDisplayOnGraphNode), made with
 * a property row generator instead of a details view (UJointEditorSettings::bUsePropertyRowsForSimpleDisplay; experimental, on by default).
 *
 * - Only the rows of the listed properties get widgets: a name and a value widget each, under a header for each category. As in a
 *   details view, the name takes 40% of the width and the value 60% in every row, each clipped to its part.
 *   Their children (struct members, array elements) get widgets when they are expanded.
 * - The editing of a details view row: Shift + right click copies a value and Shift + left click pastes it, a context menu (copy,
 *   paste, reset to default, copy the names), a reset to default button, and a white flash of the row when its value is copied,
 *   pasted or reset (Volt).
 * - The visibility change mode of the Joint editor: the hidden properties have rows too, shown with an eye check box in the mode.
 * - No details view: no tree view, scroll box or per-row tick (the reset-to-default check of every row in every frame). The reset
 *   buttons and the row colors change on events: a change of the object's properties, the mouse, the focus.
 * - The generator doesn't validate its property nodes every tick: the rows are made again when the object's properties change in
 *   structure (array add/remove, an instanced object replaced, undo/redo), the next time the widget is painted.
 * - At low detail (zoomed out) the rows are replaced by an empty box of their last size: nothing is painted.
 * - The rows are made the first time the widget is painted at full detail: a graph opens without making the rows of the nodes off
 *   screen. Until then an empty box of an estimated height stands in. (While it waits zoomed out, the check runs in each paint of
 *   the widget: a level of detail compare.)
 */
class JOINTEDITOR_API SJointPropertyRows : public SCompoundWidget
{
public:

	SLATE_BEGIN_ARGS(SJointPropertyRows) {}
		SLATE_ARGUMENT(TWeakPtr<SJointGraphNodeBase>, OwnerGraphNode)
		SLATE_ARGUMENT(UJointNodeBase*, Object)
		SLATE_ARGUMENT(TArray<FJointGraphNodePropertyData>, PropertyData)
		/** Make the rows when the widget is first painted at full detail (not for a node off screen or zoomed out). */
		SLATE_ARGUMENT_DEFAULT(bool, bDeferUntilShown) { true };
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual ~SJointPropertyRows() override;

	/** The property rows made (top level and expanded children; the hidden ones too), not the category headers. */
	int32 GetRowCount() const { return RowStates.Num(); }

	/** Whether the rows were made (see bDeferUntilShown). */
	bool IsBuilt() const { return Generator.IsValid(); }

	/** The state of the row of the property (top level), for tests. */
	TSharedPtr<FJointPropertyRowState> FindRow(FName PropertyName) const;

private:

	/** Make the generator and the rows. */
	void Build();
	EActiveTimerReturnType HandleFirstShow(double InCurrentTime, float InDeltaTime);

	/** Make the rows of the listed properties from the generator's tree. */
	void Rebuild();

	void AddCategoryHeader(FName Category, const TArray<FName>& Properties);
	void AddRow(const TSharedRef<IDetailTreeNode>& Node, int32 Depth, FName TopLevelProperty);

	/** The top level property rows of the generator, by property name, and the category of each. */
	void CollectTopLevelRows(const TSharedRef<IDetailTreeNode>& Node, FName Category, TMap<FName, TSharedRef<IDetailTreeNode>>& OutRows, TMap<FName, FName>& OutCategories) const;

	FString GetRowKey(const TSharedRef<IDetailTreeNode>& Node) const;
	void ToggleExpansion(FString Key);

	/** The expanded rows and collapsed categories: the editor node's (kept with it), or this widget's without one. */
	TSet<FString>& GetExpansionStates();
	bool IsExpansionSet(const FString& Key);

	/** The Joint editor shows the hidden properties to change their visibility. */
	bool IsInVisibilityChangeMode() const;
	EVisibility GetPropertyVisibility(FName Property) const;

	bool UseLowDetail() const;
	int32 GetSwitcherIndex() const { return !IsBuilt() || UseLowDetail() ? 1 : 0; }
	FOptionalSize GetLowDetailWidth() const;
	FOptionalSize GetLowDetailHeight() const;

	void OnObjectPropertyChanged(UObject* Changed, FPropertyChangedEvent& Event);
	void OnObjectTransacted(UObject* Changed, const FTransactionObjectEvent& Event);
	void RequestRefresh();
	EActiveTimerReturnType HandleRefresh(double InCurrentTime, float InDeltaTime);

private:

	TWeakPtr<SJointGraphNodeBase> OwnerGraphNode;
	TWeakObjectPtr<UJointNodeBase> Object;
	TWeakObjectPtr<UJointEdGraphNode> EdNode;
	TArray<FName> PropertyNames;

	TSharedPtr<IPropertyRowGenerator> Generator;
	TSharedPtr<SVerticalBox> RowBox;
	TSharedPtr<SWidget> FullDetail;

	/** The rows' tree nodes, kept while their widgets live. */
	TArray<TSharedRef<IDetailTreeNode>> ShownNodes;
	TArray<TSharedRef<FJointPropertyRowState>> RowStates;
	TSet<FString> LocalExpansionStates;

	bool bRefreshPending = false;
	FDelegateHandle PropertyChangedHandle;
	FDelegateHandle TransactedHandle;
};
