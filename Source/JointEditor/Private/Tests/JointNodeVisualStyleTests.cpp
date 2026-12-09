//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "EditorWidget/SJointGraphPanel.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "GraphNode/JointGraphNodeSharedSlates.h"
#include "GraphNode/JointTreeNodeStyle.h"
#include "GraphNode/SJointTreeGraphNode.h"
#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointEditorSettings.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "Misc/AutomationTest.h"
#include "Tests/JointScriptingTestTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointNodeVisualStyleTest, "Joint.Editor.NodeVisualStyle", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointNodeVisualStyleTest::RunTest(const FString& Parameters)
{
	//The accents: a hue keeps its hue at the shared lightness, a near gray becomes the neutral.
	const FLinearColor Crimson = JointTreeNodeStyle::NormalizeAccent(FLinearColor(0.078f, 0.001f, 0.014f));
	TestTrue(TEXT("A dark crimson becomes a bright one"), Crimson.R > 0.8f && Crimson.R > Crimson.G * 2.f);
	const FLinearColor Gray = JointTreeNodeStyle::NormalizeAccent(FJointEdNodeSetting().NodeIconicColor);
	TestTrue(TEXT("The default color becomes the neutral"), FMath::IsNearlyEqual(Gray.R, Gray.B, 0.001f));

	UPackage* Package = CreatePackage(TEXT("/Game/JointScriptingTests/NodeVisualStyle"));
	UJointManager* Manager = NewObject<UJointManager>(Package, TEXT("NodeVisualStyle"), RF_Public | RF_Standalone | RF_Transactional);
	UJointManagerFactory::CreateDefaultRootGraphForJointManager(Manager);

	const FString NodeClass = UJointScriptingTestSimpleDisplayNode::StaticClass()->GetPathName();
	const FString FragmentClass = UJointScriptingTestFragment::StaticClass()->GetPathName();
	FJointApplyOptions Options;
	Options.bWriteBack = false;
	const bool bApplied = UJointScriptingLibrary::ApplyText(Manager, FString::Printf(
		TEXT("{ \"format\": \"joint-text\", \"version\": 1, \"asset\": \"%s\", \"graphs\": [{ \"id\": \"root\", \"nodes\": [ { \"id\": \"manager\", \"kind\": \"manager\" }, { \"id\": \"a\", \"class\": \"%s\", \"fragments\": [ { \"id\": \"b\", \"class\": \"%s\", \"fragments\": [ { \"id\": \"c\", \"class\": \"%s\" }, { \"id\": \"d\", \"class\": \"%s\" } ] } ] }, { \"id\": \"e\", \"class\": \"%s\" } ], \"links\": [ ] }] }"),
		*Package->GetName(), *NodeClass, *FragmentClass, *FragmentClass, *FragmentClass, *NodeClass), Options).bSucceeded;

	UJointEditorSettings* Settings = UJointEditorSettings::Get();
	const EJointNodeVisualStyle StyleWas = Settings->NodeVisualStyle;

	UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();
	UJointEdGraphNode* Base = nullptr;
	UJointEdGraphNode* Empty = nullptr;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		UJointEdGraphNode* EdNode = Cast<UJointEdGraphNode>(Node);
		if (!EdNode || EdNode->IsSubNode() || !EdNode->GetCastedNodeInstance() || !EdNode->GetCastedNodeInstance()->IsA<UJointScriptingTestSimpleDisplayNode>()) continue;
		if (EdNode->SubNodes.Num() > 0) Base = EdNode;
		else Empty = EdNode;
	}

	if (TestTrue(TEXT("The graph was made"), bApplied && Base && Empty && Base->SubNodes[0]->SubNodes.Num() == 2))
	{
		UJointEdGraphNode* Fragment = Base->SubNodes[0];
		UJointEdGraphNode* Nested = Fragment->SubNodes[0];

		Settings->NodeVisualStyle = EJointNodeVisualStyle::Tree;

		TSharedPtr<SJointGraphPanel> Panel;
		SAssignNew(Panel, SJointGraphPanel, SGraphPanel::FArguments().GraphObj(Graph).ShowGraphStateOverlay(false).InitialZoomToFit(false));
		Panel->Update();

		const auto Check = [&](const TCHAR* When, const bool bTree)
		{
			const TSharedPtr<SJointGraphNodeBase> BaseSlate = Base->GetGraphNodeSlateForPanel(Panel).Pin();
			if (TestTrue(FString::Printf(TEXT("%s: the base node has a widget"), When), BaseSlate.IsValid()))
			{
				TestEqual(FString::Printf(TEXT("%s: the base node's style"), When), BaseSlate->IsA(SJointTreeGraphNode::StaticType()), bTree);
			}
			for (UJointEdGraphNode* Node : {Fragment, Nested})
			{
				const TSharedPtr<SJointGraphNodeBase> Slate = Node->GetGraphNodeSlateForPanel(Panel).Pin();
				if (!TestTrue(FString::Printf(TEXT("%s: the fragment has a widget"), When), Slate.IsValid())) continue;
				TestEqual(FString::Printf(TEXT("%s: the fragment's style"), When), Slate->IsA(SJointTreeFragmentNode::StaticType()), bTree);
				TestTrue(FString::Printf(TEXT("%s: the boxes for the editor nodes"), When), Slate->NameBox.IsValid() && Slate->CenterContentBox.IsValid() && Slate->CenterWholeBox.IsValid());
			}
		};

		Check(TEXT("Tree"), true);

		//Collapsing hides what is under the row, and a copy of the node keeps it.
		if (const TSharedPtr<SJointGraphNodeBase> BaseSlate = Base->GetGraphNodeSlateForPanel(Panel).Pin())
		{
			const TSharedPtr<SJointTreeFragmentNode> Slate = StaticCastSharedPtr<SJointTreeFragmentNode>(Fragment->GetGraphNodeSlateForPanel(Panel).Pin());
			TestTrue(TEXT("The fragment has a body"), Slate->HasTreeBody());
			Slate->SlatePrepass(1.f);
			const float Expanded = Slate->GetDesiredSize().Y;
			Slate->SetTreeCollapsed(true);
			TestTrue(TEXT("Saved on the editor node"), Fragment->bTreeCollapsed);
			//The drawer slides closed (its timer runs while it is painted): to its end here.
			Slate->SlatePrepass(1.f);
			TestTrue(TEXT("The drawer closes"), Slate->GetDrawer().IsValid() && Slate->GetDrawer()->GetOpenAlpha() > 0.f);
			if (Slate->GetDrawer().IsValid()) Slate->GetDrawer()->FinishMove();
			Slate->SlatePrepass(1.f);
			TestTrue(TEXT("Collapsed is shorter"), Slate->GetDesiredSize().Y < Expanded - 10.f);
			Fragment->bTreeCollapsed = false;
		}

		Settings->NodeVisualStyle = EJointNodeVisualStyle::Legacy;
		UJointEditorSettings::RebuildOpenGraphNodeWidgets();
		Panel->Update();
		Check(TEXT("Switched to Legacy"), false);

		Settings->NodeVisualStyle = EJointNodeVisualStyle::Tree;
		UJointEditorSettings::RebuildOpenGraphNodeWidgets();
		Panel->Update();
		Check(TEXT("Switched back to Tree"), true);

		//Dropping a sub node on the insert points. There is one for each gap: before each sub node, and after the last.
		const auto Drop = [&](const EJointNodeVisualStyle Style)
		{
			const TCHAR* Name = Style == EJointNodeVisualStyle::Tree ? TEXT("Tree") : TEXT("Legacy");
			Settings->NodeVisualStyle = Style;
			UJointEditorSettings::RebuildOpenGraphNodeWidgets();
			Panel->Update();

			const auto DropOn = [&](UJointEdGraphNode* Dragged, UJointEdGraphNode* Parent, const int32 Index)
			{
				const TSharedPtr<SJointGraphNodeBase> DraggedSlate = Dragged->GetGraphNodeSlateForPanel(Panel).Pin();
				const TSharedPtr<SJointGraphNodeBase> ParentSlate = Parent->GetGraphNodeSlateForPanel(Panel).Pin();
				const bool bReady = DraggedSlate.IsValid() && ParentSlate.IsValid() && ParentSlate->InsertPoints.Num() == Parent->SubNodes.Num() + 1;
				if (!TestTrue(FString::Printf(TEXT("%s: the insert points"), Name), bReady)) return;
				for (const TSharedPtr<SJointGraphNodeInsertPoint>& Point : TArray<TSharedPtr<SJointGraphNodeInsertPoint>>(ParentSlate->InsertPoints))
				{
					if (Point->InsertIndex != Index) continue;
					const TSharedRef<FDragJointGraphNode> Operation = FDragJointGraphNode::New(Panel.ToSharedRef(), StaticCastSharedRef<SGraphNode>(DraggedSlate.ToSharedRef()));
					Point->OnDrop(FGeometry(), FDragDropEvent(FPointerEvent(), Operation));
					break;
				}
				Panel->Update();
			};

			UJointEdGraphNode* First = Fragment->SubNodes[0];
			UJointEdGraphNode* Second = Fragment->SubNodes[1];

			DropOn(First, Fragment, 2);
			TestTrue(FString::Printf(TEXT("%s: moved after the second"), Name), Fragment->SubNodes.Num() == 2 && Fragment->SubNodes[0] == Second && Fragment->SubNodes[1] == First);

			DropOn(First, Fragment, 0);
			TestTrue(FString::Printf(TEXT("%s: moved to the front"), Name), Fragment->SubNodes.Num() == 2 && Fragment->SubNodes[0] == First);

			DropOn(First, Base, 0);
			TestTrue(FString::Printf(TEXT("%s: moved to the base node"), Name), Base->SubNodes.Num() == 2 && Base->SubNodes[0] == First && First->ParentNode == Base && Fragment->SubNodes.Num() == 1);

			DropOn(First, Fragment, 0);
			TestTrue(FString::Printf(TEXT("%s: moved back"), Name), Base->SubNodes.Num() == 1 && Fragment->SubNodes.Num() == 2 && Fragment->SubNodes[0] == First);

			DropOn(Fragment, Fragment, 0);
			TestTrue(FString::Printf(TEXT("%s: not into itself"), Name), Base->SubNodes.Num() == 1 && Base->SubNodes[0] == Fragment && Fragment->ParentNode == Base && Fragment->SubNodes.Num() == 2);

			//A sub node of a sub node, dropped on a node with no sub nodes (no insert points): on the node itself.
			{
				const TSharedPtr<SJointGraphNodeBase> DraggedSlate = First->GetGraphNodeSlateForPanel(Panel).Pin();
				const TSharedPtr<SJointGraphNodeBase> EmptySlate = Empty->GetGraphNodeSlateForPanel(Panel).Pin();
				if (TestTrue(FString::Printf(TEXT("%s: the slates for the drop on the node"), Name), DraggedSlate.IsValid() && EmptySlate.IsValid()))
				{
					const TSharedRef<FDragJointGraphNode> Operation = FDragJointGraphNode::New(Panel.ToSharedRef(), StaticCastSharedRef<SGraphNode>(DraggedSlate.ToSharedRef()));
					const FDragDropEvent Event(FPointerEvent(), Operation);
					EmptySlate->OnDragEnter(FGeometry(), Event);
					EmptySlate->OnDragOver(FGeometry(), Event);
					AddInfo(FString::Printf(TEXT("%s: drop on the node: valid %d"), Name, Operation->IsValidOperation()));
					EmptySlate->OnDrop(FGeometry(), Event);

					Panel->Update();
				}
				TestTrue(FString::Printf(TEXT("%s: moved onto the node with no sub nodes"), Name), Empty->SubNodes.Num() == 1 && Empty->SubNodes[0] == First && First->ParentNode == Empty && Fragment->SubNodes.Num() == 1);

				//Back, for the next style.
				DropOn(First, Fragment, 0);
				TestTrue(FString::Printf(TEXT("%s: moved back from the node"), Name), Empty->SubNodes.Num() == 0 && Fragment->SubNodes.Num() == 2);
			}
		};

		Drop(EJointNodeVisualStyle::Tree);
		Drop(EJointNodeVisualStyle::Legacy);
	}

	Settings->NodeVisualStyle = StyleWas;
	Manager->ClearFlags(RF_Public | RF_Standalone);
	Manager->MarkAsGarbage();
	Package->SetDirtyFlag(false);
	Package->MarkAsGarbage();
	return true;
}

#endif
