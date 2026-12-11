//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Layout/JointGraphArranger.h"

#include "EdGraphNode_Comment.h"
#include "GraphEditor.h"
#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "ScopedTransaction.h"
#include "SGraphPanel.h"
#include "GraphNode/SJointGraphNodeBase.h"
#include "JointEditorFunctionLibrary.h"
#include "JointEdGraphSchemaActions.h"
#include "Node/JointEdGraphNode_Connector.h"
#include "Node/JointEdGraphNode_Reroute.h"

#define LOCTEXT_NAMESPACE "JointGraphArranger"

namespace JointGraphArrangerHelpers
{
	/** Estimates of the boxes a Joint node draws (no widget): a node, a fragment, the gap between fragments and the padding around them. */
	const FVector2D EstimatedNodeSize(280, 110);
	const FVector2D EstimatedFragmentSize(240, 56);
	const FVector2D EstimatedRerouteSize(48, 32);
	const FVector2D EstimatedConnectorSize(180, 48);
	constexpr float EstimatedFragmentGap = 8;
	constexpr float EstimatedFragmentPadding = 16;

	/** The width at which an estimate wraps the fragments of a horizontal fragment box to the next row: two fragments. */
	constexpr float EstimatedRowWidth = 2 * 240 + EstimatedFragmentGap;

	/** Around the nodes of a comment box: the sides, and the title above them. */
	constexpr float CommentPadding = 30;
	constexpr float CommentTitleHeight = 70;

	UEdGraphNode* GetTopNode(UEdGraphNode* Node)
	{
		if (UJointEdGraphNode* JointNode = Cast<UJointEdGraphNode>(Node))
		{
			if (UJointEdGraphNode* Parentmost = JointNode->GetParentmostNode()) return Parentmost;
		}
		return Node;
	}

	/** The estimated size of a node's content: its own box, and its fragments' boxes in the orientation of its fragment box. */
	FVector2D EstimateJointNode(UJointEdGraphNode* Node, const bool bTop)
	{
		if (Node->IsA<UJointEdGraphNode_Reroute>()) return EstimatedRerouteSize;
		if (Node->IsA<UJointEdGraphNode_Connector>()) return EstimatedConnectorSize;

		const FVector2D Base = bTop ? EstimatedNodeSize : EstimatedFragmentSize;
		const bool bHorizontal = Node->GetSubNodeBoxOrientation() == Orient_Horizontal;

		FVector2D Children = FVector2D::ZeroVector;
		int32 Count = 0;

		//A horizontal fragment box wraps its fragments in rows (a wrap box), not one long row.
		FVector2D Row = FVector2D::ZeroVector;
		const auto EndRow = [&Children, &Row]()
		{
			if (Row.X <= 0) return;
			Children.X = FMath::Max(Children.X, Row.X);
			Children.Y += (Children.Y > 0 ? EstimatedFragmentGap : 0) + Row.Y;
			Row = FVector2D::ZeroVector;
		};

		for (UJointEdGraphNode* SubNode : Node->SubNodes)
		{
			if (!SubNode) continue;

			const FVector2D Size = EstimateJointNode(SubNode, false);
			if (bHorizontal)
			{
				if (Row.X > 0 && Row.X + EstimatedFragmentGap + Size.X > EstimatedRowWidth) EndRow();
				Row.X += (Row.X > 0 ? EstimatedFragmentGap : 0) + Size.X;
				Row.Y = FMath::Max(Row.Y, Size.Y);
			}
			else
			{
				Children.Y += (Count > 0 ? EstimatedFragmentGap : 0) + Size.Y;
				Children.X = FMath::Max(Children.X, Size.X);
			}
			++Count;
		}
		EndRow();

		if (Count == 0) return Base;

		return FVector2D(FMath::Max(Base.X, Children.X + EstimatedFragmentPadding * 2), Base.Y + Children.Y + EstimatedFragmentPadding);
	}

	/** The node's widget in an open graph editor, when there is one and it has been measured. */
	TSharedPtr<SGraphNode> GetWidget(const UEdGraphNode* Node)
	{
		if (!Node || !Node->GetGraph()) return nullptr;

		const TSharedPtr<SGraphEditor> GraphEditor = SGraphEditor::FindGraphEditorForGraph(Node->GetGraph());
		const SGraphPanel* Panel = GraphEditor.IsValid() ? GraphEditor->GetGraphPanel() : nullptr;
		const TSharedPtr<SGraphNode> Widget = Panel ? Panel->GetNodeWidgetFromGuid(Node->NodeGuid) : nullptr;
		if (!Widget.IsValid()) return nullptr;

		const FVector2D Size(Widget->GetDesiredSize());
		return Size.X > 1 && Size.Y > 1 ? Widget : nullptr;
	}

