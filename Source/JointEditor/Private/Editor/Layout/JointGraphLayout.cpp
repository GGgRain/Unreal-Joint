//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Layout/JointGraphLayout.h"
#include "Misc/EngineVersionComparison.h"

namespace JointGraphLayoutHelpers
{
	struct FAdjacency
	{
		TArray<TArray<int32>> Out;
		TArray<TArray<int32>> In;

		FAdjacency(const int32 Num, const TArray<FJointLayoutEdge>& Edges)
		{
			Out.SetNum(Num);
			In.SetNum(Num);

			for (const FJointLayoutEdge& Edge : Edges)
			{
				if (!Out.IsValidIndex(Edge.From) || !Out.IsValidIndex(Edge.To) || Edge.From == Edge.To) continue;
				Out[Edge.From].AddUnique(Edge.To);
				In[Edge.To].AddUnique(Edge.From);
			}
		}
	};

	/** The parts of the graph that links connect (links in either direction), each in item order. */
	TArray<TArray<int32>> FindComponents(const int32 Num, const FAdjacency& Adjacency)
	{
		TArray<int32> ComponentOf;
		ComponentOf.Init(INDEX_NONE, Num);

		TArray<TArray<int32>> Components;

		for (int32 Start = 0; Start < Num; ++Start)
		{
			if (ComponentOf[Start] != INDEX_NONE) continue;

			const int32 Component = Components.AddDefaulted();
			TArray<int32> Stack = {Start};
			ComponentOf[Start] = Component;

			while (Stack.Num() > 0)
			{
#if UE_VERSION_OLDER_THAN(5, 5, 0)
				const int32 Current = Stack.Pop(false);
#else
				const int32 Current = Stack.Pop(EAllowShrinking::No);
#endif
				Components[Component].Add(Current);

				for (const TArray<int32>* Neighbours : {&Adjacency.Out[Current], &Adjacency.In[Current]})
				{
					for (const int32 Next : *Neighbours)
					{
						if (ComponentOf[Next] != INDEX_NONE) continue;
						ComponentOf[Next] = Component;
						Stack.Add(Next);
					}
				}
			}

			Components[Component].Sort();
		}

		return Components;
	}

