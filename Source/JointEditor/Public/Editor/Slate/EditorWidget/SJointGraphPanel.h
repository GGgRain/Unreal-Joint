// Copyright Epic Games, Inc. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Misc/Guid.h"
#include "Misc/Attribute.h"
#include "EdGraph/EdGraphPin.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Layout/Geometry.h"
#include "Input/Events.h"
#include "Input/Reply.h"
#include "Widgets/SWidget.h"
#include "Animation/CurveSequence.h"
#include "UObject/GCObject.h"
#include "GraphEditor.h"
#include "SNodePanel.h"
#include "SGraphNode.h"
#include "GraphEditAction.h"
#include "SGraphPin.h"
#include "GraphSplineOverlapResult.h"
#include "SGraphPanel.h"

#include "Misc/EngineVersionComparison.h"


class FActiveTimerHandle;
class FSlateWindowElementList;
class IToolTip;
class IMenu;
class UEdGraph;

class SJointGraphNodeBase;
class SJointPropertyRows;

class SJointGraphPanel : public SGraphPanel
{
public:

	SLATE_BEGIN_ARGS( SJointGraphPanel )
		: _GraphObj( nullptr )
#if UE_VERSION_OLDER_THAN(5,1,0)
		, _GraphObjToDiff( nullptr )
#else
		, _DiffResults( nullptr )
#endif
		, _InitialZoomToFit( false )
		, _IsEditable( true )
		, _DisplayAsReadOnly( false )
		, _ShowGraphStateOverlay(true)
		, _OnUpdateGraphPanel()
		{
			_Clipping = EWidgetClipping::ClipToBounds;
		}

		SLATE_EVENT( FOnGetContextMenuFor, OnGetContextMenuFor )
		SLATE_EVENT( SGraphEditor::FOnSelectionChanged, OnSelectionChanged )
		SLATE_EVENT( FSingleNodeEvent, OnNodeDoubleClicked )
		SLATE_EVENT( SGraphEditor::FOnDropActor, OnDropActor )
		SLATE_EVENT( SGraphEditor::FOnDropStreamingLevel, OnDropStreamingLevel )
		SLATE_ARGUMENT( class UEdGraph*, GraphObj )
#if UE_VERSION_OLDER_THAN(5,1,0)
		SLATE_ARGUMENT( class UEdGraph*, GraphObjToDiff )
#else
		SLATE_ARGUMENT( TSharedPtr<TArray<FDiffSingleResult>>, DiffResults )
#endif
		SLATE_ARGUMENT( bool, InitialZoomToFit )
		SLATE_ATTRIBUTE( bool, IsEditable )
		SLATE_ATTRIBUTE( bool, DisplayAsReadOnly )
		SLATE_ATTRIBUTE( bool, IsInPreviewMode )
		/** Show overlay elements for the graph state such as the PIE and read-only borders and text */
		SLATE_ATTRIBUTE(bool, ShowGraphStateOverlay)
		SLATE_EVENT( FOnNodeVerifyTextCommit, OnVerifyTextCommit )
		SLATE_EVENT( FOnNodeTextCommitted, OnTextCommitted )
		SLATE_EVENT( SGraphEditor::FOnSpawnNodeByShortcut, OnSpawnNodeByShortcut )
		SLATE_EVENT( FOnUpdateGraphPanel, OnUpdateGraphPanel )
		SLATE_EVENT( SGraphEditor::FOnDisallowedPinConnection, OnDisallowedPinConnection )
		SLATE_EVENT( SGraphEditor::FOnDoubleClicked, OnDoubleClicked )
		//SLATE_ATTRIBUTE( FGraphAppearanceInfo, Appearance )
	SLATE_END_ARGS()

	/**
	 * Construct a widget
	 *
	 * @param InArgs    The declaration describing how the widgets should be constructed.
	 */
	void Construct( const SJointGraphPanel::FArguments& InArgs );

	void Construct( const SJointGraphPanel::FArguments& InArgs, const SGraphPanel::FArguments& InNestedArgs);


public:
	
	void PaintBackground(const FSlateBrush* BackgroundImage, const FGeometry& AllottedGeometry,
	                     const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
	                     int32& DrawLayerId) const;

public:

	virtual FReply OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	
	virtual int32 OnPaint( const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled ) const override;

public:

	//The trays of the property rows' summary display (SJointPropertyRows): shown by the tray layer over the panel (SJointPropertyTrayLayer).

