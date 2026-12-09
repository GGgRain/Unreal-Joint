//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Input/Reply.h"
#include "Styling/SlateColor.h"
#include "VoltAnimationManager.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SCompoundWidget.h"

class SImage;

/**
 * The value of a node pointer on the Tree visual style: a line high, with the accent of the node, its name, and the actions
 * (pick, go to, copy, paste, clear) over its right end while the mouse is over it.
 */
class JOINTEDITOR_API SJointTreeNodePicker : public SCompoundWidget
{
public:

	SLATE_BEGIN_ARGS(SJointTreeNodePicker) : _Accent(FLinearColor::Gray) {}
		SLATE_ATTRIBUTE(FText, Text)
		/** A second line of the tooltip. */
		SLATE_ATTRIBUTE(FText, SubText)
		SLATE_ATTRIBUTE(FSlateColor, Accent)
		SLATE_EVENT(FOnClicked, OnPick)
		SLATE_EVENT(FOnClicked, OnGoTo)
		SLATE_EVENT(FOnClicked, OnCopy)
		SLATE_EVENT(FOnClicked, OnPaste)
		SLATE_EVENT(FOnClicked, OnClear)
		SLATE_EVENT(FSimpleDelegate, OnHovered)
		SLATE_EVENT(FSimpleDelegate, OnUnhovered)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);

	virtual void OnMouseEnter(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual void OnMouseLeave(const FPointerEvent& MouseEvent) override;

	/** Turn white at once, then fade the white out. */
	void Blink();

private:

	TSharedPtr<SWidget> Buttons;
	TSharedPtr<SImage> Flash;
	FVoltAnimationTrack FlashTrack;
	FSimpleDelegate OnHoveredDelegate;
	FSimpleDelegate OnUnhoveredDelegate;
};
