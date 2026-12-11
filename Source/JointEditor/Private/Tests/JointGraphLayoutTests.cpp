//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "JointEdGraph.h"
#include "EdGraphNode_Comment.h"
#include "JointEdGraphNode.h"
#include "Node/JointEdGraphNode_Reroute.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "Editor/Layout/JointGraphArranger.h"
#include "Editor/Layout/JointGraphLayout.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Misc/AutomationTest.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonReader.h"
#include "Dom/JsonObject.h"
#include "Node/Derived/JN_Foundation.h"
#include "Tests/JointScriptingTestTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace JointGraphLayoutTests
{
	bool AnyOverlap(const TArray<FJointLayoutItem>& Items, const FVector2D& Gap = FVector2D::ZeroVector)
	{
		for (int32 A = 0; A < Items.Num(); ++A)
		{
			for (int32 B = A + 1; B < Items.Num(); ++B)
			{
				if (FJointGraphLayout::Overlaps(Items[A], Items[B], Gap)) return true;
			}
		}
		return false;
	}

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

	FString Node(const FString& Id, const int32 Fragments = 0)
	{
		FString List;
		for (int32 Index = 0; Index < Fragments; ++Index)
		{
			List += FString::Printf(TEXT("%s{ \"id\": \"%s.f%d\", \"class\": \"%s\" }"), Index > 0 ? TEXT(", ") : TEXT(""), *Id, Index, *UJointScriptingTestFragment::StaticClass()->GetPathName());
		}

		return FString::Printf(TEXT("{ \"id\": \"%s\", \"class\": \"%s\"%s }"), *Id, *UJN_Foundation::StaticClass()->GetPathName(),
			List.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(", \"fragments\": [ %s ]"), *List));
	}

	FString Link(const FString& From, const FString& FromPin, const FString& To)
	{
		return FString::Printf(TEXT("{ \"from\": \"%s\", \"fromPin\": \"%s\", \"to\": \"%s\", \"toPin\": \"In\" }"), *From, *FromPin, *To);
	}

	FString Document(const FString& Asset, const TArray<FString>& Nodes, const TArray<FString>& Links)
	{
		return FString::Printf(TEXT("{ \"format\": \"joint-text\", \"version\": 1, \"asset\": \"%s\", \"graphs\": [{ \"id\": \"root\", \"nodes\": [\n")
			TEXT("{ \"id\": \"manager\", \"kind\": \"manager\" }, %s ], \"links\": [ %s ] }] }"), *Asset, *FString::Join(Nodes, TEXT(", ")), *FString::Join(Links, TEXT(", ")));
	}

	/** Apply the document; a failure is reported with its messages. */
	bool Apply(FAutomationTestBase& Test, UJointManager* Manager, const FString& Text)
	{
		FJointApplyOptions Options;
		Options.bWriteBack = false;

		const FJointScriptResult Result = UJointScriptingLibrary::ApplyText(Manager, Text, Options);
		if (Result.bSucceeded) return true;

		FString Messages = Result.Message;
		for (const FJointScriptMessage& Message : Result.Messages) Messages += TEXT(" | ") + Message.Message;
		Test.AddError(TEXT("Apply failed: ") + Messages);
		return false;
	}

	/** The reroutes the layout placed in the root graph. */
	TArray<UEdGraphNode*> GetLayoutReroutes(UJointManager* Manager)
	{
		TArray<UEdGraphNode*> Reroutes;
		for (UEdGraphNode* EdNode : Manager->GetJointGraphAs<UJointEdGraph>()->Nodes)
		{
			if (FJointGraphArranger::IsLayoutReroute(EdNode)) Reroutes.Add(EdNode);
		}
		return Reroutes;
	}

	/** The exported document as JSON. */
	TSharedPtr<FJsonObject> Export(UJointManager* Manager)
	{
		FString Text;
		UJointScriptingLibrary::ExportText(Manager, FJointExportOptions(), Text);
		TSharedPtr<FJsonObject> Object;
		FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object);
		return Object;
	}

	/** The link of the exported root graph from the node, and the ids of its nodes. */
	TSharedPtr<FJsonObject> FindLink(const TSharedPtr<FJsonObject>& Document, const FString& From, TArray<FString>* OutNodeIds = nullptr)
	{
		const TSharedPtr<FJsonObject> Root = Document->GetArrayField(TEXT("graphs"))[0]->AsObject();
		if (OutNodeIds)
		{
			for (const TSharedPtr<FJsonValue>& Node : Root->GetArrayField(TEXT("nodes"))) OutNodeIds->Add(Node->AsObject()->GetStringField(TEXT("id")));
		}
		for (const TSharedPtr<FJsonValue>& Link : Root->GetArrayField(TEXT("links")))
		{
			if (Link->AsObject()->GetStringField(TEXT("from")) == From) return Link->AsObject();
		}
		return nullptr;
	}

	/** The number of operations a dry run of the document plans. */
	int32 CountPlanned(UJointManager* Manager, const FString& Text)
	{
		FJointApplyOptions Options;
		Options.bWriteBack = false;
		Options.bDryRun = true;
		return UJointScriptingLibrary::ApplyText(Manager, Text, Options).CountOperations();
	}

	/** The top nodes of the root graph as layout items, with the sizes the arranger uses, by text id. */
	TMap<FString, FJointLayoutItem> GetBoxes(UJointManager* Manager)
	{
		TMap<FString, FJointLayoutItem> Boxes;
		UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();

		for (UEdGraphNode* EdNode : Graph->Nodes)
		{
			const FString Id = EdNode ? Graph->FindNodeTextId(EdNode->NodeGuid) : FString();
			if (Id.IsEmpty()) continue;
			Boxes.Add(Id, FJointLayoutItem(FVector2D(EdNode->NodePosX, EdNode->NodePosY), FJointGraphArranger::GetNodeSize(EdNode)));
		}

		if (const UEdGraphNode* Entry = Graph->FindEntryNode(); Entry && !Boxes.Contains(TEXT("manager")))
		{
			Boxes.Add(TEXT("manager"), FJointLayoutItem(FVector2D(Entry->NodePosX, Entry->NodePosY), FJointGraphArranger::GetNodeSize(Entry)));
		}

		return Boxes;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointGraphLayoutColumnsTest, "Joint.Editor.Scripting.Layout.Columns", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Each box is right of the boxes that link to it, a column is as wide as its widest box, nothing overlaps, and the anchor stays. */
bool FJointGraphLayoutColumnsTest::RunTest(const FString& Parameters)
{
	using namespace JointGraphLayoutTests;

	TArray<FJointLayoutItem> Items = {
		FJointLayoutItem(FVector2D(1000, 500), FVector2D(200, 100)), //0 entry
		FJointLayoutItem(FVector2D(0, 0), FVector2D(400, 100)),      //1 wide
		FJointLayoutItem(FVector2D(0, 0), FVector2D(200, 600)),      //2 tall
		FJointLayoutItem(FVector2D(0, 0), FVector2D(200, 100)),      //3
		FJointLayoutItem(FVector2D(0, 0), FVector2D(200, 100)),      //4 after 2 and 3
	};
	const TArray<FJointLayoutEdge> Edges = {{0, 1}, {1, 2}, {1, 3}, {2, 4}, {3, 4}};
	const FJointLayoutSettings Settings;

	FJointGraphLayout::Arrange(Items, Edges, Settings, 0);

	TestEqual(TEXT("The anchor keeps its position"), Items[0].Position, FVector2D(1000, 500));
	TestFalse(TEXT("Nothing overlaps, with the spacing"), AnyOverlap(Items, Settings.Spacing - FVector2D(1, 1)));

	for (const FJointLayoutEdge& Edge : Edges)
	{
		TestTrue(*FString::Printf(TEXT("%d is right of %d"), Edge.To, Edge.From), Items[Edge.To].Position.X >= Items[Edge.From].Right() + Settings.Spacing.X - 0.5f);
	}

	TestEqual(TEXT("2 and 3 share a column"), Items[2].Position.X, Items[3].Position.X);
	TestTrue(TEXT("The column after the wide box starts after its width"), Items[2].Position.X >= Items[1].Position.X + 400 + Settings.Spacing.X - 0.5f);
	TestTrue(TEXT("The box after the tall one is in the next column"), Items[4].Position.X >= Items[2].Right() + Settings.Spacing.X - 0.5f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointGraphLayoutLoopsTest, "Joint.Editor.Scripting.Layout.LoopsAndParts", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** A loop doesn't push the boxes further right, and a part that no link connects goes below the first one. */
bool FJointGraphLayoutLoopsTest::RunTest(const FString& Parameters)
{
	using namespace JointGraphLayoutTests;

	TArray<FJointLayoutItem> Items;
	for (int32 Index = 0; Index < 5; ++Index) Items.Emplace(FVector2D::ZeroVector, FVector2D(200, 100));

	//0 -> 1 -> 2 -> 1 (loop), and 3 -> 4 apart.
	const TArray<FJointLayoutEdge> Edges = {{0, 1}, {1, 2}, {2, 1}, {3, 4}};
	FJointGraphLayout::Arrange(Items, Edges, FJointLayoutSettings(), 0);

	TestTrue(TEXT("1 is right of 0"), Items[1].Position.X > Items[0].Position.X);
	TestTrue(TEXT("2 is right of 1: the link back to 1 doesn't move 1"), Items[2].Position.X > Items[1].Position.X);
	TestFalse(TEXT("Nothing overlaps"), AnyOverlap(Items));

	const float FirstBottom = FMath::Max3(Items[0].Bottom(), Items[1].Bottom(), Items[2].Bottom());
	TestTrue(TEXT("The other part is below"), Items[3].Position.Y >= FirstBottom && Items[4].Position.Y >= FirstBottom);
	TestTrue(TEXT("And laid out the same way"), Items[4].Position.X > Items[3].Position.X);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointGraphLayoutSourcesTest, "Joint.Editor.Scripting.Layout.SourcesNearTheirTargets", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * A box nothing links to (the connector a jump comes out of) goes in a column of its own just left of the box it links to, at the
 * height of its links (a straight link that crosses nothing), also on a loop. The box it links to follows its other inputs.
 */
bool FJointGraphLayoutSourcesTest::RunTest(const FString& Parameters)
{
	using namespace JointGraphLayoutTests;

	TArray<FJointLayoutItem> Items;
	for (int32 Index = 0; Index < 6; ++Index) Items.Emplace(FVector2D::ZeroVector, FVector2D(200, 100));
	Items[2].Size = FVector2D(200, 400);

	//0 -> 1 -> 2 (tall) -> 3, and 4 -> 3: 4 is a source of a box deep in the graph.
	const TArray<FJointLayoutEdge> Edges = {{0, 1}, {1, 2}, {2, 3}, {4, 3}};
	const FJointLayoutSettings Settings;
	FJointGraphLayout::Arrange(Items, Edges, Settings, 0);
	TestTrue(TEXT("4 is right of 2"), Items[4].Position.X >= Items[2].Right() + Settings.Spacing.X - 0.5f);
	TestTrue(TEXT("3 is right of 4"), Items[3].Position.X >= Items[4].Right() + Settings.Spacing.X - 0.5f);
	TestEqual(TEXT("4 is at the height of 3's links"), Items[4].Position.Y + FJointGraphLayout::LinkRow(Items[4]), Items[3].Position.Y + FJointGraphLayout::LinkRow(Items[3]));
	TestEqual(TEXT("3 follows 2, not 4"), Items[3].Position.Y + Items[3].Size.Y * 0.5f, Items[2].Position.Y + Items[2].Size.Y * 0.5f);
	TestTrue(TEXT("4's link crosses nothing"), FJointGraphLayout::RouteLink(Items, 4, 3,
		FVector2D(Items[4].Right(), Items[4].Position.Y + FJointGraphLayout::LinkRow(Items[4])),
		FVector2D(Items[3].Position.X, Items[3].Position.Y + FJointGraphLayout::LinkRow(Items[3])), Settings).Num() == 0);
	TestFalse(TEXT("Nothing overlaps (sources)"), AnyOverlap(Items));

	TArray<FJointLayoutItem> Loop;
	for (int32 Index = 0; Index < 5; ++Index) Loop.Emplace(FVector2D::ZeroVector, FVector2D(200, 100));
	//0 -> 1 -> 2 -> 3 (a connector the loop goes into), 4 (its pair) -> 1.
	const TArray<FJointLayoutEdge> LoopEdges = {{0, 1}, {1, 2}, {2, 3}, {4, 1}};
	FJointGraphLayout::Arrange(Loop, LoopEdges, FJointLayoutSettings(), 0);
	TestTrue(TEXT("The connector the loop comes out of is left of where it goes"), Loop[4].Right() < Loop[1].Position.X);
	TestTrue(TEXT("The connector the loop goes into is right of the last box"), Loop[3].Position.X > Loop[2].Right());
	TestFalse(TEXT("Nothing overlaps"), AnyOverlap(Loop));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointGraphLayoutGroupsTest, "Joint.Editor.Scripting.Layout.GroupsApart", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Boxes of a column in different groups (comment boxes) are GroupSpacing apart, boxes of one group or of none Spacing apart; also when placed one by one. */
bool FJointGraphLayoutGroupsTest::RunTest(const FString& Parameters)
{
	using namespace JointGraphLayoutTests;

	const FJointLayoutSettings Settings;
	const TArray<FJointLayoutEdge> Edges = {{0, 1}, {0, 2}, {0, 3}};

	TArray<FJointLayoutItem> Items;
	for (int32 Index = 0; Index < 4; ++Index) Items.Emplace(FVector2D::ZeroVector, FVector2D(200, 100));
	Items[1].Group = 0;
	Items[2].Group = 1;
	Items[3].Group = 1;
	FJointGraphLayout::Arrange(Items, Edges, Settings, 0);

	TArray<FJointLayoutItem> Column = {Items[1], Items[2], Items[3]};
	Column.Sort([](const FJointLayoutItem& A, const FJointLayoutItem& B) { return A.Position.Y < B.Position.Y; });
	for (int32 Index = 1; Index < Column.Num(); ++Index)
	{
		const float Gap = Column[Index].Position.Y - Column[Index - 1].Bottom();
		const float Expected = Column[Index].Group != Column[Index - 1].Group ? Settings.GroupSpacing : Settings.Spacing.Y;
		TestTrue(*FString::Printf(TEXT("Gap %d is %.0f, at least %.0f"), Index, Gap, Expected), Gap >= Expected - 0.5f);
	}

	//Groups over two columns: 1 -> 2 (tall) and 3 -> 4. The boxes of the groups don't overlap, also where the tall box is.
	TArray<FJointLayoutItem> Wide;
	for (int32 Index = 0; Index < 5; ++Index) Wide.Emplace(FVector2D::ZeroVector, FVector2D(200, 100));
	Wide[2].Size = FVector2D(200, 500);
	Wide[1].Group = Wide[2].Group = 0;
	Wide[3].Group = Wide[4].Group = 1;
	FJointGraphLayout::Arrange(Wide, {{0, 1}, {1, 2}, {0, 3}, {3, 4}}, Settings, 0);

	FBox2D First(ForceInit);
	FBox2D Second(ForceInit);
	for (int32 Index = 1; Index < 5; ++Index)
	{
		FBox2D& Box = Wide[Index].Group == 0 ? First : Second;
		Box += Wide[Index].Position;
		Box += Wide[Index].Position + Wide[Index].Size;
	}
	const bool bFirstAbove = First.Min.Y <= Second.Min.Y;
	const float Between = bFirstAbove ? Second.Min.Y - First.Max.Y : First.Min.Y - Second.Max.Y;
	TestTrue(*FString::Printf(TEXT("The groups are %.0f apart, at least the group spacing"), Between), Between >= Settings.GroupSpacing - 0.5f);
	TestFalse(TEXT("Nothing overlaps (groups)"), AnyOverlap(Wide));

	//Placed one by one: 2 (another group) goes below 1 with the group spacing.
	TArray<FJointLayoutItem> Movable = {
		FJointLayoutItem(FVector2D(0, 0), FVector2D(200, 100), false),
		FJointLayoutItem(FVector2D(320, 0), FVector2D(200, 100), false),
		FJointLayoutItem(FVector2D::ZeroVector, FVector2D(200, 100)),
	};
	Movable[1].Group = 0;
	Movable[2].Group = 1;
	FJointGraphLayout::PlaceMovable(Movable, {{0, 1}, {0, 2}}, Settings);
	TestTrue(TEXT("2 went below 1 with the group spacing"), Movable[2].Position.Y >= Movable[1].Bottom() + Settings.GroupSpacing - 0.5f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointGraphLayoutPlaceMovableTest, "Joint.Editor.Scripting.Layout.PlaceMovable", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** New boxes go right of the box that links to them, below whatever is there; the other boxes stay. */
bool FJointGraphLayoutPlaceMovableTest::RunTest(const FString& Parameters)
{
	using namespace JointGraphLayoutTests;

	const FJointLayoutSettings Settings;
	TArray<FJointLayoutItem> Items = {
		FJointLayoutItem(FVector2D(0, 0), FVector2D(200, 100), false),    //0 kept
		FJointLayoutItem(FVector2D(320, 0), FVector2D(200, 300), false),  //1 kept, where 2 would go
		FJointLayoutItem(FVector2D::ZeroVector, FVector2D(200, 100)),     //2 new, linked from 0
		FJointLayoutItem(FVector2D::ZeroVector, FVector2D(200, 100)),     //3 new, linked from 0
		FJointLayoutItem(FVector2D::ZeroVector, FVector2D(200, 100)),     //4 new, no link
	};
	FJointGraphLayout::PlaceMovable(Items, {{0, 2}, {0, 3}}, Settings);

	TestEqual(TEXT("Kept boxes stay"), Items[0].Position, FVector2D(0, 0));
	TestEqual(TEXT("Kept boxes stay (1)"), Items[1].Position, FVector2D(320, 0));
	TestEqual(TEXT("2 is right of 0"), Items[2].Position.X, 200 + Settings.Spacing.X);
	TestTrue(TEXT("2 went below 1"), Items[2].Position.Y >= Items[1].Bottom() + Settings.Spacing.Y);
	TestTrue(TEXT("3 went below 2"), Items[3].Position.Y >= Items[2].Bottom() + Settings.Spacing.Y);
	TestTrue(TEXT("4 is right of everything"), Items[4].Position.X >= Items[1].Right() + Settings.Spacing.X);
	TestFalse(TEXT("Nothing overlaps, with the spacing"), AnyOverlap(Items, Settings.Spacing - FVector2D(1, 1)));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointGraphLayoutApplyTest, "Joint.Editor.Scripting.Layout.ApplyPlacesBySize", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * Nodes applied without a layout: a new graph is arranged as a whole by the links and sizes; nodes added later go next to the nodes
 * that link to them and the others stay. Without a graph editor the sizes are estimates, and the nodes are recorded for the editor.
 */
bool FJointGraphLayoutApplyTest::RunTest(const FString& Parameters)
{
	using namespace JointGraphLayoutTests;

	const FString Name = TEXT("JM_LayoutApplyTest");
	const FString Asset = TEXT("/Game/JointScriptingTests/") + Name;
	UJointManager* Manager = CreateManager(Name);
	UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();

	TArray<FString> Nodes = {Node(TEXT("a")), Node(TEXT("tall"), 6), Node(TEXT("b")), Node(TEXT("c"))};
	//An Out pin takes one link: a flow manager -> a -> tall -> c, and b on its own.
	TArray<FString> Links = {Link(TEXT("manager"), TEXT("Start"), TEXT("a")), Link(TEXT("a"), TEXT("Out"), TEXT("tall")), Link(TEXT("tall"), TEXT("Out"), TEXT("c"))};

	if (!Apply(*this, Manager, Document(Asset, Nodes, Links)))
	{
		DestroyManager(Manager);
		return false;
	}

	TMap<FString, FJointLayoutItem> Boxes = GetBoxes(Manager);
	for (const TCHAR* Id : {TEXT("manager"), TEXT("a"), TEXT("tall"), TEXT("b"), TEXT("c")})
	{
		if (!Boxes.Contains(Id))
		{
			AddError(FString::Printf(TEXT("No node [%s] after the apply."), Id));
			DestroyManager(Manager);
			return false;
		}
	}
	TArray<FJointLayoutItem> Items;
	Boxes.GenerateValueArray(Items);

	TestFalse(TEXT("No two nodes overlap"), AnyOverlap(Items));
	const auto Area = [](const FJointLayoutItem& Item) { return Item.Size.X * Item.Size.Y; };
	TestTrue(TEXT("The node with fragments is estimated larger"), Area(Boxes[TEXT("tall")]) > Area(Boxes[TEXT("b")]) * 1.5);
	TestTrue(TEXT("a is right of the manager"), Boxes[TEXT("a")].Position.X >= Boxes[TEXT("manager")].Right());
	TestTrue(TEXT("tall is right of a"), Boxes[TEXT("tall")].Position.X >= Boxes[TEXT("a")].Right());
	TestTrue(TEXT("c is right of tall, after its whole width"), Boxes[TEXT("c")].Position.X >= Boxes[TEXT("tall")].Right());
	TestEqual(TEXT("The placed nodes are recorded as estimated"), Graph->NodesWithEstimatedLayout.Num(), 4);

	//Fixed size nodes made without a size are fitted to (an estimate of) their content, not left at the minimum size.
	for (UEdGraphNode* EdNode : Graph->Nodes)
	{
		const FString Id = EdNode ? Graph->FindNodeTextId(EdNode->NodeGuid) : FString();
		const UJointEdGraphNode* JointNode = Cast<UJointEdGraphNode>(EdNode);
		if (Id.IsEmpty() || Id == TEXT("manager") || !JointNode || !JointNode->GetUseFixedNodeSize()) continue;

		//Within the node's size limits.
		const FVector2D Expected = FVector2D::Max(FJointGraphArranger::EstimateNodeSize(JointNode), JointNode->GetNodeMinimumSize());
		TestEqual(*FString::Printf(TEXT("%s is fitted to its content"), *Id), JointNode->GetSize(), Expected);
		TestTrue(*FString::Printf(TEXT("%s is recorded with an estimated size"), *Id), Graph->NodesWithEstimatedSize.Contains(JointNode->NodeGuid));
	}

	//A node added later: the others stay where they are.
	const TMap<FString, FJointLayoutItem> Before = Boxes;
	Nodes.Add(Node(TEXT("d")));
	Links.Add(Link(TEXT("c"), TEXT("Out"), TEXT("d")));
	if (!Apply(*this, Manager, Document(Asset, Nodes, Links)) || !GetBoxes(Manager).Contains(TEXT("d")))
	{
		AddError(TEXT("The second apply made no node [d]."));
		DestroyManager(Manager);
		return false;
	}

	Boxes = GetBoxes(Manager);
	for (const TPair<FString, FJointLayoutItem>& Pair : Before)
	{
		TestEqual(*FString::Printf(TEXT("%s stays"), *Pair.Key), Boxes[Pair.Key].Position, Pair.Value.Position);
	}
	TestTrue(TEXT("d is right of c"), Boxes[TEXT("d")].Position.X >= Boxes[TEXT("c")].Right());

	Items.Reset();
	Boxes.GenerateValueArray(Items);
	TestFalse(TEXT("d overlaps nothing"), AnyOverlap(Items));

	//A comment box around a and tall, with tall smaller than its content: Arrange enlarges tall, and the box keeps both.
	UJointEdGraphNode* Tall = nullptr;
	TArray<UEdGraphNode*> Wrapped;
	for (UEdGraphNode* EdNode : Graph->Nodes)
	{
		const FString Id = EdNode ? Graph->FindNodeTextId(EdNode->NodeGuid) : FString();
		if (Id == TEXT("tall")) Tall = Cast<UJointEdGraphNode>(EdNode);
		if (Id == TEXT("a") || Id == TEXT("tall")) Wrapped.Add(EdNode);
	}
	if (Tall && Tall->GetUseFixedNodeSize()) Tall->ResizeNode(Tall->GetNodeMinimumSize());

	UEdGraphNode_Comment* Comment = NewObject<UEdGraphNode_Comment>(Graph);
	Comment->CreateNewGuid();
	Graph->AddNode(Comment, false, false);
	FJointGraphArranger::FitCommentAround(Comment, Wrapped);

	//Arrange Nodes moves them all, and the manager stays.
	const FVector2D ManagerPosition = Boxes[TEXT("manager")].Position;
	TestTrue(TEXT("Arrange"), UJointScriptingLibrary::ArrangeNodes(Manager).bSucceeded);
	Boxes = GetBoxes(Manager);
	TestEqual(TEXT("The manager stays"), Boxes[TEXT("manager")].Position, ManagerPosition);
	Items.Reset();
	Boxes.GenerateValueArray(Items);
	TestFalse(TEXT("Arranged nodes overlap nothing"), AnyOverlap(Items));

	const TArray<UEdGraphNode*> Inside = FJointGraphArranger::GetNodesInComment(Comment);
	for (UEdGraphNode* EdNode : Wrapped)
	{
		TestTrue(*FString::Printf(TEXT("%s is still in the comment box"), *Graph->FindNodeTextId(EdNode->NodeGuid)), Inside.Contains(EdNode));
	}
	TestEqual(TEXT("The comment box has only its nodes"), Inside.Num(), Wrapped.Num());

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointGraphLayoutEstimateTest, "Joint.Editor.Scripting.Layout.EstimatedSize", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Without a widget, a node's size is estimated from its fragments; Arrange enlarges a node smaller than its content and keeps a larger one. */
bool FJointGraphLayoutEstimateTest::RunTest(const FString& Parameters)
{
	using namespace JointGraphLayoutTests;

	const FString Name = TEXT("JM_LayoutEstimateTest");
	UJointManager* Manager = CreateManager(Name);
	UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();

	if (!Apply(*this, Manager, Document(TEXT("/Game/JointScriptingTests/") + Name, {Node(TEXT("plain")), Node(TEXT("two"), 2), Node(TEXT("five"), 5)}, {})))
	{
		DestroyManager(Manager);
		return false;
	}

	TMap<FString, UEdGraphNode*> ById;
	for (UEdGraphNode* EdNode : Graph->Nodes)
	{
		const FString Id = EdNode ? Graph->FindNodeTextId(EdNode->NodeGuid) : FString();
		if (!Id.IsEmpty()) ById.Add(Id, EdNode);
	}

	if (!ById.Contains(TEXT("plain")) || !ById.Contains(TEXT("two")) || !ById.Contains(TEXT("five")))
	{
		AddError(TEXT("The apply didn't make the nodes."));
		DestroyManager(Manager);
		return false;
	}

	const FVector2D Plain = FJointGraphArranger::EstimateNodeSize(ById[TEXT("plain")]);
	const FVector2D Two = FJointGraphArranger::EstimateNodeSize(ById[TEXT("two")]);
	const FVector2D Five = FJointGraphArranger::EstimateNodeSize(ById[TEXT("five")]);
	//Taller or wider by the orientation of the fragment box.
	TestTrue(TEXT("Fragments make a node larger"), Plain.X * Plain.Y < Two.X * Two.Y && Two.X * Two.Y < Five.X * Five.Y);

	bool bEstimated = false;
	FJointGraphArranger::GetNodeSize(ById[TEXT("plain")], &bEstimated);
	TestTrue(TEXT("No graph editor: estimated"), bEstimated);

	//Arrange makes a node whose size is an estimate at least as large as its content, and keeps a larger size the user chose. Without a
	//graph editor, a size that isn't an estimate (an editor measured it, or the user set it) stays: the estimate is rougher.
	UJointEdGraphNode* Small = Cast<UJointEdGraphNode>(ById[TEXT("five")]);
	UJointEdGraphNode* Large = Cast<UJointEdGraphNode>(ById[TEXT("two")]);
	UJointEdGraphNode* Measured = Cast<UJointEdGraphNode>(ById[TEXT("plain")]);
	if (Small && Large && Measured && Small->GetUseFixedNodeSize() && Large->GetUseFixedNodeSize() && Measured->GetUseFixedNodeSize())
	{
		Small->ResizeNode(FVector2D(100, 100));
		Large->ResizeNode(FVector2D(900, 900));
		Measured->ResizeNode(Measured->GetNodeMinimumSize());
		const FVector2D MeasuredSize = Measured->GetSize();
		Graph->NodesWithEstimatedSize.Reset();
		Graph->NodesWithEstimatedSize.Add(Small->NodeGuid);

		FJointGraphArranger::ArrangeNodes(Graph);

		TestTrue(TEXT("A node smaller than its content is enlarged"), Small->GetSize().X >= Five.X - 0.5 && Small->GetSize().Y >= Five.Y - 0.5);
		TestEqual(TEXT("A node larger than its content keeps its size"), Large->GetSize(), FVector2D(900, 900));
		TestEqual(TEXT("A size that isn't an estimate stays"), Measured->GetSize(), MeasuredSize);
		TestTrue(TEXT("The enlarged node is recorded with an estimated size"), Graph->NodesWithEstimatedSize.Contains(Small->NodeGuid));
		TestFalse(TEXT("The kept one isn't"), Graph->NodesWithEstimatedSize.Contains(Large->NodeGuid));
	}
	else
	{
		AddError(TEXT("The foundation nodes were expected to have a fixed size."));
	}

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointGraphLayoutRouteLinkTest, "Joint.Editor.Scripting.Layout.RouteLink", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** A link that goes right past nothing is straight; one that crosses a box or goes back passes above or below the boxes in its way. */
bool FJointGraphLayoutRouteLinkTest::RunTest(const FString& Parameters)
{
	const TArray<FJointLayoutItem> Items = {
		FJointLayoutItem(FVector2D(0, 0), FVector2D(200, 100)),     //0
		FJointLayoutItem(FVector2D(320, 0), FVector2D(200, 100)),   //1 between 0 and 2
		FJointLayoutItem(FVector2D(640, 0), FVector2D(200, 100)),   //2
		FJointLayoutItem(FVector2D(320, 300), FVector2D(200, 100)), //3 below 1
	};
	const auto Start = [&Items](const int32 Index) { return FVector2D(Items[Index].Right(), Items[Index].Position.Y + 40); };
	const auto End = [&Items](const int32 Index) { return FVector2D(Items[Index].Position.X, Items[Index].Position.Y + 40); };

	TestEqual(TEXT("Next column: straight"), FJointGraphLayout::RouteLink(Items, 0, 1, Start(0), End(1)).Num(), 0);
	TestEqual(TEXT("Down to a box nothing is in front of: straight"), FJointGraphLayout::RouteLink(Items, 0, 3, Start(0), End(3)).Num(), 0);

	const TArray<FVector2D> Over = FJointGraphLayout::RouteLink(Items, 0, 2, Start(0), End(2));
	if (TestEqual(TEXT("Across 1: two points"), Over.Num(), 2))
	{
		TestTrue(TEXT("Above the boxes (nearer than below)"), Over[0].Y < 0 && Over[1].Y == Over[0].Y);
		TestTrue(TEXT("Out right of 0, in left of 2"), Over[0].X > Items[0].Right() && Over[1].X < Items[2].Position.X);
	}

	const TArray<FVector2D> Back = FJointGraphLayout::RouteLink(Items, 2, 0, Start(2), End(0));
	if (TestEqual(TEXT("Back: two points"), Back.Num(), 2))
	{
		TestTrue(TEXT("Out right of 2, in left of 0"), Back[0].X > Items[2].Right() && Back[1].X < Items[0].Position.X);
		TestTrue(TEXT("Clear of the boxes"), Back[0].Y < 0 || Back[0].Y > Items[3].Bottom());
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointGraphLayoutRoutesApplyTest, "Joint.Editor.Scripting.Layout.RoutesOnApply", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * An apply without a layout routes a link back around the nodes with reroutes of the layout. They are a part of the link: the export
 * writes them as its points ("via"), the document without them plans nothing, a document can give the points, and they go with the link.
 */
bool FJointGraphLayoutRoutesApplyTest::RunTest(const FString& Parameters)
{
	using namespace JointGraphLayoutTests;

	const FString Name = TEXT("JM_LayoutRoutesTest");
	const FString Asset = TEXT("/Game/JointScriptingTests/") + Name;
	UJointManager* Manager = CreateManager(Name);

	const TArray<FString> Nodes = {Node(TEXT("a")), Node(TEXT("b")), Node(TEXT("c"))};
	TArray<FString> Links = {Link(TEXT("manager"), TEXT("Start"), TEXT("a")), Link(TEXT("a"), TEXT("Out"), TEXT("b")), Link(TEXT("b"), TEXT("Out"), TEXT("c")), Link(TEXT("c"), TEXT("Out"), TEXT("a"))};
	const FString Text = Document(Asset, Nodes, Links);

	if (!Apply(*this, Manager, Text))
	{
		DestroyManager(Manager);
		return false;
	}

	TestEqual(TEXT("The link back got two reroutes"), GetLayoutReroutes(Manager).Num(), 2);

	TArray<FString> Ids;
	const TSharedPtr<FJsonObject> Exported = Export(Manager);
	const TSharedPtr<FJsonObject> Back = Exported.IsValid() ? FindLink(Exported, TEXT("c"), &Ids) : nullptr;
	if (TestTrue(TEXT("The export has the link back"), Back.IsValid()))
	{
		TestEqual(TEXT("To a"), Back->GetStringField(TEXT("to")), FString(TEXT("a")));
		TestEqual(TEXT("Its points are the reroutes"), Back->HasField(TEXT("via")) ? Back->GetArrayField(TEXT("via")).Num() : 0, 2);
	}
	TestEqual(TEXT("The reroutes are not nodes of the document"), Ids.Num(), 4);
	TestEqual(TEXT("The document without points plans nothing"), CountPlanned(Manager, Text), 0);

	//The points a document gives.
	Links[3] = TEXT("{ \"from\": \"c\", \"fromPin\": \"Out\", \"to\": \"a\", \"toPin\": \"In\", \"via\": [[100, -400], [900, -400], [500, -500]] }");
	if (Apply(*this, Manager, Document(Asset, Nodes, Links)))
	{
		const TArray<UEdGraphNode*> Reroutes = GetLayoutReroutes(Manager);
		TestEqual(TEXT("Three points: three reroutes"), Reroutes.Num(), 3);
		bool bAt = false;
		for (const UEdGraphNode* Reroute : Reroutes) bAt |= Reroute->NodePosX == 500 && Reroute->NodePosY == -500;
		TestTrue(TEXT("At the points"), bAt);
	}

	//Without the link, its reroutes go.
	Links.RemoveAt(3);
	if (Apply(*this, Manager, Document(Asset, Nodes, Links)))
	{
		TestEqual(TEXT("No reroute without the link"), GetLayoutReroutes(Manager).Num(), 0);
	}

	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointGraphLayoutCommentWrapsTest, "Joint.Editor.Scripting.Layout.CommentWraps", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** A comment box written with the nodes it wraps and no layout goes around them, and the export lists them. */
bool FJointGraphLayoutCommentWrapsTest::RunTest(const FString& Parameters)
{
	using namespace JointGraphLayoutTests;

	const FString Name = TEXT("JM_LayoutWrapsTest");
	const FString Asset = TEXT("/Game/JointScriptingTests/") + Name;
	UJointManager* Manager = CreateManager(Name);

	const FString Note = TEXT("{ \"id\": \"note\", \"kind\": \"comment\", \"comment\": \"The greeting\", \"wraps\": [\"a\", \"b\"] }");
	const FString Text = Document(Asset, {Node(TEXT("a")), Node(TEXT("b"), 3), Node(TEXT("c")), Note},
		{Link(TEXT("manager"), TEXT("Start"), TEXT("a")), Link(TEXT("a"), TEXT("Out"), TEXT("b")), Link(TEXT("b"), TEXT("Out"), TEXT("c"))});

	if (!Apply(*this, Manager, Text))
	{
		DestroyManager(Manager);
		return false;
	}

	UEdGraphNode_Comment* Comment = nullptr;
	for (UEdGraphNode* EdNode : Manager->GetJointGraphAs<UJointEdGraph>()->Nodes)
	{
		if (UEdGraphNode_Comment* Found = Cast<UEdGraphNode_Comment>(EdNode)) Comment = Found;
	}

	if (TestNotNull(TEXT("The comment box"), Comment))
	{
		UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();
		TArray<FString> Inside;
		for (const UEdGraphNode* EdNode : FJointGraphArranger::GetNodesInComment(Comment)) Inside.Add(Graph->FindNodeTextId(EdNode->NodeGuid));
		TestEqual(TEXT("It goes around a and b, not c"), FString::Join(Inside, TEXT(",")), FString(TEXT("a,b")));
	}

	TArray<FString> Wraps;
	if (const TSharedPtr<FJsonObject> Exported = Export(Manager))
	{
		for (const TSharedPtr<FJsonValue>& Node : Exported->GetArrayField(TEXT("graphs"))[0]->AsObject()->GetArrayField(TEXT("nodes")))
		{
			if (Node->AsObject()->GetStringField(TEXT("id")) != TEXT("note") || !Node->AsObject()->HasField(TEXT("wraps"))) continue;
			for (const TSharedPtr<FJsonValue>& Id : Node->AsObject()->GetArrayField(TEXT("wraps"))) Wraps.Add(Id->AsString());
		}
	}
	TestEqual(TEXT("The export lists them"), FString::Join(Wraps, TEXT(",")), FString(TEXT("a,b")));
	TestEqual(TEXT("The document plans nothing more"), CountPlanned(Manager, Text), 0);

	DestroyManager(Manager);
	return true;
}

#endif
