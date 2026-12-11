//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "GraphNode/SJointTreeGraphNode.h"

#include "GraphNode/JointTreeNodeStyle.h"
#include "JointAdvancedWidgets.h"
#include "JointEditorStyle.h"
#include "Node/JointEdGraphNode.h"
#include "Node/JointEdGraphNode_Manager.h"
#include "Node/SubNode/JointEdGraphNode_Fragment.h"
#include "ScopedTransaction.h"
#include "SlateOptMacros.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/SInlineEditableTextBlock.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "SJointTreeGraphNode"

namespace JointTreeGraphNode
{
	/** The name and the class of the node. Assigns NameBox, which the editor nodes add their slates on. */
	void MakeNameBox(SJointGraphNodeBase* Slate, UJointEdGraphNode* Node)
	{
		const bool bShowClass = Node->GetEdTreeNodeSetting().bShowClassName && Slate->GetWhetherToDisplayIconicNodeText();

		SAssignNew(Slate->NameBox, SHorizontalBox)
		.IsEnabled(Slate, &SJointGraphNodeBase::IsNodeEditable)
		.Visibility(Node->GetShouldHideNameBox() ? EVisibility::Collapsed : EVisibility::SelfHitTestInvisible);

		const FSlateBrush* Icon = Slate->GetIconicNodeSlateBrush();

		if (Icon && !Icon->ImageSize.IsNearlyZero() && Icon->DrawAs != ESlateBrushDrawType::NoDrawType && Icon->HasUObject())
		{
			Slate->NameBox->AddSlot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(0, 0, 5, 0)
			[
				SNew(SImage)
				.Visibility(EVisibility::SelfHitTestInvisible)
				.DesiredSizeOverride(FVector2D(14, 14))
				.Image(Icon)
			];
		}

		Slate->NameBox->AddSlot()
		.AutoWidth()
		.VAlign(VAlign_Center)
		.Padding(0, 0, 6, 0)
		[
			Slate->CreateNameText("JointUI.InlineEditableTextBlock.TreeName")
		];

		if (bShowClass)
		{
			Slate->NameBox->AddSlot()
			.FillWidth(1)
			.VAlign(VAlign_Center)
			.Padding(0, 0, 6, 0)
			[
				SNew(STextBlock)
				.Visibility(EVisibility::SelfHitTestInvisible)
				.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
				.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.TreeClass")
				.Text(Slate->GetIconicNodeText())
			];
		}
		else
		{
			//The slates the editor nodes add go to the right end.
			Slate->NameBox->AddSlot().FillWidth(1)[ SNullWidget::NullWidget ];
		}
	}

	TSharedRef<SJointOutlineBorder> MakeBackground(SJointGraphNodeBase* Slate)
	{
		FLinearColor Normal, Hover, OutlineNormal, OutlineHover;
		Slate->GetNodeColorScheme(false, Normal, Hover, OutlineNormal, OutlineHover);

		const FSlateBrush* Brush = FJointEditorStyle::Get().GetBrush("JointUI.Border.Round");
		Slate->NodeBackgroundInBorderImage = Brush;
		Slate->NodeBackgroundOutBorderImage = Brush;

		return SAssignNew(Slate->NodeBackground, SJointOutlineBorder)
			.IsEnabled(Slate, &SJointGraphNodeBase::IsNodeEditable)
			.RenderTransformPivot(FVector2D(0.5f))
			.NormalColor(Normal)
			.HoverColor(Hover)
			.OutlineNormalColor(OutlineNormal)
			.OutlineHoverColor(OutlineHover)
			.OutlinePadding(1.f)
			.UnHoverAnimationSpeed(9)
			.HoverAnimationSpeed(9)
			.InnerBorderImage(Brush)
			.OuterBorderImage(Brush);
	}

