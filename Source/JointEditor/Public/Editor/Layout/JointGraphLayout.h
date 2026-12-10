//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * A box of a graph layout: its top left position and its size.
 */
struct JOINTEDITOR_API FJointLayoutItem
{
	FVector2D Position = FVector2D::ZeroVector;
	FVector2D Size = FVector2D(100, 100);

	/** PlaceMovable: false keeps the item where it is. Arrange moves every item. */
	bool bMovable = true;

	FJointLayoutItem() = default;
	FJointLayoutItem(const FVector2D& InPosition, const FVector2D& InSize, const bool bInMovable = true) : Position(InPosition), Size(InSize), bMovable(bInMovable) {}

	float Right() const { return Position.X + Size.X; }
	float Bottom() const { return Position.Y + Size.Y; }
};

/** A link between two items, by index: the flow goes from From to To. */
struct JOINTEDITOR_API FJointLayoutEdge
{
	int32 From = INDEX_NONE;
	int32 To = INDEX_NONE;

	FJointLayoutEdge() = default;
	FJointLayoutEdge(const int32 InFrom, const int32 InTo) : From(InFrom), To(InTo) {}
};

struct JOINTEDITOR_API FJointLayoutSettings
{
	/** Between the columns (X) and between the boxes of a column (Y). */
	FVector2D Spacing = FVector2D(120, 60);

	/** Between the parts of the graph that no link connects. */
	float ComponentSpacing = 160;
};

/**
 * Layout of boxes and links, left to right, that knows the size of each box. No graph types: the Joint graph adapter
 * (FJointGraphArranger) gives it the nodes, their sizes and their links.
 */
class JOINTEDITOR_API FJointGraphLayout
{
public:

	/**
	 * Arrange every item in columns by its links: each item is right of the items that link to it (links that close a loop are
	 * ignored for the columns), the order in a column follows the links to cut crossings, and each column is as wide as its
	 * widest item. The parts of the graph that no link connects are stacked below the first one.
	 * @param Anchor The item that keeps its position (ex, the entry node); INDEX_NONE: the first root.
	 */
	static void Arrange(TArray<FJointLayoutItem>& Items, const TArray<FJointLayoutEdge>& Edges, const FJointLayoutSettings& Settings = FJointLayoutSettings(), int32 Anchor = INDEX_NONE);

	/**
	 * Place the movable items and keep the others: a movable item goes right of a placed item that links to it, as high as that item,
	 * then down until it overlaps nothing; an item that no placed item links to goes right of everything placed.
	 */
	static void PlaceMovable(TArray<FJointLayoutItem>& Items, const TArray<FJointLayoutEdge>& Edges, const FJointLayoutSettings& Settings = FJointLayoutSettings());

	/** Whether two items overlap, with a gap that counts as overlapping. */
	static bool Overlaps(const FJointLayoutItem& A, const FJointLayoutItem& B, const FVector2D& Gap = FVector2D::ZeroVector);

	/**
	 * The points a link goes through so it doesn't cross the other items: none when it goes right and crosses nothing. Else two points,
	 * out to the right of the item it leaves and in to the left of the item it enters, on a line above or below every item between
	 * them (the side nearer to its ends). A link that goes back (a loop) always gets them.
	 * @param Start The start of the link, on the right edge of the item From.
	 * @param End The end of the link, on the left edge of the item To.
	 */
	static TArray<FVector2D> RouteLink(const TArray<FJointLayoutItem>& Items, int32 From, int32 To, const FVector2D& Start, const FVector2D& End,
		const FJointLayoutSettings& Settings = FJointLayoutSettings());
};