	/** A node the editor draws at its stored size, which fitting sets (reroutes have no size of their own). */
	UJointEdGraphNode* AsFixedSizeNode(UEdGraphNode* Node)
	{
		UJointEdGraphNode* JointNode = Cast<UJointEdGraphNode>(Node);
		return JointNode && JointNode->GetUseFixedNodeSize() && !JointNode->IsA<UJointEdGraphNode_Reroute>() ? JointNode : nullptr;
	}

	bool IsRecorded(const UEdGraphNode* Node, TSet<FGuid> UJointEdGraph::* Set)
	{
		const UJointEdGraph* Graph = Node ? Cast<UJointEdGraph>(Node->GetGraph()) : nullptr;
		return Graph && (Graph->*Set).Contains(Node->NodeGuid);
	}

	/** Record whether a node's size or position came from an estimate. */
	void Record(UEdGraphNode* Node, TSet<FGuid> UJointEdGraph::* Set, const bool bEstimated)
	{
		UJointEdGraph* Graph = Cast<UJointEdGraph>(Node->GetGraph());
		if (!Graph || (Graph->*Set).Contains(Node->NodeGuid) == bEstimated) return;

		Graph->Modify();
		if (bEstimated) (Graph->*Set).Add(Node->NodeGuid);
		else (Graph->*Set).Remove(Node->NodeGuid);
	}

	/** The nodes of a graph to lay out (every node but the comment boxes), their boxes, and their links (between top nodes). */
	struct FCollected
	{
		TArray<UEdGraphNode*> Nodes;
		TArray<FJointLayoutItem> Items;
		TArray<bool> Estimated;
		TArray<FJointLayoutEdge> Edges;
		TMap<UEdGraphNode*, int32> IndexOf;

		FCollected(UEdGraph* Graph, const TSet<UEdGraphNode*>* Only, const TMap<const UEdGraphNode*, int32>* Groups = nullptr)
		{
			for (UEdGraphNode* Node : Graph->Nodes)
			{
				if (!Node || Node->IsA<UEdGraphNode_Comment>() || FJointGraphArranger::IsLayoutReroute(Node)) continue;
				if (Only && !Only->Contains(Node)) continue;

				bool bEstimated = false;
				IndexOf.Add(Node, Nodes.Add(Node));
				Items.Emplace(FVector2D(Node->NodePosX, Node->NodePosY), FJointGraphArranger::GetNodeSize(Node, &bEstimated));
				if (const int32* Group = Groups ? Groups->Find(Node) : nullptr) Items.Last().Group = *Group;
				Estimated.Add(bEstimated);
			}

			for (int32 Index = 0; Index < Nodes.Num(); ++Index) AddLinks(Index, Nodes[Index]);
		}

		int32 Find(const UEdGraphNode* Node) const
		{
			const int32* Index = IndexOf.Find(const_cast<UEdGraphNode*>(Node));
			return Index ? *Index : INDEX_NONE;
		}

	private:

		/** The output links of the node and of its fragments. */
		void AddLinks(const int32 From, UEdGraphNode* Node)
		{
			for (const UEdGraphPin* Pin : Node->Pins)
			{
				if (!Pin || Pin->Direction != EGPD_Output) continue;

				for (UEdGraphPin* Linked : Pin->LinkedTo)
				{
					//Through the layout's reroutes, to the node the link goes to.
					const UEdGraphPin* End = Linked ? FJointGraphArranger::FollowRoute(Linked) : nullptr;
					const int32 To = End ? Find(GetTopNode(End->GetOwningNodeUnchecked())) : INDEX_NONE;
					if (To != INDEX_NONE && To != From) Edges.Emplace(From, To);
				}
			}

			if (const UJointEdGraphNode* JointNode = Cast<UJointEdGraphNode>(Node))
			{
				for (UJointEdGraphNode* SubNode : JointNode->SubNodes)
				{
					if (SubNode) AddLinks(From, SubNode);
				}
			}
		}
	};

	int32 FindEntry(UEdGraph* Graph, const FCollected& Collected)
	{
		const UJointEdGraph* JointGraph = Cast<UJointEdGraph>(Graph);
		return JointGraph ? Collected.Find(JointGraph->FindEntryNode()) : INDEX_NONE;
	}

