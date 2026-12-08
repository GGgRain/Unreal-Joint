//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Asset/Thumbnail/JointManagerThumbnail.h"

#include "CanvasTypes.h"
#include "Misc/EngineVersionComparison.h"
#include "JointEdGraph.h"
#include "JointEditorSettings.h"
#include "JointManager.h"
#include "ObjectTools.h"
#include "RenderingThread.h"
#include "SGraphPanel.h"
#include "Asset/Thumbnail/JointManagerThumbnailRenderer.h"
#include "EditorWidget/SJointGraphPanel.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/PackageName.h"
#include "ProfilingDebugging/CpuProfilerTrace.h"
#include "Slate/WidgetRenderer.h"
#include "ThumbnailRendering/ThumbnailManager.h"
#include "UObject/Package.h"
#include "UObject/UObjectGlobals.h"

namespace JointManagerThumbnailHelpers
{
	FDelegateHandle PackageDirtyHandle;

	/** The space around the nodes in a capture, in graph units. */
	constexpr float CaptureMargin = 40.f;

	UJointEdGraph* GetRootGraph(const UJointManager* Manager)
	{
		return Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
	}

	/** Tell the content browser to load or draw the thumbnail again. */
	void RefreshContentBrowser(const UJointManager* Manager)
	{
#if UE_VERSION_OLDER_THAN(5, 1, 0)
		// Before 5.1 the content browser's thumbnails are dirtied by a changed property, as the engine's own editors do.
		FPropertyChangedEvent Event(nullptr);
		FCoreUObjectDelegates::OnObjectPropertyChanged.Broadcast(const_cast<UJointManager*>(Manager), Event);
#else
		UThumbnailManager::Get().GetOnThumbnailDirtied().Broadcast(FSoftObjectPath(Manager));
#endif
	}

	/**
	 * A package became dirty: its Joint manager's thumbnail is drawn again when it is saved. The event comes with every change of a
	 * dirty package too; once per save is enough (the thumbnail stays dirty until the save draws it).
	 */
	void OnPackageMarkedDirty(UPackage* Package, const bool bWasDirty)
	{
		if (bWasDirty || !Package || IsGarbageCollecting() || GIsSavingPackage) return;

		UJointManager* Manager = FindObjectFast<UJointManager>(Package, FName(*FPackageName::GetShortName(Package)));
		if (Manager) FJointManagerThumbnail::Invalidate(Manager);
	}
}

void FJointManagerThumbnail::Register()
{
	UThumbnailManager::Get().RegisterCustomRenderer(UJointManager::StaticClass(), UJointManagerThumbnailRenderer::StaticClass());
	JointManagerThumbnailHelpers::PackageDirtyHandle = UPackage::PackageMarkedDirtyEvent.AddStatic(&JointManagerThumbnailHelpers::OnPackageMarkedDirty);
}

void FJointManagerThumbnail::Unregister()
{
	UPackage::PackageMarkedDirtyEvent.Remove(JointManagerThumbnailHelpers::PackageDirtyHandle);

	if (UObjectInitialized() && !IsEngineExitRequested())
	{
		UThumbnailManager::Get().UnregisterCustomRenderer(UJointManager::StaticClass());
	}
}

bool FJointManagerThumbnail::ShouldCapture(const UJointManager* Manager)
{
	const UJointEdGraph* Graph = JointManagerThumbnailHelpers::GetRootGraph(Manager);
	if (!Graph || Graph->Nodes.Num() == 0) return false;

	const UJointEditorSettings* Settings = UJointEditorSettings::Get();
	if (!Settings || !Settings->bCaptureGraphForThumbnail) return false;
	if (Settings->ThumbnailCaptureMaxNodes > 0 && Graph->Nodes.Num() > Settings->ThumbnailCaptureMaxNodes) return false;

	//Widgets are drawn only where Slate renders (not a commandlet, not -NullRHI), and not while the engine closes (a save at exit
	//draws the diagram: no graph widgets made and no wait for the render thread then).
	return !IsEngineExitRequested() && FApp::CanEverRender() && !IsRunningCommandlet() && FSlateApplication::IsInitialized() && FSlateApplication::Get().GetRenderer() != nullptr;
}

