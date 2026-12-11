//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Misc/EngineVersionComparison.h"
#include "SJointGraphNodeBase.h"
#include "SJointGraphNodeSubNodeBase.h"

/**
 * What is under a Tree sub node's row, as a drawer: it slides up under the row as the node collapses, and down out of it as it
 * expands (its height and its content's place follow; 0.25 s, expo out), however the state changes (the chevron, an undo).
 * Clipped only while it moves: the drop indicators of the sub nodes in it reach out of it.
 */
class JOINTEDITOR_API SJointTreeDrawer : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SJointTreeDrawer) : _IsOpen(true) {}
		SLATE_ATTRIBUTE(bool, IsOpen)
		SLATE_DEFAULT_SLOT(FArguments, Content)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	/** How far it is open: 0 closed, 1 open. */
	float GetOpenAlpha() const { return OpenAlpha; }

	/** Go to the end of the move at once. */
	void FinishMove();

	virtual FVector2D ComputeDesiredSize(float LayoutScaleMultiplier) const override;
	virtual void OnArrangeChildren(const FGeometry& AllottedGeometry, FArrangedChildren& ArrangedChildren) const override;

private:
	/** Start moving toward the state of IsOpen, if it changed. */
	void SyncOpen();
	EVisibility GetDrawerVisibility() const;
	EActiveTimerReturnType UpdateOpen(double InCurrentTime, float InDeltaTime);

	TAttribute<bool> IsOpen;
	bool bOpen = true;
	float OpenAlpha = 1.f;
	float OpenFrom = 1.f;
	/** The time the move has run (the timer's deltas: the clocks of the timers and of the application can differ). */
	float MoveElapsed = 0.f;
	TSharedPtr<FActiveTimerHandle> MoveTimer;
};

/**
 * The base nodes on the Tree visual style (EJointNodeVisualStyle::Tree): a title row over the list of the sub nodes.
 * The boxes the editor nodes add their slates on (NameBox, CenterContentBox, CenterWholeBox) are where the Legacy style has them.
 */
class JOINTEDITOR_API SJointTreeGraphNode : public SJointGraphNodeBase
{
public:
	JOINT_GRAPH_NODE_CLASS_ITEM_TYPE(SJointTreeGraphNode, SJointGraphNodeBase)

public:
	SLATE_BEGIN_ARGS(SJointTreeGraphNode) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, UEdGraphNode* InNode);

public:
	virtual TSharedRef<SWidget> CreateNameBox() override;
	virtual TSharedRef<SBorder> CreateNodeBody(const bool bSphere = false) override;
	virtual TSharedRef<SJointOutlineBorder> CreateNodeBackground(const bool bSphere = false) override;
	/** A node of a fixed size keeps its width, and is as tall as its content. */
	virtual FVector2D ComputeDesiredSize(float LayoutScaleMultiplier) const override;

	virtual FLinearColor GetNodeBodyBackgroundColor() const override;
	virtual void GetNodeColorScheme(const bool bIsSelected, FLinearColor& NormalColor, FLinearColor& HoverColor, FLinearColor& OutlineNormalColor, FLinearColor& OutlineHoverColor) const override;

	virtual void PopulateSubNodePanel() override;
	virtual void ClearChildrenOnSubNodePanel() override;
	virtual void AddSlateOnSubNodePanel(const TSharedRef<SWidget>& Slate) override;
	virtual EOrientation GetSubNodeSlotOrientation() const override { return Orient_Vertical; }
	virtual EHorizontalAlignment GetSubNodeSlotHAlign() const override { return HAlign_Fill; }
	virtual bool IsTreeStyle() const override { return true; }
	virtual float GetPinBoxInset() const override;

protected:
	/** Only the sides resize the node: its height follows its content. */
#if UE_VERSION_OLDER_THAN(5, 6, 0)
	virtual EResizableWindowZone FindMouseZone(const FVector2D& LocalMouseCoordinates) const override;
#else
	using SJointGraphNodeBase::FindMouseZone;
	virtual EResizableWindowZone FindMouseZone(const FVector2f& LocalMouseCoordinates) const override;
#endif
};

/**
 * The sub nodes on the Tree visual style: a row with the accent bar, the chevron and the name, and under it, along a dashed line of the
 * accent, the content, the properties and the sub nodes. A dissolved sub node has no row, as on the Legacy style.
 */
class JOINTEDITOR_API SJointTreeFragmentNode : public SJointGraphNodeSubNodeBase
{
public:
	JOINT_GRAPH_NODE_CLASS_ITEM_TYPE(SJointTreeFragmentNode, SJointGraphNodeSubNodeBase)

public:
	SLATE_BEGIN_ARGS(SJointTreeFragmentNode) {}
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, UEdGraphNode* InNode);

public:
	virtual void PopulateNodeSlates() override;
	virtual TSharedRef<SWidget> CreateNameBox() override;
	virtual TSharedRef<SWidget> CreateSubNodePanelSection() override;
	virtual TSharedRef<SBorder> CreateNodeBody(const bool bSphere = false) override;
	virtual TSharedRef<SJointOutlineBorder> CreateNodeBackground(const bool bSphere = false) override;
	virtual FLinearColor GetNodeBodyBackgroundColor() const override;
	virtual void GetNodeColorScheme(const bool bIsSelected, FLinearColor& NormalColor, FLinearColor& HoverColor, FLinearColor& OutlineNormalColor, FLinearColor& OutlineHoverColor) const override;

	virtual void PopulateSubNodePanel() override;
	virtual void ClearChildrenOnSubNodePanel() override;
	virtual void AddSlateOnSubNodePanel(const TSharedRef<SWidget>& Slate) override;
	virtual EOrientation GetSubNodeSlotOrientation() const override { return Orient_Vertical; }
	virtual EHorizontalAlignment GetSubNodeSlotHAlign() const override { return HAlign_Fill; }
	virtual bool IsTreeStyle() const override { return true; }

public:
	/** Whether the node has anything to show under its row. */
	bool HasTreeBody() const;

	/** Whether the node shows only its row now. */
	bool IsTreeCollapsed() const;

	/** What is under the row (made with the row; none for a dissolved sub node). */
	TSharedPtr<SJointTreeDrawer> GetDrawer() const { return Drawer; }

	void SetTreeCollapsed(bool bCollapsed);

private:
	TSharedRef<SWidget> CreateRow();
	TSharedRef<SWidget> CreateBody();

	/** The content, the properties, the sub nodes and the tags: what is under the row. */
	TSharedRef<SWidget> CreateContent();

	/** Whether the sub node sits on a base node, and not on another sub node. */
	bool IsTopLevel() const;

	FReply OnChevronClicked();
	EVisibility GetChevronVisibility() const;
	const FSlateBrush* GetChevronBrush() const;
	EVisibility GetBodyVisibility() const;
	TOptional<FSlateRenderTransform> GetChevronTransform() const;

	TSharedPtr<SJointTreeDrawer> Drawer;
	EVisibility GetContentVisibility() const;
	EVisibility GetCountVisibility() const;
	FText GetCountText() const;
};
