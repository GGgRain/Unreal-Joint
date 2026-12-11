//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "GraphNode/SJointPropertyRows.h"
#include "Components/ActorComponent.h"
#include "GameFramework/Actor.h"
#include "GraphNode/JointTreeNodeStyle.h"
#include "PropertyCustomizationHelpers.h"

#include "IDetailTreeNode.h"
#include "IDetailCustomization.h"
#include "Misc/EngineVersionComparison.h"
#include "Node/JointNodeBase.h"
#include "IPropertyRowGenerator.h"
#include "JointEdGraphNode.h"
#include "JointEdGraphNodesCustomization.h"
#include "JointEditorSettings.h"
#include "JointEditorStyle.h"
#include "JointEditorToolkit.h"
#include "HAL/PlatformApplicationMisc.h"
#include "PropertyEditorModule.h"
#include "PropertyHandle.h"
#include "ScopedTransaction.h"
#include "SGraphPanel.h"
#include "VoltDecl.h"
#include "EditorWidget/SJointGraphPanel.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "GraphNode/SJointGraphNodeBase.h"
#if __has_include("Misc/TransactionObjectEvent.h")
#include "Misc/TransactionObjectEvent.h"
#else
#include "Misc/ITransaction.h" // FTransactionObjectEvent before 5.1
#endif
#include "Module/Volt_ASM_InterpBackgroundColor.h"
#include "Module/Volt_ASM_InterpRenderOpacity.h"
#include "Module/Volt_ASM_InterpWidgetTransform.h"
#include "Modules/ModuleManager.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "UObject/UObjectGlobals.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SPanel.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Brushes/SlateRoundedBoxBrush.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Text/STextBlock.h"

#define LOCTEXT_NAMESPACE "SJointPropertyRows"

namespace JointPropertyRowsDefs
{
	constexpr float IndentPerDepth = 12.f;
	constexpr float ExpanderSize = 12.f;
	const FMargin CellPadding(2.f, 1.f);
	constexpr float NameColumnMinWidth = 80.f;

	/** The part of a row's width for the name (the rest is for the value), as the columns of a details view. */
	constexpr float NameColumnRatio = 0.35f;

	/** The most of a name's width a row makes room for: a longer name is cut (its tooltip shows it). */
	constexpr float NameColumnMaxDesiredWidth = 120.f;

	/** The height of a row, to stand in for rows not made yet. */
	constexpr float EstimatedRowHeight = 22.f;

	const FLinearColor RestColor(1.f, 1.f, 1.f, 0.f);
	const FLinearColor HoverColor(1.f, 1.f, 1.f, 0.055f);
	/** The white of a pulse, over the row's widgets. */
	const FLinearColor PulseColor(1.f, 1.f, 1.f, 0.5f);
	constexpr float PulseSeconds = 0.6f;

	//The motion (the design's motion spec; Volt, alpha based).
	constexpr float HoverInSeconds = 0.22f;
	constexpr float HoverOutSeconds = 0.3f;
	constexpr float ArrowSeconds = 0.35f;
	constexpr float TrayOpenSeconds = 0.4f;
	constexpr float TrayCloseDelay = 0.25f;
	/** On the Tree style, how long the mouse stays on a node before its tray takes the place of another's: it may be on its way there. */
	constexpr float TraySwitchDelay = 0.15f;
	constexpr float TrayCloseSeconds = 0.2f;
	/** The tray on the right (Tree) closes this much faster: its wait and its motion. */
	constexpr float RightTrayCloseSpeed = 2.f;
	constexpr float ChipOutSeconds = 0.3f;
	constexpr float PinInSeconds = 0.4f;
	constexpr float PinOutSeconds = 0.25f;
	constexpr float PinHoverScale = 1.15f;
	constexpr float PinRestOpacity = 0.35f;
	/** The least width of a node pointer's picker (its value), so the node's name shows. */
	constexpr float NodePointerPickerMinWidth = 140.f;
	/** The most of a value widget's least width a chip keeps. */
	constexpr float ChipValueMinWidth = 60.f;
	/** A chip opens the tray, then flashes its property's row this much later. */
	constexpr float FocusFlashDelay = 0.12f;

	/** The tray is as wide as the node, but not narrower than this. */
	constexpr float MinTrayWidth = 260.f;

	/** The gap between a node and the tray on its right: the output pins stick out of the node, and stay usable. */
	constexpr float TrayRightGap = 18.f;

	FLinearColor Srgb(const uint8 R, const uint8 G, const uint8 B) { return FLinearColor(FColor(R, G, B)); }
	const FLinearColor ChipColor = Srgb(0x2E, 0x2E, 0x34);
	const FLinearColor ChipHoverColor = Srgb(0x3A, 0x3A, 0x42);
	const FLinearColor TrayColor = Srgb(0x1E, 0x1E, 0x22);
	const FLinearColor TrayOutlineColor = Srgb(0x3A, 0x3A, 0x42);
	const FLinearColor LabelColor = Srgb(0xA9, 0xA9, 0xB0);
	const FLinearColor ValueColor = Srgb(0xF0, 0xF0, 0xF0);
	const FLinearColor MutedColor = Srgb(0x75, 0x75, 0x7E);

	const FSlateBrush* WhiteBrush() { return FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush("WhiteBrush"); }

	/** A capsule: its corners rounded by half its height, whatever its height (a fixed radius larger than that squashes the ends). */
	const FSlateBrush* CapsuleBrush()
	{
		static const FSlateRoundedBoxBrush Brush(FLinearColor::White);
		return &Brush;
	}

	bool IsSameOrInside(const UObject* Changed, const UObject* Object)
	{
		return Changed && Object && (Changed == Object || Changed->IsIn(Object));
	}

	FWidgetTransform MakeTransform(const FVector2D Translation, const float Scale, const float Angle)
	{
		return FWidgetTransform(Translation, FVector2D(Scale, Scale), FVector2D::ZeroVector, Angle);
	}

	FVoltAnimationTrack PlayColor(const TSharedPtr<SWidget>& Border, const FLinearColor& Target, const float Seconds, const EEasingFunc::Type Easing)
	{
		const UVoltAnimation* Animation = VOLT_MAKE_ANIMATION()(
			VOLT_MAKE_MODULE(UVolt_ASM_InterpBackgroundColor)
			.InterpolationMode(EVoltInterpMode::AlphaBased)
			.TargetColor(Target)
			.AlphaBasedDuration(Seconds)
			.AlphaBasedEasingFunction(Easing)
		);
		return VOLT_PLAY_ANIM(Border, Animation);
	}

	/** Volt starts a transform from the one it set last, not from the widget's: give the start when it was set otherwise. */
	FVoltAnimationTrack PlayTransform(const TSharedPtr<SWidget>& Widget, const FWidgetTransform& Target, const float Seconds, const EEasingFunc::Type Easing, const TOptional<FWidgetTransform>& Start = TOptional<FWidgetTransform>())
	{
		const UVoltAnimation* Animation = VOLT_MAKE_ANIMATION()(
			VOLT_MAKE_MODULE(UVolt_ASM_InterpWidgetTransform)
			.InterpolationMode(EVoltInterpMode::AlphaBased)
			.bUseStartWidgetTransform(Start.IsSet())
			.StartWidgetTransform(Start.Get(FWidgetTransform()))
			.TargetWidgetTransform(Target)
			.AlphaBasedDuration(Seconds)
			.AlphaBasedEasingFunction(Easing)
		);
		return VOLT_PLAY_ANIM(Widget, Animation);
	}

	FVoltAnimationTrack PlayOpacity(const TSharedPtr<SWidget>& Widget, const float Target, const float Seconds, const EEasingFunc::Type Easing)
	{
		const UVoltAnimation* Animation = VOLT_MAKE_ANIMATION()(
			VOLT_MAKE_MODULE(UVolt_ASM_InterpRenderOpacity)
			.InterpolationMode(EVoltInterpMode::AlphaBased)
			.TargetOpacity(Target)
			.AlphaBasedDuration(Seconds)
			.AlphaBasedEasingFunction(Easing)
		);
		return VOLT_PLAY_ANIM(Widget, Animation);
	}
}

/**
 * The two parts of a property row, the name and the value, side by side at a fixed ratio of the width (as the columns of a details
 * view), so the rows line up. It wants the width that gives each part its own desired width at that ratio; narrower (a node of a
 * fixed size), both parts shrink at the ratio.
 */
class SJointPropertyRowColumns : public SPanel
{
public:

	SLATE_BEGIN_ARGS(SJointPropertyRowColumns) {}
	SLATE_END_ARGS()

	SJointPropertyRowColumns() : Children(this) {}

	void Construct(const FArguments& InArgs, const TSharedRef<SWidget>& Name, const TSharedRef<SWidget>& Value)
	{
		Children.Add(Name);
		Children.Add(Value);
	}

	virtual FChildren* GetChildren() override { return &Children; }

	virtual void OnArrangeChildren(const FGeometry& AllottedGeometry, FArrangedChildren& ArrangedChildren) const override
	{
		const FVector2D Size = AllottedGeometry.GetLocalSize();
		const float NameWidth = Size.X * JointPropertyRowsDefs::NameColumnRatio;
		const TSharedRef<SWidget> Name = ConstCastSharedRef<SWidget>(Children.GetChildAt(0));
		const TSharedRef<SWidget> Value = ConstCastSharedRef<SWidget>(Children.GetChildAt(1));
		ArrangedChildren.AddWidget(AllottedGeometry.MakeChild(Name, FVector2D(0.f, 0.f), FVector2D(NameWidth, Size.Y)));
		ArrangedChildren.AddWidget(AllottedGeometry.MakeChild(Value, FVector2D(NameWidth, 0.f), FVector2D(Size.X - NameWidth, Size.Y)));
	}

protected:

	virtual FVector2D ComputeDesiredSize(float) const override
	{
		const FVector2D Name = Children.GetChildAt(0)->GetDesiredSize();
		const float NameWidth = FMath::Min<float>(Name.X, JointPropertyRowsDefs::NameColumnMaxDesiredWidth);
		const FVector2D Value = Children.GetChildAt(1)->GetDesiredSize();
		const float Ratio = JointPropertyRowsDefs::NameColumnRatio;
		return FVector2D(FMath::Max(NameWidth / Ratio, Value.X / (1.f - Ratio)), FMath::Max(Name.Y, Value.Y));
	}

private:

	TSlotlessChildren<SWidget> Children;
};

/**
 * A cell of a property row (its name or its value): the editing input of the row. It holds the cell's widgets, so the clicks the
 * widgets leave unhandled come here, as in a details view row.
 */
class SJointPropertyRowCell : public SCompoundWidget
{
public:

