//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "ThumbnailRendering/ThumbnailRenderer.h"
#include "Misc/EngineVersionComparison.h"

/** UThumbnailRenderer::GetThumbnailRenderFrequency, from 5.1. Before, the renderer gives the same behavior by other means. */
#define JOINT_WITH_THUMBNAIL_RENDER_FREQUENCY !UE_VERSION_OLDER_THAN(5, 1, 0)
#include "JointManagerThumbnailRenderer.generated.h"

/**
 * The thumbnail of a Joint manager (FJointManagerThumbnail): a capture of its root graph as the graph editor shows it, drawn into the
 * thumbnail when the package is saved, or, where that isn't drawn, a diagram of the graph drawn on the canvas from the nodes'
 * positions, sizes, colors and links. The editor saves it into the package; FJointManagerThumbnail marks it dirty after a change.
 */
UCLASS()
class JOINTEDITOR_API UJointManagerThumbnailRenderer : public UThumbnailRenderer
{
	GENERATED_BODY()

public:

	virtual bool CanVisualizeAsset(UObject* Object) override;
	virtual void GetThumbnailSize(UObject* Object, float Zoom, uint32& OutWidth, uint32& OutHeight) const override;
	virtual void Draw(UObject* Object, int32 X, int32 Y, uint32 Width, uint32 Height, FRenderTarget* Viewport, FCanvas* Canvas, bool bAdditionalViewFamily) override;
#if JOINT_WITH_THUMBNAIL_RENDER_FREQUENCY
	virtual EThumbnailRenderFrequency GetThumbnailRenderFrequency(UObject* Object) const override;
#else
	/** Before 5.1: drawn again when the asset changes, as OnPropertyChange; a capture is drawn as OnAssetSave (see Draw). */
	virtual bool AllowsRealtimeThumbnails(UObject* Object) const override { return false; }
#endif
};