bool FJointManagerThumbnail::DrawCapture(const UJointManager* Manager, FCanvas* Canvas, const int32 X, const int32 Y, const uint32 Width, const uint32 Height)
{
	TRACE_CPUPROFILER_EVENT_SCOPE(JointThumbnail_DrawCapture);

	UJointEdGraph* Graph = JointManagerThumbnailHelpers::GetRootGraph(Manager);
	FRenderTarget* Target = Canvas ? Canvas->GetRenderTarget() : nullptr;
	if (!Graph || Graph->Nodes.Num() == 0 || !Target || Width < 1 || Height < 1) return false;

	TSharedPtr<SJointGraphPanel> Panel;
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(JointThumbnail_CreatePanel);
		SAssignNew(Panel, SJointGraphPanel, SGraphPanel::FArguments()
			.GraphObj(Graph)
			.DisplayAsReadOnly(true)
			.ShowGraphStateOverlay(false)
			.InitialZoomToFit(false));
		Panel->Update();
	}

	//1. The bounds of the nodes: their positions and measured sizes. Each node widget is measured on its own (the panel measures only
	//   the nodes in its view).
	FBox2D Bounds(ForceInit);
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(JointThumbnail_Measure);
		for (const UEdGraphNode* Node : Graph->Nodes)
		{
			const TSharedPtr<SGraphNode> Widget = Node ? Panel->GetNodeWidgetFromGuid(Node->NodeGuid) : nullptr;
			if (!Widget.IsValid()) continue;

			Widget->SlatePrepass(1.f);
			const FVector2D Position(Node->NodePosX, Node->NodePosY);
			Bounds += Position;
			Bounds += Position + FVector2D(Widget->GetDesiredSize());
		}
	}
	if (!Bounds.bIsValid) return false;

	const FVector2D Min = Bounds.Min - FVector2D(JointManagerThumbnailHelpers::CaptureMargin);
	const FVector2D Max = Bounds.Max + FVector2D(JointManagerThumbnailHelpers::CaptureMargin);
	const FVector2D DrawSize(Width, Height);

	//2. Frame the nodes: the largest zoom level of the panel that shows them all, centered. (The panel's own ZoomToFit runs in its
	//   tick, which a widget renderer doesn't run.) The panel snaps to the nearest of its zoom levels: lower the request until the
	//   level it picks fits.
	const FVector2D Extent = FVector2D::Max(Max - Min, FVector2D(1, 1));
	const float Fit = FMath::Min(DrawSize.X / Extent.X, DrawSize.Y / Extent.Y);

	float Requested = Fit;
	for (int32 Attempt = 0; Attempt < 32; ++Attempt)
	{
		Panel->RestoreViewSettings(FVector2D::ZeroVector, Requested);
		if (Panel->GetZoomAmount() <= Fit + KINDA_SMALL_NUMBER) break;
		Requested *= 0.85f;
	}

	const float Zoom = Panel->GetZoomAmount();
	Panel->RestoreViewSettings((Min + Max) * 0.5f - DrawSize * 0.5f / Zoom, Zoom);

	//3. Draw into the canvas' target, over what the canvas drew (as the engine draws widget blueprints into their thumbnails).
	//   Twice: the nodes choose their detail by the zoom as they are drawn.
	Canvas->Flush_GameThread();

	FWidgetRenderer* Renderer = new FWidgetRenderer(true, false);
	Renderer->SetIsPrepassNeeded(true);
	Renderer->ViewOffset = FVector2D(X, Y);
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(JointThumbnail_Draw);
		Renderer->DrawWidget(Target, Panel.ToSharedRef(), DrawSize, 0.f);
		Renderer->DrawWidget(Target, Panel.ToSharedRef(), DrawSize, 0.f);
	}
	BeginCleanup(Renderer);

	//The draws are done before the panel goes away.
	{
		TRACE_CPUPROFILER_EVENT_SCOPE(JointThumbnail_FlushRendering);
		FlushRenderingCommands();
	}
	return true;
}

void FJointManagerThumbnail::Refresh(UJointManager* Manager)
{
	if (!Manager) return;

	//Dirty first: a package that becomes dirty marks its thumbnail dirty, and the one drawn now is the one to save.
	Manager->MarkPackageDirty();
	ThumbnailTools::GenerateThumbnailForObjectToSaveToDisk(Manager);

	JointManagerThumbnailHelpers::RefreshContentBrowser(Manager);
}

void FJointManagerThumbnail::Invalidate(UJointManager* Manager)
{
	if (!Manager) return;

	//As the engine does for a changed property (UThumbnailManager::DirtyThumbnailForObject): the thumbnail in memory, else the
	//one saved in the package, is marked dirty, so the save draws it again instead of keeping the saved one.
	const FString FullName = Manager->GetFullName();
	UPackage* Package = Manager->GetPackage();

	FObjectThumbnail* Thumbnail = ThumbnailTools::GetThumbnailForObject(Manager);
	if (!Thumbnail && !Package->HasAnyPackageFlags(PKG_NewlyCreated) && !FPackageName::IsMemoryPackage(Package->GetName()))
	{
		FThumbnailMap Loaded;
		if (ThumbnailTools::ConditionallyLoadThumbnailsForObjects({FName(*FullName)}, Loaded))
		{
			if (FObjectThumbnail* Saved = Loaded.Find(FName(*FullName))) Thumbnail = ThumbnailTools::CacheThumbnail(FullName, Saved, Package);
		}
	}

	if (Thumbnail && !Thumbnail->IsDirty()) Thumbnail->MarkAsDirty();
	JointManagerThumbnailHelpers::RefreshContentBrowser(Manager);
}