	/**
	 * Columns of one component: a depth first walk from its roots marks the links that close a loop, and each item goes one column
	 * right of the furthest item that links to it through the other links. Returns the items of each column in the order of the walk.
	 * OutSources: the items nothing links to that got a column of their own, left of the item they link to.
	 */
	TArray<TArray<int32>> MakeColumns(const TArray<int32>& Component, const FAdjacency& Adjacency, const int32 Anchor, TMap<int32, TArray<int32>>& OutForwardIn,
		TSet<int32>& OutSources)
	{
		const TSet<int32> Members(Component);

		//Roots: the anchor, then the items nothing links to, then (a component that is all loops) its first item.
		TArray<int32> Roots;
		if (Members.Contains(Anchor)) Roots.Add(Anchor);
		for (const int32 Item : Component)
		{
			if (Adjacency.In[Item].Num() == 0) Roots.AddUnique(Item);
		}
		if (Roots.Num() == 0) Roots.Add(Component[0]);

		//Depth first walk: a link to an item on the current path closes a loop.
		TMap<int32, int32> State; //0 unseen, 1 on the path, 2 done
		TArray<int32> Discovery;
		TSet<TPair<int32, int32>> LoopLinks;

		const auto Walk = [&](const int32 Root)
		{
			if (State.FindRef(Root) != 0) return;

			TArray<TPair<int32, int32>> Stack; //item, next link index
			Stack.Emplace(Root, 0);
			State.Add(Root, 1);
			Discovery.Add(Root);

			while (Stack.Num() > 0)
			{
				TPair<int32, int32>& Top = Stack.Last();
				const TArray<int32>& Outs = Adjacency.Out[Top.Key];

				if (Top.Value >= Outs.Num())
				{
					State.Add(Top.Key, 2);
#if UE_VERSION_OLDER_THAN(5, 5, 0)
					Stack.Pop(false);
#else
					Stack.Pop(EAllowShrinking::No);
#endif
					continue;
				}

				const int32 Next = Outs[Top.Value++];
				const int32 NextState = State.FindRef(Next);

				if (NextState == 1)
				{
					LoopLinks.Add(TPair<int32, int32>(Stack.Last().Key, Next));
				}
				else if (NextState == 0)
				{
					State.Add(Next, 1);
					Discovery.Add(Next);
					Stack.Emplace(Next, 0);
				}
			}
		};

		for (const int32 Root : Roots) Walk(Root);
		for (const int32 Item : Component) Walk(Item);

		//The links that go forward, by target.
		for (const int32 Item : Component)
		{
			TArray<int32>& Forward = OutForwardIn.FindOrAdd(Item);
			for (const int32 From : Adjacency.In[Item])
			{
				if (!LoopLinks.Contains(TPair<int32, int32>(From, Item))) Forward.Add(From);
			}
		}

		//Longest path over the forward links, in a topological order.
		TMap<int32, int32> Pending;
		for (const int32 Item : Component) Pending.Add(Item, OutForwardIn[Item].Num());

		TArray<int32> Ready;
		for (const int32 Item : Discovery)
		{
			if (Pending[Item] == 0) Ready.Add(Item);
		}

		TMap<int32, int32> ColumnOf;
		for (int32 Index = 0; Index < Ready.Num(); ++Index)
		{
			const int32 Item = Ready[Index];
			int32& Column = ColumnOf.FindOrAdd(Item);

			for (const int32 From : OutForwardIn[Item]) Column = FMath::Max(Column, ColumnOf.FindRef(From) + 1);

			for (const int32 Next : Adjacency.Out[Item])
			{
				if (LoopLinks.Contains(TPair<int32, int32>(Item, Next))) continue;
				if (--Pending[Next] == 0) Ready.Add(Next);
			}
		}

		//Slots: column C is slot 2C + 1, and slot 2C is a column of its own for the items that only lead into column C.
		TMap<int32, int32> SlotOf;
		for (const int32 Item : Discovery) SlotOf.Add(Item, ColumnOf.FindRef(Item) * 2 + 1);

		//An item nothing links to (other than the anchor), like the connector a jump comes out of, goes just left of the nearest item
		//it links to, not at the far left, and not in the column of the items before that one: its link would cross them.
		for (const int32 Item : Discovery)
		{
			if (Item == Anchor || OutForwardIn[Item].Num() > 0) continue;

			int32 Nearest = MAX_int32;
			for (const int32 Next : Adjacency.Out[Item])
			{
				if (!LoopLinks.Contains(TPair<int32, int32>(Item, Next))) Nearest = FMath::Min(Nearest, ColumnOf.FindRef(Next));
			}
			if (Nearest == MAX_int32 || Nearest == 0) continue;

			SlotOf.Add(Item, Nearest * 2);
			OutSources.Add(Item);
		}

		TArray<TArray<int32>> Slots;
		for (const int32 Item : Discovery)
		{
			const int32 Slot = SlotOf[Item];
			if (Slots.Num() <= Slot) Slots.SetNum(Slot + 1);
			Slots[Slot].Add(Item);
		}

		TArray<TArray<int32>> Columns;
		for (TArray<int32>& Slot : Slots)
		{
			if (Slot.Num() > 0) Columns.Add(MoveTemp(Slot));
		}

		return Columns;
	}

