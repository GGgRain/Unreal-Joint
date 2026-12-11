//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Thumbnail/JointManagerThumbnailRenderer.h"

#include "CanvasItem.h"
#include "CanvasTypes.h"
#include "Editor.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Misc/ObjectThumbnail.h"
#include "ObjectTools.h"
#include "UObject/StrongObjectPtr.h"
#include "EdGraphNode_Comment.h"
#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointManager.h"
#include "Asset/Thumbnail/JointManagerThumbnail.h"
#include "Editor/Layout/JointGraphArranger.h"

namespace JointManagerThumbnailRendererHelpers
{
	const FLinearColor BackgroundColor(0.010f, 0.010f, 0.014f);
	const FLinearColor LinkColor(0.62f, 0.64f, 0.72f, 0.85f);
	const FLinearColor OutlineColor(1.f, 1.f, 1.f, 0.16f);
	const FLinearColor EntryOutlineColor(0.35f, 0.75f, 1.f, 1.f);
	const FLinearColor FallbackAccentColor(0.32f, 0.36f, 0.52f);

	/** The part of the thumbnail around the diagram, and the most fragment rows drawn in a node. */
	constexpr float Margin = 0.06f;
	constexpr int32 MaxFragmentRows = 12;
	constexpr int32 LinkSegments = 16;

	struct FDiagramNode
	{
		FVector2D Position;
		FVector2D Size;
		FLinearColor Body;
		FLinearColor Accent;
		TArray<FLinearColor> Fragments;
		/** The fragments are side by side (else one under the other), as the node's fragment box. */
		bool bFragmentsInRow = false;
		bool bEntry = false;
	};

	struct FDiagramComment
	{
		FVector2D Position;
		FVector2D Size;
		FLinearColor Color;
	};

	/** The root graph as boxes and links, in graph units. */
	struct FDiagram
	{
		TArray<FDiagramNode> Nodes;
		TArray<FDiagramComment> Comments;
		TArray<TPair<int32, int32>> Links;
		FBox2D Bounds = FBox2D(ForceInit);
	};

	/** A color that shows on the dark background (node colors default to near black). */
	FLinearColor Visible(const FLinearColor& Color, const FLinearColor& Fallback)
	{
		return Color.GetLuminance() < 0.05f ? Fallback : Color;
	}

	void CollectFragments(UJointEdGraphNode* Node, TArray<FLinearColor>& OutColors)
	{
		for (UJointEdGraphNode* SubNode : Node->SubNodes)
		{
			if (!SubNode || OutColors.Num() >= MaxFragmentRows) continue;
			OutColors.Add(Visible(SubNode->GetNodeTitleColor(), FallbackAccentColor * 0.8f));
			CollectFragments(SubNode, OutColors);
		}
	}

	UEdGraphNode* GetTopNode(UEdGraphNode* Node)
	{
		UJointEdGraphNode* JointNode = Cast<UJointEdGraphNode>(Node);
		UJointEdGraphNode* Parentmost = JointNode ? JointNode->GetParentmostNode() : nullptr;
		return Parentmost ? Parentmost : Node;
	}

	void CollectLinks(UEdGraphNode* Node, const int32 From, const TMap<UEdGraphNode*, int32>& IndexOf, TArray<TPair<int32, int32>>& OutLinks)
	{
		for (const UEdGraphPin* Pin : Node->Pins)
		{
			if (!Pin || Pin->Direction != EGPD_Output) continue;

			for (const UEdGraphPin* Linked : Pin->LinkedTo)
			{
				const int32* To = Linked ? IndexOf.Find(GetTopNode(Linked->GetOwningNodeUnchecked())) : nullptr;
				if (To && *To != From) OutLinks.AddUnique(TPair<int32, int32>(From, *To));
			}
		}

		if (const UJointEdGraphNode* JointNode = Cast<UJointEdGraphNode>(Node))
		{
			for (UJointEdGraphNode* SubNode : JointNode->SubNodes)
			{
				if (SubNode) CollectLinks(SubNode, From, IndexOf, OutLinks);
			}
		}
	}

