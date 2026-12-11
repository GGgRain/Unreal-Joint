//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Widgets/SPanel.h"
#include "Layout/Children.h"

class SJointGraphPanel;
class SJointPropertyRows;

/**
 * The layer of the property rows' trays (SJointPropertyRows, summary display) over a Joint graph panel: put it over the panel, the
 * same size (a slot of the panel's overlay that fills it, as SJointGraphEditorImpl does).
 *
 * The trays are its children: Slate lays them out, paints them, hit tests them and routes events to them as any widget, so where a
 * tray's widgets are painted is where the mouse finds them. It places each open tray under its node (on its right, on the Tree style) as the panel places its nodes
 * (their graph position, the view offset and the zoom), and lays it out at the panel's zoom. Over the panel, it paints them over every
 * node and wire. The rest of it lets the mouse through to the panel.
 */
class JOINTEDITOR_API SJointPropertyTrayLayer : public SPanel
{
public:

	SLATE_BEGIN_ARGS(SJointPropertyTrayLayer) {}
		SLATE_ARGUMENT(TSharedPtr<SJointGraphPanel>, Panel)
	SLATE_END_ARGS()

	SJointPropertyTrayLayer();

	void Construct(const FArguments& InArgs);

	/** The panel's open trays changed: they become the children. */
	void RefreshTrays();

	virtual FChildren* GetChildren() override { return &Trays; }
	virtual void OnArrangeChildren(const FGeometry& AllottedGeometry, FArrangedChildren& ArrangedChildren) const override;
	virtual float GetRelativeLayoutScale(int32 ChildIndex, float LayoutScaleMultiplier) const override;

	/** The rings around the nodes of the open trays (SJointGraphPanel::GetPropertyTrayFocusRings), then the trays over them. */
	virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry, const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements, int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override;

protected:

	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D::ZeroVector; }

private:

	TWeakPtr<SJointGraphPanel> Panel;
	TSlotlessChildren<SWidget> Trays;

	/** The rows of each child, in the same order. */
	TArray<TWeakPtr<SJointPropertyRows>> TrayRows;
};