	SLATE_BEGIN_ARGS(SJointPropertyRowCell) {}
		SLATE_DEFAULT_SLOT(FArguments, Content)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, const TSharedRef<FJointPropertyRowState>& InRow)
	{
		Row = InRow;

		TSharedPtr<SBorder> Border;
		TSharedPtr<SImage> Flash;
		ChildSlot
		[
			SNew(SOverlay)
			+ SOverlay::Slot()
			[
				SAssignNew(Border, SBorder)
				.BorderImage(JointPropertyRowsDefs::WhiteBrush())
				.BorderBackgroundColor(JointPropertyRowsDefs::RestColor)
				.Padding(JointPropertyRowsDefs::CellPadding)
				.VAlign(VAlign_Center)
				[
					InArgs._Content.Widget
				]
			]
			+ SOverlay::Slot()
			[
				SAssignNew(Flash, SImage)
				.Visibility(EVisibility::HitTestInvisible)
				.Image(JointPropertyRowsDefs::WhiteBrush())
				.ColorAndOpacity(JointPropertyRowsDefs::PulseColor)
				.RenderOpacity(0.f)
			]
		];
		InRow->Cells.Add(Border);
		InRow->Flashes.Add(Flash);
	}

	virtual void OnMouseEnter(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
	{
		SCompoundWidget::OnMouseEnter(MyGeometry, MouseEvent);
		if (const TSharedPtr<FJointPropertyRowState> State = Row.Pin()) State->SetHovered(true);
	}

	virtual void OnMouseLeave(const FPointerEvent& MouseEvent) override
	{
		SCompoundWidget::OnMouseLeave(MouseEvent);
		if (const TSharedPtr<FJointPropertyRowState> State = Row.Pin()) State->SetHovered(false);
	}

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
	{
		//Take the presses of the row's inputs (right click, Shift + left click), so their release comes here and not to the graph
		//panel (which would pan, select or drag). A plain left click goes on to the node.
		const FKey Button = MouseEvent.GetEffectingButton();
		if (Button == EKeys::RightMouseButton || (Button == EKeys::LeftMouseButton && MouseEvent.IsShiftDown())) return FReply::Handled();
		return FReply::Unhandled();
	}

	virtual FReply OnMouseButtonUp(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
	{
		const TSharedPtr<FJointPropertyRowState> State = Row.Pin();
		if (!State.IsValid()) return FReply::Unhandled();

		//As a details view row: Shift + right click copies, Shift + left click pastes.
		if (MouseEvent.IsShiftDown())
		{
			if (MouseEvent.GetEffectingButton() == EKeys::RightMouseButton)
			{
				State->Copy();
				return FReply::Handled();
			}
			if (MouseEvent.GetEffectingButton() == EKeys::LeftMouseButton && State->CanPaste())
			{
				State->Paste();
				return FReply::Handled();
			}
		}
		else if (MouseEvent.GetEffectingButton() == EKeys::RightMouseButton)
		{
			const FWidgetPath WidgetPath = MouseEvent.GetEventPath() != nullptr ? *MouseEvent.GetEventPath() : FWidgetPath();
			FSlateApplication::Get().PushMenu(AsShared(), WidgetPath, State->MakeContextMenu(), MouseEvent.GetScreenSpacePosition(), FPopupTransitionEffect::ContextMenu);
			return FReply::Handled();
		}
		return FReply::Unhandled();
	}

private:

	TWeakPtr<FJointPropertyRowState> Row;
};

/**
 * The tray of the summary display: painted by SJointGraphPanel over the graph, under the node. It tells its rows widget when the
 * mouse is over it, and takes the clicks its rows leave, so the graph panel doesn't select, deselect or pan under it.
 */
class SJointPropertyTray : public SCompoundWidget
{
public:

	SLATE_BEGIN_ARGS(SJointPropertyTray) {}
		SLATE_DEFAULT_SLOT(FArguments, Content)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs, const TSharedRef<SJointPropertyRows>& InOwner)
	{
		Owner = InOwner;

		//Its content slides out from under the node: clipped to the tray's place.
		SetClipping(EWidgetClipping::ClipToBounds);

		//Never in the way of a drag and drop: what is dragged goes to the nodes under it (a tray on the right covers the next node).
		SetVisibility(TAttribute<EVisibility>::CreateLambda([]()
		{
			return FSlateApplication::Get().IsDragDropping() ? EVisibility::HitTestInvisible : EVisibility::Visible;
		}));
		ChildSlot[ InArgs._Content.Widget ];
	}

	virtual void OnMouseEnter(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
	{
		SCompoundWidget::OnMouseEnter(MyGeometry, MouseEvent);
		if (const TSharedPtr<SJointPropertyRows> Rows = Owner.Pin()) Rows->SetTrayHovered(true);
	}

	virtual void OnMouseLeave(const FPointerEvent& MouseEvent) override
	{
		SCompoundWidget::OnMouseLeave(MouseEvent);
		if (const TSharedPtr<SJointPropertyRows> Rows = Owner.Pin()) Rows->SetTrayHovered(false);
	}

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override { return FReply::Handled(); }
	virtual FReply OnMouseButtonUp(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override { return FReply::Handled(); }
	virtual FReply OnMouseButtonDoubleClick(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override { return FReply::Handled(); }

private:

	TWeakPtr<SJointPropertyRows> Owner;
};

//FJointPropertyRowState

void FJointPropertyRowState::Copy()
{
	if (Actions.CopyMenuAction.ExecuteAction.IsBound())
	{
		Actions.CopyMenuAction.Execute();
		Pulse();
		return;
	}

	FString Value;
	if (Handle.IsValid() && Handle->IsValidHandle() && Handle->GetValueAsFormattedString(Value, PPF_Copy) == FPropertyAccess::Success)
	{
		FPlatformApplicationMisc::ClipboardCopy(*Value);
		Pulse();
	}
}

bool FJointPropertyRowState::CanPaste() const
{
	if (Actions.PasteMenuAction.ExecuteAction.IsBound()) return Actions.PasteMenuAction.CanExecute();
	if (!Handle.IsValid() || !Handle->IsValidHandle() || Handle->IsEditConst()) return false;

	FString Clipboard;
	FPlatformApplicationMisc::ClipboardPaste(Clipboard);
	return !Clipboard.IsEmpty();
}

void FJointPropertyRowState::Paste()
{
	if (Actions.PasteMenuAction.ExecuteAction.IsBound())
	{
		Actions.PasteMenuAction.Execute();
		Pulse();
		return;
	}
	if (!CanPaste()) return;

	FString Clipboard;
	FPlatformApplicationMisc::ClipboardPaste(Clipboard);

	FScopedTransaction Transaction(LOCTEXT("PasteProperty", "Paste Property"));
	if (Handle->SetValueFromFormattedString(Clipboard, EPropertyValueSetFlags::InstanceObjects) == FPropertyAccess::Success) Pulse();
	else Transaction.Cancel();
}

bool FJointPropertyRowState::CanReset() const
{
	if (!Handle.IsValid() || !Handle->IsValidHandle()) return false;
	if (Handle->HasMetaData(TEXT("NoResetToDefault")) || Handle->GetInstanceMetaData(TEXT("NoResetToDefault"))) return false;
	return Handle->CanResetToDefault();
}

void FJointPropertyRowState::Reset()
{
	if (!CanReset()) return;

	Handle->ResetToDefault();
	Pulse();
	UpdateResetButton();
}

void FJointPropertyRowState::UpdateResetButton()
{
	if (const TSharedPtr<SWidget> Button = ResetButton.Pin())
	{
		//Hidden, not collapsed: the value column keeps its width.
		Button->SetVisibility(CanReset() ? EVisibility::Visible : EVisibility::Hidden);
	}
}

void FJointPropertyRowState::UpdatePinButton(const bool bAnimate)
{
	using namespace JointPropertyRowsDefs;

	if (const TSharedPtr<SImage> Image = PinImage.Pin())
	{
		Image->SetImage(FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush(bPinned ? "Icons.Pinned" : "Icons.Unpinned"));
	}

	const TSharedPtr<SWidget> Button = PinButton.Pin();
	if (!Button.IsValid()) return;

	const float Opacity = bPinned || HoveredCells > 0 ? 1.f : PinRestOpacity;
	VOLT_STOP_ANIM(PinTrack);
	if (bAnimate) PinTrack = PlayOpacity(Button, Opacity, PinInSeconds, EEasingFunc::CircularOut);
	else Button->SetRenderOpacity(Opacity);
}

void FJointPropertyRowState::SetHovered(const bool bInHovered)
{
	HoveredCells = FMath::Max(0, HoveredCells + (bInHovered ? 1 : -1));
	ApplyRestColor();
	UpdatePinButton(true);
	if (const TSharedPtr<SWidget> Hovering = HoverActions.Pin()) Hovering->SetVisibility(HoveredCells > 0 ? EVisibility::SelfHitTestInvisible : EVisibility::Collapsed);
}

FLinearColor FJointPropertyRowState::GetRestColor() const
{
	using namespace JointPropertyRowsDefs;
	return HoveredCells > 0 ? HoverColor : RestColor;
}

void FJointPropertyRowState::ApplyRestColor()
{
	using namespace JointPropertyRowsDefs;

	for (FVoltAnimationTrack& Track : HoverTracks) VOLT_STOP_ANIM(Track);
	HoverTracks.Reset();

	const bool bHovered = HoveredCells > 0;
	const FLinearColor Color = GetRestColor();
	for (const TWeakPtr<SBorder>& Cell : Cells)
	{
		if (const TSharedPtr<SBorder> Border = Cell.Pin())
		{
			HoverTracks.Add(PlayColor(Border, Color, bHovered ? HoverInSeconds : HoverOutSeconds, EEasingFunc::ExpoOut));
		}
	}
}

void FJointPropertyRowState::Pulse()
{
	for (FVoltAnimationTrack& Track : PulseTracks) VOLT_STOP_ANIM(Track);
	PulseTracks.Reset();

	for (const TWeakPtr<SWidget>& WeakFlash : Flashes)
	{
		const TSharedPtr<SWidget> Flash = WeakFlash.Pin();
		if (!Flash.IsValid()) continue;

		//White at once (the start is set: Volt would start from the opacity it last set), then fading out: slow first, faster at the end.
		const UVoltAnimation* Animation = VOLT_MAKE_ANIMATION()(
			VOLT_MAKE_MODULE(UVolt_ASM_InterpRenderOpacity)
			.InterpolationMode(EVoltInterpMode::AlphaBased)
			.bUseStartOpacity(true)
			.StartOpacity(1.f)
			.TargetOpacity(0.f)
			.AlphaBasedDuration(JointPropertyRowsDefs::PulseSeconds)
			.AlphaBasedEasingFunction(EEasingFunc::EaseIn)
			.AlphaBasedBlendExp(2.5)
		);
		PulseTracks.Add(VOLT_PLAY_ANIM(Flash, Animation));
	}
}

TSharedRef<SWidget> FJointPropertyRowState::MakeContextMenu()
{
	FMenuBuilder Menu(true, nullptr);
	const TSharedRef<FJointPropertyRowState> This = AsShared();

	Menu.BeginSection(NAME_None, LOCTEXT("Edit", "Edit"));
	Menu.AddMenuEntry(LOCTEXT("Copy", "Copy"), LOCTEXT("CopyTooltip", "Copy the value (Shift + right click)."),
		FSlateIcon(FAppStyle::GetAppStyleSetName(), "GenericCommands.Copy"),
		FUIAction(FExecuteAction::CreateSP(This, &FJointPropertyRowState::Copy)));
	Menu.AddMenuEntry(LOCTEXT("Paste", "Paste"), LOCTEXT("PasteTooltip", "Paste the value (Shift + left click)."),
		FSlateIcon(FAppStyle::GetAppStyleSetName(), "GenericCommands.Paste"),
		FUIAction(FExecuteAction::CreateSP(This, &FJointPropertyRowState::Paste), FCanExecuteAction::CreateSP(This, &FJointPropertyRowState::CanPaste)));
	Menu.AddMenuEntry(LOCTEXT("ResetToDefault", "Reset to Default"), LOCTEXT("ResetToDefaultTooltip", "Reset the value to its default."),
		FSlateIcon(FAppStyle::GetAppStyleSetName(), "PropertyWindow.DiffersFromDefault"),
		FUIAction(FExecuteAction::CreateSP(This, &FJointPropertyRowState::Reset), FCanExecuteAction::CreateSP(This, &FJointPropertyRowState::CanReset)));
	Menu.EndSection();

	if (Handle.IsValid() && Handle->IsValidHandle())
	{
		const FString DisplayName = Handle->GetPropertyDisplayName().ToString();
		const FString InternalName = Handle->GetProperty() ? Handle->GetProperty()->GetName() : FString();

		Menu.BeginSection(NAME_None, LOCTEXT("Names", "Names"));
		Menu.AddMenuEntry(LOCTEXT("CopyDisplayName", "Copy Display Name"), FText::FromString(DisplayName), FSlateIcon(),
			FUIAction(FExecuteAction::CreateLambda([DisplayName]() { FPlatformApplicationMisc::ClipboardCopy(*DisplayName); })));
		Menu.AddMenuEntry(LOCTEXT("CopyInternalName", "Copy Internal Name"), FText::FromString(InternalName), FSlateIcon(),
			FUIAction(FExecuteAction::CreateLambda([InternalName]() { FPlatformApplicationMisc::ClipboardCopy(*InternalName); })));
		Menu.EndSection();
	}

	if (!Actions.CustomMenuItems.IsEmpty())
	{
		Menu.BeginSection(NAME_None);
		for (const FNodeWidgetActionsCustomMenuData& Item : Actions.CustomMenuItems) Menu.AddMenuEntry(Item.Name, Item.Tooltip, Item.SlateIcon, Item.Action);
		Menu.EndSection();
	}

	return Menu.MakeWidget();
}

//SJointPropertyRows

void SJointPropertyRows::Construct(const FArguments& InArgs)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(SJointPropertyRows_Construct);

	OwnerGraphNode = InArgs._OwnerGraphNode;
	Object = InArgs._Object;
	StyleOverride = InArgs._Style;
	if (const TSharedPtr<SJointGraphNodeBase> Owner = OwnerGraphNode.Pin())
	{
		bTreeNode = Owner->IsTreeStyle();
	}
	EdNode = Object.IsValid() ? Cast<UJointEdGraphNode>(Object->EdGraphNode.Get()) : nullptr;
	for (const FJointGraphNodePropertyData& Data : InArgs._PropertyData)
	{
		PropertyNames.AddUnique(Data.PropertyName);
		if (Data.bAlwaysShowOnNode) ClassPinnedProperties.Add(Data.PropertyName);
	}

	SetVisibility(EVisibility::SelfHitTestInvisible);

	ChildSlot
	[
		SNew(SWidgetSwitcher)
		.WidgetIndex(this, &SJointPropertyRows::GetSwitcherIndex)
		+ SWidgetSwitcher::Slot()
		[
			SAssignNew(FullDetail, SBorder)
			.BorderImage(FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush(bTreeNode ? "NoBrush" : "Brushes.Panel"))
			.Padding(FMargin(2.f, 2.f))
			.Clipping(EWidgetClipping::ClipToBounds)
			[
				SAssignNew(RowBox, SVerticalBox)
			]
		]
		+ SWidgetSwitcher::Slot()
		[
			//Low detail: the size of the rows, nothing painted.
			SNew(SBox)
			.WidthOverride(this, &SJointPropertyRows::GetLowDetailWidth)
			.HeightOverride(this, &SJointPropertyRows::GetLowDetailHeight)
		]
	];

	if (!Object.IsValid() || PropertyNames.IsEmpty()) return;

	if (InArgs._bDeferUntilShown) RegisterActiveTimer(0.f, FWidgetActiveTimerDelegate::CreateSP(this, &SJointPropertyRows::HandleFirstShow));
	else Build();
}

EActiveTimerReturnType SJointPropertyRows::HandleFirstShow(double InCurrentTime, float InDeltaTime)
{
	//Active timers run when their widget is painted: here the node is on screen. Wait for full detail.
	if (UseLowDetail()) return EActiveTimerReturnType::Continue;

	if (Object.IsValid() && !IsBuilt()) Build();
	return EActiveTimerReturnType::Stop;
}

void SJointPropertyRows::Build()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(SJointPropertyRows_Build);

	Generator = MakeGenerator();
	//The node's rows. (Not Rebuild: the tray's generator refreshes the tray's.)
	Generator->OnRowsRefreshed().AddSP(this, &SJointPropertyRows::RebuildBodyRows);
	Generator->SetObjects({Object.Get()});
	if (BodyRows.IsEmpty() && ChipCount == 0) Rebuild();

	PropertyChangedHandle = FCoreUObjectDelegates::OnObjectPropertyChanged.AddSP(this, &SJointPropertyRows::OnObjectPropertyChanged);
	TransactedHandle = FCoreUObjectDelegates::OnObjectTransacted.AddSP(this, &SJointPropertyRows::OnObjectTransacted);
}

TSharedRef<IPropertyRowGenerator> SJointPropertyRows::MakeGenerator()
{
	FPropertyEditorModule& PropertyEditorModule = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
	const TSharedRef<IPropertyRowGenerator> NewGenerator = PropertyEditorModule.CreatePropertyRowGenerator(FPropertyRowGeneratorArgs());

	//The generator ticks always; skip its validation of every property node in every tick. Changes in structure refresh it instead.
#if UE_VERSION_OLDER_THAN(5, 1, 0)
	//Before 5.1 the rows can't be listed ignoring their visibility: hidden rows (properties not editable on instances) come with no layout that hides them.
	NewGenerator->RegisterInstancedCustomPropertyLayout(UJointNodeBase::StaticClass(), FOnGetDetailCustomizationInstance::CreateLambda([]()
	{
		struct FShowEveryProperty : public IDetailCustomization
		{
			virtual void CustomizeDetails(IDetailLayoutBuilder&) override {}
		};
		return MakeShared<FShowEveryProperty>();
	}));
#endif
	NewGenerator->SetCustomValidatePropertyNodesFunction(FOnValidatePropertyRowGeneratorNodes::CreateLambda([](const FRootPropertyNodeList&) { return false; }));
	return NewGenerator;
}

void SJointPropertyRows::OnTrayRowsRefreshed()
{
	if (TrayBox.IsValid()) RebuildTray();
}

SJointPropertyRows::~SJointPropertyRows()
{
	FCoreUObjectDelegates::OnObjectPropertyChanged.Remove(PropertyChangedHandle);
	FCoreUObjectDelegates::OnObjectTransacted.Remove(TransactedHandle);
}

int32 SJointPropertyRows::GetNodeRowCount() const
{
	int32 Count = 0;
	for (const TSharedRef<FJointPropertyRowState>& Row : BodyRows) Count += Row->bTopLevel ? 1 : 0;
	return Count;
}

TSharedPtr<FJointPropertyRowState> SJointPropertyRows::FindRow(const FName PropertyName) const
{
	for (const TArray<TSharedRef<FJointPropertyRowState>>* Rows : {&BodyRows, &TrayRows})
	{
		for (const TSharedRef<FJointPropertyRowState>& Row : *Rows)
		{
			if (Row->bTopLevel && Row->TopLevelProperty == PropertyName) return Row;
		}
	}
	return nullptr;
}

bool SJointPropertyRows::IsSummary() const
{
	const EJointSimpleDisplayStyle Style = StyleOverride.IsSet() ? StyleOverride.GetValue() : UJointEditorSettings::Get()->SimpleDisplayStyle;
	return Style == EJointSimpleDisplayStyle::Summary && !bTreeNode;
}

bool SJointPropertyRows::IsTree() const
{
	const EJointSimpleDisplayStyle Style = StyleOverride.IsSet() ? StyleOverride.GetValue() : UJointEditorSettings::Get()->SimpleDisplayStyle;
	return Style == EJointSimpleDisplayStyle::Summary && bTreeNode;
}

void SJointPropertyRows::AddTreeRows(const TArray<FName>& CategoryOrder, const TMap<FName, TArray<FName>>& CategoryProperties)
{
	using namespace JointPropertyRowsDefs;

	const FString Key = TEXT("TreeAllProperties");
	const bool bAll = IsExpansionSet(Key);

	int32 RestCount = 0;
	for (const FName& Category : CategoryOrder)
	{
		for (const FName& Name : CategoryProperties[Category])
		{

			const TSharedRef<IDetailTreeNode> Node = TopLevelRows[Name];
			const TSharedPtr<IPropertyHandle> Handle = Node->CreatePropertyHandle();
			const bool bRest = !IsPinned(Name) && !(Handle.IsValid() && Handle->IsValidHandle() && Handle->DiffersFromDefault());

			if (bRest) ++RestCount;
			if (!bRest || bAll) AddRow(RowBox.ToSharedRef(), Node, 0, Name, false);
		}
	}

	if (RestCount == 0) return;

	RowBox->AddSlot().AutoHeight().HAlign(HAlign_Left)
	[
		SNew(SButton)
		.ButtonStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "NoBorder")
		.ContentPadding(FMargin(2.f, 3.f))
		.ToolTipText(LOCTEXT("TreeMoreTooltip", "The properties at their default value."))
		.OnClicked_Lambda([this, Key]() { ToggleExpansion(Key); return FReply::Handled(); })
		[
			SNew(STextBlock)
			.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.TreeClass")
			.Text(bAll ? LOCTEXT("TreeFewer", "Show fewer") : FText::Format(LOCTEXT("MoreProperties", "+{0} more"), FText::AsNumber(RestCount)))
		]
	];
}

