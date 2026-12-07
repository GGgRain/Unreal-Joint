//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "EditorSubsystem.h"
#include "Containers/Ticker.h"
#include "JointTextSyncSubsystem.generated.h"

class UJointManager;
class UPackage;
struct FAssetData;
struct FFileChangeData;
class FObjectPostSaveContext;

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

/**
 * Keeps the linked Joint managers and their text documents in sync while the editor is open (text first).
 *
 * - A linked document that changes on disk (directory watcher event) is applied to its manager, in one undo step. The manager is not saved.
 *   When the manager has unsaved changes, its current state is first written to Saved/JointText/Backup.
 * - A linked manager that is saved is exported to its document - unless the document changed since the last sync and holds something else,
 *   which would be lost. That case is reported instead.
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
	 * Apply the document to its linked manager when it changed since the last sync.
	 */
	EJointTextSyncAction HandleDocumentChanged(const FString& FilePath);

	/**
	 * Export a saved linked manager to its document, if the document can be overwritten.
	 */
	EJointTextSyncAction ExportSavedManager(UJointManager* Manager);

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

	void OnDirectoryChanged(const TArray<FFileChangeData>& Changes);
	void OnPackageSaved(const FString& Filename, UPackage* Package, FObjectPostSaveContext Context);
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

	//Watched directory -> directory watcher handle.
	TMap<FString, FDelegateHandle> WatchedDirectories;

	//Managers saved this frame. Exported on the next tick, outside of the save.
	TArray<TWeakObjectPtr<UJointManager>> SavedManagers;
	FTSTicker::FDelegateHandle SavedManagersTicker;

	FDelegateHandle PackageSavedHandle;
	FDelegateHandle FilesLoadedHandle;
	FDelegateHandle AssetRemovedHandle;
	FDelegateHandle AssetRenamedHandle;

	bool bActive = false;
};