	/** Whether the parts of the node under its title row take no room. */
	bool HasNothingUnderHeader(const SJointGraphNodeBase& Slate)
	{
		if (!Slate.CenterWholeBox.IsValid()) return false;

		FChildren* Children = Slate.CenterWholeBox->GetChildren();
		for (int32 Index = 1; Index < Children->Num(); ++Index)
		{
			const TSharedRef<SWidget> Child = Children->GetChildAt(Index);
			if (Child->GetVisibility() != EVisibility::Collapsed && Child->GetDesiredSize().Y > 0.5f) return false;
		}
		return true;
	}

	void ClearPanel(SJointGraphNodeBase* Slate)
	{
		if (Slate->SubNodePanel.IsValid()) StaticCastSharedPtr<SVerticalBox>(Slate->SubNodePanel)->ClearChildren();
	}

	void AddOnPanel(SJointGraphNodeBase* Slate, const TSharedRef<SWidget>& Widget, const FMargin& Padding)
	{
		if (!Slate->SubNodePanel.IsValid()) return;

		StaticCastSharedPtr<SVerticalBox>(Slate->SubNodePanel)->AddSlot()
			.AutoHeight()
			.HAlign(HAlign_Fill)
			.Padding(Padding)
			[
				Widget
			];
	}
}

BEGIN_SLATE_FUNCTION_BUILD_OPTIMIZATION

void SJointTreeGraphNode::Construct(const FArguments& InArgs, UEdGraphNode* InNode)
{
	SJointGraphNodeBase::Construct(SJointGraphNodeBase::FArguments(), InNode);
}

TSharedRef<SWidget> SJointTreeGraphNode::CreateNameBox()
{
	UJointEdGraphNode* Node = GetCastedGraphNode();
	if (!Node) return SNullWidget::NullWidget;

	JointTreeGraphNode::MakeNameBox(this, Node);

	//The root node (the Joint manager's): a band in the root color over its title row, a start mark and a badge.
	const bool bRoot = Node->IsA<UJointEdGraphNode_Manager>();
	if (bRoot)
	{
		NameBox->InsertSlot(0)
		.AutoWidth()
		.VAlign(VAlign_Center)
		.Padding(0, 0, 4, 0)
		[
			SNew(SImage)
			.Visibility(EVisibility::HitTestInvisible)
			.DesiredSizeOverride(FVector2D(12, 12))
			.Image(FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush("Icons.ChevronRight"))
			.ColorAndOpacity(JointTreeNodeStyle::RootColor())
		];

		NameBox->AddSlot()
		.AutoWidth()
		.VAlign(VAlign_Center)
		.Padding(4, 0, 0, 0)
		[
			SNew(SBorder)
			.Visibility(EVisibility::HitTestInvisible)
			.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Tree.Capsule"))
			.BorderBackgroundColor(JointTreeNodeStyle::RootColor())
			.Padding(FMargin(6, 0))
			[
				SNew(STextBlock)
				.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.TreeLabel")
				.ColorAndOpacity(FLinearColor::FromSRGBColor(FColor(0x1B, 0x1B, 0x1B)))
				.Text(LOCTEXT("RootBadge", "ROOT"))
			]
		];
	}

	//A pixel inside, so the outline of the node shows around the title row.
	const TSharedRef<SWidget> Header = SNew(SBox)
		.Visibility(Node->GetShouldHideNameBox() ? EVisibility::Collapsed : EVisibility::SelfHitTestInvisible)
		.MinDesiredHeight(JointTreeNodeStyle::HeaderHeight)
		.MinDesiredWidth(JointTreeNodeStyle::MinNodeWidth)
		.Padding(1)
		[
			SNew(SBorder)
			.Visibility(EVisibility::SelfHitTestInvisible)
			//Rounded at the bottom too while nothing is under it (a node with no sub nodes and no properties).
			.BorderImage_Lambda([WeakThis = TWeakPtr<SJointGraphNodeBase>(SharedThis(this))]()
			{
				const TSharedPtr<SJointGraphNodeBase> This = WeakThis.Pin();
				return FJointEditorStyle::Get().GetBrush(This.IsValid() && JointTreeGraphNode::HasNothingUnderHeader(*This) ? "JointUI.Tree.HeaderAlone" : "JointUI.Tree.Header");
			})
			.Padding(FMargin(8, 0, 6, 0))
			.VAlign(VAlign_Center)
			[
				NameBox.ToSharedRef()
			]
		];

	if (!bRoot) return Header;

	return SNew(SOverlay)
		.Visibility(EVisibility::SelfHitTestInvisible)
		+ SOverlay::Slot()
		[
			Header
		]
		+ SOverlay::Slot()
		.VAlign(VAlign_Top)
		.Padding(1)
		[
			SNew(SBox)
			.Visibility(EVisibility::HitTestInvisible)
			.HeightOverride(JointTreeNodeStyle::RootBandHeight)
			[
				SNew(SImage)
				.Image(FJointEditorStyle::Get().GetBrush("JointUI.Tree.HeaderBand"))
				.ColorAndOpacity(JointTreeNodeStyle::RootColor())
			]
		];
}

