//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "GraphNode/SJointPropertyRows.h"

#include "IDetailTreeNode.h"
#include "IDetailCustomization.h"
#include "Misc/EngineVersionComparison.h"
#include "Node/JointNodeBase.h"
#include "IPropertyRowGenerator.h"
#include "JointEdGraphNode.h"
#include "JointEdGraphNodesCustomization.h"
#include "JointEditorStyle.h"
#include "JointEditorToolkit.h"
#include "HAL/PlatformApplicationMisc.h"
#include "PropertyEditorModule.h"
#include "PropertyHandle.h"
#include "ScopedTransaction.h"
#include "SGraphPanel.h"
#include "VoltDecl.h"
#include "Framework/Application/SlateApplication.h"
#include "Framework/MultiBox/MultiBoxBuilder.h"
#include "GraphNode/SJointGraphNodeBase.h"
#if __has_include("Misc/TransactionObjectEvent.h")
#include "Misc/TransactionObjectEvent.h"
#else
#include "Misc/ITransaction.h" // FTransactionObjectEvent before 5.1
#endif
#include "Module/Volt_ASM_InterpRenderOpacity.h"
#include "Modules/ModuleManager.h"
#include "Node/JointNodeBase.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "UObject/UObjectGlobals.h"
#include "Widgets/SOverlay.h"
#include "Widgets/SPanel.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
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
	const FLinearColor HoverColor(1.f, 1.f, 1.f, 0.045f);
	/** The white of a pulse, over the row's widgets. */
	const FLinearColor PulseColor(1.f, 1.f, 1.f, 0.5f);
	constexpr float PulseSeconds = 0.6f;

	const FSlateBrush* WhiteBrush() { return FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush("WhiteBrush"); }

	bool IsSameOrInside(const UObject* Changed, const UObject* Object)
	{
		return Changed && Object && (Changed == Object || Changed->IsIn(Object));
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

void FJointPropertyRowState::SetHovered(const bool bInHovered)
{
	HoveredCells = FMath::Max(0, HoveredCells + (bInHovered ? 1 : -1));
	ApplyRestColor();
}

FLinearColor FJointPropertyRowState::GetRestColor() const
{
	using namespace JointPropertyRowsDefs;
	return HoveredCells > 0 ? HoverColor : RestColor;
}

void FJointPropertyRowState::ApplyRestColor()
{
	const FLinearColor Color = GetRestColor();
	for (const TWeakPtr<SBorder>& Cell : Cells)
	{
		if (const TSharedPtr<SBorder> Border = Cell.Pin()) Border->SetBorderBackgroundColor(Color);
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
	EdNode = Object.IsValid() ? Cast<UJointEdGraphNode>(Object->EdGraphNode.Get()) : nullptr;
	for (const FJointGraphNodePropertyData& Data : InArgs._PropertyData) PropertyNames.AddUnique(Data.PropertyName);

	SetVisibility(EVisibility::SelfHitTestInvisible);

	ChildSlot
	[
		SNew(SWidgetSwitcher)
		.WidgetIndex(this, &SJointPropertyRows::GetSwitcherIndex)
		+ SWidgetSwitcher::Slot()
		[
			SAssignNew(FullDetail, SBorder)
			.BorderImage(FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush("Brushes.Panel"))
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

	if (Object.IsValid()) Build();
	return EActiveTimerReturnType::Stop;
}

void SJointPropertyRows::Build()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(SJointPropertyRows_Build);

	FPropertyEditorModule& PropertyEditorModule = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
	Generator = PropertyEditorModule.CreatePropertyRowGenerator(FPropertyRowGeneratorArgs());

	//The generator ticks always; skip its validation of every property node in every tick. Changes in structure refresh it instead.
#if UE_VERSION_OLDER_THAN(5, 1, 0)
	//Before 5.1 the rows can't be listed ignoring their visibility: hidden rows (properties not editable on instances) come with no layout that hides them.
	Generator->RegisterInstancedCustomPropertyLayout(UJointNodeBase::StaticClass(), FOnGetDetailCustomizationInstance::CreateLambda([]()
	{
		struct FShowEveryProperty : public IDetailCustomization
		{
			virtual void CustomizeDetails(IDetailLayoutBuilder&) override {}
		};
		return MakeShared<FShowEveryProperty>();
	}));
#endif
	Generator->SetCustomValidatePropertyNodesFunction(FOnValidatePropertyRowGeneratorNodes::CreateLambda([](const FRootPropertyNodeList&) { return false; }));
	Generator->OnRowsRefreshed().AddSP(this, &SJointPropertyRows::Rebuild);
	Generator->SetObjects({Object.Get()});
	if (RowStates.IsEmpty()) Rebuild();

	PropertyChangedHandle = FCoreUObjectDelegates::OnObjectPropertyChanged.AddSP(this, &SJointPropertyRows::OnObjectPropertyChanged);
	TransactedHandle = FCoreUObjectDelegates::OnObjectTransacted.AddSP(this, &SJointPropertyRows::OnObjectTransacted);
}

SJointPropertyRows::~SJointPropertyRows()
{
	FCoreUObjectDelegates::OnObjectPropertyChanged.Remove(PropertyChangedHandle);
	FCoreUObjectDelegates::OnObjectTransacted.Remove(TransactedHandle);
}

TSharedPtr<FJointPropertyRowState> SJointPropertyRows::FindRow(const FName PropertyName) const
{
	for (const TSharedRef<FJointPropertyRowState>& Row : RowStates)
	{
		if (Row->Handle.IsValid() && Row->Handle->GetProperty() && Row->Handle->GetProperty()->GetFName() == PropertyName) return Row;
	}
	return nullptr;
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

void SJointPropertyRows::Rebuild()
{
	TRACE_CPUPROFILER_EVENT_SCOPE(SJointPropertyRows_Rebuild);

	RowBox->ClearChildren();
	ShownNodes.Reset();
	RowStates.Reset();

	if (!Generator.IsValid() || !Object.IsValid()) return;

	TMap<FName, TSharedRef<IDetailTreeNode>> Rows;
	TMap<FName, FName> Categories;
	for (const TSharedRef<IDetailTreeNode>& Root : Generator->GetRootTreeNodes()) CollectTopLevelRows(Root, NAME_None, Rows, Categories);

	//The categories in the order of their first property in the property data, and each one's properties in that order.
	TArray<FName> CategoryOrder;
	TMap<FName, TArray<FName>> CategoryProperties;
	for (const FName& Name : PropertyNames)
	{
		if (!Rows.Contains(Name)) continue;

		const FName Category = Categories.FindRef(Name);
		CategoryOrder.AddUnique(Category);
		CategoryProperties.FindOrAdd(Category).Add(Name);
	}

	for (const FName& Category : CategoryOrder)
	{
		const TArray<FName>& Properties = CategoryProperties[Category];
		AddCategoryHeader(Category, Properties);

		if (IsExpansionSet(TEXT("Collapsed:") + Category.ToString())) continue;
		for (const FName& Name : Properties) AddRow(Rows[Name], 0, Name);
	}
}

void SJointPropertyRows::AddCategoryHeader(const FName Category, const TArray<FName>& Properties)
{
	const FString Key = TEXT("Collapsed:") + Category.ToString();
	const bool bCollapsed = IsExpansionSet(Key);

	//Shown while one of its properties is.
	TAttribute<EVisibility> CategoryVisibility = TAttribute<EVisibility>::Create(TAttribute<EVisibility>::FGetter::CreateLambda([WeakThis = TWeakPtr<SJointPropertyRows>(SharedThis(this)), Properties]()
	{
		const TSharedPtr<SJointPropertyRows> This = WeakThis.Pin();
		if (!This) return EVisibility::Collapsed;
		for (const FName& Name : Properties)
		{
			if (This->GetPropertyVisibility(Name) == EVisibility::Visible) return EVisibility::Visible;
		}
		return EVisibility::Collapsed;
	}));

	RowBox->AddSlot().AutoHeight()
	[
		SNew(SButton)
		.Visibility(CategoryVisibility)
		.ButtonStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "NoBorder")
		.ContentPadding(FMargin(2.f, 3.f))
		.OnClicked_Lambda([this, Key]() { ToggleExpansion(Key); return FReply::Handled(); })
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 4.f, 0.f))
			[
				SNew(SImage)
				.Image(FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush(bCollapsed ? "TreeArrow_Collapsed" : "TreeArrow_Expanded"))
				.ColorAndOpacity(FSlateColor::UseForeground())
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

FString SJointPropertyRows::GetRowKey(const TSharedRef<IDetailTreeNode>& Node) const
{
	const TSharedPtr<IPropertyHandle> Handle = Node->CreatePropertyHandle();
	return Handle.IsValid() ? Handle->GeneratePathToProperty() : Node->GetNodeName().ToString();
}

void SJointPropertyRows::AddRow(const TSharedRef<IDetailTreeNode>& Node, const int32 Depth, const FName TopLevelProperty)
{
	using namespace JointPropertyRowsDefs;

	const FNodeWidgets Widgets = Node->CreateNodeWidgets();
	ShownNodes.Add(Node);

	const TSharedRef<FJointPropertyRowState> Row = MakeShared<FJointPropertyRowState>();
	Row->Handle = Node->CreatePropertyHandle();
	Row->Actions = Widgets.Actions;
	RowStates.Add(Row);

	TArray<TSharedRef<IDetailTreeNode>> Children;
	Node->GetChildren(Children);

	const FString Key = GetRowKey(Node);
	const bool bExpanded = IsExpansionSet(Key);

	//Hidden properties have rows too, shown in the visibility change mode of the Joint editor.
	const TAttribute<EVisibility> RowVisibility = TAttribute<EVisibility>::CreateSP(this, &SJointPropertyRows::GetPropertyVisibility, TopLevelProperty);

	TSharedRef<SWidget> Expander = Children.IsEmpty()
		? StaticCastSharedRef<SWidget>(SNew(SSpacer).Size(FVector2D(ExpanderSize, ExpanderSize)))
		: StaticCastSharedRef<SWidget>(SNew(SButton)
			.ButtonStyle(FJointEditorStyle::GetUEEditorSlateStyleSet(), "NoBorder")
			.ContentPadding(0)
			.OnClicked_Lambda([this, Key]() { ToggleExpansion(Key); return FReply::Handled(); })
			[
				SNew(SImage)
				.Image(FJointEditorStyle::GetUEEditorSlateStyleSet().GetBrush(bExpanded ? "TreeArrow_Expanded" : "TreeArrow_Collapsed"))
				.ColorAndOpacity(FSlateColor::UseForeground())
			]);

	const TSharedRef<SHorizontalBox> NameCell = SNew(SHorizontalBox)
		+ SHorizontalBox::Slot().AutoWidth()[ SNew(SSpacer).Size(FVector2D(IndentPerDepth * Depth, 1.f)) ]
		+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)[ Expander ];

	if (Widgets.WholeRowWidget.IsValid())
	{
		NameCell->AddSlot().FillWidth(1.f).VAlign(VAlign_Center)[ Widgets.WholeRowWidget.ToSharedRef() ];
		RowBox->AddSlot().AutoHeight()[ SNew(SJointPropertyRowCell, Row).Visibility(RowVisibility).Clipping(EWidgetClipping::ClipToBounds)[ NameCell ] ];
	}
	else
	{
		if (Widgets.EditConditionWidget.IsValid()) NameCell->AddSlot().AutoWidth().VAlign(VAlign_Center)[ Widgets.EditConditionWidget.ToSharedRef() ];
		if (Widgets.NameWidget.IsValid())
		{
			//The top level rows get the eye check box of the visibility change mode.
			const TSharedRef<SWidget> Name = Depth == 0 && Row->Handle.IsValid()
				? StaticCastSharedRef<SWidget>(SNew(SJointNodeInstanceSimpleDisplayPropertyName)
					.NameWidget(Widgets.NameWidget)
					.PropertyHandle(Row->Handle)
					.EdNode(EdNode.Get()))
				: Widgets.NameWidget.ToSharedRef();
			NameCell->AddSlot().AutoWidth().VAlign(VAlign_Center)[ Name ];
		}


		TSharedPtr<SButton> ResetButton;
		const TSharedRef<SHorizontalBox> ValueCell = SNew(SHorizontalBox);
		if (Widgets.ValueWidget.IsValid())
		{
			ValueCell->AddSlot().FillWidth(1.f).VAlign(VAlign_Center)
			[
				SNew(SBox)
				.MinDesiredWidth(Widgets.ValueWidgetLayoutData.MinWidth.Get(0.f))
				.MaxDesiredWidth(Widgets.ValueWidgetLayoutData.MaxWidth.IsSet() ? FOptionalSize(Widgets.ValueWidgetLayoutData.MaxWidth.GetValue()) : FOptionalSize())
				.HAlign(Widgets.ValueWidgetLayoutData.HorizontalAlignment)
				[
					Widgets.ValueWidget.ToSharedRef()
				]
			];
		}
		ValueCell->AddSlot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(4.f, 0.f, 0.f, 0.f))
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

		//The name and the value share the width at a fixed ratio in every row, so the columns line up; each is clipped to its part.
		RowBox->AddSlot().AutoHeight()
		[
			SNew(SJointPropertyRowColumns,
				SNew(SJointPropertyRowCell, Row)
				.Clipping(EWidgetClipping::ClipToBounds)
				[
					SNew(SBox).MinDesiredWidth(NameColumnMinWidth)[ NameCell ]
				],
				SNew(SJointPropertyRowCell, Row)
				.Clipping(EWidgetClipping::ClipToBounds)
				[
					ValueCell
				])
			.Visibility(RowVisibility)
		];
	}
	Row->UpdateResetButton();

	if (bExpanded)
	{
		for (const TSharedRef<IDetailTreeNode>& Child : Children) AddRow(Child, Depth + 1, TopLevelProperty);
	}
}

void SJointPropertyRows::ToggleExpansion(const FString Key)
{
	TSet<FString>& States = GetExpansionStates();
	if (States.Remove(Key) == 0) States.Add(Key);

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

bool SJointPropertyRows::IsInVisibilityChangeMode() const
{
	const UJointEdGraphNode* Node = EdNode.Get();
	return Node && Node->OptionalToolkit.IsValid() && Node->OptionalToolkit.Pin()->GetCheckedToggleVisibilityChangeModeForSimpleDisplayProperty();
}

EVisibility SJointPropertyRows::GetPropertyVisibility(const FName Property) const
{
	const UJointEdGraphNode* Node = EdNode.Get();
	const bool bHidden = Node && Node->SimpleDisplayHiddenProperties.Contains(Property);
	return !bHidden || IsInVisibilityChangeMode() ? EVisibility::Visible : EVisibility::Collapsed;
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
	for (const TSharedRef<FJointPropertyRowState>& Row : RowStates) Row->UpdateResetButton();

	//A value shows by itself (the value widgets read it when they are painted); a change in structure needs the rows made again.
	EPropertyChangeType::Type StructureChanges = EPropertyChangeType::ArrayAdd | EPropertyChangeType::ArrayRemove | EPropertyChangeType::ArrayClear |
		EPropertyChangeType::Duplicate | EPropertyChangeType::Redirected | EPropertyChangeType::Unspecified;
#if !UE_VERSION_OLDER_THAN(5, 1, 0)
	StructureChanges |= EPropertyChangeType::ArrayMove; //Before 5.1 a move is reported as a remove and an add.
#endif
	const bool bObjectReplaced = Event.ChangeType == EPropertyChangeType::ValueSet && CastField<FObjectPropertyBase>(Event.Property) != nullptr;

	if ((Event.ChangeType & StructureChanges) != 0 || bObjectReplaced) RequestRefresh();
}

void SJointPropertyRows::OnObjectTransacted(UObject* Changed, const FTransactionObjectEvent& Event)
{
	if (Event.GetEventType() != ETransactionObjectEventType::UndoRedo) return;
	if (!JointPropertyRowsDefs::IsSameOrInside(Changed, Object.Get())) return;

	if (Generator.IsValid()) Generator->InvalidateCachedState();
	RequestRefresh();
}

void SJointPropertyRows::RequestRefresh()
{
	if (bRefreshPending) return;
	bRefreshPending = true;

	//Once, the next time the widget is painted (not in the middle of the change, which may come from one of the rows).
	RegisterActiveTimer(0.f, FWidgetActiveTimerDelegate::CreateSP(this, &SJointPropertyRows::HandleRefresh));
}

EActiveTimerReturnType SJointPropertyRows::HandleRefresh(double InCurrentTime, float InDeltaTime)
{
	bRefreshPending = false;

	//Setting the object again makes the property nodes again: the generator refreshes its rows (OnRowsRefreshed).
	if (Generator.IsValid() && Object.IsValid()) Generator->SetObjects({Object.Get()});
	return EActiveTimerReturnType::Stop;
}

#undef LOCTEXT_NAMESPACE
