//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "IDetailTreeNode.h"
#include "VoltAnimationManager.h"
#include "SharedType/JointSharedTypes.h"
#include "Widgets/SCompoundWidget.h"

enum class EJointSimpleDisplayStyle : uint8;
class IPropertyHandle;
class IPropertyRowGenerator;
class SBorder;
class SBox;
class SImage;
class SVerticalBox;
class SJointGraphNodeBase;
class SJointGraphPanel;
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

	/** The top level property the row belongs to, and whether the row is that property's own row (not a child). */
	FName TopLevelProperty;
	bool bTopLevel = false;

	/** Whether the row is in the tray of the summary display (not on the node). */
	bool bInTray = false;

	TArray<TWeakPtr<SBorder>> Cells;

	/** A white layer over each cell, transparent but in a pulse. */
	TArray<TWeakPtr<SWidget>> Flashes;
	TWeakPtr<SWidget> ResetButton;

	/** The pin toggle of a top level row in the tray, and its image. */
	TWeakPtr<SWidget> PinButton;
	TWeakPtr<SImage> PinImage;
	bool bPinned = false;

	/** The reset and the pin on the Tree style: over the end of the name, while the row is hovered. */
	TWeakPtr<SWidget> HoverActions;

	void Copy();
	bool CanPaste() const;
	void Paste();
	bool CanReset() const;
	void Reset();

	/** Show the reset button when the value differs from the default (called on a change of the object's properties). */
	void UpdateResetButton();

	/** The pin image and its opacity: pinned, or not (brighter while the row is hovered). */
	void UpdatePinButton(bool bAnimate);

	void SetHovered(bool bInHovered);

	/** Turn the row white at once, then fade the white out (Volt). */
	void Pulse();

	TSharedRef<SWidget> MakeContextMenu();

private:

	FLinearColor GetRestColor() const;
	void ApplyRestColor();

	int32 HoveredCells = 0;
	TArray<FVoltAnimationTrack> PulseTracks;
	TArray<FVoltAnimationTrack> HoverTracks;
	FVoltAnimationTrack PinTrack;
};