void SJointPropertyRows::CollectTopLevelRows(const TSharedRef<IDetailTreeNode>& Node, FName Category, TMap<FName, TSharedRef<IDetailTreeNode>>& OutRows, TMap<FName, FName>& OutCategories) const
{
	const EDetailNodeType Type = Node->GetNodeType();
	if (Type == EDetailNodeType::Item)
	{
		const TSharedPtr<IPropertyHandle> Handle = Node->CreatePropertyHandle();
		if (Handle.IsValid() && Handle->GetProperty() && PropertyNames.Contains(Handle->GetProperty()->GetFName()))
		{
			OutRows.Add(Handle->GetProperty()->GetFName(), Node);
			OutCategories.Add(Handle->GetProperty()->GetFName(), Category);
		}
		return;
	}

	//Categories and their advanced groups hold the top level rows.
	if (Type == EDetailNodeType::Category) Category = Node->GetNodeName();

	TArray<TSharedRef<IDetailTreeNode>> Children;
#if UE_VERSION_OLDER_THAN(5, 1, 0)
	Node->GetChildren(Children); //Nothing is hidden: see the layout of the generator.
#else
	Node->GetChildren(Children, true);
#endif
	for (const TSharedRef<IDetailTreeNode>& Child : Children) CollectTopLevelRows(Child, Category, OutRows, OutCategories);
}