	/** Move the nodes of the indices to their items, and record whether their placement used an estimated size. */
	void ApplyPositions(const FCollected& Collected, const TArray<int32>& Indices)
	{
		//A placement is as good as the sizes it used: of the node, and of the nodes around it.
		const bool bAnyEstimated = Collected.Estimated.Contains(true);

		for (const int32 Index : Indices)
		{
			UEdGraphNode* Node = Collected.Nodes[Index];
			const int32 X = FMath::RoundToInt(Collected.Items[Index].Position.X);
			const int32 Y = FMath::RoundToInt(Collected.Items[Index].Position.Y);

			if (Node->NodePosX != X || Node->NodePosY != Y)
			{
				Node->Modify();
				Node->NodePosX = X;
				Node->NodePosY = Y;
			}

			Record(Node, &UJointEdGraph::NodesWithEstimatedLayout, bAnyEstimated);
		}
	}

	/**
	 * Place the nodes of the set and keep the others; a graph whose other nodes are only its entry (or none) is arranged as a whole.
	 * Returns the indices that were placed.
	 */
	TArray<int32> PlaceSet(UEdGraph* Graph, FCollected& Collected, const TSet<UEdGraphNode*>& ToPlace, const FJointLayoutSettings& Settings)
	{
		TArray<int32> Placed;
		TArray<int32> Kept;
		for (int32 Index = 0; Index < Collected.Nodes.Num(); ++Index)
		{
			(ToPlace.Contains(Collected.Nodes[Index]) ? Placed : Kept).Add(Index);
		}
		if (Placed.Num() == 0) return Placed;

		const int32 Entry = FindEntry(Graph, Collected);

		if (Kept.Num() == 0 || (Kept.Num() == 1 && Kept[0] == Entry))
		{
			FJointGraphLayout::Arrange(Collected.Items, Collected.Edges, Settings, Entry);
		}
		else
		{
			for (int32 Index = 0; Index < Collected.Items.Num(); ++Index) Collected.Items[Index].bMovable = ToPlace.Contains(Collected.Nodes[Index]);
			FJointGraphLayout::PlaceMovable(Collected.Items, Collected.Edges, Settings);
		}

		ApplyPositions(Collected, Placed);
		return Placed;
	}

	UEdGraphPin* FindPin(UEdGraphNode* Node, const EEdGraphPinDirection Direction)
	{
		if (!Node) return nullptr;
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (Pin && Pin->Direction == Direction) return Pin;
		}
		return nullptr;
	}

	/** A reroute is drawn as a point: its position is that far from the point of the route. */
	const FVector2D RerouteHalfSize(10, 10);

	/** Where a link leaves (the right edge) or enters (the left edge) a node's box: a row down, or the middle of a small box. */
	FVector2D LinkPoint(const FJointLayoutItem& Item, const bool bLeave)
	{
		return FVector2D(bLeave ? Item.Right() : Item.Position.X, Item.Position.Y + FJointGraphLayout::LinkRow(Item));
	}

	/** The comment boxes of a graph and the nodes inside them (FJointGraphArranger::GetNodesInComment), to make the boxes follow the nodes. */
	TMap<UEdGraphNode_Comment*, TArray<UEdGraphNode*>> FindCommentContents(UEdGraph* Graph)
	{
		TMap<UEdGraphNode_Comment*, TArray<UEdGraphNode*>> Contents;
		for (UEdGraphNode* Node : Graph->Nodes)
		{
			UEdGraphNode_Comment* Comment = Cast<UEdGraphNode_Comment>(Node);
			if (!Comment) continue;

			TArray<UEdGraphNode*> Inside = FJointGraphArranger::GetNodesInComment(Comment);
			if (Inside.Num() > 0) Contents.Add(Comment, MoveTemp(Inside));
		}
		return Contents;
	}

	/** A group for the nodes of each comment box (the layout keeps the boxes apart). A node in two boxes is in the first. */
	TMap<const UEdGraphNode*, int32> GroupsOf(const TMap<UEdGraphNode_Comment*, TArray<UEdGraphNode*>>& Contents)
	{
		TMap<const UEdGraphNode*, int32> Groups;
		int32 Group = 0;
		for (const TPair<UEdGraphNode_Comment*, TArray<UEdGraphNode*>>& Pair : Contents)
		{
			for (const UEdGraphNode* Node : Pair.Value)
			{
				if (!Groups.Contains(Node)) Groups.Add(Node, Group);
			}
			++Group;
		}
		return Groups;
	}

	bool HasEstimates(const UEdGraph* Graph)
	{
		const UJointEdGraph* JointGraph = Cast<UJointEdGraph>(Graph);
		return JointGraph && (JointGraph->NodesWithEstimatedSize.Num() > 0 || JointGraph->NodesWithEstimatedLayout.Num() > 0);
	}

	struct FWatch
	{
		FDelegateHandle GraphChangedHandle;
		bool bScheduled = false;
	};

	TMap<TWeakObjectPtr<UEdGraph>, FWatch>& GetWatches()
	{
		static TMap<TWeakObjectPtr<UEdGraph>, FWatch> Watches;
		return Watches;
	}

	/** Resolve the estimated sizes on the frames after this one, once the graph editor's widgets are measured. */
	void ScheduleResolve(UEdGraph* Graph)
	{
		if (!HasEstimates(Graph)) return;

		FWatch& Watch = GetWatches().FindOrAdd(Graph);
		if (Watch.bScheduled) return;

		const TSharedPtr<SGraphEditor> GraphEditor = SGraphEditor::FindGraphEditorForGraph(Graph);
		if (!GraphEditor.IsValid()) return;

		Watch.bScheduled = true;

		//New widgets are made and measured over a few frames; a graph that isn't shown is tried again on its next change.
		constexpr int32 MaxFrames = 300;
		const TWeakObjectPtr<UEdGraph> WeakGraph(Graph);

		GraphEditor->RegisterActiveTimer(0.f, FWidgetActiveTimerDelegate::CreateLambda([WeakGraph, MaxFrames, Frames = 0](double, float) mutable
		{
			UEdGraph* CurrentGraph = WeakGraph.Get();
			if (CurrentGraph && !FJointGraphArranger::ResolveEstimatedSizes(CurrentGraph) && ++Frames < MaxFrames) return EActiveTimerReturnType::Continue;

			if (FWatch* Found = GetWatches().Find(WeakGraph)) Found->bScheduled = false;
			return EActiveTimerReturnType::Stop;
		}));
	}
}

