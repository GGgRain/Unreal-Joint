//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class FCanvas;
class UJointManager;

/**
 * The thumbnails of Joint managers, drawn by UJointManagerThumbnailRenderer.
 *
 * - Where widgets can be drawn (the editor, not a commandlet), the thumbnail is a capture of the root graph as the graph editor
 *   shows it: its node widgets, framed on the nodes (UJointEditorSettings::bCaptureGraphForThumbnail). A capture makes a widget
 *   for every node, so it is drawn when the package is saved, not while the graph is edited.
 * - Otherwise (the setting off, more nodes than UJointEditorSettings::ThumbnailCaptureMaxNodes, a commandlet) it is a diagram of
 *   the graph, drawn on the canvas.
 * - Either way the saved thumbnail is marked dirty when the package becomes dirty, so the next save draws it again.
 */
class JOINTEDITOR_API FJointManagerThumbnail
{
public:

	/** Register the renderer and the dirty tracking. Called by the Joint editor module. */
	static void Register();
	static void Unregister();

	/** Whether the thumbnail of the Joint manager is a capture of its graph here (else a diagram). */
	static bool ShouldCapture(const UJointManager* Manager);

	/**
	 * Draw the root graph with its node widgets into the canvas' render target, in the given rectangle, framed on the nodes.
	 * Synchronous: the node widgets are made, measured and drawn in this call. Flushes the canvas first.
	 * @return False when nothing was drawn (ex, an empty graph): draw something else.
	 */
	static bool DrawCapture(const UJointManager* Manager, FCanvas* Canvas, int32 X, int32 Y, uint32 Width, uint32 Height);

	/** Draw the thumbnail again now (ex, one saved by an older Joint), and mark the package dirty to save it. */
	static void Refresh(UJointManager* Manager);

	/** Mark the saved thumbnail dirty, so the next save draws it again. */
	static void Invalidate(UJointManager* Manager);
};
