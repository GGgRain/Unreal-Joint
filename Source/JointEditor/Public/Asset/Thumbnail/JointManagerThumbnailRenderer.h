//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "ThumbnailRendering/ThumbnailRenderer.h"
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
	virtual EThumbnailRenderFrequency GetThumbnailRenderFrequency(UObject* Object) const override;
};