FJointLayoutSettings FJointGraphArranger::GetDefaultSettings()
{
	return FJointLayoutSettings();
}

FVector2D FJointGraphArranger::GetNodeSize(const UEdGraphNode* Node, bool* bOutEstimated)
{
	using namespace JointGraphArrangerHelpers;

	if (bOutEstimated) *bOutEstimated = false;
	if (!Node) return FVector2D::ZeroVector;

	//A fixed size node is drawn at its size; it is an estimate while it was fitted to an estimate.
	if (const UJointEdGraphNode* FixedNode = AsFixedSizeNode(const_cast<UEdGraphNode*>(Node)))
	{
		if (bOutEstimated) *bOutEstimated = IsRecorded(Node, &UJointEdGraph::NodesWithEstimatedSize);
		return FixedNode->GetSize();
	}

	if (const TSharedPtr<SGraphNode> Widget = GetWidget(Node)) return FVector2D(Widget->GetDesiredSize());

	if (bOutEstimated) *bOutEstimated = true;
	return EstimateNodeSize(Node);
}

FVector2D FJointGraphArranger::EstimateNodeSize(const UEdGraphNode* Node)
{
	using namespace JointGraphArrangerHelpers;

	if (UJointEdGraphNode* JointNode = const_cast<UJointEdGraphNode*>(Cast<UJointEdGraphNode>(Node))) return EstimateJointNode(JointNode, true);
	if (!Node) return FVector2D::ZeroVector;

	return FVector2D(FMath::Max(Node->NodeWidth, 100), FMath::Max(Node->NodeHeight, 60));
}

void FJointGraphArranger::FitNodeSizes(UEdGraph* Graph, const TArray<UEdGraphNode*>& Nodes, const bool bExpandOnly)
{
	using namespace JointGraphArrangerHelpers;

	for (UEdGraphNode* Node : Nodes)
	{
		UJointEdGraphNode* FixedNode = AsFixedSizeNode(GetTopNode(Node));
		if (!FixedNode || FixedNode->GetGraph() != Graph) continue;

		//The content's size from the widget, else an estimate.
		const TSharedPtr<SGraphNode> Widget = GetWidget(FixedNode);
		const bool bEstimated = !Widget.IsValid();

		//An estimate doesn't enlarge a node whose size was measured (an editor fitted it) or set by hand: the estimate is rougher.
		if (bEstimated && bExpandOnly && !IsRecorded(FixedNode, &UJointEdGraph::NodesWithEstimatedSize)) continue;
		const FVector2D Content = bEstimated ? EstimateJointNode(FixedNode, true) : StaticCastSharedPtr<SJointGraphNodeBase>(Widget)->ComputeContentSize();

		const FVector2D Current = FixedNode->GetSize();
		const FVector2D Target = bExpandOnly ? FVector2D(FMath::Max(Current.X, Content.X), FMath::Max(Current.Y, Content.Y)) : Content;

		if (!Target.Equals(Current, 0.5))
		{
			FixedNode->Modify();
			FixedNode->ResizeNode(Target);
		}

		//An estimate is recorded only when it decided the size; a size the content fits in stays as it is.
		if (!bExpandOnly || !Target.Equals(Current, 0.5)) Record(FixedNode, &UJointEdGraph::NodesWithEstimatedSize, bEstimated);
	}
}