void SJointPropertyRows::GetCategorizedProperties(TArray<FName>& OutCategoryOrder, TMap<FName, TArray<FName>>& OutCategoryProperties) const
{
	//The categories in the order of their first property in the property data, and each one's properties in that order.
	for (const FName& Name : PropertyNames)
	{
		if (!TopLevelRows.Contains(Name)) continue;

		const FName Category = RowCategories.FindRef(Name);
		OutCategoryOrder.AddUnique(Category);
		OutCategoryProperties.FindOrAdd(Category).Add(Name);
	}
}

void SJointPropertyRows::Rebuild()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(SJointPropertyRows_Rebuild);

	RebuildBodyRows();
	if (TrayBox.IsValid()) RebuildTray();

	//The arrow of the toggled expansion has turned.
	LastToggledKey.Reset();
}

void SJointPropertyRows::RebuildBodyRows()
{
	TopLevelRows.Reset();
	RowCategories.Reset();
	if (Generator.IsValid() && Object.IsValid())
	{
		for (const TSharedRef<IDetailTreeNode>& Root : Generator->GetRootTreeNodes()) CollectTopLevelRows(Root, NAME_None, TopLevelRows, RowCategories);
	}

	RebuildBody();
}

void SJointPropertyRows::RebuildBody()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(SJointPropertyRows_RebuildBody);
	using namespace JointPropertyRowsDefs;

	RowBox->ClearChildren();
	BodyNodes.Reset();
	BodyRows.Reset();
	ChipCount = 0;

	if (!Generator.IsValid() || !Object.IsValid()) return;

	TArray<FName> CategoryOrder;
	TMap<FName, TArray<FName>> CategoryProperties;
	GetCategorizedProperties(CategoryOrder, CategoryProperties);

	if (IsTree())
	{
		AddTreeRows(CategoryOrder, CategoryProperties);
		return;
	}

	if (!IsSummary())
	{
		for (const FName& Category : CategoryOrder)
		{
			const TArray<FName>& Properties = CategoryProperties[Category];
			AddCategoryHeader(RowBox.ToSharedRef(), Category, Properties);

			if (IsExpansionSet(TEXT("Collapsed:") + Category.ToString())) continue;
			for (const FName& Name : Properties) AddRow(RowBox.ToSharedRef(), TopLevelRows[Name], 0, Name, false);
		}
		return;
	}

	//The summary: the pinned properties as rows, the others that differ from their default as chips, a count of the rest.
	const TSharedRef<SWrapBox> Chips = SNew(SWrapBox)
		.UseAllottedSize(true)
		.InnerSlotPadding(FVector2D(4.f, 4.f));

	int32 RestCount = 0;
	for (const FName& Category : CategoryOrder)
	{
		for (const FName& Name : CategoryProperties[Category])
		{

			const TSharedRef<IDetailTreeNode> Node = TopLevelRows[Name];
			if (IsPinned(Name))
			{
				AddRow(RowBox.ToSharedRef(), Node, 0, Name, false, true);
				continue;
			}

			const TSharedPtr<IPropertyHandle> Handle = Node->CreatePropertyHandle();
			if (Handle.IsValid() && Handle->IsValidHandle() && Handle->DiffersFromDefault())
			{
				Chips->AddSlot().VAlign(VAlign_Center)[ MakeChip(Name, Node) ];
				++ChipCount;
			}
			else
			{
				++RestCount;
			}
		}
	}

	if (RestCount > 0)
	{
		const TWeakPtr<SJointPropertyRows> WeakSelf = SharedThis(this);
		Chips->AddSlot().VAlign(VAlign_Center)
		[
			SNew(SButton)
			.ButtonStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "NoBorder")
			//No side padding: at the start of a line it lines up with the rows' names.
			.ContentPadding(FMargin(0.f, 3.f))
			.ToolTipText(LOCTEXT("MoreTooltip", "Properties at their default value. Hover the node, or click here, to see every property."))
			.OnClicked_Lambda([WeakSelf]()
			{
				if (const TSharedPtr<SJointPropertyRows> This = WeakSelf.Pin()) This->OpenTray();
				return FReply::Handled();
			})
			[
				SNew(STextBlock)
				.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Regular.h4")
				.ColorAndOpacity(MutedColor)
				.Text(FText::Format(LOCTEXT("MoreProperties", "+{0} more"), FText::AsNumber(RestCount)))
			]
		];
	}

	if (ChipCount > 0 || RestCount > 0)
	{
		RowBox->AddSlot().AutoHeight().Padding(FMargin(2.f, BodyRows.IsEmpty() ? 2.f : 6.f, 2.f, 2.f))[ Chips ];
	}
}

void SJointPropertyRows::RebuildTray()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(SJointPropertyRows_RebuildTray);

	TrayBox->ClearChildren();
	TrayNodes.Reset();
	TrayRows.Reset();

	if (!Generator.IsValid() || !Object.IsValid()) return;

	if (!TrayGenerator.IsValid())
	{
		TrayGenerator = MakeGenerator();
		//The rows are listed below: bound after, so this setting doesn't make them in the middle of this.
		TrayGenerator->SetObjects({Object.Get()});
		TrayGenerator->OnRowsRefreshed().AddSP(this, &SJointPropertyRows::OnTrayRowsRefreshed);
	}
	TrayTopLevelRows.Reset();
	TMap<FName, FName> TrayCategories;
	for (const TSharedRef<IDetailTreeNode>& Root : TrayGenerator->GetRootTreeNodes()) CollectTopLevelRows(Root, NAME_None, TrayTopLevelRows, TrayCategories);

	TArray<FName> CategoryOrder;
	TMap<FName, TArray<FName>> CategoryProperties;
	GetCategorizedProperties(CategoryOrder, CategoryProperties);

	for (const FName& Category : CategoryOrder)
	{
		//A label for each category with a property to show; a collapsed one shows no rows (as in the Rows style: the same state).
		const bool bCollapsed = IsExpansionSet(TEXT("Collapsed:") + Category.ToString());
		bool bLabeled = false;
		for (const FName& Name : CategoryProperties[Category])
		{
			if (!bLabeled)
			{
				AddTrayCategoryLabel(Category, bCollapsed);
				bLabeled = true;
			}
			const TSharedRef<IDetailTreeNode>* Node = TrayTopLevelRows.Find(Name);
			if (!bCollapsed && Node) AddRow(TrayBox.ToSharedRef(), *Node, 0, Name, true);
		}
	}
}

TSharedRef<SWidget> SJointPropertyRows::MakeArrow(const FString& Key, const bool bExpanded)
{
	using namespace JointPropertyRowsDefs;

	//One arrow pointing down, turned to the right when collapsed.
	const float Angle = bExpanded ? 0.f : -90.f;
	const TSharedRef<SImage> Arrow = SNew(SImage)
		.Image(FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush("TreeArrow_Expanded"))
		.ColorAndOpacity(FSlateColor::UseForeground());
	Arrow->SetRenderTransformPivot(FVector2D(0.5f, 0.5f));

	if (!LastToggledKey.IsEmpty() && Key == LastToggledKey)
	{
		const FWidgetTransform From = MakeTransform(FVector2D::ZeroVector, 1.f, bExpanded ? -90.f : 0.f);
		Arrow->SetRenderTransform(From.ToSlateRenderTransform());
		PlayTransform(Arrow, MakeTransform(FVector2D::ZeroVector, 1.f, Angle), ArrowSeconds, EEasingFunc::ExpoOut, From);
	}
	else
	{
		Arrow->SetRenderTransform(MakeTransform(FVector2D::ZeroVector, 1.f, Angle).ToSlateRenderTransform());
	}
	return Arrow;
}

void SJointPropertyRows::AddCategoryHeader(const TSharedRef<SVerticalBox>& Box, const FName Category, const TArray<FName>& Properties)
{
	const FString Key = TEXT("Collapsed:") + Category.ToString();
	const bool bCollapsed = IsExpansionSet(Key);

	Box->AddSlot().AutoHeight()
	[
		SNew(SButton)
		.ButtonStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "NoBorder")
		.ContentPadding(FMargin(2.f, 3.f))
		.OnClicked_Lambda([this, Key]() { ToggleExpansion(Key); return FReply::Handled(); })
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 4.f, 0.f))
			[
				MakeArrow(Key, !bCollapsed)
			]
			+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.TextStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "DetailsView.CategoryTextStyle")
				.Text(Category.IsNone() ? LOCTEXT("Default", "Default") : FText::FromName(Category))
			]
		]
	];
}

void SJointPropertyRows::AddTrayCategoryLabel(const FName Category, const bool bCollapsed)
{
	using namespace JointPropertyRowsDefs;

	const FString Name = Category.IsNone() ? LOCTEXT("Default", "Default").ToString() : Category.ToString();
	const FString Key = TEXT("Collapsed:") + Category.ToString();
	TrayBox->AddSlot().AutoHeight().Padding(FMargin(0.f, 4.f, 0.f, 0.f))
	[
		SNew(SButton)
		.ButtonStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "NoBorder")
		.ContentPadding(FMargin(2.f, 2.f))
		.ToolTipText(bCollapsed ? LOCTEXT("ExpandCategory", "Show this category's properties") : LOCTEXT("CollapseCategory", "Hide this category's properties"))
		.OnClicked_Lambda([this, Key]() { ToggleExpansion(Key); return FReply::Handled(); })
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 4.f, 0.f))
			[
				MakeArrow(Key, !bCollapsed)
			]
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
			[
				SNew(STextBlock)
				.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Regular.h5")
				.ColorAndOpacity(MutedColor)
				.Text(FText::FromString(Name.ToUpper()))
			]
		]
	];
}