/**
 * The simple display of a node's properties on its graph node (UJointNodeBase::PropertyDataForSimpleDisplayOnGraphNode), made with
 * a property row generator instead of a details view (UJointEditorSettings::bUsePropertyRowsForSimpleDisplay; experimental, on by default).
 *
 * Two styles (UJointEditorSettings::SimpleDisplayStyle):
 * - Rows: every listed property is a row (a name and a value widget) under a header for its category. As in a details view, the name
 *   takes 35% of the width and the value the rest in every row, each clipped to its part. Children (struct members, array elements)
 *   get widgets when they are expanded.
 * - Summary (default): the node shows the pinned properties as compact rows (the name, the value and its buttons at their own widths,
 *   so the node is as wide as they need), and the others that differ from their default as chips: the name and the property's own
 *   value widget (its customization's), editable in place. Hovering the node opens a tray under it with the rows of every property, each with a pin toggle; a chip opens the
 *   tray and flashes its property's row; the tray stays open while the node is the only one selected, and closes at once when a drag
 *   starts (a node, a fragment, a pan, a marquee). The tray floats over the graph, centered under the node: SJointGraphPanel paints it
 *   after every node and wire, and the graph doesn't move. While it is shown, the node's part isn't made again for value changes (a
 *   chip coming or going would move the tray under the mouse); it is once the tray closes. A property is pinned by the node class
 *   (FJointGraphNodePropertyData::bAlwaysShowOnNode) or on the node (UJointEdGraphNode::SimpleDisplayPinOverrides).
 *
 * Common to both:
 * - The editing of a details view row: Shift + right click copies a value and Shift + left click pastes it, a context menu (copy,
 *   paste, reset to default, copy the names), a reset to default button, and a white flash of the row when its value is copied,
 *   pasted or reset (Volt).
 * - Motion (Volt, alpha based): a row's hover color (0.22 s in, 0.3 s out, expo out), the expanders and category arrows turning
 *   (0.35 s, expo out), the tray sliding down from under the node (0.4 s, expo out) and back up 0.25 s after the mouse leaves (0.2 s,
 *   expo in; on the right of a Tree node, twice as fast: 0.125 s after, in 0.1 s), a chip brightening under the mouse (0.22 s in, 0.3 s out), pins growing under it (0.4 s, circular out).
 * - No details view: no tree view, scroll box or per-row tick (the reset-to-default check of every row in every frame). The reset
 *   buttons, chips and row colors change on events: a change of the object's properties, the mouse, the selection.
 * - The generator doesn't validate its property nodes every tick: the rows are made again when the object's properties change in
 *   structure (array add/remove, an instanced object replaced, undo/redo), the next time the widget is painted. In the summary, a
 *   value set (not an interactive drag) makes the node's part again; the tray's rows stay (they may be in use).
 * - At low detail (zoomed out) the node's part is replaced by an empty box of its last size, nothing is painted, and the tray doesn't open.
 * - The rows are made the first time the widget is painted at full detail: a graph opens without making the rows of the nodes off
 *   screen. Until then an empty box of an estimated height stands in. (While it waits zoomed out, the check runs in each paint of
 *   the widget: a level of detail compare.) The tray's rows are made when it first opens.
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
		/** The style to use instead of the editor setting's (tests). */
		SLATE_ARGUMENT(TOptional<EJointSimpleDisplayStyle>, Style)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual ~SJointPropertyRows() override;

	/** The property rows made (on the node and in the tray; top level and expanded children; the hidden ones too), not the category headers. */
	int32 GetRowCount() const { return BodyRows.Num() + TrayRows.Num(); }

	/** The top level property rows on the node: every visible one in the Rows style, the pinned ones in the summary. */
	int32 GetNodeRowCount() const;

	/** The chips on the node (summary). */
	int32 GetChipCount() const { return ChipCount; }

	/** Whether the rows were made (see bDeferUntilShown). */
	bool IsBuilt() const { return Generator.IsValid(); }

	/** The state of the row of the property (top level; on the node first, then in the tray), for tests. */
	TSharedPtr<FJointPropertyRowState> FindRow(FName PropertyName) const;

	/** Whether the summary style shows (not the Rows style). */
	bool IsSummary() const;

	/**
	 * Whether the rows show as the Tree visual style has them (with the summary style, on a node of the Tree style): the pinned properties
	 * and the ones that differ from their default as rows, and a button that shows the others in place. The tray opens on the right of the graph node.
	 */
	bool IsTree() const;

	/** Whether the node has a tray (the summary style, on either node style). */
	bool HasTray() const { return IsSummary() || IsTree(); }

	/** Whether the tray opens on the right of the graph node, and slides out from its side (Tree), and not under the node. */
	bool OpensTrayOnRight() const { return bTreeNode; }

	//The pins of the summary.

	bool IsPinned(FName Property) const;

	/** Pin or unpin the property on this node (UJointEdGraphNode::SimpleDisplayPinOverrides). */
	void SetPinned(FName Property, bool bPinned);

	//The tray of the summary. SJointGraphPanel tells it the mouse and the selection, and paints it while it is shown.

	/** Open the tray (as a chip does), and flash the row of the property, if one is given. */
	void OpenTray(FName FocusProperty = NAME_None);

	/** The mouse is over the node, and no node with property rows inside it (a fragment) is. */
	void SetNodeHovered(bool bHovered);

	/** The mouse is over the tray. */
	void SetTrayHovered(bool bHovered);

	/** The node is the only one selected. */
	void SetSelectedAlone(bool bSelected);

	/** Open or close the tray as the mouse, the selection and the panel (a drag) say now. */
	void RefreshTray();

	/** Close the tray at once (no delay), as a drag starts. */
	void CloseTrayNow();

	/** Whether the tray is shown (opening, open or closing). */
	bool IsTrayShown() const { return bTrayShown; }

	/** The tray's widget (made when it first opens). */
	TSharedPtr<SWidget> GetTrayWidget() const;

	/**
	 * Where the tray goes: the middle of its top, under the node (its top left, on the right of the node: see OpensTrayOnRight), in the panel's local space (as the panel places its nodes: their
	 * graph position, the view offset and the zoom), and its least width in the node's units (the node's; wider when its rows need it).
	 * False when the node hasn't been painted yet.
	 */
	bool GetTrayPlacement(const SJointGraphPanel& Panel, FVector2D& OutPosition, float& OutWidth) const;

	/** Make the rows again, the next time the widget is painted (a change of the style). */
	void RequestRefresh();