int32 FJointGraphArranger::ArrangeNodes(UEdGraph* Graph, const TArray<UEdGraphNode*>& Nodes, const FJointLayoutSettings& Settings)
{
	using namespace JointGraphArrangerHelpers;

	if (!Graph) return 0;

	TSet<UEdGraphNode*> Only;
	for (UEdGraphNode* Node : Nodes)
	{
		if (Node && !Node->IsA<UEdGraphNode_Comment>()) Only.Add(GetTopNode(Node));
	}

	const FScopedTransaction Transaction(LOCTEXT("ArrangeNodes", "Arrange Nodes"));
	Graph->Modify();

	//The nodes of each comment box before anything moves or grows: a node that grows out of its box stays in it.
	const TMap<UEdGraphNode_Comment*, TArray<UEdGraphNode*>> CommentContents = FindCommentContents(Graph);

	//Each node at least as large as its content first: the columns follow the sizes.
	TArray<UEdGraphNode*> ToFit = Only.Array();
	if (Only.Num() == 0)
	{
		for (UEdGraphNode* Node : Graph->Nodes) ToFit.Add(Node);
	}
	FitNodeSizes(Graph, ToFit, true);

	const TMap<const UEdGraphNode*, int32> Groups = GroupsOf(CommentContents);
	FCollected Collected(Graph, Only.Num() > 0 ? &Only : nullptr, &Groups);
	if (Collected.Nodes.Num() == 0) return 0;

	FJointGraphLayout::Arrange(Collected.Items, Collected.Edges, Settings, FindEntry(Graph, Collected));

	TArray<int32> All;
	for (int32 Index = 0; Index < Collected.Nodes.Num(); ++Index) All.Add(Index);

	ApplyPositions(Collected, All);
	for (const TPair<UEdGraphNode_Comment*, TArray<UEdGraphNode*>>& Pair : CommentContents)
	{
		if (Pair.Value.ContainsByPredicate([&Collected](const UEdGraphNode* Node) { return Collected.Find(Node) != INDEX_NONE; })) FitCommentAround(Pair.Key, Pair.Value);
	}
	RouteLinks(Graph, Collected.Nodes);

	Graph->NotifyGraphChanged();
	return Collected.Nodes.Num();
}

void FJointGraphArranger::PlaceNewNodes(UEdGraph* Graph, const TArray<UEdGraphNode*>& NewNodes, const FJointLayoutSettings& Settings,
	const TMap<const UEdGraphNode*, int32>* Groups)
{
	using namespace JointGraphArrangerHelpers;

	if (!Graph || NewNodes.Num() == 0) return;

	TSet<UEdGraphNode*> ToPlace;
	for (UEdGraphNode* Node : NewNodes)
	{
		if (Node && !Node->IsA<UEdGraphNode_Comment>()) ToPlace.Add(GetTopNode(Node));
	}

	const TMap<const UEdGraphNode*, int32> CurrentGroups = Groups ? TMap<const UEdGraphNode*, int32>() : GroupsOf(FindCommentContents(Graph));
	FCollected Collected(Graph, nullptr, Groups ? Groups : &CurrentGroups);
	PlaceSet(Graph, Collected, ToPlace, Settings);
}