	FDiagram MakeDiagram(UJointEdGraph* Graph)
	{
		FDiagram Diagram;
		TMap<UEdGraphNode*, int32> IndexOf;
		const UEdGraphNode* Entry = Graph->FindEntryNode();

		for (UEdGraphNode* Node : Graph->Nodes)
		{
			if (!Node) continue;

			const FVector2D Position(Node->NodePosX, Node->NodePosY);

			if (const UEdGraphNode_Comment* Comment = Cast<UEdGraphNode_Comment>(Node))
			{
				Diagram.Comments.Add({Position, FVector2D(Comment->NodeWidth, Comment->NodeHeight), Comment->CommentColor});
				continue;
			}

			FDiagramNode& Box = Diagram.Nodes.AddDefaulted_GetRef();
			Box.Position = Position;
			Box.Size = FJointGraphArranger::GetNodeSize(Node);
			Box.bEntry = Node == Entry;

			if (UJointEdGraphNode* JointNode = Cast<UJointEdGraphNode>(Node))
			{
				Box.Body = JointNode->GetNodeBodyTintColor();
				Box.Accent = Visible(JointNode->GetNodeTitleColor(), FallbackAccentColor);
				Box.bFragmentsInRow = JointNode->GetSubNodeBoxOrientation() == Orient_Horizontal;
				CollectFragments(JointNode, Box.Fragments);
			}
			else
			{
				Box.Body = FLinearColor(0.08f, 0.08f, 0.09f);
				Box.Accent = FallbackAccentColor;
			}

			IndexOf.Add(Node, Diagram.Nodes.Num() - 1);
			Diagram.Bounds += Box.Position;
			Diagram.Bounds += Box.Position + Box.Size;
		}

		for (const TPair<UEdGraphNode*, int32>& Pair : IndexOf) CollectLinks(Pair.Key, Pair.Value, IndexOf, Diagram.Links);

		return Diagram;
	}

	void DrawRect(FCanvas* Canvas, const FVector2D& Position, const FVector2D& Size, const FLinearColor& Color)
	{
		if (Size.X <= 0 || Size.Y <= 0) return;

		FCanvasTileItem Tile(Position, GWhiteTexture, Size, Color);
		Tile.BlendMode = Color.A < 1.f ? SE_BLEND_Translucent : SE_BLEND_Opaque;
		Canvas->DrawItem(Tile);
	}

	void DrawOutline(FCanvas* Canvas, const FVector2D& Position, const FVector2D& Size, const FLinearColor& Color, const float Thickness)
	{
		FCanvasBoxItem Box(Position, Size);
		Box.SetColor(Color);
		Box.LineThickness = Thickness;
		Box.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Box);
	}

	/** A link as a curve from the right side of the source to the left side of the target, like the graph editor draws it. */
	void DrawLink(FCanvas* Canvas, const FVector2D& Start, const FVector2D& End, const float Scale)
	{
		const float Tangent = FMath::Max(FMath::Abs(End.X - Start.X) * 0.5f, 60.f * Scale);
		const FVector2D P1 = Start + FVector2D(Tangent, 0);
		const FVector2D P2 = End - FVector2D(Tangent, 0);
		const float Thickness = FMath::Clamp(3.f * Scale, 1.f, 3.f);

		FVector2D Previous = Start;
		for (int32 Segment = 1; Segment <= LinkSegments; ++Segment)
		{
			const float T = static_cast<float>(Segment) / LinkSegments;
			const float U = 1.f - T;
			const FVector2D Point = U * U * U * Start + 3 * U * U * T * P1 + 3 * U * T * T * P2 + T * T * T * End;

			FCanvasLineItem Line(Previous, Point);
			Line.SetColor(LinkColor);
			Line.LineThickness = Thickness;
			Line.BlendMode = SE_BLEND_Translucent;
			Canvas->DrawItem(Line);

			Previous = Point;
		}
	}
}

bool UJointManagerThumbnailRenderer::CanVisualizeAsset(UObject* Object)
{
	const UJointManager* Manager = Cast<UJointManager>(Object);
	const UJointEdGraph* Graph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;

	return Graph && Graph->Nodes.Num() > 0;
}

void UJointManagerThumbnailRenderer::GetThumbnailSize(UObject* Object, const float Zoom, uint32& OutWidth, uint32& OutHeight) const
{
	OutWidth = OutHeight = FMath::TruncToInt(512 * Zoom);
}