	/** Reorder each column by the mean order of the items linked in the neighbouring columns (a few sweeps in both directions). */
	void OrderColumns(TArray<TArray<int32>>& Columns, const FAdjacency& Adjacency)
	{
		TMap<int32, int32> ColumnOf;
		for (int32 Column = 0; Column < Columns.Num(); ++Column)
		{
			for (const int32 Item : Columns[Column]) ColumnOf.Add(Item, Column);
		}

		const auto SortColumn = [&](const int32 Column, const int32 NeighbourColumn, const bool bByInputs)
		{
			if (!Columns.IsValidIndex(NeighbourColumn)) return;

			TMap<int32, int32> OrderOf;
			for (int32 Index = 0; Index < Columns[NeighbourColumn].Num(); ++Index) OrderOf.Add(Columns[NeighbourColumn][Index], Index);

			TMap<int32, float> Key;
			for (int32 Index = 0; Index < Columns[Column].Num(); ++Index)
			{
				const int32 Item = Columns[Column][Index];
				float Sum = 0;
				int32 Count = 0;

				for (const int32 Linked : bByInputs ? Adjacency.In[Item] : Adjacency.Out[Item])
				{
					if (const int32* Order = OrderOf.Find(Linked))
					{
						Sum += *Order;
						++Count;
					}
				}

				//An item without links to the neighbour keeps its place.
				Key.Add(Item, Count > 0 ? Sum / Count : Index);
			}

			Columns[Column].StableSort([&Key](const int32 A, const int32 B) { return Key[A] < Key[B]; });
		};

		for (int32 Sweep = 0; Sweep < 4; ++Sweep)
		{
			for (int32 Column = 1; Column < Columns.Num(); ++Column) SortColumn(Column, Column - 1, true);
			for (int32 Column = Columns.Num() - 2; Column >= 0; --Column) SortColumn(Column, Column + 1, false);
		}
	}

	/** Positions of one component, its top left corner at the origin. */
	void PlaceColumns(TArray<FJointLayoutItem>& Items, const TArray<TArray<int32>>& Columns, const TMap<int32, TArray<int32>>& ForwardIn,
		const TSet<int32>& Sources, const FAdjacency& Adjacency, const FJointLayoutSettings& Settings)
	{
		float X = 0;

		for (const TArray<int32>& Column : Columns)
		{
			float Width = 0;
			for (const int32 Item : Column) Width = FMath::Max(Width, Items[Item].Size.X);

			float Bottom = -TNumericLimits<float>::Max();
			int32 Above = INDEX_NONE;

			for (const int32 Item : Column)
			{
				//As high as the center of the items that link to it (the sources follow the item instead, when it has other inputs),
				//then below the item above it.
				const TArray<int32>& Froms = ForwardIn.FindChecked(Item);
				const bool bSkipSources = Froms.ContainsByPredicate([&Sources](const int32 From) { return !Sources.Contains(From); });

				float CenterSum = 0;
				int32 Count = 0;
				for (const int32 From : Froms)
				{
					if (bSkipSources && Sources.Contains(From)) continue;
					CenterSum += Items[From].Position.Y + Items[From].Size.Y * 0.5f;
					++Count;
				}

				float Y = Count > 0 ? CenterSum / Count - Items[Item].Size.Y * 0.5f : 0;
				if (Above != INDEX_NONE) Y = FMath::Max(Y, Bottom + FJointGraphLayout::SpacingBetween(Items[Above], Items[Item], Settings).Y);

				Items[Item].Position = FVector2D(X, Y);
				Bottom = Y + Items[Item].Size.Y;
				Above = Item;
			}

			X += Width + Settings.Spacing.X;
		}

		//The columns of the sources: each source at the height of the links of the items it links to, then below the source above it.
		for (const TArray<int32>& Column : Columns)
		{
			if (Column.Num() == 0 || !Sources.Contains(Column[0])) continue;

			TMap<int32, float> Wanted;
			for (const int32 Item : Column)
			{
				float Sum = 0;
				int32 Count = 0;
				for (const int32 Next : Adjacency.Out[Item])
				{
					if (Items[Next].Position.X <= Items[Item].Position.X) continue;
					Sum += Items[Next].Position.Y + FJointGraphLayout::LinkRow(Items[Next]);
					++Count;
				}
				Wanted.Add(Item, Count > 0 ? Sum / Count - FJointGraphLayout::LinkRow(Items[Item]) : Items[Item].Position.Y);
			}

			TArray<int32> Ordered = Column;
			Ordered.StableSort([&Wanted](const int32 A, const int32 B) { return Wanted[A] < Wanted[B]; });

			float Bottom = -TNumericLimits<float>::Max();
			int32 Above = INDEX_NONE;
			for (const int32 Item : Ordered)
			{
				float Y = Wanted[Item];
				if (Above != INDEX_NONE) Y = FMath::Max(Y, Bottom + FJointGraphLayout::SpacingBetween(Items[Above], Items[Item], Settings).Y);
				Items[Item].Position.Y = Y;
				Bottom = Y + Items[Item].Size.Y;
				Above = Item;
			}
		}

		//Top at 0.
		float Top = TNumericLimits<float>::Max();
		for (const TArray<int32>& Column : Columns)
		{
			for (const int32 Item : Column) Top = FMath::Min(Top, Items[Item].Position.Y);
		}
		for (const TArray<int32>& Column : Columns)
		{
			for (const int32 Item : Column) Items[Item].Position.Y -= Top;
		}
	}
}

