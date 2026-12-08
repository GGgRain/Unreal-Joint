//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "JointEdGraph.h"
#include "Misc/EngineVersionComparison.h"
#include "JointEdGraphNode.h"
#include "JointEditorSettings.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "RenderingThread.h"
#include "PropertyHandle.h"
#include "SGraphPanel.h"
#include "TickableEditorObject.h"
#include "Async/TaskGraphInterfaces.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "EditorWidget/SJointGraphPanel.h"
#include "EditorWidget/SJointPropertyTrayLayer.h"
#include "Widgets/SOverlay.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Framework/Application/SlateApplication.h"
#include "GraphNode/SJointGraphNodeBase.h"
#include "GraphNode/SJointPropertyRows.h"
#include "Misc/AutomationTest.h"
#include "Slate/WidgetRenderer.h"
#include "Tests/JointScriptingTestTypes.h"
#include "UObject/StrongObjectPtr.h"
#include "VoltSubsystem.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace JointSimpleDisplayTests
{
	UJointManager* CreateManager(const FString& Name)
	{
		UPackage* Package = CreatePackage(*(TEXT("/Game/JointScriptingTests/") + Name));
		UJointManager* Manager = NewObject<UJointManager>(Package, *Name, RF_Public | RF_Standalone | RF_Transactional);
		UJointManagerFactory::CreateDefaultRootGraphForJointManager(Manager);
		return Manager;
	}

	void DestroyManager(UJointManager* Manager)
	{
		if (!Manager) return;
		UPackage* Package = Manager->GetPackage();
		Manager->ClearFlags(RF_Public | RF_Standalone);
		Manager->MarkAsGarbage();
		Package->SetDirtyFlag(false);
		Package->MarkAsGarbage();
	}

	/** Columns x Rows simple display nodes in a grid (no links), Spacing apart. */
	bool ApplyGrid(UJointManager* Manager, const int32 Columns, const int32 Rows, const FVector2D Spacing)
	{
		const FString NodeClass = UJointScriptingTestSimpleDisplayNode::StaticClass()->GetPathName();
		FString Nodes;
		for (int32 Index = 0; Index < Columns * Rows; ++Index)
		{
			Nodes += FString::Printf(TEXT(", { \"id\": \"n%d\", \"class\": \"%s\" }"), Index, *NodeClass);
		}
		const FString Document = FString::Printf(
			TEXT("{ \"format\": \"joint-text\", \"version\": 1, \"asset\": \"%s\", \"graphs\": [{ \"id\": \"root\", \"nodes\": [ { \"id\": \"manager\", \"kind\": \"manager\" }%s ], \"links\": [ ] }] }"),
			*Manager->GetPackage()->GetName(), *Nodes);

		FJointApplyOptions Options;
		Options.bWriteBack = false;
		if (!UJointScriptingLibrary::ApplyText(Manager, Document, Options).bSucceeded) return false;

		int32 Index = 0;
		for (UEdGraphNode* Node : Manager->GetJointGraphAs<UJointEdGraph>()->Nodes)
		{
			UJointEdGraphNode* EdNode = Cast<UJointEdGraphNode>(Node);
			if (!EdNode || !Cast<UJointScriptingTestSimpleDisplayNode>(EdNode->GetCastedNodeInstance())) continue;

			Node->NodePosX = FMath::RoundToInt((Index % Columns) * Spacing.X);
			Node->NodePosY = FMath::RoundToInt((Index / Columns) * Spacing.Y);
			++Index;
		}
		return Index == Columns * Rows;
	}

	/** Set the simple display settings for a test (property rows or details views, and the rows' style), and put them back. */
	struct FScopedPropertyRows
	{
		explicit FScopedPropertyRows(const bool bRows, const EJointSimpleDisplayStyle Style = EJointSimpleDisplayStyle::Rows)
		{
			bWas = UJointEditorSettings::Get()->bUsePropertyRowsForSimpleDisplay;
			StyleWas = UJointEditorSettings::Get()->SimpleDisplayStyle;
			UJointEditorSettings::Get()->bUsePropertyRowsForSimpleDisplay = bRows;
			UJointEditorSettings::Get()->SimpleDisplayStyle = Style;
		}

		~FScopedPropertyRows()
		{
			UJointEditorSettings::Get()->bUsePropertyRowsForSimpleDisplay = bWas;
			UJointEditorSettings::Get()->SimpleDisplayStyle = StyleWas;
		}

		bool bWas = false;
		EJointSimpleDisplayStyle StyleWas = EJointSimpleDisplayStyle::Summary;
	};

	/** Slate marks the active timers that are due in its tick (protected): a frame by hand does it too. */
	struct FSlateTimerAccess : public FSlateApplicationBase
	{
		static void UpdatePendingTimers()
		{
#if UE_VERSION_OLDER_THAN(5, 1, 0)
			bool (FSlateApplicationBase::*Update)() = &FSlateTimerAccess::AnyActiveTimersArePending; // 5.0: it updates and returns the flag
#else
			void (FSlateApplicationBase::*Update)() = &FSlateTimerAccess::UpdateAnyActiveTimersArePending;
#endif
			(FSlateApplicationBase::Get().*Update)();
		}
	};

	/**
	 * Runs editor frames by hand, without the engine loop: the editor tickables (property row generators tick there), the game
	 * thread tasks (the details views finish their setup in one), and a draw of the widget (which ticks the widgets and runs their
	 * active timers, as a window's paint does).
	 */
	struct FFrameDriver
	{
		explicit FFrameDriver(const FIntPoint InSize, const float InScale = 1.f)
			: Size(InSize)
			, Scale(InScale)
			, Target(NewObject<UTextureRenderTarget2D>(GetTransientPackage(), NAME_None, RF_Transient))
		{
			//sRGB, as UMG draws widgets into render targets: the pixels read back are the colors on screen.
			Target->SRGB = true;
			Target->RenderTargetFormat = RTF_RGBA8;
			Target->ClearColor = FLinearColor(0.010f, 0.010f, 0.014f);
			Target->InitCustomFormat(Size.X, Size.Y, PF_B8G8R8A8, false);
			Target->UpdateResourceImmediate(true);

			Renderer = new FWidgetRenderer(false, true);
			Renderer->SetIsPrepassNeeded(true);
			Time = FApp::GetCurrentTime();
		}

		~FFrameDriver()
		{
			BeginCleanup(Renderer);
			FlushRenderingCommands();
		}

		/** One frame. Adds its game thread time: the tickables and tasks, and the draw. */
		void Frame(const TSharedPtr<SWidget>& Widget, double& InOutTickMs, double& InOutDrawMs)
		{
			constexpr float DeltaTime = 1.f / 60.f;
			Time = FMath::Max(Time + DeltaTime, FPlatformTime::Seconds());
			FApp::SetCurrentTime(Time);
			FApp::SetDeltaTime(DeltaTime);

			//Not measured: Slate's time and its due timers, as its tick does.
			FSlateApplication::Get().Tick(ESlateTickType::Time);
			FSlateTimerAccess::UpdatePendingTimers();
			//Volt's animations, as Slate's pre-tick (in a widget tick, not run here) does.
			if (UVoltSubsystem* Volt = GEngine ? GEngine->GetEngineSubsystem<UVoltSubsystem>() : nullptr) Volt->OnSlateApplicationPreTick(DeltaTime);

			const double Start = FPlatformTime::Seconds();
			FTickableEditorObject::TickObjects(DeltaTime);
			FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
			const double Ticked = FPlatformTime::Seconds();
			//At a scale: as the editor at a DPI scale.
			if (Widget.IsValid()) Renderer->DrawWidget(Target.Get(), Widget.ToSharedRef(), Scale, FVector2D(Size) / Scale, DeltaTime);
			const double Drawn = FPlatformTime::Seconds();

			//Not measured: the render thread draws the frame.
			FlushRenderingCommands();

			InOutTickMs += (Ticked - Start) * 1000.0;
			InOutDrawMs += (Drawn - Ticked) * 1000.0;
		}

		FIntPoint Size;
		float Scale = 1.f;
		TStrongObjectPtr<UTextureRenderTarget2D> Target;
		FWidgetRenderer* Renderer = nullptr;
		double Time = 0;
	};

	/** The widgets under a widget by type name, and their count. */
	void CountWidgets(const TSharedRef<SWidget>& Widget, TMap<FName, int32>& OutCounts, int32& OutTotal)
	{
		++OutTotal;
		OutCounts.FindOrAdd(Widget->GetType())++;

		FChildren* Children = Widget->GetAllChildren();
		for (int32 Index = 0; Children && Index < Children->Num(); ++Index) CountWidgets(Children->GetChildAt(Index), OutCounts, OutTotal);
	}

	/** The first visible widget of a type under a widget. */
	TSharedPtr<SWidget> FindWidgetOfType(const TSharedRef<SWidget>& Widget, const FName Type)
	{
		if (!Widget->GetVisibility().IsVisible()) return nullptr;
		if (Widget->GetType() == Type) return Widget;
		FChildren* Children = Widget->GetAllChildren();
		for (int32 Index = 0; Children && Index < Children->Num(); ++Index)
		{
			if (const TSharedPtr<SWidget> Found = FindWidgetOfType(Children->GetChildAt(Index), Type)) return Found;
		}
		return nullptr;
	}

	/** The geometry of a widget as the events find it: arranged down from a widget (ArrangeChildren), as a widget path is made. */
	bool FindArrangedGeometry(const TSharedRef<SWidget>& Widget, const FGeometry& Geometry, const SWidget* Target, FGeometry& OutGeometry)
	{
		if (&Widget.Get() == Target)
		{
			OutGeometry = Geometry;
			return true;
		}
		FArrangedChildren Arranged(EVisibility::Visible);
		Widget->ArrangeChildren(Geometry, Arranged);
		for (int32 Index = 0; Index < Arranged.Num(); ++Index)
		{
			if (FindArrangedGeometry(Arranged[Index].Widget, Arranged[Index].Geometry, Target, OutGeometry)) return true;
		}
		return false;
	}

	bool CanDrawWidgets()
	{
		return FApp::CanEverRender() && !IsRunningCommandlet() && FSlateApplication::IsInitialized() && FSlateApplication::Get().GetRenderer() != nullptr;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointSimpleDisplayRowsTest, "Joint.Editor.Scripting.SimpleDisplay.Rows", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** The property rows show the listed properties of the node instance, in their order, except the ones hidden on the editor node. */
bool FJointSimpleDisplayRowsTest::RunTest(const FString& Parameters)
{
	using namespace JointSimpleDisplayTests;

	UJointManager* Manager = CreateManager(TEXT("JM_SimpleDisplayRowsTest"));
	if (!TestTrue(TEXT("Apply a node"), ApplyGrid(Manager, 1, 1, FVector2D::ZeroVector)))
	{
		DestroyManager(Manager);
		return false;
	}

	UJointEdGraphNode* EdNode = nullptr;
	for (UEdGraphNode* Node : Manager->GetJointGraphAs<UJointEdGraph>()->Nodes)
	{
		UJointEdGraphNode* Candidate = Cast<UJointEdGraphNode>(Node);
		if (Candidate && Cast<UJointScriptingTestSimpleDisplayNode>(Candidate->GetCastedNodeInstance())) EdNode = Candidate;
	}
	UJointNodeBase* Instance = EdNode ? EdNode->GetCastedNodeInstance() : nullptr;
	if (!TestNotNull(TEXT("The node"), Instance))
	{
		DestroyManager(Manager);
		return false;
	}

	const TArray<FJointGraphNodePropertyData>& Data = Instance->EdNodeSetting.PropertyDataForSimpleDisplayOnGraphNode;

	TSharedRef<SJointPropertyRows> Rows = SNew(SJointPropertyRows).Object(Instance).PropertyData(Data).Style(EJointSimpleDisplayStyle::Rows);
	TestFalse(TEXT("Not made before it is shown"), Rows->IsBuilt());

	Rows = SNew(SJointPropertyRows).Object(Instance).PropertyData(Data).Style(EJointSimpleDisplayStyle::Rows).bDeferUntilShown(false);
	TestEqual(TEXT("A row for each listed property"), Rows->GetRowCount(), Data.Num());

	//A hidden property has a row too (shown in the visibility change mode).
	EdNode->SimpleDisplayHiddenProperties.Add(TEXT("Speaker"));
	Rows = SNew(SJointPropertyRows).Object(Instance).PropertyData(Data).Style(EJointSimpleDisplayStyle::Rows).bDeferUntilShown(false);
	TestEqual(TEXT("The hidden one has a row"), Rows->GetRowCount(), Data.Num());
	EdNode->SimpleDisplayHiddenProperties.Remove(TEXT("Speaker"));

	//Reset to default, copy and paste, as a details view row does.
	UJointScriptingTestSimpleDisplayNode* Node = CastChecked<UJointScriptingTestSimpleDisplayNode>(Instance);
	const TSharedPtr<FJointPropertyRowState> CountRow = Rows->FindRow(TEXT("Count"));
	if (TestTrue(TEXT("The Count row"), CountRow.IsValid()))
	{
		const int32 Default = GetDefault<UJointScriptingTestSimpleDisplayNode>()->Count;
		TestFalse(TEXT("No reset at the default"), CountRow->CanReset());

		//As an edit does: through the property, which notifies the change.
		CountRow->Handle->SetValue(Default + 4);
		TestTrue(TEXT("A reset when it differs"), CountRow->CanReset());
		CountRow->Reset();
		TestEqual(TEXT("Reset to the default"), Node->Count, Default);

		Node->Count = 42;
		CountRow->Copy();
		Node->Count = 1;
		TestTrue(TEXT("Something to paste"), CountRow->CanPaste());
		CountRow->Paste();
		TestEqual(TEXT("Pasted the copied value"), Node->Count, 42);
	}

	//The layout is kept with the editor node: a node widget made again shows the rows expanded as they were.
	EdNode->SimpleDisplayExpansionStates.Add(TEXT("Numbers"));
	Rows = SNew(SJointPropertyRows).Object(Instance).PropertyData(Data).Style(EJointSimpleDisplayStyle::Rows).bDeferUntilShown(false);
	TestEqual(TEXT("The expanded array shows its elements again"), Rows->GetRowCount(), Data.Num() + Node->Numbers.Num());
	EdNode->SimpleDisplayExpansionStates.Reset();

	//The visibility change mode of the Joint editor goes in and out of node widgets with property rows (no details view).
	{
		FScopedPropertyRows Setting(true);
		TSharedPtr<SJointGraphPanel> Panel;
		SAssignNew(Panel, SJointGraphPanel, SGraphPanel::FArguments().GraphObj(Manager->GetJointGraphAs<UJointEdGraph>()));
		Panel->Update();

		const TSharedPtr<SGraphNode> Widget = Panel->GetNodeWidgetFromGuid(EdNode->NodeGuid);
		if (TestTrue(TEXT("The node widget"), Widget.IsValid()))
		{
			const TSharedPtr<SJointGraphNodeBase> JointWidget = StaticCastSharedPtr<SJointGraphNodeBase>(Widget);
			JointWidget->OnVisibilityChangeModeForSimpleDisplayPropertyEnter();
			JointWidget->OnVisibilityChangeModeForSimpleDisplayPropertyExit();
			TestTrue(TEXT("In and out of the visibility change mode"), true);
		}
	}

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointSimpleDisplayTimingTest, "Joint.Editor.Scripting.SimpleDisplay.Timing", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The game thread time of the simple display of 48 nodes (9 properties each) in a graph panel drawn at 2560x1440, with details views
 * and with property rows: making the panel, the first 1.5 s (the details views are made late), then frames at zoom 0.75 (every node
 * on screen, full detail) and at zoom 0.25 (low detail). The frames' time is over a panel of the same graph without the section.
 * Needs widgets drawn; skipped otherwise.
 */
bool FJointSimpleDisplayTimingTest::RunTest(const FString& Parameters)
{
	using namespace JointSimpleDisplayTests;

	if (!CanDrawWidgets())
	{
		AddInfo(TEXT("Skipped: widgets aren't drawn here."));
		return true;
	}

	constexpr int32 Columns = 8;
	constexpr int32 RowsOfNodes = 6;
	const FVector2D Spacing(420.f, 310.f);
	const FIntPoint Size(2560, 1440);
	constexpr int32 WarmupFrames = 90;
	constexpr double WarmupSeconds = 1.5;
	constexpr int32 MeasuredFrames = 120;

	UJointManager* Manager = CreateManager(TEXT("JM_SimpleDisplayTimingTest"));
	if (!TestTrue(TEXT("Apply the grid"), ApplyGrid(Manager, Columns, RowsOfNodes, Spacing)))
	{
		DestroyManager(Manager);
		return false;
	}
	UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();
	const FVector2D Center = FVector2D(Columns * Spacing.X, RowsOfNodes * Spacing.Y) * 0.5f;

	FFrameDriver Driver(Size);

	const auto MakePanel = [Graph]()
	{
		TSharedPtr<SJointGraphPanel> Panel;
		SAssignNew(Panel, SJointGraphPanel, SGraphPanel::FArguments()
			.GraphObj(Graph)
			.ShowGraphStateOverlay(false)
			.InitialZoomToFit(false));
		Panel->Update();
		return Panel;
	};

	const auto View = [&Center, &Size](const TSharedPtr<SJointGraphPanel>& Panel, const float Zoom)
	{
		Panel->RestoreViewSettings(Center - FVector2D(Size) * 0.5f / Zoom, Zoom);
	};

	struct FResult
	{
		double CreateMs = 0;
		double WarmupMs = 0;
		double Tick075 = 0, Draw075 = 0, Tick025 = 0, Draw025 = 0;
		int32 Widgets = 0, DetailsViews = 0, RowWidgets = 0;
	};

	//Frames: the average time of a frame at each zoom, and the setup (making the panel, then the warmup frames).
	const auto Run = [&](const bool bRows, const bool bWithSection, const EJointSimpleDisplayStyle Style = EJointSimpleDisplayStyle::Rows) -> FResult
	{
		FResult Result;
		FScopedPropertyRows Setting(bRows, Style);

		//The section is in the nodes' property data: without it, the node widgets have no section.
		TArray<TArray<FJointGraphNodePropertyData>> Saved;
		if (!bWithSection)
		{
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				UJointEdGraphNode* EdNode = Cast<UJointEdGraphNode>(Node);
				UJointNodeBase* Instance = EdNode ? EdNode->GetCastedNodeInstance() : nullptr;
				Saved.Add(Instance ? Instance->EdNodeSetting.PropertyDataForSimpleDisplayOnGraphNode : TArray<FJointGraphNodePropertyData>());
				if (Instance) Instance->EdNodeSetting.PropertyDataForSimpleDisplayOnGraphNode.Reset();
			}
		}

		const double Start = FPlatformTime::Seconds();
		TSharedPtr<SJointGraphPanel> Panel = MakePanel();
		Result.CreateMs = (FPlatformTime::Seconds() - Start) * 1000.0;

		View(Panel, 0.75f);
		//The details views are made after a random delay (in real time): run until it has passed.
		double WarmupTick = 0, WarmupDraw = 0;
		const double WarmupEnd = FPlatformTime::Seconds() + WarmupSeconds;
		for (int32 Frame = 0; Frame < WarmupFrames || FPlatformTime::Seconds() < WarmupEnd; ++Frame) Driver.Frame(Panel, WarmupTick, WarmupDraw);
		Result.WarmupMs = WarmupTick + WarmupDraw;

		TMap<FName, int32> Counts;
		CountWidgets(Panel.ToSharedRef(), Counts, Result.Widgets);
		Result.DetailsViews = Counts.FindRef(TEXT("SDetailsView"));
		Result.RowWidgets = Counts.FindRef(TEXT("SJointPropertyRows"));

		for (int32 Frame = 0; Frame < MeasuredFrames; ++Frame) Driver.Frame(Panel, Result.Tick075, Result.Draw075);

		View(Panel, 0.25f);
		double Unused0 = 0, Unused1 = 0;
		for (int32 Frame = 0; Frame < 30; ++Frame) Driver.Frame(Panel, Unused0, Unused1);
		for (int32 Frame = 0; Frame < MeasuredFrames; ++Frame) Driver.Frame(Panel, Result.Tick025, Result.Draw025);

		Result.Tick075 /= MeasuredFrames;
		Result.Draw075 /= MeasuredFrames;
		Result.Tick025 /= MeasuredFrames;
		Result.Draw025 /= MeasuredFrames;

		Panel.Reset();
		FlushRenderingCommands();
		CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);

		if (!bWithSection)
		{
			int32 Index = 0;
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				UJointEdGraphNode* EdNode = Cast<UJointEdGraphNode>(Node);
				if (UJointNodeBase* Instance = EdNode ? EdNode->GetCastedNodeInstance() : nullptr) Instance->EdNodeSetting.PropertyDataForSimpleDisplayOnGraphNode = Saved[Index];
				++Index;
			}
		}
		return Result;
	};

	const auto Report = [this](const TCHAR* Name, const FResult& Result, const FResult& Base)
	{
		AddInfo(FString::Printf(TEXT("SIMPLEDISPLAY %-14s | widgets %6d, details views %3d, property rows %3d"), Name, Result.Widgets, Result.DetailsViews, Result.RowWidgets));
		AddInfo(FString::Printf(TEXT("SIMPLEDISPLAY %-14s | make panel %7.1f ms | setup frames %8.1f ms | frame at 0.75: tick %6.2f + draw %6.2f ms (+%6.2f over none) | frame at 0.25: tick %6.2f + draw %6.2f ms (+%6.2f over none)"),
			Name, Result.CreateMs, Result.WarmupMs,
			Result.Tick075, Result.Draw075, (Result.Tick075 + Result.Draw075) - (Base.Tick075 + Base.Draw075),
			Result.Tick025, Result.Draw025, (Result.Tick025 + Result.Draw025) - (Base.Tick025 + Base.Draw025)));
	};

	//A first run warms the caches (fonts, styles, the classes' customizations); not reported.
	Run(false, true);
	Run(true, true);

	const FResult None = Run(false, false);
	const FResult DetailsViews = Run(false, true);
	const FResult PropertyRows = Run(true, true);
	const FResult Summary = Run(true, true, EJointSimpleDisplayStyle::Summary);

	Report(TEXT("none"), None, None);
	Report(TEXT("details views"), DetailsViews, None);
	Report(TEXT("property rows"), PropertyRows, None);
	Report(TEXT("summary"), Summary, None);

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointSimpleDisplaySummaryTest, "Joint.Editor.Scripting.SimpleDisplay.Summary", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The summary style: the pinned properties are rows on the node (by the class, or pinned / unpinned on the node), the others that
 * differ from their default are chips, and the tray has a row of every property that isn't hidden.
 */
bool FJointSimpleDisplaySummaryTest::RunTest(const FString& Parameters)
{
	using namespace JointSimpleDisplayTests;

	UJointManager* Manager = CreateManager(TEXT("JM_SimpleDisplaySummaryTest"));
	if (!TestTrue(TEXT("Apply a node"), ApplyGrid(Manager, 1, 1, FVector2D::ZeroVector)))
	{
		DestroyManager(Manager);
		return false;
	}

	UJointEdGraphNode* EdNode = nullptr;
	for (UEdGraphNode* Node : Manager->GetJointGraphAs<UJointEdGraph>()->Nodes)
	{
		UJointEdGraphNode* Candidate = Cast<UJointEdGraphNode>(Node);
		if (Candidate && Cast<UJointScriptingTestSimpleDisplayNode>(Candidate->GetCastedNodeInstance())) EdNode = Candidate;
	}
	UJointScriptingTestSimpleDisplayNode* Node = EdNode ? Cast<UJointScriptingTestSimpleDisplayNode>(EdNode->GetCastedNodeInstance()) : nullptr;
	if (!TestNotNull(TEXT("The node"), Node))
	{
		DestroyManager(Manager);
		return false;
	}

	TArray<FJointGraphNodePropertyData> Data = Node->EdNodeSetting.PropertyDataForSimpleDisplayOnGraphNode;
	const auto Make = [&Data, Node]()
	{
		return SNew(SJointPropertyRows).Object(Node).PropertyData(Data).Style(EJointSimpleDisplayStyle::Summary).bDeferUntilShown(false);
	};

	TSharedRef<SJointPropertyRows> Rows = Make();
	TestTrue(TEXT("The summary shows"), Rows->IsSummary());
	TestEqual(TEXT("At the defaults: no chip"), Rows->GetChipCount(), 0);
	TestEqual(TEXT("At the defaults: no row on the node"), Rows->GetNodeRowCount(), 0);

	//A value that differs from its default is a chip.
	Node->Count = 7;
	Node->Speaker = TEXT("Narrator");
	Rows = Make();
	TestEqual(TEXT("Two values differ: two chips"), Rows->GetChipCount(), 2);

	//Pinned on the node: a row instead of a chip; pinned by the class: a row; the node's unpin wins over the class.
	EdNode->SimpleDisplayPinOverrides.Add(TEXT("Count"), true);
	Rows = Make();
	TestEqual(TEXT("The pinned one is a row"), Rows->GetNodeRowCount(), 1);
	TestEqual(TEXT("The pinned one is no chip"), Rows->GetChipCount(), 1);
	TestTrue(TEXT("Count is pinned"), Rows->IsPinned(TEXT("Count")));

	for (FJointGraphNodePropertyData& Entry : Data)
	{
		if (Entry.PropertyName == TEXT("Weight")) Entry.bAlwaysShowOnNode = true;
	}
	Rows = Make();
	TestEqual(TEXT("The class pins Weight: two rows"), Rows->GetNodeRowCount(), 2);

	Rows->SetPinned(TEXT("Weight"), false);
	TestEqual(TEXT("Unpinned on the node: kept as an override"), EdNode->SimpleDisplayPinOverrides.FindRef(TEXT("Weight")), false);
	Rows->SetPinned(TEXT("Weight"), true);
	TestFalse(TEXT("Pinned as the class does: no override"), EdNode->SimpleDisplayPinOverrides.Contains(TEXT("Weight")));

	//The tray: a row of every property but the hidden ones.
	EdNode->SimpleDisplayHiddenProperties.Add(TEXT("Line"));
	Rows = Make();
	Rows->OpenTray(TEXT("Count"));
	TestTrue(TEXT("The tray is shown"), Rows->IsTrayShown());
	TestTrue(TEXT("The tray was made"), Rows->GetTrayWidget().IsValid());
	TestEqual(TEXT("A tray row for each property but the hidden one"), Rows->GetRowCount() - Rows->GetNodeRowCount(), Data.Num() - 1);
	const TSharedPtr<FJointPropertyRowState> CountRow = Rows->FindRow(TEXT("Count"));
	TestTrue(TEXT("The Count row"), CountRow.IsValid());

	//A node pointer shows its customization's picker in its row (not an empty struct value to expand).
	TestTrue(TEXT("The node pointer's picker in the tray"), Rows->GetTrayWidget().IsValid() && JointSimpleDisplayTests::FindWidgetOfType(Rows->GetTrayWidget().ToSharedRef(), TEXT("SJointNodePointerSlateFeatureButtons")).IsValid());

	EdNode->SimpleDisplayHiddenProperties.Remove(TEXT("Line"));
	EdNode->SimpleDisplayPinOverrides.Reset();
	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointSimpleDisplayImagesTest, "Joint.Editor.Scripting.SimpleDisplay.Images", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Draw two simple display nodes at zoom 1, with details views and with property rows, and write them to
 * Saved/Automation/JointSimpleDisplay (BMP), to look at them. Needs widgets drawn; skipped otherwise.
 */
bool FJointSimpleDisplayImagesTest::RunTest(const FString& Parameters)
{
	using namespace JointSimpleDisplayTests;

	if (!CanDrawWidgets())
	{
		AddInfo(TEXT("Skipped: widgets aren't drawn here."));
		return true;
	}

	UJointManager* Manager = CreateManager(TEXT("JM_SimpleDisplayImagesTest"));
	if (!TestTrue(TEXT("Apply"), ApplyGrid(Manager, 2, 1, FVector2D(520.f, 0.f))))
	{
		DestroyManager(Manager);
		return false;
	}
	UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();

	//An asset in the asset reference, as a real node has.
	UTexture2D* Texture = LoadObject<UTexture2D>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
	UJointNodeBase* FirstInstance = nullptr;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		UJointEdGraphNode* EdNode = Cast<UJointEdGraphNode>(Node);
		if (UJointScriptingTestSimpleDisplayNode* Instance = EdNode ? Cast<UJointScriptingTestSimpleDisplayNode>(EdNode->GetCastedNodeInstance()) : nullptr)
		{
			Instance->Texture = Texture;
			if (!FirstInstance) FirstInstance = Instance;
		}
	}

	const FIntPoint Size(1100, 760);
	const FString Directory = FPaths::ProjectSavedDir() / TEXT("Automation") / TEXT("JointSimpleDisplay");

	//Values that differ from their default (chips) and a pinned property (a row), for the summary.
	if (UJointScriptingTestSimpleDisplayNode* Instance = Cast<UJointScriptingTestSimpleDisplayNode>(FirstInstance))
	{
		Instance->Count = 7;
		Instance->Speaker = TEXT("Narrator");
		Instance->bEnabled = false;
	}
	if (UJointEdGraphNode* FirstEdNode = FirstInstance ? Cast<UJointEdGraphNode>(FirstInstance->EdGraphNode.Get()) : nullptr)
	{
		FirstEdNode->SimpleDisplayPinOverrides.Add(TEXT("Line"), true);
	}

	enum class EImage { DetailsViews, PropertyRows, Summary, SummaryTray };
	for (const EImage Image : {EImage::DetailsViews, EImage::PropertyRows, EImage::Summary, EImage::SummaryTray})
	{
		const bool bRows = Image != EImage::DetailsViews;
		FScopedPropertyRows Setting(bRows, Image == EImage::Summary || Image == EImage::SummaryTray ? EJointSimpleDisplayStyle::Summary : EJointSimpleDisplayStyle::Rows);
		//The tray at a DPI scale of 1.25, as many editors run.
		FFrameDriver Driver(Image == EImage::SummaryTray ? FIntPoint(Size.X, 1400) : Size, Image == EImage::SummaryTray ? 1.25f : 1.f);

		TSharedPtr<SJointGraphPanel> Panel;
		SAssignNew(Panel, SJointGraphPanel, SGraphPanel::FArguments()
			.GraphObj(Graph)
			.ShowGraphStateOverlay(false)
			.InitialZoomToFit(false));
		Panel->Update();
		Panel->RestoreViewSettings(FVector2D(-40.f, -40.f), 1.f);

		//As the graph editor: the trays' layer over the panel.
		TSharedPtr<SWidget> Root = SNew(SOverlay)
			+ SOverlay::Slot()[ Panel.ToSharedRef() ]
			+ SOverlay::Slot()[ SNew(SJointPropertyTrayLayer).Panel(Panel) ];

		double Tick = 0, Draw = 0;
		const double End = FPlatformTime::Seconds() + 1.0;
		while (FPlatformTime::Seconds() < End) Driver.Frame(Root, Tick, Draw);

		//The tray of the first node, opened as its chip does, after its opening motion.
		if (Image == EImage::SummaryTray && FirstInstance)
		{
			const TSharedPtr<SJointGraphNodeBase> NodeWidget = StaticCastSharedPtr<SJointGraphNodeBase>(Panel->GetNodeWidgetFromGuid(FirstInstance->EdGraphNode->NodeGuid));
			const TSharedPtr<SJointPropertyRows> Rows = NodeWidget.IsValid() ? NodeWidget->GetPropertyRows() : nullptr;
			if (TestTrue(TEXT("The first node's property rows"), Rows.IsValid()))
			{
				Rows->OpenTray(TEXT("Count"));
				TestTrue(TEXT("The tray is shown"), Rows->IsTrayShown());

				//Partway through its slide out from under the node.
				for (int32 Frame = 0; Frame < 2; ++Frame) Driver.Frame(Root, Tick, Draw);
				TArray<FColor> SlidePixels;
				FTextureRenderTargetResource* SlideResource = Driver.Target->GameThread_GetRenderTargetResource();
				if (SlideResource && SlideResource->ReadPixels(SlidePixels) && SlidePixels.Num() == Driver.Size.X * Driver.Size.Y)
				{
					FFileHelper::CreateBitmap(*(Directory / TEXT("SummaryTraySliding.bmp")), Driver.Size.X, Driver.Size.Y, SlidePixels.GetData());
				}

				const double TrayEnd = FPlatformTime::Seconds() + 0.8;
				while (FPlatformTime::Seconds() < TrayEnd) Driver.Frame(Root, Tick, Draw);

				//The events find the tray's widgets where they are painted (a widget path is made with ArrangeChildren).
				for (const float Zoom : {1.f, 1.25f, 0.75f})
				{
					Panel->RestoreViewSettings(FVector2D(-40.f, -40.f), Zoom);
					for (int32 Frame = 0; Frame < 10; ++Frame) Driver.Frame(Root, Tick, Draw);

					const TSharedPtr<SWidget> CheckBox = Rows->GetTrayWidget().IsValid() ? FindWidgetOfType(Rows->GetTrayWidget().ToSharedRef(), TEXT("SCheckBox")) : nullptr;
					FGeometry Arranged;
					if (TestTrue(TEXT("A check box in the tray"), CheckBox.IsValid())
						&& TestTrue(TEXT("The check box is arranged under the panel"), FindArrangedGeometry(Root.ToSharedRef(), Root->GetPaintSpaceGeometry(), CheckBox.Get(), Arranged)))
					{
						const FGeometry& Painted = CheckBox->GetPaintSpaceGeometry();
						AddInfo(FString::Printf(TEXT("TRAYHIT zoom %.2f (panel zoom %.3f) painted %s size %s | arranged %s size %s"), Zoom, Panel->GetZoomAmount(),
							*Painted.GetAbsolutePosition().ToString(), *Painted.GetAbsoluteSize().ToString(), *Arranged.GetAbsolutePosition().ToString(), *Arranged.GetAbsoluteSize().ToString()));
						TestTrue(*FString::Printf(TEXT("Arranged where painted at zoom %.2f"), Zoom), Painted.GetAbsolutePosition().Equals(Arranged.GetAbsolutePosition(), 0.5f) && Painted.GetAbsoluteSize().Equals(Arranged.GetAbsoluteSize(), 0.5f));
					}
				}
				Panel->RestoreViewSettings(FVector2D(-40.f, -40.f), 1.f);
				for (int32 Frame = 0; Frame < 10; ++Frame) Driver.Frame(Root, Tick, Draw);

				{
					FVector2D Position;
					float Width = 0.f;
					const bool bPlaced = Rows->GetTrayPlacement(*Panel, Position, Width);
					const FGeometry& NodeGeometry = NodeWidget->GetPaintSpaceGeometry();
					const FGeometry& TrayGeometry = Rows->GetTrayWidget()->GetPaintSpaceGeometry();
					AddInfo(FString::Printf(TEXT("TRAYPLACE placed %d at %s width %.1f | node abs %s size %s local %s | tray abs %s | panel abs %s scale %.2f"), bPlaced,
						*Position.ToString(), Width, *NodeGeometry.GetAbsolutePosition().ToString(), *NodeGeometry.GetAbsoluteSize().ToString(), *NodeGeometry.GetLocalSize().ToString(),
						*TrayGeometry.GetAbsolutePosition().ToString(), *Panel->GetPaintSpaceGeometry().GetAbsolutePosition().ToString(), Panel->GetPaintSpaceGeometry().Scale));
				}
			}
		}

		TArray<FColor> Pixels;
		FTextureRenderTargetResource* Resource = Driver.Target->GameThread_GetRenderTargetResource();
		if (TestTrue(TEXT("Read the image"), Resource && Resource->ReadPixels(Pixels) && Pixels.Num() == Driver.Size.X * Driver.Size.Y))
		{
			const TCHAR* Names[] = {TEXT("DetailsViews.bmp"), TEXT("PropertyRows.bmp"), TEXT("Summary.bmp"), TEXT("SummaryTray.bmp")};
			const FString File = Directory / Names[static_cast<int32>(Image)];
			TestTrue(*FString::Printf(TEXT("Write %s"), *File), FFileHelper::CreateBitmap(*File, Driver.Size.X, Driver.Size.Y, Pixels.GetData()));
			AddInfo(TEXT("Wrote ") + File);
		}

		//The tray follows the mouse and the selection: it closes a moment after the mouse leaves the node, and stays open while the
		//node is the only one selected.
		if (Image == EImage::SummaryTray && FirstInstance)
		{
			const TSharedPtr<SJointGraphNodeBase> NodeWidget = StaticCastSharedPtr<SJointGraphNodeBase>(Panel->GetNodeWidgetFromGuid(FirstInstance->EdGraphNode->NodeGuid));
			const TSharedPtr<SJointPropertyRows> Rows = NodeWidget.IsValid() ? NodeWidget->GetPropertyRows() : nullptr;
			if (Rows.IsValid())
			{
				const auto RunFor = [&](const double Seconds)
				{
					const double Until = FPlatformTime::Seconds() + Seconds;
					while (FPlatformTime::Seconds() < Until) Driver.Frame(Root, Tick, Draw);
				};

				Panel->NotifyNodeHovered(NodeWidget.ToSharedRef(), true);
				Panel->NotifyNodeHovered(NodeWidget.ToSharedRef(), false);
				TestTrue(TEXT("Still shown right after the mouse leaves"), Rows->IsTrayShown());
				RunFor(0.8);
				TestFalse(TEXT("Closed a moment after the mouse left"), Rows->IsTrayShown());

				Panel->SelectionManager.SelectSingleNode(FirstInstance->EdGraphNode.Get());
				TestTrue(TEXT("Open while the node is selected alone"), Rows->IsTrayShown());
				RunFor(0.8);
				TestTrue(TEXT("Still open while selected"), Rows->IsTrayShown());
				Panel->SelectionManager.ClearSelectionSet();
				RunFor(0.8);
				TestFalse(TEXT("Closed once deselected"), Rows->IsTrayShown());

				//A drag closes it at once and opens none. After it, the dragged selection keeps none open, and the node under the mouse
				//opens one only once the mouse leaves it and enters it again.
				Panel->SelectionManager.SelectSingleNode(FirstInstance->EdGraphNode.Get());
				TestTrue(TEXT("Open while selected, before the drag"), Rows->IsTrayShown());
				Panel->SuppressPropertyTrays();
				RunFor(0.4);
				TestFalse(TEXT("Closed when a drag starts"), Rows->IsTrayShown());
				Panel->NotifyNodeHovered(NodeWidget.ToSharedRef(), true);
				TestFalse(TEXT("None opens during the drag"), Rows->IsTrayShown());
				Panel->OnMouseMove(Panel->GetPaintSpaceGeometry(), FPointerEvent());
				TestFalse(TEXT("None reopens after the drag (the selection, the node under the mouse)"), Rows->IsTrayShown());
				Panel->NotifyNodeHovered(NodeWidget.ToSharedRef(), false);
				Panel->NotifyNodeHovered(NodeWidget.ToSharedRef(), true);
				TestTrue(TEXT("Opens when the mouse enters the node again"), Rows->IsTrayShown());
				Panel->NotifyNodeHovered(NodeWidget.ToSharedRef(), false);
				Panel->SelectionManager.ClearSelectionSet();
			}
		}

		Root.Reset();
		Panel.Reset();
		FlushRenderingCommands();
	}

	//The rows at the width they want, and in a box narrower than that (a node of a fixed size): they must stay inside it.
	if (FirstInstance)
	{
		for (const float Width : {0.f, 240.f})
		{
			const FIntPoint ImageSize(Width > 0.f ? 320 : 640, 420);
			FFrameDriver Driver(ImageSize);
			const TSharedRef<SWidget> Rows = SNew(SBox)
				.Padding(FMargin(20.f))
				.HAlign(HAlign_Left)
				.VAlign(VAlign_Top)
				[
					SNew(SBox)
					.WidthOverride(Width > 0.f ? FOptionalSize(Width) : FOptionalSize())
					[
						SNew(SJointPropertyRows)
						.Style(EJointSimpleDisplayStyle::Rows)
						.Object(FirstInstance)
						.PropertyData(FirstInstance->EdNodeSetting.PropertyDataForSimpleDisplayOnGraphNode)
						.bDeferUntilShown(false)
					]
				];

			double Tick = 0, Draw = 0;
			for (int32 Frame = 0; Frame < 10; ++Frame) Driver.Frame(Rows, Tick, Draw);

			TArray<FColor> Pixels;
			FTextureRenderTargetResource* Resource = Driver.Target->GameThread_GetRenderTargetResource();
			if (TestTrue(TEXT("Read the rows image"), Resource && Resource->ReadPixels(Pixels) && Pixels.Num() == ImageSize.X * ImageSize.Y))
			{
				const FString File = Directory / (Width > 0.f ? TEXT("PropertyRowsNarrow.bmp") : TEXT("PropertyRowsFree.bmp"));
				TestTrue(*FString::Printf(TEXT("Write %s"), *File), FFileHelper::CreateBitmap(*File, ImageSize.X, ImageSize.Y, Pixels.GetData()));
			}
		}
	}

	DestroyManager(Manager);
	return true;
}

#endif
