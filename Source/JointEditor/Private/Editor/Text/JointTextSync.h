//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Editor/Script/JointFileFormat.h"

class UJointManager;
struct FAssetData;
struct FSoftObjectPath;

/** A sync was recorded for a linked file: (owner, file). The editor sync updates the dependencies it watches. */
DECLARE_MULTICAST_DELEGATE_TwoParams(FOnJointSyncRecorded, const FSoftObjectPath&, const FString&);

/**
 * A file read for a Joint manager (FJointTextSync::ReadFile).
 */
struct FJointFileRead
{
	/** The file as it is on disk, for the sync record. */
	FString FileText;

	/** The joint-text document. */
	FString Document;

	/** The format class that read the file. */
	UClass* Format = nullptr;

	/** Where the nodes are written in the file, keyed by node id, when the format reported it. */
	TMap<FString, FJointSourceLocation> SourceMap;

	/** Other files the document was made from: absolute, normalized, without the file itself. */
	TArray<FString> Dependencies;
};

/** What a Joint manager was synced with: the hash of its file, and of each file it was read with (stored paths). */
struct FJointSyncRecord
{
	FString Hash;
	TMap<FString, FString> Dependencies;

	bool IsSet() const { return !Hash.IsEmpty(); }
	bool operator==(const FJointSyncRecord& Other) const { return Hash == Other.Hash && Dependencies.OrderIndependentCompareEqual(Other.Dependencies); }
	bool operator!=(const FJointSyncRecord& Other) const { return !(*this == Other); }
};

/**
 * Links between Joint managers and their files, and the record of what was last synced.
 *
 * - The link is stored in the manager's root graph (UJointEdGraph::FileLink): a path relative to the project directory and the exact format class and version.
 *   It is exposed as the asset registry tag "JointFileLink" (file|format), so the linked managers can be listed without loading them.
 * - A linked file is always read and written by the format of its link. A file that is not linked is read by the only format of its extension (FindUnlinkedFormat).
 * - The sync record is on the link (FJointFileLink::SyncedHash, SyncedDependencies): the hash of the file the saved asset holds, and of every dependency
 *   the format reported when it read the file. It is written only when the asset is saved and holds what its file holds (StoreSyncRecord, before every save),
 *   so it travels with the asset through source control. The tag "JointFileSync" exposes it without loading the asset.
 * - A sync of this session that is not saved yet (apply, export, an in-sync status) is kept in memory, keyed by the manager.
 * - <Project>/Saved/JointText/SyncState.json mirrors the records of the saved assets for tools outside the engine. The engine never reads it.
 */
class FJointTextSync
{
public:

	static const FName AssetRegistryTag;

	/** The asset registry tag of the sync record: hash|dependency=hash|... Absent when the asset has no record. */
	static const FName SyncRecordTag;

	/** The link of the manager, with the file relative to the project. Empty when the manager is not linked. */
	static FJointFileLink GetLink(const UJointManager* Manager);

	/** The link from the asset registry tags, without loading the asset. Only File and Format are known there. */
	static FJointFileLink GetLink(const FAssetData& AssetData);

	/**
	 * Absolute path of the linked document. Empty when the manager is not linked.
	 */
	static FString GetLinkedFile(const UJointManager* Manager);

	/**
	 * Absolute path of the linked document from the asset registry tag, without loading the asset. Empty when not linked.
	 */
	static FString GetLinkedFile(const FAssetData& AssetData);

	/** Whether the file is the linked file of the manager. */
	static bool IsLinkedFile(const UJointManager* Manager, const FString& FilePath);

	/** The default document of a package: <Project>/JointScripts/<package path>.joint.json */
	static FString GetDefaultFile(const FString& PackageName);