namespace JointGraphLayoutHelpers
{
	/**
	 * Move the groups of a component apart, and the items in no group away from the groups: the box of each group (its items, with half the group spacing above and below them, and a
	 * quarter of the column spacing on the sides: the groups of neighbouring columns don't touch) must not overlap
	 * the box of another group. A group that overlaps a group above it goes down, with everything at its height and below it (but the
	 * items of the group above): a band of space is put in, so no other item comes to overlap.
	 */
	void SeparateGroups(TArray<FJointLayoutItem>& Items, const TArray<int32>& Component, const FJointLayoutSettings& Settings)
	{
		const FVector2D Margin(Settings.Spacing.X / 4, Settings.GroupSpacing / 2);

		//An item in no group is a box of its own (a negative key): it keeps clear of the groups, not of the other items.
		const auto KeyOf = [&Items](const int32 Item) { return Items[Item].Group != INDEX_NONE ? Items[Item].Group : -2 - Item; };

		for (int32 Round = 0; Round < 64; ++Round)
		{
			TMap<int32, FBox2D> Bounds;
			for (const int32 Item : Component)
			{
				FBox2D& Box = Bounds.FindOrAdd(KeyOf(Item), FBox2D(ForceInit));
				Box += Items[Item].Position;
				Box += Items[Item].Position + Items[Item].Size;
			}

			int32 Upper = INDEX_NONE;
			int32 Lower = INDEX_NONE;
			float Delta = 0;

			for (const TPair<int32, FBox2D>& A : Bounds)
			{
				for (const TPair<int32, FBox2D>& B : Bounds)
				{
					if (A.Key == B.Key || (A.Key < 0 && B.Key < 0) || A.Value.Min.Y > B.Value.Min.Y || (A.Value.Min.Y == B.Value.Min.Y && A.Key > B.Key)) continue;

					//Boxes that only touch are apart.
					const FBox2D BoxA(A.Value.Min - Margin, A.Value.Max + Margin);
					const FBox2D BoxB(B.Value.Min - Margin, B.Value.Max + Margin);
					const float Overlap = BoxA.Max.Y - BoxB.Min.Y;
					if (BoxA.Max.X <= BoxB.Min.X || BoxB.Max.X <= BoxA.Min.X || Overlap <= 0.5f || BoxB.Max.Y <= BoxA.Min.Y) continue;

					Upper = A.Key;
					Lower = B.Key;
					Delta = Overlap;
					break;
				}
				if (Lower != INDEX_NONE) break;
			}

			if (Lower == INDEX_NONE || Delta <= 0) return;

			const float Top = Bounds[Lower].Min.Y;
			for (const int32 Item : Component)
			{
				if (KeyOf(Item) != Upper && Items[Item].Position.Y >= Top - 0.5f) Items[Item].Position.Y += Delta;
			}
		}
	}
}