float SJointTreeGraphNode::GetPinBoxInset() const
{
	//The node body's shadow margin: the pins' tabs touch the visible edge.
	return FJointEditorStyle::Margin_Shadow.Right;
}

TSharedRef<SBorder> SJointTreeGraphNode::CreateNodeBody(const bool bSphere)
{
	const TSharedRef<SBorder> Body = SJointGraphNodeBase::CreateNodeBody(false);

	NodeBodyBorderImage = FJointEditorStyle::Get().GetBrush("JointUI.Border.NodeShadow");
	Body->SetBorderImage(NodeBodyBorderImage);
	Body->SetPadding(FJointEditorStyle::Margin_Shadow);
	FocusRingInset = FJointEditorStyle::Margin_Shadow;

	return Body;
}

TSharedRef<SJointOutlineBorder> SJointTreeGraphNode::CreateNodeBackground(const bool bSphere)
{
	return JointTreeGraphNode::MakeBackground(this);
}

FLinearColor SJointTreeGraphNode::GetNodeBodyBackgroundColor() const
{
	return JointTreeNodeStyle::NodeColor();
}

void SJointTreeGraphNode::GetNodeColorScheme(const bool bIsSelected, FLinearColor& NormalColor, FLinearColor& HoverColor, FLinearColor& OutlineNormalColor, FLinearColor& OutlineHoverColor) const
{
	NormalColor = JointTreeNodeStyle::NodeColor();
	HoverColor = JointTreeNodeStyle::NodeHoverColor();
	OutlineNormalColor = bIsSelected ? JointTreeNodeStyle::SelectionColor() : JointTreeNodeStyle::NodeOutlineColor();
	OutlineHoverColor = bIsSelected ? JointTreeNodeStyle::SelectionColor() : JointTreeNodeStyle::NodeOutlineHoverColor();
}

FVector2D SJointTreeGraphNode::ComputeDesiredSize(const float LayoutScaleMultiplier) const
{
	FVector2D Size = SJointGraphNodeBase::ComputeDesiredSize(LayoutScaleMultiplier);

	const UJointEdGraphNode* Node = GetCastedGraphNode();

	if (Node && Node->GetUseFixedNodeSize()) Size.Y = SNodePanel::SNode::ComputeDesiredSize(1).Y;

	return Size;
}

#if UE_VERSION_OLDER_THAN(5, 6, 0)
SGraphNodeResizable::EResizableWindowZone SJointTreeGraphNode::FindMouseZone(const FVector2D& LocalMouseCoordinates) const
#else
SGraphNodeResizable::EResizableWindowZone SJointTreeGraphNode::FindMouseZone(const FVector2f& LocalMouseCoordinates) const
#endif
{
	const EResizableWindowZone Zone = SJointGraphNodeBase::FindMouseZone(LocalMouseCoordinates);

	switch (Zone)
	{
	case CRWZ_TopLeftBorder:
	case CRWZ_BottomLeftBorder:
		return CRWZ_LeftBorder;
	case CRWZ_TopRightBorder:
	case CRWZ_BottomRightBorder:
		return CRWZ_RightBorder;
	case CRWZ_TopBorder:
	case CRWZ_BottomBorder:
		return CRWZ_InWindow;
	default:
		return Zone;
	}
}