	/**
	 * Link the manager to a file, or unlink it with an empty path. Marks the manager dirty; it is not saved.
	 * The format is the given one, else the only format whose extensions match the file. The link stores the format class and its version.
	 * Relinking the same file without a format keeps the link's format and mode.
	 * @param FormatOptions The options of the format (FJointFileLink::FormatOptions). Null: keep them when the format doesn't change.
	 * @return false with OutError when the path is outside the project directory, no format or several formats match, the file is linked to another manager,
	 * an option is invalid, or the manager has no root graph. Nothing is changed then.
	 */
	static bool SetLink(UJointManager* Manager, const FString& FilePath, FString& OutError, UClass* Format = nullptr, const TMap<FName, FString>* FormatOptions = nullptr);

	/** The package of another Joint manager linked to the file (a loaded one, else from the asset registry), or empty. */
	static FString FindOtherLinkedManager(const UJointManager* Manager, const FString& FilePath);

	/** The format class that reads the file of the link, or null when the class doesn't exist (ex, its plugin was removed). */
	static UClass* GetFormatClass(const FJointFileLink& Link);

	/**
	 * Whether the file is the linked document of the manager and must not be written:
	 * the link is read only, its format can't update files, or its format class is missing.
	 */
	static bool IsReadOnlyDocument(const UJointManager* Manager, const FString& FilePath);

	/**
	 * Whether the file can be written from the manager: a file that is not linked to it, or its linked file when the link allows it.
	 * A CreateOnly format writes its linked file only when it doesn't exist yet.
	 */
	static bool CanWriteFile(const UJointManager* Manager, const FString& FilePath, FString& OutReason);

	/**
	 * The format of a file that is not linked: joint-text for a .json file, else the only format whose extensions match the file.
	 * @return null with OutError when no format or several formats match.
	 */
	static UClass* FindUnlinkedFormat(const FString& FilePath, FString& OutError);

	/**
	 * Read a file for the manager. The linked file of the manager is read by the link's format with the link's options;
	 * another file by UnlinkedFormat when it is given, else by its format (FindUnlinkedFormat).
	 * @param bAcceptFormatChange Read with the current version of the link's format even when it is not compatible with the recorded one.
	 * @return The result. Fails without reading when the link's format class is missing (Environment), its version is not compatible (FormatChanged),
	 * or its options are invalid (InvalidInput).
	 */
	static FJointScriptResult ReadFile(const UJointManager* Manager, const FString& FilePath, FJointFileRead& Out, bool bAcceptFormatChange = false, UClass* UnlinkedFormat = nullptr);

	/**
	 * Write a joint-text document to a file for the manager. The linked file of the manager is written by the link's format with the link's options;
	 * another file by UnlinkedFormat, else as a joint-text document. Call CanWriteFile first.
	 * @param OutFileText The file as written, for the sync record.
	 */
	static FJointScriptResult WriteFile(const UJointManager* Manager, const FString& FilePath, const FString& Document, FString& OutFileText, UClass* UnlinkedFormat = nullptr);

	/** The origin the records of the nodes applied from a file name: the file as a link stores it, the format and its version. */
	static FJointNodeOrigin MakeNodeOrigin(const UJointManager* Manager, const FString& FilePath, UClass* Format);

	/**
	 * The record of a node, by its editor node guid or its node instance guid, with its position in its file.
	 * The position comes from the last read of the file in this session (ReadFile); with bReadIfChanged, the file is read again
	 * through its format when it changed since. Positions are never stored on the asset.
	 */
	static FJointNodeRecordInfo GetNodeRecord(const UJointManager* Manager, const FGuid& NodeGuid, bool bReadIfChanged);

	/**
	 * After the linked file was applied, record the version of the format that read it. Marks the manager dirty when the version changed.
	 */
	static void RecordFormatVersion(UJointManager* Manager);

	/**
	 * Make the link of the manager read only or writable. Marks the manager dirty; it is not saved.
	 * @return false with OutError when the manager is not linked.
	 */
	static bool SetLinkReadOnly(UJointManager* Manager, bool bReadOnly, FString& OutError);

	/** Register and unregister the JointFileLink and JointFileSync asset registry tag provider. */
	static FDelegateHandle RegisterAssetRegistryTags();
	static void UnregisterAssetRegistryTags(FDelegateHandle Handle);