void FJointGraphLayout::Arrange(TArray<FJointLayoutItem>& Items, const TArray<FJointLayoutEdge>& Edges, const FJointLayoutSettings& Settings, int32 Anchor)
{
	using namespace JointGraphLayoutHelpers;

	if (Items.Num() == 0) return;

	const FAdjacency Adjacency(Items.Num(), Edges);
	TArray<TArray<int32>> Components = FindComponents(Items.Num(), Adjacency);

	//The component of the anchor first; the others in item order.
	if (!Items.IsValidIndex(Anchor)) Anchor = INDEX_NONE;
	Components.StableSort([Anchor](const TArray<int32>& A, const TArray<int32>& B) { return A.Contains(Anchor) && !B.Contains(Anchor); });

	TArray<FVector2D> Original;
	for (const FJointLayoutItem& Item : Items) Original.Add(Item.Position);

	float Top = 0;
	int32 AnchorItem = Anchor;

	for (const TArray<int32>& Component : Components)
	{
		TMap<int32, TArray<int32>> ForwardIn;
		TSet<int32> Sources;
		TArray<TArray<int32>> Columns = MakeColumns(Component, Adjacency, Anchor, ForwardIn, Sources);
		OrderColumns(Columns, Adjacency);
		PlaceColumns(Items, Columns, ForwardIn, Sources, Adjacency, Settings);
		SeparateGroups(Items, Component, Settings);

		if (AnchorItem == INDEX_NONE && Columns.Num() > 0 && Columns[0].Num() > 0) AnchorItem = Columns[0][0];

		float Bottom = 0;
		for (const int32 Item : Component)
		{
			Items[Item].Position.Y += Top;
			Bottom = FMath::Max(Bottom, Items[Item].Bottom());
		}

		Top = Bottom + Settings.ComponentSpacing;
	}

	//The anchor keeps its position: the whole layout moves with it.
	const FVector2D Offset = Original[AnchorItem] - Items[AnchorItem].Position;
	for (FJointLayoutItem& Item : Items) Item.Position += Offset;
}

void FJointGraphLayout::PlaceMovable(TArray<FJointLayoutItem>& Items, const TArray<FJointLayoutEdge>& Edges, const FJointLayoutSettings& Settings)
{
	using namespace JointGraphLayoutHelpers;

	const FAdjacency Adjacency(Items.Num(), Edges);

	TArray<bool> Placed;
	for (const FJointLayoutItem& Item : Items) Placed.Add(!Item.bMovable);

	const auto MoveDownUntilFree = [&](const int32 Index)
	{
		for (bool bMoved = true; bMoved;)
		{
			bMoved = false;
			for (int32 Other = 0; Other < Items.Num(); ++Other)
			{
				const FVector2D Spacing = SpacingBetween(Items[Other], Items[Index], Settings);
				if (Other == Index || !Placed[Other] || !Overlaps(Items[Index], Items[Other], Spacing)) continue;
				Items[Index].Position.Y = Items[Other].Bottom() + Spacing.Y;
				bMoved = true;
			}
		}
	};

	for (int32 Remaining = Placed.FilterByPredicate([](const bool bPlaced) { return !bPlaced; }).Num(); Remaining > 0; --Remaining)
	{
		//Next: the first item that a placed item links to, else the first item left.
		int32 Next = INDEX_NONE;
		int32 Anchor = INDEX_NONE;

		for (int32 Index = 0; Index < Items.Num() && Next == INDEX_NONE; ++Index)
		{
			if (Placed[Index]) continue;
			for (const int32 From : Adjacency.In[Index])
			{
				if (!Placed[From]) continue;
				Next = Index;
				Anchor = From;
				break;
			}
		}

		if (Next == INDEX_NONE)
		{
			Next = Placed.IndexOfByKey(false);

			float Right = -TNumericLimits<float>::Max();
			float Top = TNumericLimits<float>::Max();
			for (int32 Index = 0; Index < Items.Num(); ++Index)
			{
				if (!Placed[Index]) continue;
				Right = FMath::Max(Right, Items[Index].Right());
				Top = FMath::Min(Top, Items[Index].Position.Y);
			}

			Items[Next].Position = Right > -TNumericLimits<float>::Max() ? FVector2D(Right + Settings.Spacing.X, Top) : FVector2D::ZeroVector;
		}
		else
		{
			Items[Next].Position = FVector2D(Items[Anchor].Right() + Settings.Spacing.X, Items[Anchor].Position.Y);
		}

		MoveDownUntilFree(Next);
		Placed[Next] = true;
	}
}

FVector2D FJointGraphLayout::SpacingBetween(const FJointLayoutItem& A, const FJointLayoutItem& B, const FJointLayoutSettings& Settings)
{
	const bool bApart = A.Group != B.Group && (A.Group != INDEX_NONE || B.Group != INDEX_NONE);
	return FVector2D(Settings.Spacing.X, bApart ? FMath::Max(Settings.Spacing.Y, Settings.GroupSpacing) : Settings.Spacing.Y);
}