	/** The layer that shows the trays (a panel without one shows none). */
	void SetPropertyTrayLayer(const TSharedRef<class SJointPropertyTrayLayer>& Layer) { PropertyTrayLayer = Layer; }
	const TArray<TWeakPtr<SJointPropertyRows>>& GetOpenPropertyTrays() const { return OpenPropertyTrays; }

	/** A point of the graph in the panel's local space, as the panel places its nodes (the view offset and the zoom). */
	FVector2D GraphToPanelPoint(const FVector2D& GraphPoint) const { return FVector2D(GraphCoordToPanelCoord(GraphPoint)); }

	/**
	 * The nodes whose ring of an open tray shows (SJointGraphNodeBase::SetPropertyTrayFocus). The tray layer paints the rings over
	 * every node: a node paints in its parent's clip (a fragment in a node), and the ring goes out of it.
	 */
	void SetPropertyTrayFocusRing(const TSharedRef<SJointGraphNodeBase>& Node, bool bShown);
	const TArray<TWeakPtr<SJointGraphNodeBase>>& GetPropertyTrayFocusRings() const { return FocusRingNodes; }

	/** The rings moved: the layer paints again. */
	void InvalidatePropertyTrayFocusRings();

	/** A tray opened: shown until it is removed. */
	void AddOpenPropertyTray(const TSharedRef<SJointPropertyRows>& Rows);
	void RemoveOpenPropertyTray(const TSharedRef<SJointPropertyRows>& Rows);

	/**
	 * The mouse entered or left a node widget. Of the hovered nodes with a summary display, the innermost (a fragment in a node) opens
	 * its tray: the hovered node of the smallest size.
	 */
	void NotifyNodeHovered(const TSharedRef<SJointGraphNodeBase>& Node, bool bHovered);

	/**
	 * A drag started (a node, a fragment, a pan, a marquee): close every tray at once, and open none until the mouse moves again with
	 * no button down.
	 */
	void SuppressPropertyTrays();
	bool ArePropertyTraysSuppressed() const { return bPropertyTraysSuppressed; }

	/**
	 * The mouse buttons were released (a click or the end of a drag). After a click, the node it selected alone keeps its tray open;
	 * after a drag, no tray opens until the mouse enters a node again, and the dragged selection keeps none open.
	 */
	void ReleasePropertyTrays();

	virtual FReply OnMouseButtonUp(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;

private:

	/** The node selected alone keeps its tray open. */
	void HandleSelectionChanged(const FGraphPanelSelectionSet& NewSelection);

	TWeakPtr<class SJointPropertyTrayLayer> PropertyTrayLayer;

	TArray<TWeakPtr<SJointPropertyRows>> OpenPropertyTrays;
	TArray<TWeakPtr<SJointGraphNodeBase>> FocusRingNodes;
	TArray<TWeakPtr<SJointGraphNodeBase>> HoveredNodes;
	TWeakPtr<SJointPropertyRows> HoveredPropertyRows;
	TWeakPtr<SJointPropertyRows> SelectedPropertyRows;
	bool bPropertyTraysSuppressed = false;

	/** A node selected alone while a button was down: its tray opens on the release, unless it was a drag. */
	TWeakPtr<SJointPropertyRows> PendingSelectedPropertyRows;
	bool bSelectionPending = false;

	/** The nodes hovered when a drag ended: they open no tray until the mouse leaves them and enters again. */
	TArray<TWeakPtr<SJointGraphNodeBase>> HoverBlockedNodes;

	/** Open the tray of the innermost hovered node (not a blocked one), and close the one it replaces. */
	void UpdateHoveredPropertyRows();

	/** The selection change event given to the panel, called before the trays are told. */
	SGraphEditor::FOnSelectionChanged OuterSelectionChanged;


public:

	void SetAllowContinousZoomInterpolation(bool bAllow);

private:
	
	static inline float Joint_FancyMod(float Value, float Size);

private:

	TAttribute<bool> Joint_DisplayAsReadOnly;

	/** The current node factory to create nodes, pins and connections. Uses the static FNodeFactory if not set. */
	TSharedPtr<class FGraphNodeFactory> Joint_NodeFactory;

	/** Sets the current widget factory. */
	void SetNodeFactory(const TSharedRef<class FGraphNodeFactory>& NewNodeFactory);
	
	void Joint_OnSplineHoverStateChanged(const FGraphSplineOverlapResult& NewSplineHoverState);

public:
	
	bool IsInPreviewMode() const;
	
private:
	
	TAttribute<bool> IsInPreviewModeAttr;
	
};

