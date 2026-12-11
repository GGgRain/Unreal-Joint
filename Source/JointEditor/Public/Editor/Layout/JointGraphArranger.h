//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Editor/Layout/JointGraphLayout.h"

class SGraphEditor;
class UEdGraph;
class UEdGraphNode;

/**
 * Sizes, places and arranges the nodes of a Joint graph by their content and links (FJointGraphLayout).
 *
 * - Size: most Joint nodes have a fixed size (UJointEdGraphNode::GetUseFixedNodeSize) that the editor draws them at. A node made
 *   without a size (ex, applied from a file without a layout) is fitted to its content, so it doesn't stay at the minimum size.
 * - Place: a new node goes right of a node that links to it, where it overlaps nothing; the other nodes stay.
 * - Arrange: the nodes in columns by their links, each node at least as large as its content.
 *
 * The content's size is measured by the node's widget, which only an open graph editor has. Without one (the JointScript commandlet,
 * the file sync of an asset that no editor shows) the size is estimated from the node's fragments, and the node is recorded in its
 * graph (UJointEdGraph::NodesWithEstimatedSize, NodesWithEstimatedLayout). When a graph editor shows the graph, those nodes are
 * fitted and placed again with their real size, in an undo step of their own.
 */
class JOINTEDITOR_API FJointGraphArranger
{
public:

	static FJointLayoutSettings GetDefaultSettings();

	/** The size the layout uses for a node: the size of a fixed size node, else its widget's size, else an estimate. */
	static FVector2D GetNodeSize(const UEdGraphNode* Node, bool* bOutEstimated = nullptr);

	/** The size of a Joint node's content estimated from its fragments and the orientation of their boxes (no widget). */
	static FVector2D EstimateNodeSize(const UEdGraphNode* Node);

	/**
	 * Fit the fixed size nodes to their content: measured by an open graph editor, else estimated (and recorded).
	 * @param bExpandOnly Only make nodes larger (a size the user chose stays when the content fits in it).
	 * Called inside the caller's undo step.
	 */
	static void FitNodeSizes(UEdGraph* Graph, const TArray<UEdGraphNode*>& Nodes, bool bExpandOnly);

	/**
	 * Arrange the nodes in columns by their links (FJointGraphLayout::Arrange): the given nodes, or every node of the graph when none
	 * are given, after making each one at least as large as its content. The entry node (else the first node) keeps its position, and
	 * a comment box around arranged nodes follows them. One undo step. Returns the number of nodes arranged.
	 */
	static int32 ArrangeNodes(UEdGraph* Graph, const TArray<UEdGraphNode*>& Nodes = TArray<UEdGraphNode*>(), const FJointLayoutSettings& Settings = GetDefaultSettings());

	/**
	 * Place new nodes (ex, nodes an apply made without a layout) and keep the others: right of a node that links to them, where they
	 * overlap nothing. A graph whose other nodes are only its entry is arranged as a whole. Called inside the caller's undo step.
	 * @param Groups The comment box of each node that will be in one (ex, the wraps of a document), by any number: nodes of different
	 * boxes are placed further apart, so the boxes don't overlap. Without it, the comment boxes the nodes are in now.
	 */
	static void PlaceNewNodes(UEdGraph* Graph, const TArray<UEdGraphNode*>& NewNodes, const FJointLayoutSettings& Settings = GetDefaultSettings(),
		const TMap<const UEdGraphNode*, int32>* Groups = nullptr);

	/**
	 * Fit and place again the nodes recorded with an estimated size, now that an open graph editor measures them.
	 * @return False when it can't yet: no graph editor shows the graph, or its widgets aren't measured yet.
	 */
	static bool ResolveEstimatedSizes(UEdGraph* Graph);

	/** A graph editor was made for the graph: resolve the estimated sizes once it shows them, now and after each change of the graph. */
	static void WatchGraphEditor(UEdGraph* Graph, const TSharedRef<SGraphEditor>& GraphEditor);

	//Routes: the reroute nodes the layout places on a link (UJointEdGraphNode_Reroute::bPlacedByLayout) are a part of that link.

	/** Whether the node is a reroute the layout placed on a link. */
	static bool IsLayoutReroute(const UEdGraphNode* Node);

	/**
	 * Follow a link through the layout's reroutes: the pin it ends at (not a layout reroute's), and the reroutes on the way in order.
	 * @param LinkedPin A pin the output pin is linked to.
	 */
	static UEdGraphPin* FollowRoute(UEdGraphPin* LinkedPin, TArray<UEdGraphNode*>* OutReroutes = nullptr);

	/** Whether the output pin is linked to the input pin, directly or through the layout's reroutes. */
	static bool AreLinked(UEdGraphPin* From, UEdGraphPin* To);

	/** Break the link from the output pin to the input pin, and remove the layout's reroutes on it. */
	static bool BreakLink(UEdGraphPin* From, UEdGraphPin* To);

	/**
	 * Link the output pin to the input pin through layout reroutes at the points (their positions; none: a straight link), in place of
	 * the route it had. Called inside the caller's undo step.
	 */
	static bool SetRoute(UEdGraphPin* From, UEdGraphPin* To, const TArray<FVector2D>& Points);

	/**
	 * Route the links into and out of the nodes (and their fragments) around the other nodes (FJointGraphLayout::RouteLink): a link
	 * that goes back or crosses other nodes gets layout reroutes, and the routes the links had are replaced. Links out of the pins of
	 * KeepRoutes keep theirs. Called inside the caller's undo step.
	 */
	static void RouteLinks(UEdGraph* Graph, const TArray<UEdGraphNode*>& Nodes, const TSet<const UEdGraphPin*>& KeepRoutes = TSet<const UEdGraphPin*>());

	/** Remove the layout's reroutes that no longer carry a link (no link in or out). Called inside the caller's undo step. */
	static void RemoveLooseReroutes(UEdGraph* Graph);

	/**
	 * Fit a comment box around the nodes (a margin, and room for its title above them).
	 */
	static void FitCommentAround(class UEdGraphNode_Comment* Comment, const TArray<UEdGraphNode*>& Nodes);

	/** The top level nodes inside a comment box (their whole box), in the order of the graph. Comments and layout reroutes aren't counted. */
	static TArray<UEdGraphNode*> GetNodesInComment(const class UEdGraphNode_Comment* Comment);
};