private:

	/** Make the generator and the rows. */
	void Build();

	/**
	 * A generator of the object's rows. The tray has its own: a customization makes some widgets once (a node pointer's picker, any
	 * custom row), and a widget has one parent, so the node's rows and the tray's can't share them.
	 */
	TSharedRef<IPropertyRowGenerator> MakeGenerator();

	/** The tray's generator refreshed its rows (a change in structure): the tray's rows again. */
	void OnTrayRowsRefreshed();
	EActiveTimerReturnType HandleFirstShow(double InCurrentTime, float InDeltaTime);

	/** Make the rows of the listed properties from the generators' trees: the node's part, and the tray's if it was made. */
	void Rebuild();

	/** The node's part, from the generator's tree. */
	void RebuildBodyRows();

	/** The rows of the Tree style (see IsTree). */
	void AddTreeRows(const TArray<FName>& CategoryOrder, const TMap<FName, TArray<FName>>& CategoryProperties);

	/** The node's part: every row (Rows style), or the pinned rows and the chips (summary). */
	void RebuildBody();

	/** The tray's rows (summary). */
	void RebuildTray();

	void AddCategoryHeader(const TSharedRef<SVerticalBox>& Box, FName Category, const TArray<FName>& Properties);
	/** A category of the tray: a label that folds it. */
	void AddTrayCategoryLabel(FName Category, bool bCollapsed);

	/**
	 * A property row and, if expanded, its children's. Compact (the summary's rows on the node): the name, the value and its buttons
	 * at their own widths, the expander last; otherwise the name and the value in columns at a fixed ratio, the expander first.
	 */
	void AddRow(const TSharedRef<SVerticalBox>& Box, const TSharedRef<IDetailTreeNode>& Node, int32 Depth, FName TopLevelProperty, bool bInTray, bool bCompact = false);
	TSharedRef<SWidget> MakeChip(FName Property, const TSharedRef<IDetailTreeNode>& Node);

	/** A node pointer's picker (FJointNodePointer: its customization's whole row of the Node member), or nothing for another property. */
	TSharedPtr<SWidget> MakeNodePointerPicker(const TSharedRef<IDetailTreeNode>& Node, const TArray<TSharedRef<IDetailTreeNode>>& Children, bool bInTray);
	/** The name of a row of the Tree style, with its buttons over its end (see FJointPropertyRowState::HoverActions). */
	TSharedRef<SWidget> MakeTreeNameCell(const TSharedRef<FJointPropertyRowState>& Row, const TSharedRef<SWidget>& Name, const TSharedRef<SWidget>& Buttons) const;
	/** An asset's picker a line high, with no thumbnail (Tree style), or nothing for another property. */
	TSharedPtr<SWidget> MakeAssetPicker(const TSharedPtr<IPropertyHandle>& Handle) const;
	TSharedRef<SWidget> MakeTray();

	/** An arrow that turns (0 down, -90 right) from where it was when its key was toggled last. */
	TSharedRef<SWidget> MakeArrow(const FString& Key, bool bExpanded);

	/** The top level property rows of the generator, by property name, and the category of each. */
	void CollectTopLevelRows(const TSharedRef<IDetailTreeNode>& Node, FName Category, TMap<FName, TSharedRef<IDetailTreeNode>>& OutRows, TMap<FName, FName>& OutCategories) const;

	/** The listed properties that have a row, grouped by category, in the order of the property data. */
	void GetCategorizedProperties(TArray<FName>& OutCategoryOrder, TMap<FName, TArray<FName>>& OutCategoryProperties) const;

	FString GetRowKey(const TSharedRef<IDetailTreeNode>& Node) const;
	void ToggleExpansion(FString Key);

	/** The expanded rows and collapsed categories: the editor node's (kept with it), or this widget's without one. */
	TSet<FString>& GetExpansionStates();
	bool IsExpansionSet(const FString& Key);

	bool UseLowDetail() const;
	int32 GetSwitcherIndex() const { return !IsBuilt() || UseLowDetail() ? 1 : 0; }
	FOptionalSize GetLowDetailWidth() const;
	FOptionalSize GetLowDetailHeight() const;

	void OnObjectPropertyChanged(UObject* Changed, FPropertyChangedEvent& Event);
	void OnObjectTransacted(UObject* Changed, const FTransactionObjectEvent& Event);
	EActiveTimerReturnType HandleRefresh(double InCurrentTime, float InDeltaTime);
	void RequestBodyRefresh();

	//The tray.

	TSharedPtr<SJointGraphPanel> GetJointPanel() const;

	/** Open or close the tray as the mouse and the selection say. */
	void UpdateTray();
	void ShowTray();
	void HideTray();
	/** Open (from hidden: from above its place, transparent) or close (from where it is). */
	void PlayTrayAnimation(bool bOpen, bool bFromHidden);

	/** Where the tray's content slides from, as it opens: up by its height, or left by its width (see OpensTrayOnRight). */
	FVector2D GetTraySlideOffset() const;