void SJointTreeGraphNode::PopulateSubNodePanel()
{
	SAssignNew(SubNodePanel, SVerticalBox)
	.IsEnabled(this, &SJointGraphNodeBase::IsNodeEditable)
	.Visibility(EVisibility::SelfHitTestInvisible);
}

void SJointTreeGraphNode::ClearChildrenOnSubNodePanel() { JointTreeGraphNode::ClearPanel(this); }

void SJointTreeGraphNode::AddSlateOnSubNodePanel(const TSharedRef<SWidget>& Slate) { JointTreeGraphNode::AddOnPanel(this, Slate, FMargin(4, 2)); }


void SJointTreeFragmentNode::Construct(const FArguments& InArgs, UEdGraphNode* InNode)
{
	SJointGraphNodeSubNodeBase::Construct(SJointGraphNodeSubNodeBase::FArguments(), InNode);
}

void SJointTreeFragmentNode::PopulateNodeSlates()
{
	UpdateBreakpoint();
	UpdateErrorInfo();
	UpdateBuildTargetPreset();

	//A dissolved sub node is its content only: no row, no line.
	if (IsDissolvedSubNode())
	{
		SAssignNew(CenterWholeBox, SVerticalBox)
		.IsEnabled(this, &SJointGraphNodeBase::IsNodeEditable)
		.Visibility(EVisibility::SelfHitTestInvisible)
		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			CreateContent()
		];

		this->ContentScale.Bind(this, &SGraphNode::GetContentScale);

		this->GetOrAddSlot(ENodeZone::Center)
		    .HAlign(HAlign_Fill)
		    .VAlign(VAlign_Fill)
		[
			CenterWholeBox.ToSharedRef()
		];

		ModifySlateFromGraphNode();

		return;
	}

	CreateNodeBody();

	SAssignNew(CenterWholeBox, SVerticalBox)
	.IsEnabled(this, &SJointGraphNodeBase::IsNodeEditable)
	.Visibility(EVisibility::SelfHitTestInvisible)
	+ SVerticalBox::Slot()
	.AutoHeight()
	[
		CreateRow()
	]
	+ SVerticalBox::Slot()
	.AutoHeight()
	[
		CreateBody()
	];

	NodeBody->SetContent(
		SNew(SBorder)
		.Visibility(EVisibility::SelfHitTestInvisible)
		//Read when painted: a drag and drop moves a sub node to another level, and keeps its widget.
		.BorderImage_Lambda([WeakThis = TWeakPtr<SJointTreeFragmentNode>(SharedThis(this))]()
		{
			const TSharedPtr<SJointTreeFragmentNode> This = WeakThis.Pin();
			return FJointEditorStyle::Get().GetBrush(!This.IsValid() || This->IsTopLevel() ? "JointUI.Tree.Group" : "JointUI.Tree.Row");
		})
		.Padding_Lambda([WeakThis = TWeakPtr<SJointTreeFragmentNode>(SharedThis(this))]()
		{
			const TSharedPtr<SJointTreeFragmentNode> This = WeakThis.Pin();
			return FMargin(!This.IsValid() || This->IsTopLevel() ? 1.f : 0.f);
		})
		[
			CenterWholeBox.ToSharedRef()
		]
	);

	this->ContentScale.Bind(this, &SGraphNode::GetContentScale);

	this->GetOrAddSlot(ENodeZone::Center)
	    .HAlign(HAlign_Fill)
	    .VAlign(VAlign_Fill)
	[
		NodeBody.ToSharedRef()
	];

	InitializeVoltVariables();

	ModifySlateFromGraphNode();
}