bool FJointGraphArranger::ResolveEstimatedSizes(UEdGraph* Graph)
{
	using namespace JointGraphArrangerHelpers;

	UJointEdGraph* JointGraph = Cast<UJointEdGraph>(Graph);
	if (!HasEstimates(Graph)) return true;
	if (!SGraphEditor::FindGraphEditorForGraph(Graph).IsValid()) return false;

	TArray<UEdGraphNode*> ToFit;
	TSet<UEdGraphNode*> ToPlace;

	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (!Node) continue;

		const bool bSize = JointGraph->NodesWithEstimatedSize.Contains(Node->NodeGuid);
		const bool bLayout = JointGraph->NodesWithEstimatedLayout.Contains(Node->NodeGuid);
		if (!bSize && !bLayout) continue;

		//Wait until every one of them has a measured widget.
		if (!GetWidget(Node).IsValid()) return false;

		if (bSize) ToFit.Add(Node);
		if (bLayout) ToPlace.Add(Node);
	}

	const FScopedTransaction Transaction(LOCTEXT("ResolveEstimates", "Fit and Place Nodes by Their Content"));
	JointGraph->Modify();

	//The comment boxes follow the nodes in them (the nodes' corners: their estimated boxes may stick out of the comment).
	TMap<UEdGraphNode_Comment*, TArray<UEdGraphNode*>> CommentContents;
	TMap<UEdGraphNode_Comment*, TArray<UEdGraphNode*>> AllContents;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		UEdGraphNode_Comment* Comment = Cast<UEdGraphNode_Comment>(Node);
		if (!Comment) continue;

		const FBox2D Box(FVector2D(Comment->NodePosX, Comment->NodePosY), FVector2D(Comment->NodePosX + Comment->NodeWidth, Comment->NodePosY + Comment->NodeHeight));
		TArray<UEdGraphNode*> Inside;
		bool bMoves = false;
		for (UEdGraphNode* Other : Graph->Nodes)
		{
			if (!Other || Other->IsA<UEdGraphNode_Comment>() || IsLayoutReroute(Other) || !Box.IsInside(FVector2D(Other->NodePosX, Other->NodePosY))) continue;
			Inside.Add(Other);
			bMoves |= ToPlace.Contains(Other) || ToFit.Contains(Other);
		}
		AllContents.Add(Comment, Inside);
		if (bMoves) CommentContents.Add(Comment, Inside);
	}

	//Also forgets the nodes that were deleted since.
	JointGraph->NodesWithEstimatedSize.Reset();
	FitNodeSizes(Graph, ToFit, false);

	JointGraph->NodesWithEstimatedLayout.Reset();
	if (ToPlace.Num() > 0)
	{
		const TMap<const UEdGraphNode*, int32> Groups = GroupsOf(AllContents);
		FCollected Collected(Graph, nullptr, &Groups);
		PlaceSet(Graph, Collected, ToPlace, GetDefaultSettings());
	}

	for (const TPair<UEdGraphNode_Comment*, TArray<UEdGraphNode*>>& Pair : CommentContents) FitCommentAround(Pair.Key, Pair.Value);

	TArray<UEdGraphNode*> Moved = ToPlace.Array();
	for (UEdGraphNode* Node : ToFit) Moved.AddUnique(Node);
	RouteLinks(Graph, Moved);

	Graph->NotifyGraphChanged();
	return true;
}

void FJointGraphArranger::WatchGraphEditor(UEdGraph* Graph, const TSharedRef<SGraphEditor>& GraphEditor)
{
	using namespace JointGraphArrangerHelpers;

	if (!Graph) return;

	FWatch& Watch = GetWatches().FindOrAdd(Graph);
	if (!Watch.GraphChangedHandle.IsValid())
	{
		const TWeakObjectPtr<UEdGraph> WeakGraph(Graph);
		Watch.GraphChangedHandle = Graph->AddOnGraphChangedHandler(FOnGraphChanged::FDelegate::CreateLambda([WeakGraph](const FEdGraphEditAction&)
		{
			if (UEdGraph* ChangedGraph = WeakGraph.Get()) ScheduleResolve(ChangedGraph);
		}));
	}

	ScheduleResolve(Graph);
}

bool FJointGraphArranger::IsLayoutReroute(const UEdGraphNode* Node)
{
	const UJointEdGraphNode_Reroute* Reroute = Cast<UJointEdGraphNode_Reroute>(Node);
	return Reroute && Reroute->bPlacedByLayout;
}

UEdGraphPin* FJointGraphArranger::FollowRoute(UEdGraphPin* LinkedPin, TArray<UEdGraphNode*>* OutReroutes)
{
	using namespace JointGraphArrangerHelpers;

	UEdGraphPin* Pin = LinkedPin;
	TSet<UEdGraphNode*> Seen;

	while (Pin && IsLayoutReroute(Pin->GetOwningNodeUnchecked()))
	{
		UEdGraphNode* Reroute = Pin->GetOwningNodeUnchecked();
		if (Seen.Contains(Reroute)) return nullptr;
		Seen.Add(Reroute);
		if (OutReroutes) OutReroutes->Add(Reroute);

		const UEdGraphPin* Out = FindPin(Reroute, EGPD_Output);
		if (!Out || Out->LinkedTo.Num() != 1) return nullptr;
		Pin = Out->LinkedTo[0];
	}

	return Pin;
}