float FJointGraphLayout::LinkRow(const FJointLayoutItem& Item)
{
	return FMath::Min(Item.Size.Y * 0.5f, 40.f);
}

bool FJointGraphLayout::Overlaps(const FJointLayoutItem& A, const FJointLayoutItem& B, const FVector2D& Gap)
{
	return A.Position.X < B.Right() + Gap.X && B.Position.X < A.Right() + Gap.X
		&& A.Position.Y < B.Bottom() + Gap.Y && B.Position.Y < A.Bottom() + Gap.Y;
}

namespace JointGraphLayoutRouteHelpers
{
	/** Whether the segment crosses the box (Liang-Barsky clipping). */
	bool SegmentCrossesBox(const FVector2D& A, const FVector2D& B, const FBox2D& Box)
	{
		const FVector2D Delta = B - A;
		double Enter = 0;
		double Exit = 1;

		const auto Clip = [&Enter, &Exit](const double P, const double Q)
		{
			if (FMath::IsNearlyZero(P)) return Q >= 0;
			const double R = Q / P;
			if (P < 0)
			{
				if (R > Exit) return false;
				Enter = FMath::Max(Enter, R);
			}
			else
			{
				if (R < Enter) return false;
				Exit = FMath::Min(Exit, R);
			}
			return true;
		};

		return Clip(-Delta.X, A.X - Box.Min.X) && Clip(Delta.X, Box.Max.X - A.X)
			&& Clip(-Delta.Y, A.Y - Box.Min.Y) && Clip(Delta.Y, Box.Max.Y - A.Y) && Enter <= Exit;
	}
}

TArray<FVector2D> FJointGraphLayout::RouteLink(const TArray<FJointLayoutItem>& Items, const int32 From, const int32 To, const FVector2D& Start, const FVector2D& End,
	const FJointLayoutSettings& Settings)
{
	using namespace JointGraphLayoutRouteHelpers;

	//How far the link goes out of and into its items, and how far it passes from the items in its way.
	const double Out = Settings.Spacing.X / 3;
	const double Clearance = Settings.Spacing.Y / 2;
	const FVector2D Gap(4, 4);

	const auto BoxOf = [&Items](const int32 Index, const FVector2D& Inflate)
	{
		return FBox2D(Items[Index].Position - Inflate, Items[Index].Position + Items[Index].Size + Inflate);
	};

	const bool bForward = End.X >= Start.X + 2 * Out;

	if (bForward)
	{
		bool bCrosses = false;
		for (int32 Index = 0; Index < Items.Num() && !bCrosses; ++Index)
		{
			if (Index != From && Index != To) bCrosses = SegmentCrossesBox(Start, End, BoxOf(Index, Gap));
		}
		if (!bCrosses) return {};
	}

	const double OutX = Start.X + Out;
	const double InX = End.X - Out;
	const double Left = FMath::Min(OutX, InX);
	const double Right = FMath::Max(OutX, InX);

	//Every item the line between the two points passes over or under, and the two items of the link.
	double Top = FMath::Min(Start.Y, End.Y);
	double Bottom = FMath::Max(Start.Y, End.Y);
	for (int32 Index = 0; Index < Items.Num(); ++Index)
	{
		const FJointLayoutItem& Item = Items[Index];
		const bool bInSpan = Item.Right() >= Left && Item.Position.X <= Right;
		if (!bInSpan && Index != From && Index != To) continue;

		Top = FMath::Min(Top, Item.Position.Y);
		Bottom = FMath::Max(Bottom, Item.Bottom());
	}

	const double Above = Top - Clearance;
	const double Below = Bottom + Clearance;
	const auto Distance = [&Start, &End](const double Y) { return FMath::Abs(Y - Start.Y) + FMath::Abs(Y - End.Y); };
	const double Y = Distance(Above) <= Distance(Below) ? Above : Below;

	return {FVector2D(OutX, Y), FVector2D(InX, Y)};
}
