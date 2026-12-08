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
#include "Engine/TextureRenderTarget2D.h"
#include "Framework/Application/SlateApplication.h"
#include "GraphNode/SJointGraphNodeBase.h"
#include "GraphNode/SJointPropertyRows.h"
#include "Misc/AutomationTest.h"
#include "Slate/WidgetRenderer.h"
#include "Tests/JointScriptingTestTypes.h"
#include "UObject/StrongObjectPtr.h"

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

	/** Set the simple display setting for a test, and put it back. */
	struct FScopedPropertyRows
	{
		explicit FScopedPropertyRows(const bool bRows)
		{
			bWas = UJointEditorSettings::Get()->bUsePropertyRowsForSimpleDisplay;
			UJointEditorSettings::Get()->bUsePropertyRowsForSimpleDisplay = bRows;
		}

		~FScopedPropertyRows() { UJointEditorSettings::Get()->bUsePropertyRowsForSimpleDisplay = bWas; }

		bool bWas = false;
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
		explicit FFrameDriver(const FIntPoint InSize)
			: Size(InSize)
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

			const double Start = FPlatformTime::Seconds();
			FTickableEditorObject::TickObjects(DeltaTime);
			FTaskGraphInterface::Get().ProcessThreadUntilIdle(ENamedThreads::GameThread);
			const double Ticked = FPlatformTime::Seconds();
			if (Widget.IsValid()) Renderer->DrawWidget(Target.Get(), Widget.ToSharedRef(), FVector2D(Size), DeltaTime);
			const double Drawn = FPlatformTime::Seconds();

			//Not measured: the render thread draws the frame.
			FlushRenderingCommands();

			InOutTickMs += (Ticked - Start) * 1000.0;
			InOutDrawMs += (Drawn - Ticked) * 1000.0;
		}

		FIntPoint Size;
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

	TSharedRef<SJointPropertyRows> Rows = SNew(SJointPropertyRows).Object(Instance).PropertyData(Data);
	TestFalse(TEXT("Not made before it is shown"), Rows->IsBuilt());

	Rows = SNew(SJointPropertyRows).Object(Instance).PropertyData(Data).bDeferUntilShown(false);
	TestEqual(TEXT("A row for each listed property"), Rows->GetRowCount(), Data.Num());

	//A hidden property has a row too (shown in the visibility change mode).
	EdNode->SimpleDisplayHiddenProperties.Add(TEXT("Speaker"));
	Rows = SNew(SJointPropertyRows).Object(Instance).PropertyData(Data).bDeferUntilShown(false);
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
	Rows = SNew(SJointPropertyRows).Object(Instance).PropertyData(Data).bDeferUntilShown(false);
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
	const auto Run = [&](const bool bRows, const bool bWithSection) -> FResult
	{
		FResult Result;
		FScopedPropertyRows Setting(bRows);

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

	Report(TEXT("none"), None, None);
	Report(TEXT("details views"), DetailsViews, None);
	Report(TEXT("property rows"), PropertyRows, None);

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

	for (const bool bRows : {false, true})
	{
		FScopedPropertyRows Setting(bRows);
		FFrameDriver Driver(Size);

		TSharedPtr<SJointGraphPanel> Panel;
		SAssignNew(Panel, SJointGraphPanel, SGraphPanel::FArguments()
			.GraphObj(Graph)
			.ShowGraphStateOverlay(false)
			.InitialZoomToFit(false));
		Panel->Update();
		Panel->RestoreViewSettings(FVector2D(-40.f, -40.f), 1.f);

		double Tick = 0, Draw = 0;
		const double End = FPlatformTime::Seconds() + 1.0;
		while (FPlatformTime::Seconds() < End) Driver.Frame(Panel, Tick, Draw);

		TArray<FColor> Pixels;
		FTextureRenderTargetResource* Resource = Driver.Target->GameThread_GetRenderTargetResource();
		if (TestTrue(TEXT("Read the image"), Resource && Resource->ReadPixels(Pixels) && Pixels.Num() == Size.X * Size.Y))
		{
			const FString File = Directory / (bRows ? TEXT("PropertyRows.bmp") : TEXT("DetailsViews.bmp"));
			TestTrue(*FString::Printf(TEXT("Write %s"), *File), FFileHelper::CreateBitmap(*File, Size.X, Size.Y, Pixels.GetData()));
			AddInfo(TEXT("Wrote ") + File);
		}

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