bool FJointGraphArranger::AreLinked(UEdGraphPin* From, UEdGraphPin* To)
{
	if (!From || !To) return false;

	for (UEdGraphPin* Linked : From->LinkedTo)
	{
		if (FollowRoute(Linked) == To) return true;
	}
	return false;
}

bool FJointGraphArranger::BreakLink(UEdGraphPin* From, UEdGraphPin* To)
{
	if (!From || !To) return false;

	for (UEdGraphPin* Linked : TArray<UEdGraphPin*>(From->LinkedTo))
	{
		if (FollowRoute(Linked) != To) continue;

		UEdGraphNode* FromNode = From->GetOwningNode();
		UEdGraphNode* LinkedNode = Linked->GetOwningNode();
		FromNode->Modify();
		LinkedNode->Modify();
		From->BreakLinkTo(Linked);
		FromNode->NodeConnectionListChanged();
		LinkedNode->NodeConnectionListChanged();

		//A reroute of the route that no other link goes through has no link in now.
		if (LinkedNode != To->GetOwningNode()) RemoveLooseReroutes(FromNode->GetGraph());
		return true;
	}

	return false;
}

bool FJointGraphArranger::SetRoute(UEdGraphPin* From, UEdGraphPin* To, const TArray<FVector2D>& Points)
{
	using namespace JointGraphArrangerHelpers;

	if (!From || !To) return false;
	UEdGraph* Graph = From->GetOwningNode()->GetGraph();

	//The same route already: nothing to do.
	TArray<UEdGraphNode*> Current;
	for (UEdGraphPin* Linked : From->LinkedTo)
	{
		TArray<UEdGraphNode*> Reroutes;
		if (FollowRoute(Linked, &Reroutes) != To) continue;

		bool bSame = Reroutes.Num() == Points.Num();
		for (int32 Index = 0; bSame && Index < Points.Num(); ++Index)
		{
			bSame = FMath::RoundToInt(Points[Index].X) == Reroutes[Index]->NodePosX && FMath::RoundToInt(Points[Index].Y) == Reroutes[Index]->NodePosY;
		}
		if (bSame) return true;
	}

	BreakLink(From, To);

	//From the end back: a reroute learns the nodes after it when it is linked (UJointEdGraphNode_Reroute::NodeConnectionListChanged).
	UEdGraphPin* Next = To;
	bool bRouted = true;
	for (int32 Index = Points.Num() - 1; Index >= 0 && bRouted; --Index)
	{
		UJointEdGraphNode_Reroute* Reroute = FJointSchemaAction_NewNode::SpawnNode<UJointEdGraphNode_Reroute>(Graph, nullptr, Points[Index], false);
		if (!Reroute)
		{
			bRouted = false;
			break;
		}

		//As the schema's own reroutes (UJointEdGraphSchema::OnPinConnectionDoubleCicked): the pins are made from the pin data.
		Reroute->UpdatePins();
		Reroute->bPlacedByLayout = true;
		Reroute->NodePosX = FMath::RoundToInt(Points[Index].X);
		Reroute->NodePosY = FMath::RoundToInt(Points[Index].Y);

		UEdGraphPin* In = FindPin(Reroute, EGPD_Input);
		UEdGraphPin* Out = FindPin(Reroute, EGPD_Output);
		bRouted = In && Out && UJointEditorFunctionLibrary::TryMakeConnectionBetweenPins(Out, Next);
		Next = In;
	}

	if (bRouted && UJointEditorFunctionLibrary::TryMakeConnectionBetweenPins(From, Next)) return true;

	//No route: the link stays, straight.
	RemoveLooseReroutes(Graph);
	return UJointEditorFunctionLibrary::TryMakeConnectionBetweenPins(From, To) && Points.Num() == 0;
}