FString SJointPropertyRows::GetRowKey(const TSharedRef<IDetailTreeNode>& Node) const
{
	const TSharedPtr<IPropertyHandle> Handle = Node->CreatePropertyHandle();
	return Handle.IsValid() ? Handle->GeneratePathToProperty() : Node->GetNodeName().ToString();
}

void SJointPropertyRows::AddRow(const TSharedRef<SVerticalBox>& Box, const TSharedRef<IDetailTreeNode>& Node, const int32 Depth, const FName TopLevelProperty, const bool bInTray, const bool bCompact)
{
	using namespace JointPropertyRowsDefs;

	const FNodeWidgets Widgets = Node->CreateNodeWidgets();
	(bInTray ? TrayNodes : BodyNodes).Add(Node);

	const TSharedRef<FJointPropertyRowState> Row = MakeShared<FJointPropertyRowState>();
	Row->Handle = Node->CreatePropertyHandle();
	Row->Actions = Widgets.Actions;
	Row->TopLevelProperty = TopLevelProperty;
	Row->bTopLevel = Depth == 0;
	Row->bInTray = bInTray;
	(bInTray ? TrayRows : BodyRows).Add(Row);

	TArray<TSharedRef<IDetailTreeNode>> Children;
	Node->GetChildren(Children);

	//A node pointer shows its picker as its value (its customization puts it in a child row): no children to expand.
	const TSharedPtr<SWidget> NodePointerPicker = MakeNodePointerPicker(Node, Children, bInTray);
	if (NodePointerPicker.IsValid()) Children.Reset();

	const FString Key = GetRowKey(Node);
	const bool bExpanded = IsExpansionSet(Key);

	TSharedRef<SWidget> Expander = Children.IsEmpty()
		? StaticCastSharedRef<SWidget>(SNew(SSpacer).Size(FVector2D(ExpanderSize, ExpanderSize)))
		: StaticCastSharedRef<SWidget>(SNew(SButton)
			.ButtonStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "NoBorder")
			.ContentPadding(0)
			.OnClicked_Lambda([this, Key]() { ToggleExpansion(Key); return FReply::Handled(); })
			[
				MakeArrow(Key, bExpanded)
			]);

	//The pin toggle of a top level row in the tray.
	TSharedPtr<SWidget> Pin;
	if ((bInTray || IsTree()) && Depth == 0)
	{
		const TWeakPtr<SJointPropertyRows> WeakSelf = SharedThis(this);
		const TSharedRef<FVoltAnimationTrack> ScaleTrack = MakeShared<FVoltAnimationTrack>();
		const TSharedRef<TWeakPtr<SWidget>> WeakButton = MakeShared<TWeakPtr<SWidget>>();
		TSharedPtr<SImage> PinImage;
		const TSharedRef<SButton> Button = SNew(SButton)
			.ButtonStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "NoBorder")
			.ContentPadding(FMargin(3.f, 0.f))
			.ToolTipText(LOCTEXT("PinTooltip", "Pin: always show this property on the node as a row. Unpin: show it as a chip when it differs from its default."))
			.OnClicked_Lambda([WeakSelf, TopLevelProperty]()
			{
				if (const TSharedPtr<SJointPropertyRows> This = WeakSelf.Pin()) This->SetPinned(TopLevelProperty, !This->IsPinned(TopLevelProperty));
				return FReply::Handled();
			})
			.OnHovered_Lambda([ScaleTrack, WeakButton]()
			{
				VOLT_STOP_ANIM(*ScaleTrack);
				if (const TSharedPtr<SWidget> Widget = WeakButton->Pin()) *ScaleTrack = PlayTransform(Widget, MakeTransform(FVector2D::ZeroVector, PinHoverScale, 0.f), PinInSeconds, EEasingFunc::CircularOut);
			})
			.OnUnhovered_Lambda([ScaleTrack, WeakButton]()
			{
				VOLT_STOP_ANIM(*ScaleTrack);
				if (const TSharedPtr<SWidget> Widget = WeakButton->Pin()) *ScaleTrack = PlayTransform(Widget, MakeTransform(FVector2D::ZeroVector, 1.f, 0.f), PinOutSeconds, EEasingFunc::ExpoOut);
			})
			[
				SAssignNew(PinImage, SImage)
				.ColorAndOpacity(FSlateColor::UseForeground())
			];
		Button->SetRenderTransformPivot(FVector2D(0.5f, 0.5f));
		*WeakButton = Button;
		Row->PinButton = Button;
		Row->PinImage = PinImage;
		Row->bPinned = IsPinned(TopLevelProperty);
		Pin = Button;
	}

	//Compact: the expander goes last (only when there are children), so every row's name starts where the chips do.
	const TSharedRef<SHorizontalBox> NameCell = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()[ SNew(SSpacer).Size(FVector2D(IndentPerDepth * Depth, 1.f)) ];
	//On the Tree style the names line up with the rows the editor nodes add: an expander only where there is something to expand.
	if (!bCompact && !(IsTree() && Depth == 0 && Children.IsEmpty())) NameCell->AddSlot().AutoWidth().VAlign(VAlign_Center)[ Expander ];
	const bool bTrailingExpander = bCompact && !Children.IsEmpty();

	if (Widgets.WholeRowWidget.IsValid())
	{
		if (bCompact) NameCell->AddSlot().AutoWidth().VAlign(VAlign_Center)[ Widgets.WholeRowWidget.ToSharedRef() ];
		else NameCell->AddSlot().FillWidth(1.f).VAlign(VAlign_Center)[ Widgets.WholeRowWidget.ToSharedRef() ];
		if (bTrailingExpander) NameCell->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(4.f, 0.f, 0.f, 0.f))[ Expander ];
		if (Pin.IsValid()) NameCell->AddSlot().AutoWidth().VAlign(VAlign_Center)[ Pin.ToSharedRef() ];
		Box->AddSlot().AutoHeight()[ SNew(SJointPropertyRowCell, Row).Clipping(EWidgetClipping::ClipToBounds)[ NameCell ] ];
	}
	else
	{
		if (Widgets.EditConditionWidget.IsValid()) NameCell->AddSlot().AutoWidth().VAlign(VAlign_Center)[ Widgets.EditConditionWidget.ToSharedRef() ];
		if (Widgets.NameWidget.IsValid())
		{
			NameCell->AddSlot().AutoWidth().VAlign(VAlign_Center)[ Widgets.NameWidget.ToSharedRef() ];
		}


		TSharedPtr<SButton> ResetButton;
		const TSharedRef<SHorizontalBox> ValueCell = SNew(SHorizontalBox);
		if (NodePointerPicker.IsValid())
		{
			const TSharedRef<SWidget> Value = SNew(SBox).MinDesiredWidth(NodePointerPickerMinWidth)[ NodePointerPicker.ToSharedRef() ];
			if (bCompact) ValueCell->AddSlot().AutoWidth().VAlign(VAlign_Center)[ Value ];
			else ValueCell->AddSlot().FillWidth(1.f).VAlign(VAlign_Center)[ Value ];
		}
		else if (const TSharedPtr<SWidget> AssetPicker = IsTree() ? MakeAssetPicker(Row->Handle) : nullptr)
		{
			ValueCell->AddSlot().FillWidth(1.f).VAlign(VAlign_Center)[ AssetPicker.ToSharedRef() ];
		}
		else if (Widgets.ValueWidget.IsValid())
		{
			const TSharedRef<SWidget> Value = SNew(SBox)
				.MinDesiredWidth(Widgets.ValueWidgetLayoutData.MinWidth.Get(0.f))
				.MaxDesiredWidth(Widgets.ValueWidgetLayoutData.MaxWidth.IsSet() ? FOptionalSize(Widgets.ValueWidgetLayoutData.MaxWidth.GetValue()) : FOptionalSize())
				.HAlign(Widgets.ValueWidgetLayoutData.HorizontalAlignment)
				[
					Widgets.ValueWidget.ToSharedRef()
				];
			if (bCompact) ValueCell->AddSlot().AutoWidth().VAlign(VAlign_Center)[ Value ];
			else ValueCell->AddSlot().FillWidth(1.f).VAlign(VAlign_Center)[ Value ];
		}
		//Tree: the values end where the rows the editor nodes add do, so the buttons are not next to them.
		const bool bTree = IsTree();
		const TSharedRef<SHorizontalBox> ButtonCell = bTree ? SNew(SHorizontalBox) : ValueCell;
		ButtonCell->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(4.f, 0.f, 0.f, 0.f))
		[
			SAssignNew(ResetButton, SButton)
			.ButtonStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "SimpleButton")
			.ContentPadding(0)
			.ToolTipText(LOCTEXT("ResetToDefaultButtonTooltip", "Reset to Default"))
			.OnClicked_Lambda([WeakRow = TWeakPtr<FJointPropertyRowState>(Row)]()
			{
				if (const TSharedPtr<FJointPropertyRowState> Pinned = WeakRow.Pin()) Pinned->Reset();
				return FReply::Handled();
			})
			[
				SNew(SImage)
				.Image(FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush("PropertyWindow.DiffersFromDefault"))
				.ColorAndOpacity(FSlateColor::UseForeground())
			]
		];
		Row->ResetButton = ResetButton;
		if (bTrailingExpander) ValueCell->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(4.f, 0.f, 0.f, 0.f))[ Expander ];
		if (Pin.IsValid()) ButtonCell->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(2.f, 0.f, 0.f, 0.f))[ Pin.ToSharedRef() ];

		//Compact: one cell, the name then the value at their own widths (the node is as wide as its widest row needs).
		if (bCompact)
		{
			NameCell->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(8.f, 0.f, 0.f, 0.f))[ ValueCell ];
			Box->AddSlot().AutoHeight()[ SNew(SJointPropertyRowCell, Row)[ NameCell ] ];
		}
		//The name and the value share the width at a fixed ratio in every row, so the columns line up; each is clipped to its part.
		else Box->AddSlot().AutoHeight()
		[
			SNew(SJointPropertyRowColumns,
				SNew(SJointPropertyRowCell, Row)
				.Clipping(EWidgetClipping::ClipToBounds)
				[
					bTree ? MakeTreeNameCell(Row, NameCell, ButtonCell) : StaticCastSharedRef<SWidget>(SNew(SBox).MinDesiredWidth(NameColumnMinWidth)[ NameCell ])
				],
				SNew(SJointPropertyRowCell, Row)
				.Clipping(EWidgetClipping::ClipToBounds)
				[
					ValueCell
				])
		];
	}
	Row->UpdateResetButton();
	Row->UpdatePinButton(false);

	if (bExpanded)
	{
		for (const TSharedRef<IDetailTreeNode>& Child : Children) AddRow(Box, Child, Depth + 1, TopLevelProperty, bInTray, bCompact);
	}
}