TSharedRef<SWidget> SJointTreeFragmentNode::CreateNameBox()
{
	UJointEdGraphNode* Node = GetCastedGraphNode();
	if (!Node) return SNullWidget::NullWidget;

	JointTreeGraphNode::MakeNameBox(this, Node);

	return NameBox.ToSharedRef();
}

TSharedRef<SWidget> SJointTreeFragmentNode::CreateRow()
{
	const FLinearColor Accent = GetCastedGraphNode() ? GetCastedGraphNode()->GetTreeAccentColor() : FLinearColor::Gray;

	return SNew(SBox)
		.Visibility(EVisibility::SelfHitTestInvisible)
		.MinDesiredHeight(JointTreeNodeStyle::RowHeight)
		[
			SNew(SOverlay)
			.Visibility(EVisibility::SelfHitTestInvisible)
			+ SOverlay::Slot()
			[
				CreateNodeBackground()
			]
			+ SOverlay::Slot()
			[
				SNew(SHorizontalBox)
				.Visibility(EVisibility::SelfHitTestInvisible)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.Padding(JointTreeNodeStyle::AccentLeft, JointTreeNodeStyle::AccentInset, 0, JointTreeNodeStyle::AccentInset)
				[
					SNew(SBox)
					.WidthOverride(JointTreeNodeStyle::AccentWidth)
					.Visibility(EVisibility::HitTestInvisible)
					[
						SNew(SImage)
						.Image(FJointEditorStyle::Get().GetBrush("JointUI.Tree.Accent"))
						.ColorAndOpacity(Accent)
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Fill)
				[
					SNew(SBox)
					.WidthOverride(JointTreeNodeStyle::ChevronWidth)
					.Visibility(EVisibility::SelfHitTestInvisible)
					[
						SNew(SButton)
						.ButtonStyle(FJointEditorStyle::Get(), "JointUI.Button.Empty")
						.ContentPadding(0)
						.IsFocusable(false)
						.HAlign(HAlign_Center)
						.VAlign(VAlign_Center)
						.ToolTipText(LOCTEXT("ChevronToolTip", "Collapse or expand this node."))
						.Visibility(this, &SJointTreeFragmentNode::GetChevronVisibility)
						.OnClicked(this, &SJointTreeFragmentNode::OnChevronClicked)
						[
							//One arrow pointing down, turned to the right as the drawer closes.
							SNew(SImage)
							.DesiredSizeOverride(FVector2D(10, 10))
							.Image(this, &SJointTreeFragmentNode::GetChevronBrush)
							.ColorAndOpacity(FLinearColor(1, 1, 1, 0.7f))
							.RenderTransformPivot(FVector2D(0.5f, 0.5f))
							.RenderTransform(this, &SJointTreeFragmentNode::GetChevronTransform)
						]
					]
				]
				+ SHorizontalBox::Slot()
				.FillWidth(1)
				.VAlign(VAlign_Center)
				[
					CreateNameBox()
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(0, 0, 6, 0)
				[
					SNew(SBorder)
					.Visibility(this, &SJointTreeFragmentNode::GetCountVisibility)
					.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Tree.Badge"))
					.Padding(FMargin(6, 1))
					.ToolTipText(LOCTEXT("CountToolTip", "The sub nodes hidden while this node is collapsed."))
					[
						SNew(STextBlock)
						.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.TreeClass")
						.Text(this, &SJointTreeFragmentNode::GetCountText)
					]
				]
			]
		];
}

TSharedRef<SWidget> SJointTreeFragmentNode::CreateBody()
{
	const FLinearColor Accent = GetCastedGraphNode() ? GetCastedGraphNode()->GetTreeAccentColor() : FLinearColor::Gray;

	//The line runs under the middle of the accent bar.
	const float LineLeft = JointTreeNodeStyle::AccentLeft + (JointTreeNodeStyle::AccentWidth - JointTreeNodeStyle::LineWidth) * 0.5f;
	const float LineRight = JointTreeNodeStyle::Indent - LineLeft - JointTreeNodeStyle::LineWidth;

	return SAssignNew(Drawer, SJointTreeDrawer)
		.IsOpen_Lambda([WeakThis = TWeakPtr<SJointTreeFragmentNode>(SharedThis(this))]()
		{
			const TSharedPtr<SJointTreeFragmentNode> This = WeakThis.Pin();
			return This.IsValid() && !This->IsTreeCollapsed();
		})
		[
		SNew(SHorizontalBox)
		.Visibility(this, &SJointTreeFragmentNode::GetBodyVisibility)
		+ SHorizontalBox::Slot()
		.AutoWidth()
		.Padding(LineLeft, 0, LineRight, 3)
		[
			SNew(SBox)
			.Visibility(EVisibility::HitTestInvisible)
			.WidthOverride(JointTreeNodeStyle::LineWidth)
			.HeightOverride(0.f)
			[
				SNew(SImage)
				.Image(FJointEditorStyle::Get().GetBrush("JointUI.Tree.Line"))
				.ColorAndOpacity(Accent)
			]
		]
		+ SHorizontalBox::Slot()
		.FillWidth(1)
		.Padding(0, 0, 4, 3)
		[
			CreateContent()
		]
		];
}

TSharedRef<SWidget> SJointTreeFragmentNode::CreateContent()
{
	return SNew(SVerticalBox)
	.Visibility(EVisibility::SelfHitTestInvisible)
	+ SVerticalBox::Slot()
	.AutoHeight()
	[
		SNew(SVerticalBox)
		.Visibility(this, &SJointTreeFragmentNode::GetContentVisibility)
		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			CreateCenterContentBox()
		]
		+ SVerticalBox::Slot()
		.AutoHeight()
		[
			PopulateSimpleDisplaySection()
		]
	]
	+ SVerticalBox::Slot()
	.AutoHeight()
	[
		CreateSubNodePanelSection()
	]
	+ SVerticalBox::Slot()
	.AutoHeight()
	[
		CreateNodeTagBox()
	];
}

TSharedRef<SWidget> SJointTreeFragmentNode::CreateSubNodePanelSection()
{
	if (!SubNodePanel.IsValid()) PopulateSubNodePanel();

	return SubNodePanel.ToSharedRef();
}

TSharedRef<SBorder> SJointTreeFragmentNode::CreateNodeBody(const bool bSphere)
{
	const TSharedRef<SBorder> Body = SJointGraphNodeSubNodeBase::CreateNodeBody(false);

	//No shadow: the debugger colors this border, which then shows as a ring around the node.
	NodeBodyBorderImage = FJointEditorStyle::Get().GetBrush("JointUI.Border.Empty");
	Body->SetBorderImage(NodeBodyBorderImage);
	Body->SetPadding(1.f);
	FocusRingInset = FMargin(0.f);

	return Body;
}

TSharedRef<SJointOutlineBorder> SJointTreeFragmentNode::CreateNodeBackground(const bool bSphere)
{
	return JointTreeGraphNode::MakeBackground(this);
}

FLinearColor SJointTreeFragmentNode::GetNodeBodyBackgroundColor() const
{
	return CheckWhetherNodeSelected() ? JointTreeNodeStyle::RowSelectedColor() : JointTreeNodeStyle::RowColor();
}

void SJointTreeFragmentNode::GetNodeColorScheme(const bool bIsSelected, FLinearColor& NormalColor, FLinearColor& HoverColor, FLinearColor& OutlineNormalColor, FLinearColor& OutlineHoverColor) const
{
	NormalColor = bIsSelected ? JointTreeNodeStyle::RowSelectedColor() : JointTreeNodeStyle::RowColor();
	HoverColor = bIsSelected ? JointTreeNodeStyle::RowSelectedColor() : JointTreeNodeStyle::RowHoverColor();
	OutlineNormalColor = bIsSelected ? JointTreeNodeStyle::SelectionColor() : JointTreeNodeStyle::RowColor();
	OutlineHoverColor = bIsSelected ? JointTreeNodeStyle::SelectionColor() : JointTreeNodeStyle::RowHoverColor();
}

void SJointTreeFragmentNode::PopulateSubNodePanel()
{
	SAssignNew(SubNodePanel, SVerticalBox)
	.Visibility(EVisibility::SelfHitTestInvisible);
}

void SJointTreeFragmentNode::ClearChildrenOnSubNodePanel() { JointTreeGraphNode::ClearPanel(this); }

void SJointTreeFragmentNode::AddSlateOnSubNodePanel(const TSharedRef<SWidget>& Slate) { JointTreeGraphNode::AddOnPanel(this, Slate, FMargin(0, 1)); }

END_SLATE_FUNCTION_BUILD_OPTIMIZATION

bool SJointTreeFragmentNode::IsTopLevel() const
{
	const UJointEdGraphNode* Node = GetCastedGraphNode();

	return !Node || !Node->ParentNode || !Node->ParentNode->IsSubNode();
}

bool SJointTreeFragmentNode::HasTreeBody() const
{
	const UJointEdGraphNode* Node = GetCastedGraphNode();
	if (!Node) return false;

	if (Node->SubNodes.Num() > 0) return true;
	if (NodeTagBox.IsValid() && NodeTagBox->GetVisibility() != EVisibility::Collapsed) return true;
	if (GetContentVisibility() == EVisibility::Collapsed) return false;

	return (CenterContentBox.IsValid() && CenterContentBox->NumSlots() > 0) || !Node->GetEdNodeSetting().PropertyDataForSimpleDisplayOnGraphNode.IsEmpty();
}

bool SJointTreeFragmentNode::IsTreeCollapsed() const
{
	return GetCastedGraphNode() && GetCastedGraphNode()->bTreeCollapsed;
}

void SJointTreeFragmentNode::SetTreeCollapsed(const bool bCollapsed)
{
	UJointEdGraphNode* Node = GetCastedGraphNode();
	if (!Node || Node->bTreeCollapsed == bCollapsed) return;

	const FScopedTransaction Transaction(bCollapsed ? LOCTEXT("Collapse", "Collapse node") : LOCTEXT("Expand", "Expand node"));
	Node->Modify();
	Node->bTreeCollapsed = bCollapsed;
}

FReply SJointTreeFragmentNode::OnChevronClicked()
{
	SetTreeCollapsed(!IsTreeCollapsed());

	return FReply::Handled();
}

EVisibility SJointTreeFragmentNode::GetChevronVisibility() const { return HasTreeBody() ? EVisibility::Visible : EVisibility::Hidden; }

const FSlateBrush* SJointTreeFragmentNode::GetChevronBrush() const
{
	return FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush("Icons.ChevronDown");
}

TOptional<FSlateRenderTransform> SJointTreeFragmentNode::GetChevronTransform() const
{
	const float Alpha = Drawer.IsValid() ? Drawer->GetOpenAlpha() : (IsTreeCollapsed() ? 0.f : 1.f);
	return FSlateRenderTransform(FQuat2D(FMath::DegreesToRadians(FMath::Lerp(-90.f, 0.f, Alpha))));
}

//The drawer opens and closes it (SJointTreeDrawer).
EVisibility SJointTreeFragmentNode::GetBodyVisibility() const { return HasTreeBody() ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed; }

namespace JointTreeDrawer
{
	constexpr float MoveSeconds = 0.25f;

	float ExpoOut(const float Alpha) { return Alpha >= 1.f ? 1.f : 1.f - FMath::Pow(2.f, -10.f * Alpha); }
}

void SJointTreeDrawer::Construct(const FArguments& InArgs)
{
	IsOpen = InArgs._IsOpen;
	bOpen = IsOpen.Get(true);
	OpenAlpha = OpenFrom = bOpen ? 1.f : 0.f;

	SetVisibility(TAttribute<EVisibility>::CreateSP(this, &SJointTreeDrawer::GetDrawerVisibility));

	ChildSlot
	[
		InArgs._Content.Widget
	];
}

void SJointTreeDrawer::SyncOpen()
{
	const bool bWanted = IsOpen.Get(true);
	if (bWanted == bOpen) return;

	bOpen = bWanted;
	OpenFrom = OpenAlpha;
	MoveElapsed = 0.f;
	SetClipping(EWidgetClipping::ClipToBounds);
	if (!MoveTimer.IsValid()) MoveTimer = RegisterActiveTimer(0.f, FWidgetActiveTimerDelegate::CreateSP(this, &SJointTreeDrawer::UpdateOpen));
}

EVisibility SJointTreeDrawer::GetDrawerVisibility() const
{
	//The state is read as Slate reads the visibility, before the layout: a close starts here, while the drawer still shows.
	const_cast<SJointTreeDrawer*>(this)->SyncOpen();
	return bOpen || OpenAlpha > 0.f ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed;
}

EActiveTimerReturnType SJointTreeDrawer::UpdateOpen(const double InCurrentTime, const float InDeltaTime)
{
	//A frame's step at most: the first delta of a timer can span the time before it (another clock).
	MoveElapsed += FMath::Min(InDeltaTime, 0.05f);
	const float Alpha = FMath::Clamp(MoveElapsed / JointTreeDrawer::MoveSeconds, 0.f, 1.f);
	OpenAlpha = FMath::Lerp(OpenFrom, bOpen ? 1.f : 0.f, JointTreeDrawer::ExpoOut(Alpha));
	ChildSlot.GetWidget()->SetRenderOpacity(FMath::Clamp(OpenAlpha * 1.5f, 0.f, 1.f));

	if (Alpha < 1.f) return EActiveTimerReturnType::Continue;

	FinishMove();
	return EActiveTimerReturnType::Stop;
}

void SJointTreeDrawer::FinishMove()
{
	OpenAlpha = bOpen ? 1.f : 0.f;
	ChildSlot.GetWidget()->SetRenderOpacity(1.f);
	SetClipping(EWidgetClipping::Inherit);
	if (MoveTimer.IsValid())
	{
		//Called from the timer too: it stops itself there.
		UnRegisterActiveTimer(MoveTimer.ToSharedRef());
		MoveTimer.Reset();
	}
}

FVector2D SJointTreeDrawer::ComputeDesiredSize(const float LayoutScaleMultiplier) const
{
	const FVector2D Content = FVector2D(ChildSlot.GetWidget()->GetDesiredSize());
	return FVector2D(Content.X, Content.Y * OpenAlpha);
}

void SJointTreeDrawer::OnArrangeChildren(const FGeometry& AllottedGeometry, FArrangedChildren& ArrangedChildren) const
{
	const TSharedRef<SWidget>& Content = ChildSlot.GetWidget();
	if (!ArrangedChildren.Accepts(Content->GetVisibility())) return;

	//At its full height, pushed up under the row by the part that is closed.
	const float Height = Content->GetDesiredSize().Y;
	ArrangedChildren.AddWidget(AllottedGeometry.MakeChild(Content, FVector2D(0.f, -(1.f - OpenAlpha) * Height), FVector2D(AllottedGeometry.GetLocalSize().X, Height)));
}

EVisibility SJointTreeFragmentNode::GetContentVisibility() const
{
	return GetSlateDetailLevel() == EJointEdSlateDetailLevel::SlateDetailLevel_Stow ? EVisibility::Collapsed : EVisibility::SelfHitTestInvisible;
}

EVisibility SJointTreeFragmentNode::GetCountVisibility() const
{
	return IsTreeCollapsed() && GetCastedGraphNode()->SubNodes.Num() > 0 ? EVisibility::Visible : EVisibility::Collapsed;
}

FText SJointTreeFragmentNode::GetCountText() const
{
	const int32 Count = GetCastedGraphNode() ? GetCastedGraphNode()->GetAllSubNodesInHierarchy().Num() : 0;

	return FText::FromString(FString::Printf(TEXT("+%d"), Count));
}

#undef LOCTEXT_NAMESPACE
