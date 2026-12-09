//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "GraphNode/SJointTreeNodePicker.h"

#include "GraphNode/JointTreeNodeStyle.h"
#include "JointEditorStyle.h"
#include "Module/Volt_ASM_InterpRenderOpacity.h"
#include "VoltDecl.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "SJointTreeNodePicker"

void SJointTreeNodePicker::Construct(const FArguments& InArgs)
{
	OnHoveredDelegate = InArgs._OnHovered;
	OnUnhoveredDelegate = InArgs._OnUnhovered;

	SetCanTick(false);

	const TSharedRef<SHorizontalBox> ButtonBox = SNew(SHorizontalBox);

	const auto AddButton = [&ButtonBox](const FOnClicked& OnClicked, const FName& Icon, const FText& ToolTip, const FLinearColor& Color = FLinearColor::White)
	{
		ButtonBox->AddSlot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SButton)
			.ButtonStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "SimpleButton")
			.ContentPadding(FMargin(3.f, 0.f))
			.IsFocusable(false)
			.ToolTipText(ToolTip)
			.OnClicked(OnClicked)
			[
				SNew(SImage)
				.DesiredSizeOverride(FVector2D(12, 12))
				.ColorAndOpacity(Color)
				.Image(FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush(Icon))
			]
		];
	};

	AddButton(InArgs._OnPick, "Icons.EyeDropper", LOCTEXT("Pick", "Pick a node on the graph."));
	AddButton(InArgs._OnGoTo, "Icons.ArrowRight", LOCTEXT("GoTo", "Go to the node."));
	AddButton(InArgs._OnCopy, "GenericCommands.Copy", LOCTEXT("Copy", "Copy the node pointer."));
	AddButton(InArgs._OnPaste, "GenericCommands.Paste", LOCTEXT("Paste", "Paste a node pointer."));
	AddButton(InArgs._OnClear, "Icons.Unlink", LOCTEXT("Clear", "Clear the node pointer."), FLinearColor(1.f, 0.5f, 0.3f));

	const TAttribute<FText> Text = InArgs._Text;
	const TAttribute<FText> SubText = InArgs._SubText;

	SetToolTipText(TAttribute<FText>::CreateLambda([Text, SubText]()
	{
		const FText Main = Text.Get(FText::GetEmpty());
		const FText Sub = SubText.Get(FText::GetEmpty());
		return Sub.IsEmpty() ? Main : FText::Format(INVTEXT("{0}\n{1}"), Main, Sub);
	}));

	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot()
		[
			JointTreeNodeStyle::MakeWell(
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(0, 0, 6, 0)
				[
					SNew(SBox).WidthOverride(JointTreeNodeStyle::AccentWidth).HeightOverride(12.f)
					[
						SNew(SImage)
						.Image(FJointEditorStyle::Get().GetBrush("JointUI.Tree.Accent"))
						.ColorAndOpacity(InArgs._Accent)
					]
				]
				+ SHorizontalBox::Slot().FillWidth(1).VAlign(VAlign_Center)
				[
					JointTreeNodeStyle::MakeValueText(Text)
				]
				)
		]
		//Over the text's end, not next to it: the text keeps its width when they come.
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Fill).Padding(1)
		[
			SAssignNew(Buttons, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Border.Round"))
			.BorderBackgroundColor(JointTreeNodeStyle::RowHoverColor())
			.Padding(0)
			.VAlign(VAlign_Center)
			[
				ButtonBox
			]
		]
		+ SOverlay::Slot()
		[
			SAssignNew(Flash, SImage)
			.Visibility(EVisibility::HitTestInvisible)
			.Image(FJointEditorStyle::Get().GetBrush("JointUI.Border.Round"))
			.RenderOpacity(0.f)
		]
	];
}

void SJointTreeNodePicker::OnMouseEnter(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	SCompoundWidget::OnMouseEnter(MyGeometry, MouseEvent);

	Buttons->SetVisibility(EVisibility::Visible);
	OnHoveredDelegate.ExecuteIfBound();
}

void SJointTreeNodePicker::OnMouseLeave(const FPointerEvent& MouseEvent)
{
	SCompoundWidget::OnMouseLeave(MouseEvent);

	Buttons->SetVisibility(EVisibility::Collapsed);
	OnUnhoveredDelegate.ExecuteIfBound();
}

void SJointTreeNodePicker::Blink()
{
	VOLT_STOP_ANIM(FlashTrack);
	Flash->SetRenderOpacity(0.5f);

	const UVoltAnimation* Animation = VOLT_MAKE_ANIMATION()(
		VOLT_MAKE_MODULE(UVolt_ASM_InterpRenderOpacity)
		.InterpolationMode(EVoltInterpMode::AlphaBased)
		.TargetOpacity(0.f)
		.AlphaBasedDuration(0.4f)
		.AlphaBasedEasingFunction(EEasingFunc::ExpoOut)
	);
	FlashTrack = VOLT_PLAY_ANIM(Flash, Animation);
}

#undef LOCTEXT_NAMESPACE
