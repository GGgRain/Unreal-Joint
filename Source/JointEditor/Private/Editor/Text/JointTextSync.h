//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UJointManager;
struct FAssetData;

/**
 * Links between Joint managers and their Joint text documents, and the record of what was last synced.
 *
 * - The link is stored in the manager's root graph (UJointEdGraph::TextSource) as a path relative to the project directory,
 *   and exposed as the asset registry tag "JointTextSource", so the linked managers can be listed without loading them.
 * - The sync record (<Project>/Saved/JointText/SyncState.json) keeps the hash of the document last synchronized with a saved manager.
 *   Unsaved changes are tracked only for the current editor session to suppress duplicate watcher events.
 */
class FJointTextSync
{
public:

	static const FName AssetRegistryTag;

	/**
	 * Absolute path of the linked document. Empty when the manager is not linked.
	 */
	static FString GetLinkedFile(const UJointManager* Manager);

	/**
	 * Absolute path of the linked document from the asset registry tag, without loading the asset. Empty when not linked.
	 */
	static FString GetLinkedFile(const FAssetData& AssetData);

	/**
	 * Link the manager to a document, or unlink it with an empty path. Marks the manager dirty; it is not saved.
	 * @return false with OutError when the path is outside the project directory or the manager has no root graph.
	 */
	static bool SetLink(UJointManager* Manager, const FString& FilePath, FString& OutError);

	/** Register and unregister the JointTextSource asset registry tag provider. */
	static FDelegateHandle RegisterAssetRegistryTags();
	static void UnregisterAssetRegistryTags(FDelegateHandle Handle);

public:

	/**
	 * Hash of a document text. Line ends are normalized, so a checkout that converts them doesn't look like a change.
	 */
	static FString HashText(const FString& Text);

	/**
	 * The document's synchronized hash. File watchers can include the unsaved manager's hash.
	 */
	static FString GetRecordedHash(const FString& FilePath, bool bIncludeUnsaved = false);

	/**
	 * Record the text only when it is the manager's linked document. Persist the hash when the manager has been saved.
	 */
	static void RecordSyncedIfLinked(UJointManager* Manager, const FString& FilePath, const FString& Text);

	/** Whether the document and graph both match the most recent in-memory sync. */
	static bool MatchesPendingSync(UJointManager* Manager, const FString& FilePath, const FString& Text);

	/**
	 * Persist a pending link hash after the commandlet has saved its manager, if the file and graph still match.
	 */
	static void RecordSavedLink(UJointManager* Manager);

	/**
	 * Remove the record of the document (ex, when it is unlinked).
	 */
	static void ForgetSynced(const FString& FilePath);

	/**
	 * Absolute, normalized path used as the key of the sync record and the links.
	 */
	static FString NormalizePath(const FString& FilePath);
};
