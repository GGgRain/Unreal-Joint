//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "JointEdGraph.h"
#include "JointEditorSettings.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "ObjectTools.h"
#include "Asset/Thumbnail/JointManagerThumbnail.h"
#include "Asset/Thumbnail/JointManagerThumbnailRenderer.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Framework/Application/SlateApplication.h"
#include "Misc/AutomationTest.h"
#include "Node/Derived/JN_Foundation.h"
#include "Tests/JointScriptingTestTypes.h"
#include "ThumbnailRendering/ThumbnailManager.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace JointThumbnailTests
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
		ThumbnailTools::CacheThumbnail(Manager->GetFullName(), nullptr, Package);
		Manager->ClearFlags(RF_Public | RF_Standalone);
		Manager->MarkAsGarbage();
		Package->SetDirtyFlag(false);
		Package->MarkAsGarbage();
	}

	bool Apply(UJointManager* Manager, const FString& Nodes, const FString& Links)
	{
		const FString Document = FString::Printf(
			TEXT("{ \"format\": \"joint-text\", \"version\": 1, \"asset\": \"%s\", \"graphs\": [{ \"id\": \"root\", \"nodes\": [ { \"id\": \"manager\", \"kind\": \"manager\" }%s ], \"links\": [ %s ] }] }"),
			*Manager->GetPackage()->GetName(), *Nodes, *Links);

		FJointApplyOptions Options;
		Options.bWriteBack = false;
		return UJointScriptingLibrary::ApplyText(Manager, Document, Options).bSucceeded;
	}

	/** manager -> n0 -> n1 -> ... with the given fragments on each node. */
	bool ApplyChain(UJointManager* Manager, const int32 Count, const int32 FragmentsPerNode)
	{
		const FString NodeClass = UJN_Foundation::StaticClass()->GetPathName();
		const FString FragmentClass = UJointScriptingTestFragment::StaticClass()->GetPathName();

		FString Nodes;
		FString Links = TEXT("{ \"from\": \"manager\", \"fromPin\": \"Start\", \"to\": \"n0\", \"toPin\": \"In\" }");
		for (int32 Index = 0; Index < Count; ++Index)
		{
			FString Fragments;
			for (int32 Fragment = 0; Fragment < FragmentsPerNode; ++Fragment)
			{
				Fragments += FString::Printf(TEXT("%s{ \"id\": \"n%d.f%d\", \"class\": \"%s\" }"), Fragment > 0 ? TEXT(", ") : TEXT(""), Index, Fragment, *FragmentClass);
			}
			Nodes += FString::Printf(TEXT(", { \"id\": \"n%d\", \"class\": \"%s\", \"fragments\": [ %s ] }"), Index, *NodeClass, *Fragments);
			if (Index > 0) Links += FString::Printf(TEXT(", { \"from\": \"n%d\", \"fromPin\": \"Out\", \"to\": \"n%d\", \"toPin\": \"In\" }"), Index - 1, Index);
		}
		return Apply(Manager, Nodes, Links);
	}

	/** Whether widgets can be drawn here (a capture needs it). */
	bool CanDrawWidgets()
	{
		return FApp::CanEverRender() && !IsRunningCommandlet() && FSlateApplication::IsInitialized() && FSlateApplication::Get().GetRenderer() != nullptr;
	}

	/** Set the thumbnail settings for a test, and put them back. */
	struct FScopedThumbnailSettings
	{
		FScopedThumbnailSettings(const bool bCapture, const int32 MaxNodes)
		{
			UJointEditorSettings* Settings = UJointEditorSettings::Get();
			bWasCapture = Settings->bCaptureGraphForThumbnail;
			WasMaxNodes = Settings->ThumbnailCaptureMaxNodes;
			Settings->bCaptureGraphForThumbnail = bCapture;
			Settings->ThumbnailCaptureMaxNodes = MaxNodes;
		}

		~FScopedThumbnailSettings()
		{
			UJointEditorSettings* Settings = UJointEditorSettings::Get();
			Settings->bCaptureGraphForThumbnail = bWasCapture;
			Settings->ThumbnailCaptureMaxNodes = WasMaxNodes;
		}

		bool bWasCapture = true;
		int32 WasMaxNodes = 0;
	};

	void Render(UJointManager* Manager, const int32 Size, FObjectThumbnail& OutThumbnail)
	{
		ThumbnailTools::RenderThumbnail(Manager, Size, Size, ThumbnailTools::EThumbnailTextureFlushMode::AlwaysFlush, nullptr, &OutThumbnail);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointThumbnailRendererTest, "Joint.Editor.Scripting.Thumbnail.Renderer", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Joint managers with nodes are drawn by their renderer: a capture when the package is saved, or a diagram whenever they change. */
bool FJointThumbnailRendererTest::RunTest(const FString& Parameters)
{
	using namespace JointThumbnailTests;

	UJointManager* Manager = CreateManager(TEXT("JM_ThumbnailRendererTest"));
	UJointManagerThumbnailRenderer* Renderer = NewObject<UJointManagerThumbnailRenderer>();

	Manager->GetJointGraphAs<UJointEdGraph>()->Nodes.Empty();
	TestFalse(TEXT("An empty graph isn't drawn"), Renderer->CanVisualizeAsset(Manager));
	DestroyManager(Manager);

	Manager = CreateManager(TEXT("JM_ThumbnailRendererTest2"));
	TestTrue(TEXT("Apply a node"), ApplyChain(Manager, 1, 0));

	//The engine makes no renderer where nothing renders (ex, -NullRHI).
	if (FApp::CanEverRender())
	{
		const FThumbnailRenderingInfo* Info = UThumbnailManager::Get().GetRenderingInfo(Manager);
		TestTrue(TEXT("The renderer of Joint managers is registered"), Info && Info->Renderer && Info->Renderer->IsA<UJointManagerThumbnailRenderer>());
	}
	TestTrue(TEXT("A graph with nodes is drawn"), Renderer->CanVisualizeAsset(Manager));

#if JOINT_WITH_THUMBNAIL_RENDER_FREQUENCY
	{
		FScopedThumbnailSettings Settings(false, 0);
		TestEqual(TEXT("The diagram is drawn when the asset changes"), Renderer->GetThumbnailRenderFrequency(Manager), EThumbnailRenderFrequency::OnPropertyChange);
	}
	{
		FScopedThumbnailSettings Settings(true, 0);
		TestEqual(TEXT("A capture is drawn when the asset is saved (else the diagram)"), Renderer->GetThumbnailRenderFrequency(Manager),
			CanDrawWidgets() ? EThumbnailRenderFrequency::OnAssetSave : EThumbnailRenderFrequency::OnPropertyChange);
	}
#else
	TestFalse(TEXT("Not drawn in real time: drawn again when the asset changes"), Renderer->AllowsRealtimeThumbnails(Manager));
#endif

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointThumbnailInvalidateTest, "Joint.Editor.Scripting.Thumbnail.Invalidate", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** A package that becomes dirty marks its thumbnail dirty, so the next save draws it again. */
bool FJointThumbnailInvalidateTest::RunTest(const FString& Parameters)
{
	using namespace JointThumbnailTests;

	UJointManager* Manager = CreateManager(TEXT("JM_ThumbnailInvalidateTest"));
	UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();
	UPackage* Package = Manager->GetPackage();

	//A saved, clean thumbnail.
	FObjectThumbnail Saved;
	Saved.SetImageSize(4, 4);
	Saved.AccessImageData().SetNumZeroed(4 * 4 * sizeof(FColor));
	FObjectThumbnail* Cached = ThumbnailTools::CacheThumbnail(Manager->GetFullName(), &Saved, Package);
	Package->SetDirtyFlag(false);
	TestFalse(TEXT("Clean to start with"), Cached && Cached->IsDirty());

	Graph->MarkPackageDirty();
	Cached = ThumbnailTools::GetThumbnailForObject(Manager);
	TestTrue(TEXT("The thumbnail is marked dirty when the package becomes dirty"), Cached && Cached->IsDirty());

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointThumbnailCaptureTest, "Joint.Editor.Scripting.Thumbnail.Capture", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** The thumbnail is a capture of the graph where widgets are drawn, within the node limit, unless the setting is off. */
bool FJointThumbnailCaptureTest::RunTest(const FString& Parameters)
{
	using namespace JointThumbnailTests;

	UJointManager* Manager = CreateManager(TEXT("JM_ThumbnailCaptureTest"));
	TestTrue(TEXT("Apply a chain"), ApplyChain(Manager, 3, 1));
	const int32 NodeCount = Manager->GetJointGraphAs<UJointEdGraph>()->Nodes.Num();

	AddInfo(FString::Printf(TEXT("Widgets drawn here: %s"), CanDrawWidgets() ? TEXT("yes") : TEXT("no")));
	{
		FScopedThumbnailSettings Settings(false, 0);
		TestFalse(TEXT("Setting off: the diagram"), FJointManagerThumbnail::ShouldCapture(Manager));
	}
	{
		FScopedThumbnailSettings Settings(true, NodeCount - 1);
		TestFalse(TEXT("More nodes than the limit: the diagram"), FJointManagerThumbnail::ShouldCapture(Manager));
	}
	{
		FScopedThumbnailSettings Settings(true, NodeCount);
		TestEqual(TEXT("Within the limit: a capture where widgets are drawn"), FJointManagerThumbnail::ShouldCapture(Manager), CanDrawWidgets());
	}

	if (CanDrawWidgets())
	{
		FObjectThumbnail Diagram;
		FObjectThumbnail Capture;
		{
			FScopedThumbnailSettings Settings(false, 0);
			Render(Manager, 128, Diagram);
		}
		{
			FScopedThumbnailSettings Settings(true, 0);
			Render(Manager, 128, Capture);
		}

		TestTrue(TEXT("The capture has the image"), Capture.GetImageWidth() == 128 && Capture.GetUncompressedImageData().Num() == 128 * 128 * 4);
		TestTrue(TEXT("And it isn't the diagram"), Capture.GetUncompressedImageData() != Diagram.GetUncompressedImageData());
	}

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointThumbnailImagesTest, "Joint.Editor.Scripting.Thumbnail.Images", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Draw the diagram and the capture of a sample graph and write them to Saved/Automation/JointThumbnail (BMP), to look at them.
 * Needs widgets drawn (run the editor, without -NullRHI); skipped otherwise.
 */
bool FJointThumbnailImagesTest::RunTest(const FString& Parameters)
{
	using namespace JointThumbnailTests;

	if (!CanDrawWidgets())
	{
		AddInfo(TEXT("Skipped: widgets aren't drawn here."));
		return true;
	}

	UJointManager* Manager = CreateManager(TEXT("JM_ThumbnailImagesTest"));

	//manager -> a -> b (fragments) -> c, and d on its own.
	const FString Node = UJN_Foundation::StaticClass()->GetPathName();
	FString Fragments;
	for (int32 Index = 0; Index < 4; ++Index)
	{
		Fragments += FString::Printf(TEXT("%s{ \"id\": \"b.f%d\", \"class\": \"%s\" }"), Index > 0 ? TEXT(", ") : TEXT(""), Index, *UJointScriptingTestFragment::StaticClass()->GetPathName());
	}
	const bool bApplied = Apply(Manager,
		FString::Printf(TEXT(", { \"id\": \"a\", \"class\": \"%s\" }, { \"id\": \"b\", \"class\": \"%s\", \"fragments\": [ %s ] }, { \"id\": \"c\", \"class\": \"%s\" }, { \"id\": \"d\", \"class\": \"%s\" }"),
			*Node, *Node, *Fragments, *Node, *Node),
		TEXT("{ \"from\": \"manager\", \"fromPin\": \"Start\", \"to\": \"a\", \"toPin\": \"In\" }, { \"from\": \"a\", \"fromPin\": \"Out\", \"to\": \"b\", \"toPin\": \"In\" }, ")
		TEXT("{ \"from\": \"b\", \"fromPin\": \"Out\", \"to\": \"c\", \"toPin\": \"In\" }"));
	if (!TestTrue(TEXT("Apply"), bApplied))
	{
		DestroyManager(Manager);
		return false;
	}

	const FString Directory = FPaths::ProjectSavedDir() / TEXT("Automation") / TEXT("JointThumbnail");
	const auto Write = [this, &Directory](const FString& Name, const FObjectThumbnail& Thumbnail)
	{
		if (!TestTrue(*FString::Printf(TEXT("%s has an image"), *Name), Thumbnail.GetImageWidth() > 0)) return;

		const TArray<uint8>& Data = Thumbnail.GetUncompressedImageData();
		const FString File = Directory / (Name + TEXT(".bmp"));
		TestTrue(*FString::Printf(TEXT("Write %s"), *File), FFileHelper::CreateBitmap(*File, Thumbnail.GetImageWidth(), Thumbnail.GetImageHeight(), reinterpret_cast<const FColor*>(Data.GetData())));
		AddInfo(TEXT("Wrote ") + File);
	};

	FObjectThumbnail Diagram;
	{
		FScopedThumbnailSettings Settings(false, 0);
		Render(Manager, 256, Diagram);
	}
	Write(TEXT("Diagram"), Diagram);

	FObjectThumbnail Capture;
	{
		FScopedThumbnailSettings Settings(true, 0);
		Render(Manager, 512, Capture);
	}
	Write(TEXT("Capture"), Capture);

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointThumbnailTimingTest, "Joint.Editor.Scripting.Thumbnail.Timing", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Measure how long the thumbnail takes, captured and as a diagram: chains of 10..400 nodes (2 fragments each), and the Joint
 * managers of the project (loaded, drawn into a thumbnail of the test only; nothing is changed or saved). Needs widgets drawn.
 */
bool FJointThumbnailTimingTest::RunTest(const FString& Parameters)
{
	using namespace JointThumbnailTests;

	if (!CanDrawWidgets())
	{
		AddInfo(TEXT("Skipped: widgets aren't drawn here."));
		return true;
	}

	//First, cold, then the median of 3 warm runs, in milliseconds.
	const auto Measure = [](const TFunction<void()>& Run, double& OutCold, double& OutWarm)
	{
		double Start = FPlatformTime::Seconds();
		Run();
		OutCold = (FPlatformTime::Seconds() - Start) * 1000.0;

		TArray<double> Warm;
		for (int32 Index = 0; Index < 3; ++Index)
		{
			Start = FPlatformTime::Seconds();
			Run();
			Warm.Add((FPlatformTime::Seconds() - Start) * 1000.0);
		}
		Warm.Sort();
		OutWarm = Warm[1];
	};

	const auto Report = [this, &Measure](const FString& Name, UJointManager* Manager)
	{
		const int32 NodeCount = Manager->GetJointGraphAs<UJointEdGraph>()->Nodes.Num();

		double DiagramCold = 0, DiagramWarm = 0, Capture256Cold = 0, Capture256Warm = 0, Capture512Cold = 0, Capture512Warm = 0;
		{
			FScopedThumbnailSettings Settings(false, 0);
			Measure([Manager]() { FObjectThumbnail Thumbnail; Render(Manager, 256, Thumbnail); }, DiagramCold, DiagramWarm);
		}
		{
			FScopedThumbnailSettings Settings(true, 0);
			Measure([Manager]() { FObjectThumbnail Thumbnail; Render(Manager, 256, Thumbnail); }, Capture256Cold, Capture256Warm);
			Measure([Manager]() { FObjectThumbnail Thumbnail; Render(Manager, 512, Thumbnail); }, Capture512Cold, Capture512Warm);
		}

		AddInfo(FString::Printf(TEXT("TIMING %-28s nodes %4d | diagram256 %7.1f / %7.1f ms | capture256 %7.1f / %7.1f ms | capture512 %7.1f / %7.1f ms (cold / warm median)"),
			*Name, NodeCount, DiagramCold, DiagramWarm, Capture256Cold, Capture256Warm, Capture512Cold, Capture512Warm));
	};

	for (const int32 Count : {10, 50, 150, 400})
	{
		UJointManager* Manager = CreateManager(FString::Printf(TEXT("JM_ThumbnailTiming%d"), Count));
		if (TestTrue(*FString::Printf(TEXT("Apply %d"), Count), ApplyChain(Manager, Count, 2))) Report(FString::Printf(TEXT("chain %d"), Count), Manager);
		DestroyManager(Manager);
	}

	//The Joint managers of the project: rendered into thumbnails of the test only.
	const TCHAR* Assets[] = {
		TEXT("/ShooterCore/CharacterExpression/Narrative/DM_Hit.DM_Hit"),
		TEXT("/ShooterCore/CharacterExpression/Narrative/DM_Healed.DM_Healed"),
		TEXT("/ShooterCore/CharacterExpression/Narrative/DM_ItemConsumed.DM_ItemConsumed"),
		TEXT("/ShooterCore/CharacterExpression/Narrative/DM_Kill.DM_Kill"),
		TEXT("/ShooterCore/CharacterExpression/Narrative/DM_Death.DM_Death"),
	};
	for (const TCHAR* Path : Assets)
	{
		if (UJointManager* Manager = LoadObject<UJointManager>(nullptr, Path, nullptr, LOAD_NoWarn | LOAD_Quiet)) Report(Manager->GetName(), Manager);
		else AddInfo(FString::Printf(TEXT("Not found: %s"), Path));
	}

	return true;
}

#endif
