//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "EditorWidget/SJointPropertyTrayLayer.h"

#include "EditorWidget/SJointGraphPanel.h"
#include "GraphNode/SJointPropertyRows.h"
#include "GraphNode/SJointGraphNodeBase.h"
#include "Layout/ArrangedChildren.h"

SJointPropertyTrayLayer::SJointPropertyTrayLayer()
	: Trays(this)
{
}

void SJointPropertyTrayLayer::Construct(const FArguments& InArgs)
{
	Panel = InArgs._Panel;

	//The trays take the mouse; the rest of the layer lets it through to the panel.
	SetVisibility(EVisibility::SelfHitTestInvisible);

	if (const TSharedPtr<SJointGraphPanel> GraphPanel = Panel.Pin()) GraphPanel->SetPropertyTrayLayer(SharedThis(this));
}

void SJointPropertyTrayLayer::RefreshTrays()
{
	Trays.Empty();
	TrayRows.Reset();

	if (const TSharedPtr<SJointGraphPanel> GraphPanel = Panel.Pin())
	{
		for (const TWeakPtr<SJointPropertyRows>& WeakRows : GraphPanel->GetOpenPropertyTrays())
		{
			const TSharedPtr<SJointPropertyRows> Rows = WeakRows.Pin();
			const TSharedPtr<SWidget> Tray = Rows.IsValid() ? Rows->GetTrayWidget() : nullptr;
			if (!Tray.IsValid()) continue;

			Trays.Add(Tray.ToSharedRef());
			TrayRows.Add(Rows);
		}
	}
	Invalidate(EInvalidateWidgetReason::ChildOrder);
}

void SJointPropertyTrayLayer::OnArrangeChildren(const FGeometry& AllottedGeometry, FArrangedChildren& ArrangedChildren) const
{
	const TSharedPtr<SJointGraphPanel> GraphPanel = Panel.Pin();
	if (!GraphPanel.IsValid() || GraphPanel->GetCurrentLOD() <= EGraphRenderingLOD::LowDetail) return;

	//The layer covers the panel: the panel's local space is the layer's.
	const float Zoom = GraphPanel->GetZoomAmount();
	for (int32 Index = 0; Index < Trays.Num() && Index < TrayRows.Num(); ++Index)
	{
		const TSharedPtr<SJointPropertyRows> Rows = TrayRows[Index].Pin();
		FVector2D Position;
		float Width = 0.f;
		if (!Rows.IsValid() || !Rows->GetTrayPlacement(*GraphPanel, Position, Width)) continue;

		//Centered on the node at its own width (as wide as the node or wider, for rows that need it), or on the right of the node.
		const TSharedRef<SWidget> Tray = ConstCastSharedRef<SWidget>(Trays.GetChildAt(Index));
		const FVector2D Size = Tray->GetDesiredSize();
		ArrangedChildren.AddWidget(AllottedGeometry.MakeChild(Tray, Size, FSlateLayoutTransform(Zoom, Position - FVector2D(Rows->OpensTrayOnRight() ? 0.f : Size.X * 0.5f * Zoom, 0.f))));
	}
}

int32 SJointPropertyTrayLayer::OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements, const int32 LayerId, const FWidgetStyle& InWidgetStyle, const bool bParentEnabled) const
{
	const TSharedPtr<SJointGraphPanel> GraphPanel = Panel.Pin();
	if (GraphPanel.IsValid() && GraphPanel->GetCurrentLOD() > EGraphRenderingLOD::LowDetail)
	{
		for (const TWeakPtr<SJointGraphNodeBase>& Weak : GraphPanel->GetPropertyTrayFocusRings())
		{
			if (const TSharedPtr<SJointGraphNodeBase> Node = Weak.Pin()) Node->PaintPropertyTrayFocus(OutDrawElements, LayerId);
		}
	}
	return SPanel::OnPaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements, LayerId + 1, InWidgetStyle, bParentEnabled);
}

float SJointPropertyTrayLayer::GetRelativeLayoutScale(int32 ChildIndex, float LayoutScaleMultiplier) const
{
	//Laid out at the zoom it is painted at (text measured at that scale), as the panel does its nodes.
	const TSharedPtr<SJointGraphPanel> GraphPanel = Panel.Pin();
	return GraphPanel.IsValid() ? GraphPanel->GetZoomAmount() : 1.f;
}