void FJointGraphArranger::RouteLinks(UEdGraph* Graph, const TArray<UEdGraphNode*>& Nodes, const TSet<const UEdGraphPin*>& KeepRoutes)
{
	using namespace JointGraphArrangerHelpers;

	if (!Graph || Nodes.Num() == 0) return;

	TSet<UEdGraphNode*> Tops;
	for (UEdGraphNode* Node : Nodes)
	{
		if (Node && !Node->IsA<UEdGraphNode_Comment>() && !IsLayoutReroute(Node)) Tops.Add(GetTopNode(Node));
	}

	const FCollected Collected(Graph, nullptr);
	const FJointLayoutSettings Settings = GetDefaultSettings();

	struct FRoute
	{
		UEdGraphPin* From;
		UEdGraphPin* To;
		TArray<FVector2D> Points;
	};
	TArray<FRoute> Routes;

	const auto AddRoutes = [&](const int32 FromIndex, UEdGraphNode* Node)
	{
		for (UEdGraphPin* Pin : Node->Pins)
		{
			if (!Pin || Pin->Direction != EGPD_Output || KeepRoutes.Contains(Pin)) continue;

			for (UEdGraphPin* Linked : Pin->LinkedTo)
			{
				TArray<UEdGraphNode*> Reroutes;
				UEdGraphPin* End = FollowRoute(Linked, &Reroutes);
				const int32 ToIndex = End ? Collected.Find(GetTopNode(End->GetOwningNode())) : INDEX_NONE;
				if (ToIndex == INDEX_NONE) continue;
				if (!Tops.Contains(Collected.Nodes[FromIndex]) && !Tops.Contains(Collected.Nodes[ToIndex])) continue;

				TArray<FVector2D> Points = FJointGraphLayout::RouteLink(Collected.Items, FromIndex, ToIndex,
					LinkPoint(Collected.Items[FromIndex], true), LinkPoint(Collected.Items[ToIndex], false), Settings);
				for (FVector2D& Point : Points) Point -= RerouteHalfSize;

				if (Points.Num() > 0 || Reroutes.Num() > 0) Routes.Add(FRoute{Pin, End, MoveTemp(Points)});
			}
		}
	};

	const TFunction<void(int32, UEdGraphNode*)> AddNodeRoutes = [&](const int32 FromIndex, UEdGraphNode* Node)
	{
		AddRoutes(FromIndex, Node);
		if (const UJointEdGraphNode* JointNode = Cast<UJointEdGraphNode>(Node))
		{
			for (UJointEdGraphNode* SubNode : JointNode->SubNodes)
			{
				if (SubNode) AddNodeRoutes(FromIndex, SubNode);
			}
		}
	};

	for (int32 Index = 0; Index < Collected.Nodes.Num(); ++Index) AddNodeRoutes(Index, Collected.Nodes[Index]);

	for (const FRoute& Route : Routes) SetRoute(Route.From, Route.To, Route.Points);
	RemoveLooseReroutes(Graph);
}

void FJointGraphArranger::RemoveLooseReroutes(UEdGraph* Graph)
{
	using namespace JointGraphArrangerHelpers;

	if (!Graph) return;

	for (bool bRemoved = true; bRemoved;)
	{
		bRemoved = false;
		for (UEdGraphNode* Node : TArray<UEdGraphNode*>(Graph->Nodes))
		{
			if (!IsLayoutReroute(Node)) continue;

			const UEdGraphPin* In = FindPin(Node, EGPD_Input);
			const UEdGraphPin* Out = FindPin(Node, EGPD_Output);
			if (In && Out && In->LinkedTo.Num() > 0 && Out->LinkedTo.Num() > 0) continue;

			bRemoved |= UJointEditorFunctionLibrary::RemoveNode(Node);
		}
	}
}

void FJointGraphArranger::FitCommentAround(UEdGraphNode_Comment* Comment, const TArray<UEdGraphNode*>& Nodes)
{
	using namespace JointGraphArrangerHelpers;

	FBox2D Bounds(ForceInit);
	for (const UEdGraphNode* Node : Nodes)
	{
		if (!Node) continue;
		const FVector2D Position(Node->NodePosX, Node->NodePosY);
		Bounds += Position;
		Bounds += Position + GetNodeSize(Node);
	}
	if (!Comment || !Bounds.bIsValid) return;

	Comment->Modify();
	Comment->SetBounds(FSlateRect(Bounds.Min.X - CommentPadding, Bounds.Min.Y - CommentTitleHeight, Bounds.Max.X + CommentPadding, Bounds.Max.Y + CommentPadding));
}

TArray<UEdGraphNode*> FJointGraphArranger::GetNodesInComment(const UEdGraphNode_Comment* Comment)
{
	TArray<UEdGraphNode*> Inside;
	if (!Comment || !Comment->GetGraph()) return Inside;

	const FBox2D Box(FVector2D(Comment->NodePosX, Comment->NodePosY), FVector2D(Comment->NodePosX + Comment->NodeWidth, Comment->NodePosY + Comment->NodeHeight));

	for (UEdGraphNode* Node : Comment->GetGraph()->Nodes)
	{
		if (!Node || Node->IsA<UEdGraphNode_Comment>() || IsLayoutReroute(Node)) continue;

		const FVector2D Position(Node->NodePosX, Node->NodePosY);
		if (Box.IsInside(Position) && Box.IsInside(Position + GetNodeSize(Node))) Inside.Add(Node);
	}

	return Inside;
}

#undef LOCTEXT_NAMESPACE