private:

	TWeakPtr<SJointGraphNodeBase> OwnerGraphNode;
	TWeakObjectPtr<UJointNodeBase> Object;
	TWeakObjectPtr<UJointEdGraphNode> EdNode;
	TArray<FName> PropertyNames;
	TSet<FName> ClassPinnedProperties;
	TOptional<EJointSimpleDisplayStyle> StyleOverride;
	bool bTreeNode = false;

	TSharedPtr<IPropertyRowGenerator> Generator;
	TSharedPtr<SVerticalBox> RowBox;
	TSharedPtr<SWidget> FullDetail;

	/** The generator's top level rows of the listed properties, and their categories (from the last rebuild). */
	TMap<FName, TSharedRef<IDetailTreeNode>> TopLevelRows;
	TMap<FName, FName> RowCategories;

	/** The tray's generator (made when it first opens) and its top level rows. */
	TSharedPtr<IPropertyRowGenerator> TrayGenerator;
	TMap<FName, TSharedRef<IDetailTreeNode>> TrayTopLevelRows;

	/** The rows' tree nodes, kept while their widgets live. */
	TArray<TSharedRef<IDetailTreeNode>> BodyNodes;
	TArray<TSharedRef<IDetailTreeNode>> TrayNodes;
	TArray<TSharedRef<FJointPropertyRowState>> BodyRows;
	TArray<TSharedRef<FJointPropertyRowState>> TrayRows;
	TSet<FString> LocalExpansionStates;
	TMap<FName, bool> LocalPinOverrides;
	int32 ChipCount = 0;

	/** The arrow of the expansion toggled last, to turn from where it was. */
	FString LastToggledKey;

	/** The tray: its widget (with a width set from the node), its rows, and its state. */
	TSharedPtr<SWidget> Tray;
	TSharedPtr<SBox> TrayWidthBox;
	TSharedPtr<SVerticalBox> TrayBox;
	TSharedPtr<class STextBlock> TrayHint;
	mutable float LastTrayWidth = -1.f;
	bool bNodeHovered = false;
	bool bTrayHovered = false;
	bool bSelectedAlone = false;
	bool bTrayShown = false;
	bool bTrayClosing = false;
	/** Grows with each change of the tray's state: a timer of an earlier state does nothing. */
	uint32 TrayGeneration = 0;
	FVoltAnimationTrack TrayTrack;

	bool bRefreshPending = false;
	bool bBodyRefreshPending = false;
	/** A value was set while the tray was shown: the node's part is made again once it closes. */
	bool bBodyRefreshOnClose = false;
	FDelegateHandle PropertyChangedHandle;
	FDelegateHandle TransactedHandle;
};