TSharedRef<SWidget> SJointPropertyRows::MakeChip(const FName Property, const TSharedRef<IDetailTreeNode>& Node)
{
	using namespace JointPropertyRowsDefs;

	//The property's own value widget (its customization's: a check box, a combo, a node pointer's picker...), editable in place.
	const FNodeWidgets Widgets = Node->CreateNodeWidgets();
	BodyNodes.Add(Node);

	const TSharedPtr<IPropertyHandle> Handle = Node->CreatePropertyHandle();
	const FText Name = Handle.IsValid() ? Handle->GetPropertyDisplayName() : FText::FromName(Property);

	const TWeakPtr<SJointPropertyRows> WeakSelf = SharedThis(this);
	const TSharedRef<FVoltAnimationTrack> ColorTrack = MakeShared<FVoltAnimationTrack>();
	const TSharedRef<TWeakPtr<SWidget>> WeakBorder = MakeShared<TWeakPtr<SWidget>>();

	//The name opens the tray at the property (and brightens the chip under the mouse).
	const TSharedRef<SHorizontalBox> Content = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
		[
			SNew(SButton)
			.ButtonStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "NoBorder")
			.ContentPadding(FMargin(0.f, 2.f))
			.ToolTipText(FText::Format(LOCTEXT("ChipTooltip", "{0}\nClick the name to see it among every property, in the tray."), Name))
			.OnClicked_Lambda([WeakSelf, Property]()
			{
				if (const TSharedPtr<SJointPropertyRows> This = WeakSelf.Pin()) This->OpenTray(Property);
				return FReply::Handled();
			})
			.OnHovered_Lambda([ColorTrack, WeakBorder]()
			{
				VOLT_STOP_ANIM(*ColorTrack);
				if (const TSharedPtr<SWidget> Widget = WeakBorder->Pin()) *ColorTrack = PlayColor(Widget, ChipHoverColor, HoverInSeconds, EEasingFunc::ExpoOut);
			})
			.OnUnhovered_Lambda([ColorTrack, WeakBorder]()
			{
				VOLT_STOP_ANIM(*ColorTrack);
				if (const TSharedPtr<SWidget> Widget = WeakBorder->Pin()) *ColorTrack = PlayColor(Widget, ChipColor, ChipOutSeconds, EEasingFunc::ExpoOut);
			})
			[
				SNew(STextBlock)
				.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Regular.h4")
				.ColorAndOpacity(LabelColor)
				.Text(Name)
			]
		];

	TArray<TSharedRef<IDetailTreeNode>> Children;
	Node->GetChildren(Children);
	const TSharedPtr<SWidget> NodePointerPicker = MakeNodePointerPicker(Node, Children, false);

	const TSharedPtr<SWidget> ValueWidget = Widgets.ValueWidget.IsValid() ? Widgets.ValueWidget : Widgets.WholeRowWidget;
	if (NodePointerPicker.IsValid())
	{
		Content->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(6.f, 1.f, 0.f, 1.f))
		[
			SNew(SBox).MinDesiredWidth(NodePointerPickerMinWidth)[ NodePointerPicker.ToSharedRef() ]
		];
	}
	else if (ValueWidget.IsValid())
	{
		Content->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(6.f, 0.f, 0.f, 0.f))
		[
			SNew(SBox)
			//A details row's least width is for its value column: a chip takes less, as long as the widget stays usable.
			.MinDesiredWidth(Widgets.ValueWidget.IsValid() ? FMath::Min(Widgets.ValueWidgetLayoutData.MinWidth.Get(0.f), ChipValueMinWidth) : 0.f)
			.MaxDesiredWidth(Widgets.ValueWidget.IsValid() && Widgets.ValueWidgetLayoutData.MaxWidth.IsSet() ? FOptionalSize(Widgets.ValueWidgetLayoutData.MaxWidth.GetValue()) : FOptionalSize())
			[
				ValueWidget.ToSharedRef()
			]
		];
	}

	TSharedPtr<SBorder> Border;
	SAssignNew(Border, SBorder)
	.BorderImage(CapsuleBrush())
	.BorderBackgroundColor(ChipColor)
	.Padding(FMargin(9.f, 1.f, 5.f, 1.f))
	[
		Content
	];
	*WeakBorder = Border;
	return Border.ToSharedRef();
}

TSharedPtr<SWidget> SJointPropertyRows::MakeNodePointerPicker(const TSharedRef<IDetailTreeNode>& Node, const TArray<TSharedRef<IDetailTreeNode>>& Children, const bool bInTray)
{
	const TSharedPtr<IPropertyHandle> Handle = Node->CreatePropertyHandle();
	const FStructProperty* StructProperty = Handle.IsValid() ? CastField<FStructProperty>(Handle->GetProperty()) : nullptr;
	if (!StructProperty || StructProperty->Struct != FJointNodePointer::StaticStruct()) return nullptr;

	//Its customization (FJointNodePointerStructCustomization) shows the picker as the whole row of the Node member.
	for (const TSharedRef<IDetailTreeNode>& Child : Children)
	{
		const TSharedPtr<IPropertyHandle> ChildHandle = Child->CreatePropertyHandle();
		if (!ChildHandle.IsValid() || !ChildHandle->GetProperty() || ChildHandle->GetProperty()->GetFName() != GET_MEMBER_NAME_CHECKED(FJointNodePointer, Node)) continue;

		const FNodeWidgets ChildWidgets = Child->CreateNodeWidgets();
		if (!ChildWidgets.WholeRowWidget.IsValid()) return nullptr;

		(bInTray ? TrayNodes : BodyNodes).Add(Child);
		return ChildWidgets.WholeRowWidget;
	}
	return nullptr;
}

TSharedRef<SWidget> SJointPropertyRows::MakeTreeNameCell(const TSharedRef<FJointPropertyRowState>& Row, const TSharedRef<SWidget>& Name, const TSharedRef<SWidget>& Buttons) const
{
	TSharedPtr<SBorder> Actions;

	const TSharedRef<SWidget> Cell = SNew(SOverlay)
		+ SOverlay::Slot().VAlign(VAlign_Center)
		[
			SNew(SBox).MinDesiredWidth(JointPropertyRowsDefs::NameColumnMinWidth)[ Name ]
		]
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Fill)
		[
			SAssignNew(Actions, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Border.Round"))
			.BorderBackgroundColor(JointTreeNodeStyle::RowHoverColor())
			.Padding(0)
			.VAlign(VAlign_Center)
			[
				Buttons
			]
		];

	Row->HoverActions = Actions;

	return Cell;
}

TSharedPtr<SWidget> SJointPropertyRows::MakeAssetPicker(const TSharedPtr<IPropertyHandle>& Handle) const
{
	const FObjectPropertyBase* Property = Handle.IsValid() ? CastField<FObjectPropertyBase>(Handle->GetProperty()) : nullptr;

	//Assets only: a class, an object edited in place, an actor and a component have widgets of their own.
	if (!Property || !Property->PropertyClass || Property->HasAnyPropertyFlags(CPF_InstancedReference | CPF_EditConst)) return nullptr;
	if (Property->IsA<FClassProperty>() || Property->IsA<FSoftClassProperty>()) return nullptr;
	if (Property->PropertyClass->IsChildOf<AActor>() || Property->PropertyClass->IsChildOf<UActorComponent>() || Property->PropertyClass->IsChildOf<UJointNodeBase>()) return nullptr;

	return SNew(SObjectPropertyEntryBox)
		.PropertyHandle(Handle)
		.AllowedClass(Property->PropertyClass)
		.DisplayThumbnail(false)
		.DisplayUseSelected(false)
		.DisplayCompactSize(true);
}