#if JOINT_WITH_THUMBNAIL_RENDER_FREQUENCY

EThumbnailRenderFrequency UJointManagerThumbnailRenderer::GetThumbnailRenderFrequency(UObject* Object) const
{
	//A capture makes a widget for every node: drawn when the asset is saved, not on every change of the graph. The diagram is cheap:
	//redrawn when the asset changes. Neither changes over time.
	return FJointManagerThumbnail::ShouldCapture(Cast<UJointManager>(Object)) ? EThumbnailRenderFrequency::OnAssetSave : EThumbnailRenderFrequency::OnPropertyChange;
}

#else

namespace JointManagerThumbnailRendererHelpers
{
	/**
	 * Before 5.1, OnAssetSave by hand: a thumbnail to save is drawn into the editor's scratch target (ThumbnailTools::RenderThumbnail with
	 * no target); the content browser draws into its own. For the content browser, the thumbnail of the last save is drawn as it is.
	 */
	bool IsDrawingForSave(FRenderTarget* Target, const uint32 Width, const uint32 Height)
	{
		UTextureRenderTarget2D* Scratch = GEditor ? GEditor->GetScratchRenderTarget(FMath::Max(Width, Height)) : nullptr;
		return Scratch && Target == Scratch->GameThread_GetRenderTargetResource();
	}

	/** The thumbnail of the last save as a texture: made again when the thumbnail changes. */
	UTexture2D* GetSavedThumbnailTexture(UJointManager* Manager)
	{
		static TMap<TWeakObjectPtr<UJointManager>, TPair<uint32, TStrongObjectPtr<UTexture2D>>> Textures;

		FObjectThumbnail* Thumbnail = ThumbnailTools::GetThumbnailForObject(Manager);
		if (!Thumbnail)
		{
			const FString FullName = Manager->GetFullName();
			FThumbnailMap Loaded;
			if (ThumbnailTools::ConditionallyLoadThumbnailsForObjects({FName(*FullName)}, Loaded))
			{
				if (FObjectThumbnail* Saved = Loaded.Find(FName(*FullName))) Thumbnail = ThumbnailTools::CacheThumbnail(FullName, Saved, Manager->GetPackage());
			}
		}
		if (!Thumbnail || Thumbnail->IsEmpty()) return nullptr;

		const TArray<uint8>& Pixels = Thumbnail->GetUncompressedImageData();
		const int32 Width = Thumbnail->GetImageWidth();
		const int32 Height = Thumbnail->GetImageHeight();
		if (Width < 1 || Height < 1 || Pixels.Num() != Width * Height * 4) return nullptr;

		const uint32 Crc = FCrc::MemCrc32(Pixels.GetData(), Pixels.Num());
		TPair<uint32, TStrongObjectPtr<UTexture2D>>& Entry = Textures.FindOrAdd(Manager);
		if (Entry.Value.IsValid() && Entry.Key == Crc) return Entry.Value.Get();

		UTexture2D* Texture = UTexture2D::CreateTransient(Width, Height, PF_B8G8R8A8);
		if (!Texture) return nullptr;
		void* Data = Texture->GetPlatformData()->Mips[0].BulkData.Lock(LOCK_READ_WRITE);
		FMemory::Memcpy(Data, Pixels.GetData(), Pixels.Num());
		Texture->GetPlatformData()->Mips[0].BulkData.Unlock();
		Texture->SRGB = true;
		Texture->UpdateResource();

		Entry = TPair<uint32, TStrongObjectPtr<UTexture2D>>(Crc, TStrongObjectPtr<UTexture2D>(Texture));
		return Texture;
	}
}

#endif