	/** Register and unregister the hook that writes the sync record of a Joint manager before its package is saved (StoreSyncRecord). */
	static FDelegateHandle RegisterSaveHook();
	static void UnregisterSaveHook(FDelegateHandle Handle);

	/** The sync record saved with the asset, from its tag, without loading it. */
	static FJointSyncRecord GetSyncRecord(const FAssetData& AssetData);

	/** The sync record on the link of the manager (the one it was saved with, or will be). */
	static FJointSyncRecord GetSyncRecord(const UJointManager* Manager);

	/**
	 * Whether the linked file of the asset and its recorded dependencies are what the asset was saved in sync with, from the tags: nothing is loaded.
	 * False when the asset has no record, its file can't be resolved, or a hash differs.
	 */
	static bool IsRecordedInSync(const FAssetData& AssetData);

	/**
	 * Before the manager is saved: write the sync of this session onto its link when the manager and its linked file still match it, else clear the record
	 * (the saved asset may differ from its file). Doesn't mark the package dirty: it is being saved. Called by the save hook.
	 */
	static void StoreSyncRecord(UJointManager* Manager);

	/** Whether the link already records the sync of this session, so a save would store nothing new. True when there is no sync to store. */
	static bool IsSyncRecordStored(const UJointManager* Manager);

public:

	/**
	 * Hash of a document text. Line ends are normalized, so a checkout that converts them doesn't look like a change.
	 */
	static FString HashText(const FString& Text);

	/**
	 * The hash the file was last synced with for this manager: the sync of this session with bIncludeUnsaved, else the record the asset was saved with
	 * (on its link when it is loaded, else from its tag).
	 */
	static FString GetRecordedHash(const FSoftObjectPath& Owner, const FString& FilePath, bool bIncludeUnsaved = false);

	/**
	 * Record the text as the sync of this session, only when it is the manager's linked document. A manager without unsaved changes
	 * is also written to the mirror. The asset's own record is written when it is saved (StoreSyncRecord).
	 * @param Dependencies The dependencies the format reported when it read the file: they are hashed now.
	 * Null keeps the dependencies of the previous record (ex, after a write, which reads no dependency).
	 */
	static void RecordSyncedIfLinked(UJointManager* Manager, const FString& FilePath, const FString& Text, const TArray<FString>* Dependencies = nullptr);

	/** The dependencies recorded with the last sync of the file, absolute. */
	static TArray<FString> GetRecordedDependencies(const FSoftObjectPath& Owner, const FString& FilePath, bool bIncludeUnsaved = false);

	/** The recorded dependencies whose content changed since the last sync of the file (or that were removed), absolute. */
	static TArray<FString> GetChangedDependencies(const FSoftObjectPath& Owner, const FString& FilePath, bool bIncludeUnsaved = false);

	/** Hash of a file's text (HashText), or "missing". */
	static FString HashFile(const FString& FilePath);

	/** Broadcast on the game thread after a sync of a linked file was recorded. */
	static FOnJointSyncRecorded& OnSyncRecorded();

	/** Whether the document and graph both match the most recent in-memory sync. */
	static bool MatchesPendingSync(UJointManager* Manager, const FString& FilePath, const FString& Text);

	/**
	 * After the manager was saved: mirror the record it was saved with to Saved/JointText/SyncState.json.
	 */
	static void RecordSavedLink(UJointManager* Manager);

	/**
	 * Forget an unsaved sync when the live link changes.
	 */
	static void ForgetPendingSync(const FSoftObjectPath& Owner, const FString& FilePath);

	/** Remove the old owner's syncs of this session and mirrored records. A rename carries the mirrored record of the retained link forward. */
	static void UpdateManagerPath(const FSoftObjectPath& PreviousOwner, const FSoftObjectPath& NewOwner, const FString& RetainedFile);

	/**
	 * Absolute, normalized path used as the key of the sync record and the links.
	 */
	static FString NormalizePath(const FString& FilePath);
};