TSharedRef<SWidget> SJointPropertyRows::MakeTray()
{
	using namespace JointPropertyRowsDefs;

	return SNew(SJointPropertyTray, SharedThis(this))
	[
		SAssignNew(TrayWidthBox, SBox)
		.MinDesiredWidth(MinTrayWidth)
		[
			//A thin outline, so the tray stands out over the nodes it covers.
			SNew(SBorder)
			.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Border.Round"))
			//The color of the ring around its node (SJointGraphNodeBase::SetPropertyTrayFocus): whose properties these are.
			.BorderBackgroundColor_Lambda([WeakOwner = OwnerGraphNode]()
			{
				const TSharedPtr<SJointGraphNodeBase> Owner = WeakOwner.Pin();
				return Owner.IsValid() ? FSlateColor(Owner->GetPropertyTrayFocusColor().CopyWithNewOpacity(0.85f)) : FSlateColor(TrayOutlineColor);
			})
			.Padding(FMargin(1.f))
			[
			SNew(SBorder)
			.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Border.Round"))
			.BorderBackgroundColor(TrayColor)
			.Padding(FMargin(6.f, 4.f, 6.f, 8.f))
			[
				SNew(SVerticalBox)
				+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(4.f, 2.f, 4.f, 2.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
					[
						SNew(STextBlock)
						.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Black.h5")
						.ColorAndOpacity(LabelColor)
						.Text(LOCTEXT("AllProperties", "ALL PROPERTIES"))
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
					[
						SAssignNew(TrayHint, STextBlock)
						.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.Regular.h5")
						.ColorAndOpacity(MutedColor)
					]
				]
				+ SVerticalBox::Slot().AutoHeight()
				[
					SAssignNew(TrayBox, SVerticalBox)
				]
			]
			]
		]
	];
}

void SJointPropertyRows::ToggleExpansion(const FString Key)
{
	TSet<FString>& States = GetExpansionStates();
	if (States.Remove(Key) == 0) States.Add(Key);
	LastToggledKey = Key;

	//Not in the click of the expander: it is one of the widgets made again.
	RegisterActiveTimer(0.f, FWidgetActiveTimerDelegate::CreateLambda([this](double, float)
	{
		Rebuild();
		return EActiveTimerReturnType::Stop;
	}));
}

TSet<FString>& SJointPropertyRows::GetExpansionStates()
{
	UJointEdGraphNode* Node = EdNode.Get();
	return Node ? Node->SimpleDisplayExpansionStates : LocalExpansionStates;
}

bool SJointPropertyRows::IsExpansionSet(const FString& Key)
{
	return GetExpansionStates().Contains(Key);
}

bool SJointPropertyRows::IsPinned(const FName Property) const
{
	const UJointEdGraphNode* Node = EdNode.Get();
	const TMap<FName, bool>& Overrides = Node ? Node->SimpleDisplayPinOverrides : LocalPinOverrides;
	if (const bool* Pinned = Overrides.Find(Property)) return *Pinned;
	return ClassPinnedProperties.Contains(Property);
}

void SJointPropertyRows::SetPinned(const FName Property, const bool bPinned)
{
	UJointEdGraphNode* Node = EdNode.Get();
	TMap<FName, bool>& Overrides = Node ? Node->SimpleDisplayPinOverrides : LocalPinOverrides;

	//Only what differs from the class is kept on the node.
	if (bPinned == ClassPinnedProperties.Contains(Property)) Overrides.Remove(Property);
	else Overrides.Add(Property, bPinned);

	for (const TSharedRef<FJointPropertyRowState>& Row : TrayRows)
	{
		if (!Row->bTopLevel || Row->TopLevelProperty != Property) continue;
		Row->bPinned = bPinned;
		Row->UpdatePinButton(true);
	}
	RequestBodyRefresh();
}

bool SJointPropertyRows::UseLowDetail() const
{
	const TSharedPtr<SJointGraphNodeBase> Owner = OwnerGraphNode.Pin();
	const TSharedPtr<SGraphPanel> Panel = Owner.IsValid() ? Owner->GetOwnerPanel() : nullptr;
	return Panel.IsValid() && Panel->GetCurrentLOD() <= EGraphRenderingLOD::LowDetail;
}

FOptionalSize SJointPropertyRows::GetLowDetailWidth() const
{
	return IsBuilt() && FullDetail.IsValid() ? FOptionalSize(FullDetail->GetDesiredSize().X) : FOptionalSize();
}

FOptionalSize SJointPropertyRows::GetLowDetailHeight() const
{
	if (!IsBuilt()) return FOptionalSize(PropertyNames.Num() * JointPropertyRowsDefs::EstimatedRowHeight);
	return FullDetail.IsValid() ? FOptionalSize(FullDetail->GetDesiredSize().Y) : FOptionalSize();
}

void SJointPropertyRows::OnObjectPropertyChanged(UObject* Changed, FPropertyChangedEvent& Event)
{
	if (!JointPropertyRowsDefs::IsSameOrInside(Changed, Object.Get())) return;

	//The reset buttons follow the values. The property nodes cache whether they differ from the default (the validation in every
	//tick, skipped here, would refresh it): a change of the object refreshes it.
	if (Generator.IsValid()) Generator->InvalidateCachedState();
	if (TrayGenerator.IsValid()) TrayGenerator->InvalidateCachedState();
	for (const TSharedRef<FJointPropertyRowState>& Row : BodyRows) Row->UpdateResetButton();
	for (const TSharedRef<FJointPropertyRowState>& Row : TrayRows) Row->UpdateResetButton();

	//A value shows by itself (the value widgets read it when they are painted); a change in structure needs the rows made again.
	EPropertyChangeType::Type StructureChanges = EPropertyChangeType::ArrayAdd | EPropertyChangeType::ArrayRemove | EPropertyChangeType::ArrayClear |
		EPropertyChangeType::Duplicate | EPropertyChangeType::Redirected | EPropertyChangeType::Unspecified;
#if !UE_VERSION_OLDER_THAN(5, 1, 0)
	StructureChanges |= EPropertyChangeType::ArrayMove; //Before 5.1 a move is reported as a remove and an add.
#endif
	const bool bObjectReplaced = Event.ChangeType == EPropertyChangeType::ValueSet && CastField<FObjectPropertyBase>(Event.Property) != nullptr;

	if ((Event.ChangeType & StructureChanges) != 0 || bObjectReplaced) RequestRefresh();
	//The summary's chips show values and which ones differ from their default: the node's part is made again (not in a drag).
	else if (HasTray() && Event.ChangeType != EPropertyChangeType::Interactive)
	{
		//Not while the tray is shown under the node: the node's size would change (a chip comes or goes) and move it under the mouse.
		if (bTrayShown && !OpensTrayOnRight()) bBodyRefreshOnClose = true;
		else RequestBodyRefresh();
	}
}

void SJointPropertyRows::OnObjectTransacted(UObject* Changed, const FTransactionObjectEvent& Event)
{
	if (Event.GetEventType() != ETransactionObjectEventType::UndoRedo) return;
	if (!JointPropertyRowsDefs::IsSameOrInside(Changed, Object.Get())) return;

	if (Generator.IsValid()) Generator->InvalidateCachedState();
	if (TrayGenerator.IsValid()) TrayGenerator->InvalidateCachedState();
	RequestRefresh();
}

void SJointPropertyRows::RequestRefresh()
{
	if (bRefreshPending || !IsBuilt()) return;
	bRefreshPending = true;

	//Once, the next time the widget is painted (not in the middle of the change, which may come from one of the rows).
	RegisterActiveTimer(0.f, FWidgetActiveTimerDelegate::CreateSP(this, &SJointPropertyRows::HandleRefresh));
}

EActiveTimerReturnType SJointPropertyRows::HandleRefresh(double InCurrentTime, float InDeltaTime)
{
	bRefreshPending = false;

	//Setting the object again makes the property nodes again: the generator refreshes its rows (OnRowsRefreshed).
	if (Generator.IsValid() && Object.IsValid()) Generator->SetObjects({Object.Get()});
	if (TrayGenerator.IsValid() && Object.IsValid()) TrayGenerator->SetObjects({Object.Get()});

	//The style may have changed (the editor setting): the tray goes away with the summary.
	if (!HasTray() && bTrayShown)
	{
		bNodeHovered = bTrayHovered = bSelectedAlone = false;
		HideTray();
	}
	return EActiveTimerReturnType::Stop;
}

void SJointPropertyRows::RequestBodyRefresh()
{
	if (bBodyRefreshPending || !IsBuilt()) return;
	bBodyRefreshPending = true;

	RegisterActiveTimer(0.f, FWidgetActiveTimerDelegate::CreateLambda([this](double, float)
	{
		bBodyRefreshPending = false;
		RebuildBody();
		return EActiveTimerReturnType::Stop;
	}));
}

//The tray

TSharedPtr<SJointGraphPanel> SJointPropertyRows::GetJointPanel() const
{
	const TSharedPtr<SJointGraphNodeBase> Owner = OwnerGraphNode.Pin();
	const TSharedPtr<SGraphPanel> Panel = Owner.IsValid() ? Owner->GetOwnerPanel() : nullptr;
	return Panel.IsValid() && Panel->GetType() == TEXT("SJointGraphPanel") ? StaticCastSharedPtr<SJointGraphPanel>(Panel) : nullptr;
}

TSharedPtr<SWidget> SJointPropertyRows::GetTrayWidget() const
{
	return Tray;
}

void SJointPropertyRows::OpenTray(const FName FocusProperty)
{
	using namespace JointPropertyRowsDefs;

	if (!HasTray() || !IsBuilt()) return;

	++TrayGeneration;
	ShowTray();
	if (FocusProperty.IsNone() || !Tray.IsValid()) return;

	//The tray opens, then the property's row flashes.
	const uint32 Generation = TrayGeneration;
	const TWeakPtr<SJointPropertyRows> WeakSelf = SharedThis(this);
	Tray->RegisterActiveTimer(FocusFlashDelay, FWidgetActiveTimerDelegate::CreateLambda([WeakSelf, FocusProperty, Generation](double, float)
	{
		const TSharedPtr<SJointPropertyRows> This = WeakSelf.Pin();
		if (This.IsValid() && This->TrayGeneration == Generation)
		{
			for (const TSharedRef<FJointPropertyRowState>& Row : This->TrayRows)
			{
				if (Row->bTopLevel && Row->TopLevelProperty == FocusProperty) Row->Pulse();
			}
		}
		return EActiveTimerReturnType::Stop;
	}));
}

void SJointPropertyRows::SetNodeHovered(const bool bHovered)
{
	bNodeHovered = bHovered;
	UpdateTray();
}

void SJointPropertyRows::SetTrayHovered(const bool bHovered)
{
	bTrayHovered = bHovered;
	UpdateTray();
}

void SJointPropertyRows::SetSelectedAlone(const bool bSelected)
{
	bSelectedAlone = bSelected;
	UpdateTray();
}

void SJointPropertyRows::UpdateTray()
{
	using namespace JointPropertyRowsDefs;

	++TrayGeneration;
	const TSharedPtr<SJointGraphPanel> Panel = GetJointPanel();
	const bool bSuppressed = Panel.IsValid() && Panel->ArePropertyTraysSuppressed();
	bool bWanted = (bNodeHovered || bTrayHovered || bSelectedAlone) && !bSuppressed && HasTray() && !UseLowDetail();

	//A collapsed node of the Tree style never painted its rows.
	if (bWanted && IsTree() && !IsBuilt() && Object.IsValid() && !PropertyNames.IsEmpty()) Build();
	bWanted &= IsBuilt();

	if (bWanted)
	{
		//On the Tree style the mouse crosses other rows on its way to the open tray.
		if (IsTree() && !bTrayShown && !bSelectedAlone && Panel.IsValid() && Panel->GetOpenPropertyTrays().Num() > 0)
		{
			const uint32 Generation = TrayGeneration;
			Panel->RegisterActiveTimer(TraySwitchDelay, FWidgetActiveTimerDelegate::CreateLambda([WeakSelf = TWeakPtr<SJointPropertyRows>(SharedThis(this)), Generation](double, float)
			{
				const TSharedPtr<SJointPropertyRows> This = WeakSelf.Pin();
				//Not if a drag started meanwhile (the panel closed the trays then).
				const TSharedPtr<SJointGraphPanel> JointPanel = This.IsValid() ? This->GetJointPanel() : nullptr;
				if (This.IsValid() && This->TrayGeneration == Generation && !(JointPanel.IsValid() && JointPanel->ArePropertyTraysSuppressed()) && !FSlateApplication::Get().IsDragDropping()) This->ShowTray();
				return EActiveTimerReturnType::Stop;
			}));
			return;
		}

		ShowTray();
		return;
	}
	if (!bTrayShown || bTrayClosing || !Tray.IsValid()) return;

	//The mouse left: close a moment later, unless it comes back (to the node or to the tray) meanwhile.
	const uint32 Generation = TrayGeneration;
	const TWeakPtr<SJointPropertyRows> WeakSelf = SharedThis(this);
	Tray->RegisterActiveTimer(OpensTrayOnRight() ? TrayCloseDelay / RightTrayCloseSpeed : TrayCloseDelay, FWidgetActiveTimerDelegate::CreateLambda([WeakSelf, Generation](double, float)
	{
		const TSharedPtr<SJointPropertyRows> This = WeakSelf.Pin();
		if (This.IsValid() && This->TrayGeneration == Generation) This->HideTray();
		return EActiveTimerReturnType::Stop;
	}));
}

void SJointPropertyRows::RefreshTray()
{
	UpdateTray();
}

void SJointPropertyRows::CloseTrayNow()
{
	//Already closing: its close is on its way (a new generation would cancel it, and leave the tray shown and closing for good).
	if (bTrayShown && bTrayClosing) return;

	//Cancels a close or an open on its way (a wait for the mouse).
	++TrayGeneration;
	if (bTrayShown) HideTray();
}

void SJointPropertyRows::ShowTray()
{
	using namespace JointPropertyRowsDefs;

	//The trays on the right are at the same place: only the one kept open by the selection stays, under this one.
	if (const TSharedPtr<SJointGraphPanel> Panel = IsTree() ? GetJointPanel() : nullptr)
	{
		const TArray<TWeakPtr<SJointPropertyRows>> Others = Panel->GetOpenPropertyTrays();
		for (const TWeakPtr<SJointPropertyRows>& Weak : Others)
		{
			const TSharedPtr<SJointPropertyRows> Other = Weak.Pin();
			if (Other.IsValid() && Other.Get() != this && Other->IsTree() && !Other->bSelectedAlone) Other->CloseTrayNow();
		}
	}

	if (!Tray.IsValid())
	{
		Tray = MakeTray();
		RebuildTray();
	}
	if (TrayHint.IsValid())
	{
		TrayHint->SetText(bSelectedAlone
			? LOCTEXT("TrayPinnedOpen", "open while selected")
			: LOCTEXT("TrayClosesOnLeave", "closes when the mouse leaves"));
	}

	const bool bWasOpen = bTrayShown && !bTrayClosing;
	const bool bFromHidden = !bTrayShown;
	bTrayClosing = false;
	if (!bTrayShown)
	{
		bTrayShown = true;
		//As wide as the rows (or the least), before it is laid out; then above its place (hidden by the clip, under the node), to
		//slide down from there. On the right: the least width, left of its place.
		const float RowsWidth = OpensTrayOnRight() ? MinTrayWidth : GetPaintSpaceGeometry().GetLocalSize().X;
		if (RowsWidth > 0.f)
		{
			LastTrayWidth = FMath::Max(RowsWidth, MinTrayWidth);
			TrayWidthBox->SetMinDesiredWidth(LastTrayWidth);
		}
		Tray->SlatePrepass(1.f);
		TrayWidthBox->SetRenderOpacity(0.f);
		TrayWidthBox->SetRenderTransform(MakeTransform(GetTraySlideOffset(), 1.f, 0.f).ToSlateRenderTransform());
		if (const TSharedPtr<SJointGraphPanel> Panel = GetJointPanel()) Panel->AddOpenPropertyTray(SharedThis(this));
	}
	if (!bWasOpen) PlayTrayAnimation(true, bFromHidden);
	if (const TSharedPtr<SJointGraphNodeBase> Owner = OwnerGraphNode.Pin()) Owner->SetPropertyTrayFocus(true);
}

void SJointPropertyRows::HideTray()
{
	using namespace JointPropertyRowsDefs;

	if (!bTrayShown || !Tray.IsValid()) return;

	bTrayClosing = true;
	PlayTrayAnimation(false, false);
	if (const TSharedPtr<SJointGraphNodeBase> Owner = OwnerGraphNode.Pin()) Owner->SetPropertyTrayFocus(false);

	//Gone from the panel once it has faded out, unless it opened again meanwhile.
	const uint32 Generation = TrayGeneration;
	const TWeakPtr<SJointPropertyRows> WeakSelf = SharedThis(this);
	Tray->RegisterActiveTimer(OpensTrayOnRight() ? TrayCloseSeconds / RightTrayCloseSpeed : TrayCloseSeconds, FWidgetActiveTimerDelegate::CreateLambda([WeakSelf, Generation](double, float)
	{
		const TSharedPtr<SJointPropertyRows> This = WeakSelf.Pin();
		if (This.IsValid() && This->TrayGeneration == Generation && This->bTrayClosing)
		{
			This->bTrayClosing = false;
			This->bTrayShown = false;
			if (const TSharedPtr<SJointGraphPanel> Panel = This->GetJointPanel()) Panel->RemoveOpenPropertyTray(This.ToSharedRef());

			//The chips of the values edited in the tray.
			if (This->bBodyRefreshOnClose)
			{
				This->bBodyRefreshOnClose = false;
				This->RequestBodyRefresh();
			}
		}
		return EActiveTimerReturnType::Stop;
	}));
}

FVector2D SJointPropertyRows::GetTraySlideOffset() const
{
	if (!TrayWidthBox.IsValid()) return FVector2D::ZeroVector;

	const FVector2D Size(TrayWidthBox->GetDesiredSize());
	return OpensTrayOnRight() ? FVector2D(-FMath::Max<float>(Size.X, 1.f), 0.f) : FVector2D(0.f, -FMath::Max<float>(Size.Y, 1.f));
}

void SJointPropertyRows::PlayTrayAnimation(const bool bOpen, const bool bFromHidden)
{
	using namespace JointPropertyRowsDefs;

	VOLT_STOP_ANIM(TrayTrack);
	const float Seconds = bOpen ? TrayOpenSeconds : (OpensTrayOnRight() ? TrayCloseSeconds / RightTrayCloseSpeed : TrayCloseSeconds);
	const EEasingFunc::Type Easing = bOpen ? EEasingFunc::ExpoOut : EEasingFunc::ExpoIn;

	//The content slides down from under the node, or right from its side (the tray clips it), and fades in; back to close.
	const UVoltAnimation* Animation = VOLT_MAKE_ANIMATION()(
		VOLT_MAKE_MODULE(UVolt_ASM_InterpRenderOpacity)
		.InterpolationMode(EVoltInterpMode::AlphaBased)
		.bUseStartOpacity(bFromHidden)
		.StartOpacity(0.f)
		.TargetOpacity(bOpen ? 1.f : 0.f)
		.AlphaBasedDuration(Seconds)
		.AlphaBasedEasingFunction(Easing),
		VOLT_MAKE_MODULE(UVolt_ASM_InterpWidgetTransform)
		.InterpolationMode(EVoltInterpMode::AlphaBased)
		//Fresh: from before its place (hidden by the clip). Otherwise from where it is (Volt's last).
		.bUseStartWidgetTransform(bFromHidden)
		.StartWidgetTransform(MakeTransform(GetTraySlideOffset(), 1.f, 0.f))
		.TargetWidgetTransform(MakeTransform(bOpen ? FVector2D::ZeroVector : GetTraySlideOffset(), 1.f, 0.f))
		.AlphaBasedDuration(Seconds)
		.AlphaBasedEasingFunction(Easing)
	);
	TrayTrack = VOLT_PLAY_ANIM(TrayWidthBox, Animation);
}

bool SJointPropertyRows::GetTrayPlacement(const SJointGraphPanel& Panel, FVector2D& OutPosition, float& OutWidth) const
{
	using namespace JointPropertyRowsDefs;

	const TSharedPtr<SJointGraphNodeBase> Owner = OwnerGraphNode.Pin();
	UJointEdGraphNode* Node = EdNode.Get();
	if (!Owner.IsValid() || !Node) return false;

	//The node of the graph that holds this one (itself, or the node of a fragment): the panel places it.
	UJointEdGraphNode* TopNode = Node->GetParentmostNode() ? Node->GetParentmostNode() : Node;
	const TSharedPtr<SJointGraphNodeBase> TopWidget = TopNode->GetGraphNodeSlateForPanel(StaticCastSharedRef<SGraphPanel>(ConstCastSharedRef<SWidget>(Panel.AsShared()))).Pin();
	if (!TopWidget.IsValid()) return false;

	const FGeometry& TopGeometry = TopWidget->GetPaintSpaceGeometry();
	const FGeometry& OwnerGeometry = Owner->GetPaintSpaceGeometry();
	const FGeometry& RowsGeometry = GetPaintSpaceGeometry();
	const FVector2D OwnerSize = OwnerGeometry.GetLocalSize();
	const FVector2D RowsSize = RowsGeometry.GetLocalSize();

	if (OpensTrayOnRight())
	{
		if (TopGeometry.GetLocalSize().IsNearlyZero() || OwnerSize.IsNearlyZero()) return false;

		//On the right of the graph node, at the top of this one: the mouse goes straight there along the row. (The rows may be
		//collapsed.)
		const FVector2D OwnerTop = TopGeometry.AbsoluteToLocal(OwnerGeometry.LocalToAbsolute(FVector2D::ZeroVector));
		const FVector2D TopPosition(Panel.GraphToPanelPoint(FVector2D(TopNode->NodePosX, TopNode->NodePosY)));
		const float Top = TopNode == Node ? FJointEditorStyle::Margin_Shadow.Top : OwnerTop.Y;
		OutWidth = MinTrayWidth;
		OutPosition = TopPosition + FVector2D(TopGeometry.GetLocalSize().X + TrayRightGap, Top) * Panel.GetZoomAmount();
		return true;
	}

	if (TopGeometry.GetLocalSize().IsNearlyZero() || OwnerSize.IsNearlyZero() || RowsSize.IsNearlyZero()) return false;

	//Where the rows and the node's bottom are in the graph node, from their last paint: relative to it, so the same in any space.
	const FVector2D RowsLeft = TopGeometry.AbsoluteToLocal(RowsGeometry.LocalToAbsolute(FVector2D::ZeroVector));
	const FVector2D RowsRight = TopGeometry.AbsoluteToLocal(RowsGeometry.LocalToAbsolute(FVector2D(RowsSize.X, 0.f)));
	//The lower of the node's bottom and the rows' (a node of a fixed size can show its rows past its bottom).
	const FVector2D OwnerBottom = TopGeometry.AbsoluteToLocal(OwnerGeometry.LocalToAbsolute(FVector2D(0.f, OwnerSize.Y)));
	const FVector2D RowsBottom = TopGeometry.AbsoluteToLocal(RowsGeometry.LocalToAbsolute(FVector2D(0.f, RowsSize.Y)));
	const FVector2D Bottom(0.f, FMath::Max(OwnerBottom.Y, RowsBottom.Y));

	//Under the node, centered on the rows (the node's body inside its margins), as wide as them or wider. The panel places the graph
	//node as it arranges its nodes (its position in the graph, the view offset and the zoom): the tray follows it in paint and in
	//the widget paths of the events alike. The width is in the node's units (the panel scales the tray by its zoom).
	const float Zoom = Panel.GetZoomAmount();
	const FVector2D TopPosition(Panel.GraphToPanelPoint(FVector2D(TopNode->NodePosX, TopNode->NodePosY)));
	const float NodeUnitsPerRowsUnit = (RowsRight.X - RowsLeft.X) / RowsSize.X;
	OutWidth = FMath::Max<float>(RowsSize.X * NodeUnitsPerRowsUnit, MinTrayWidth);
	OutPosition = TopPosition + FVector2D((RowsLeft.X + RowsRight.X) * 0.5f, Bottom.Y) * Zoom;

	if (TrayWidthBox.IsValid() && !FMath::IsNearlyEqual(LastTrayWidth, OutWidth))
	{
		LastTrayWidth = OutWidth;
		TrayWidthBox->SetMinDesiredWidth(OutWidth);
	}
	return true;
}

#undef LOCTEXT_NAMESPACE