void UJointManagerThumbnailRenderer::Draw(UObject* Object, const int32 X, const int32 Y, const uint32 Width, const uint32 Height, FRenderTarget* Viewport, FCanvas* Canvas, bool bAdditionalViewFamily)
{
	using namespace JointManagerThumbnailRendererHelpers;

	const UJointManager* Manager = Cast<UJointManager>(Object);
	UJointEdGraph* Graph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
	if (!Graph || !Canvas) return;

	DrawRect(Canvas, FVector2D(X, Y), FVector2D(Width, Height), BackgroundColor);

#if !JOINT_WITH_THUMBNAIL_RENDER_FREQUENCY
	if (FJointManagerThumbnail::ShouldCapture(Manager) && !IsDrawingForSave(Viewport, Width, Height))
	{
		if (UTexture2D* Saved = GetSavedThumbnailTexture(const_cast<UJointManager*>(Manager)))
		{
			FCanvasTileItem Tile(FVector2D(X, Y), Saved->GetResource(), FVector2D(Width, Height), FLinearColor::White);
			Tile.BlendMode = SE_BLEND_Opaque;
			Canvas->DrawItem(Tile);
			return;
		}
	}
#endif

	if (FJointManagerThumbnail::ShouldCapture(Manager) && FJointManagerThumbnail::DrawCapture(Manager, Canvas, X, Y, Width, Height)) return;

	const FDiagram Diagram = MakeDiagram(Graph);
	if (!Diagram.Bounds.bIsValid) return;

	//Fit the nodes in the thumbnail, centered.
	const FVector2D Area(Width * (1.f - 2 * Margin), Height * (1.f - 2 * Margin));
	const FVector2D Extent = FVector2D::Max(Diagram.Bounds.GetSize(), FVector2D(1, 1));
	const float Scale = FMath::Min(Area.X / Extent.X, Area.Y / Extent.Y);
	const FVector2D Origin = FVector2D(X, Y) + FVector2D(Width, Height) * 0.5f - Diagram.Bounds.GetCenter() * Scale;

	const auto ToCanvas = [&Origin, Scale](const FVector2D& Point) { return Origin + Point * Scale; };

	for (const FDiagramComment& Comment : Diagram.Comments)
	{
		FLinearColor Color = Comment.Color;
		Color.A = 0.12f;
		DrawRect(Canvas, ToCanvas(Comment.Position), Comment.Size * Scale, Color);
	}

	for (const TPair<int32, int32>& Link : Diagram.Links)
	{
		const FDiagramNode& From = Diagram.Nodes[Link.Key];
		const FDiagramNode& To = Diagram.Nodes[Link.Value];
		DrawLink(Canvas,
			ToCanvas(From.Position + FVector2D(From.Size.X, From.Size.Y * 0.5f)),
			ToCanvas(To.Position + FVector2D(0, To.Size.Y * 0.5f)),
			Scale);
	}

	for (const FDiagramNode& Node : Diagram.Nodes)
	{
		const FVector2D Position = ToCanvas(Node.Position);
		const FVector2D Size = Node.Size * Scale;

		DrawRect(Canvas, Position, Size, Node.Body);

		//A band of the node's color on top, then a row per fragment.
		const float Band = FMath::Clamp(Size.Y * 0.2f, 1.f, 12.f);
		DrawRect(Canvas, Position, FVector2D(Size.X, Band), Node.Accent);

		if (Node.Fragments.Num() > 0)
		{
			//The fragments in the body below the band: side by side or one under the other, as the node shows them.
			const float Padding = FMath::Clamp(FMath::Min(Size.X, Size.Y) * 0.08f, 1.f, 6.f);
			const FVector2D FragmentArea(Size.X - Padding * 2, Size.Y - Band - Padding * 2);
			const int32 Count = Node.Fragments.Num();
			const float Gap = 1.f;

			const FVector2D Cell = Node.bFragmentsInRow
				? FVector2D((FragmentArea.X - Gap * (Count - 1)) / Count, FMath::Min(FragmentArea.Y, 10.f))
				: FVector2D(FragmentArea.X, FMath::Min((FragmentArea.Y - Gap * (Count - 1)) / Count, 10.f));

			if (Cell.X >= 1.f && Cell.Y >= 1.f)
			{
				FVector2D CellPosition = Position + FVector2D(Padding, Band + Padding);
				for (const FLinearColor& Color : Node.Fragments)
				{
					DrawRect(Canvas, CellPosition, Cell, Color);
					(Node.bFragmentsInRow ? CellPosition.X : CellPosition.Y) += (Node.bFragmentsInRow ? Cell.X : Cell.Y) + Gap;
				}
			}
		}

		DrawOutline(Canvas, Position, Size, Node.bEntry ? EntryOutlineColor : OutlineColor, Node.bEntry ? 2.f : 1.f);
	}
}
