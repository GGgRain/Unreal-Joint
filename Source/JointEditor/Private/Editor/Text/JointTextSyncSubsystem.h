//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "EditorSubsystem.h"
#include "Containers/Ticker.h"
#include "Editor/Script/JointScriptingTypes.h"
#include "JointTextSyncSubsystem.generated.h"

class UJointManager;
class UPackage;
struct FAssetData;
struct FFileChangeData;
class FObjectPostSaveContext;
class FObjectPreSaveContext;

/**
 * What the sync did with a document or a saved manager.
 */
enum class EJointTextSyncAction : uint8
{
	NotLinked,	// No linked manager / the manager is not linked.
	Unchanged,	// The document holds what was last synced. Nothing to do.
	Applied,	// The document was applied to its manager.
	ApplyFailed,	// The document could not be applied. The manager is unchanged.
	Exported,	// The saved manager was exported to its document.
	Conflict	// The saved manager and its document differ, and the document was not overwritten.
};

/** A linked Joint manager that differs from its file (UJointTextSyncSubsystem::CheckLinkedFiles). */
struct FJointLinkDrift
{
	/** The package of the Joint manager. */
	FString Asset;

	/** The linked file, absolute. */
	FString File;

	/** Drift, MissingFile, FormatChanged or Error. */
	EJointLinkState State = EJointLinkState::Drift;

	FString Message;
};

/**
 * Keeps the linked Joint managers and their text documents in sync while the editor is open (text first).
 *
 * - At startup, once the asset registry has scanned: the linked files that changed since their assets were saved in sync with them
 *   (the sync record on the asset, FJointTextSync) are compared with their assets, and the ones that differ are told in one notification,
 *   with Apply and Show. Nothing is applied without asking.
 * - A linked document that changes on disk (directory watcher event) is applied to its manager, in one undo step. The manager is not saved.
 *   So is a linked document when one of its dependencies changes: the files its format read with it (ex, imports), recorded with the last sync.
 *   When the manager has unsaved changes, its current state is first written to Saved/JointText/Backup.
 * - A linked manager that is saved is exported to its document just before the save - unless the document changed since the last sync and holds
 *   something else, which would be lost. That case is reported instead. The save then stores the sync record on the asset.
 * - A document linked read only is applied, but never written: saving a manager that differs from it reports the difference.
 * - Writes and applies are recorded (FJointTextSync), so the change events of our own writes are ignored.
 *
 * Event driven: directory watcher, package saved and asset registry events. Nothing runs while the editor is idle.
 * Not active in commandlets - the JointScript commandlet syncs by itself.
 */
UCLASS()
class UJointTextSyncSubsystem : public UEditorSubsystem
{
	GENERATED_BODY()

public:

	virtual void Initialize(FSubsystemCollectionBase& Collection) override;
	virtual void Deinitialize() override;

public:

	/**
	 * Apply the document to its linked manager when it or one of its recorded dependencies changed since the last sync.
	 */
	EJointTextSyncAction HandleDocumentChanged(const FString& FilePath);

	/**
	 * A file changed on disk: apply it when it is a linked document, and the linked documents that depend on it.
	 * @return ApplyFailed when any apply failed, else Applied when any was applied, else Unchanged; NotLinked when no link uses the file.
	 */
	EJointTextSyncAction HandleFileChanged(const FString& FilePath);

	/** The linked documents whose last sync recorded the file as a dependency. */
	TArray<FString> FindDependentDocuments(const FString& FilePath) const;

	/**
	 * Export a linked manager that is being saved to its document, if the document can be overwritten.
	 */
	EJointTextSyncAction ExportSavedManager(UJointManager* Manager);

	/**
	 * Compare the linked Joint managers with their files: the ones whose sync record matches their file and its dependencies are in sync
	 * without loading them; the others are loaded and compared (Status). Changes nothing.
	 * @param bNotify Tell the ones that differ in one notification, with Apply and Show.
	 * @return The linked managers that differ from their files. Links whose root can't be used here are left out (they are told apart).
	 */
	TArray<FJointLinkDrift> CheckLinkedFiles(bool bNotify);

	/**
	 * Update the link of a manager whose link may have changed in this session (linked, unlinked, saved).
	 */
	void UpdateLink(UJointManager* Manager);

	/**
	 * Rebuild the links from the asset registry tags.
	 */
	void RefreshLinks();

	/**
	 * The manager linked to the document, or an invalid path.
	 */
	FSoftObjectPath FindLinkedManager(const FString& FilePath) const;

private:

	void SetLink(const FSoftObjectPath& Manager, const FString& FilePath);
	void UpdateWatchedDirectories();

	/** Read the recorded dependencies of a linked document. @return Whether they changed. */
	bool UpdateDependencies(const FString& Document);

	void OnSyncRecorded(const FSoftObjectPath& Owner, const FString& FilePath);

	void OnDirectoryChanged(const TArray<FFileChangeData>& Changes);
	void OnPackagePreSave(UPackage* Package, FObjectPreSaveContext Context);
	void OnPackageSaved(const FString& Filename, UPackage* Package, FObjectPostSaveContext Context);
	void NotifyDrift(const TArray<FJointLinkDrift>& Drifts);
	bool ProcessSavedManagers(float DeltaTime);

	void OnAssetRemoved(const FAssetData& AssetData);
	void OnAssetRenamed(const FAssetData& AssetData, const FString& OldObjectPath);

	FString WriteBackup(UJointManager* Manager) const;

	/**
	 * A saved manager whose document is read only: the document is never written. Warn when the manager differs from it.
	 */
	EJointTextSyncAction CheckSavedReadOnlyManager(UJointManager* Manager, const FString& Document);

private:

	//Linked document (normalized absolute path) -> manager.
	TMap<FString, FSoftObjectPath> FileToManager;
	TMap<FSoftObjectPath, FString> ManagerToFile;

	//Linked document -> its recorded dependencies, and dependency -> the linked documents that use it. All normalized absolute paths.
	TMap<FString, TArray<FString>> DocumentDependencies;
	TMap<FString, TSet<FString>> DependencyToDocuments;
	//Watched directory -> directory watcher handle.
	TMap<FString, FDelegateHandle> WatchedDirectories;

	//Managers saved this frame. Their records are mirrored on the next tick, outside of the save.
	TArray<TWeakObjectPtr<UJointManager>> SavedManagers;
	FTSTicker::FDelegateHandle SavedManagersTicker;

	FDelegateHandle PackagePreSaveHandle;
	FDelegateHandle PackageSavedHandle;
	FDelegateHandle FilesLoadedHandle;
	FDelegateHandle AssetRemovedHandle;
	FDelegateHandle AssetRenamedHandle;
	FDelegateHandle SyncRecordedHandle;
	FDelegateHandle RootsChangedHandle;

	//The roots that can't be used were told once, after the first refresh of the links.
	bool bMissingRootsNotified = false;

	//The linked files were checked once, after the first refresh of the links.
	bool bLinkedFilesChecked = false;

	//The Joint managers saved this session whose files were not written because their root can't be used: logged once each.
	TSet<FSoftObjectPath> UnresolvedSavesLogged;

	bool bActive = false;
};
