//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Text/JointTextSyncSubsystem.h"

#include "DirectoryWatcherModule.h"
#include "IDirectoryWatcher.h"
#include "JointEdUtils.h"
#include "JointEditorLogChannels.h"
#include "JointManager.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointTextSync.h"
#include "HAL/FileManager.h"
#include "Markdown/SJointMDSlate_Admonitions.h"
#include "Misc/DateTime.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/Package.h"

#define LOCTEXT_NAMESPACE "JointTextSyncSubsystem"

namespace JointTextSyncSubsystemHelpers
{
	const TCHAR* DocumentExtension = TEXT(".joint.json");

	int32 CountOperations(const FString& Plan)
	{
		TSharedPtr<FJsonObject> PlanObject;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Plan), PlanObject) || !PlanObject.IsValid()) return 0;

		const TArray<TSharedPtr<FJsonValue>>* Operations;
		return PlanObject->TryGetArrayField(TEXT("operations"), Operations) ? Operations->Num() : 0;
	}

	FString FirstErrors(const FJointScriptResult& Result, const int32 MaxCount = 3)
	{
		TArray<FString> Lines;
		for (const FJointScriptMessage& Message : Result.Messages)
		{
			if (Message.Severity != EJointScriptMessageSeverity::Error) continue;
			Lines.Add(Message.Message);
			if (Lines.Num() >= MaxCount) break;
		}
		return FString::Join(Lines, TEXT("\n"));
	}

	void Notify(const FText& Title, const FString& Message, const EJointMDAdmonitionType Type)
	{
		FJointEdUtils::FireNotification(Title, FText::FromString(Message), Type, Type == EJointMDAdmonitionType::Error ? 10.f : 5.f);
	}

	bool IsJointManager(const FAssetData& AssetData)
	{
		const UClass* AssetClass = AssetData.GetClass();
		return AssetClass && AssetClass->IsChildOf(UJointManager::StaticClass());
	}
}

void UJointTextSyncSubsystem::Initialize(FSubsystemCollectionBase& Collection)
{
	Super::Initialize(Collection);

	//The JointScript commandlet exports and records by itself, and nothing edits the files while a commandlet runs.
	if (IsRunningCommandlet()) return;

	bActive = true;

	PackageSavedHandle = UPackage::PackageSavedWithContextEvent.AddWeakLambda(this,
		[this](const FString& Filename, UObject* Object, FObjectPostSaveContext Context)
		{
			OnPackageSaved(Filename, Cast<UPackage>(Object), Context);
		});

	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	AssetRemovedHandle = AssetRegistry.OnAssetRemoved().AddUObject(this, &UJointTextSyncSubsystem::OnAssetRemoved);
	AssetRenamedHandle = AssetRegistry.OnAssetRenamed().AddUObject(this, &UJointTextSyncSubsystem::OnAssetRenamed);

	//The links come from the asset registry tags, so wait for the initial scan.
	if (AssetRegistry.IsLoadingAssets())
	{
		FilesLoadedHandle = AssetRegistry.OnFilesLoaded().AddUObject(this, &UJointTextSyncSubsystem::RefreshLinks);
	}
	else
	{
		RefreshLinks();
	}
}

void UJointTextSyncSubsystem::Deinitialize()
{
	if (bActive)
	{
		UPackage::PackageSavedWithContextEvent.Remove(PackageSavedHandle);

		if (FAssetRegistryModule* AssetRegistryModule = FModuleManager::GetModulePtr<FAssetRegistryModule>("AssetRegistry"))
		{
			IAssetRegistry& AssetRegistry = AssetRegistryModule->Get();
			AssetRegistry.OnFilesLoaded().Remove(FilesLoadedHandle);
			AssetRegistry.OnAssetRemoved().Remove(AssetRemovedHandle);
			AssetRegistry.OnAssetRenamed().Remove(AssetRenamedHandle);
		}

		if (FDirectoryWatcherModule* WatcherModule = FModuleManager::GetModulePtr<FDirectoryWatcherModule>("DirectoryWatcher"))
		{
			if (IDirectoryWatcher* Watcher = WatcherModule->Get())
			{
				for (const TPair<FString, FDelegateHandle>& Pair : WatchedDirectories)
				{
					Watcher->UnregisterDirectoryChangedCallback_Handle(Pair.Key, Pair.Value);
				}
			}
		}

		FTSTicker::GetCoreTicker().RemoveTicker(SavedManagersTicker);
	}

	WatchedDirectories.Empty();
	FileToManager.Empty();
	ManagerToFile.Empty();
	bActive = false;

	Super::Deinitialize();
}

void UJointTextSyncSubsystem::RefreshLinks()
{
	TArray<FAssetData> AssetDatas;
	FJointEdUtils::GetAssetOfType<UJointManager>(AssetDatas, true);

	FileToManager.Empty();
	ManagerToFile.Empty();

	for (const FAssetData& AssetData : AssetDatas)
	{
		const FString LinkedFile = FJointTextSync::GetLinkedFile(AssetData);
		if (!LinkedFile.IsEmpty()) SetLink(AssetData.ToSoftObjectPath(), LinkedFile);
	}

	//Loaded managers may have links that are not saved yet.
	for (TObjectIterator<UJointManager> It; It; ++It)
	{
		//The runtime duplicates that Joint actors play carry the link of their source, but don't own it.
		if (It->IsAsset()) UpdateLink(*It);
	}

	UpdateWatchedDirectories();
}

void UJointTextSyncSubsystem::UpdateLink(UJointManager* Manager)
{
	if (!Manager) return;

	SetLink(FSoftObjectPath(Manager), FJointTextSync::GetLinkedFile(Manager));
	UpdateWatchedDirectories();
}

void UJointTextSyncSubsystem::SetLink(const FSoftObjectPath& Manager, const FString& FilePath)
{
	const FString Key = FilePath.IsEmpty() ? FString() : FJointTextSync::NormalizePath(FilePath);

	if (const FString* OldFile = ManagerToFile.Find(Manager))
	{
		if (*OldFile == Key) return;

		FJointTextSync::ForgetPendingSync(Manager, *OldFile);
		FileToManager.Remove(*OldFile);
		ManagerToFile.Remove(Manager);
	}

	if (Key.IsEmpty()) return;

	//One document feeds one manager. A second link to the same document would make them overwrite each other.
	if (const FSoftObjectPath* Existing = FileToManager.Find(Key); Existing && *Existing != Manager)
	{
		UE_LOG(LogJointEditor, Warning, TEXT("Joint text sync: [%s] and [%s] are linked to the same document [%s]. Only [%s] is kept in sync."),
			*Existing->ToString(), *Manager.ToString(), *Key, *Existing->ToString());
		return;
	}

	FileToManager.Add(Key, Manager);
	ManagerToFile.Add(Manager, Key);
}

FSoftObjectPath UJointTextSyncSubsystem::FindLinkedManager(const FString& FilePath) const
{
	const FSoftObjectPath* Manager = FileToManager.Find(FJointTextSync::NormalizePath(FilePath));
	return Manager ? *Manager : FSoftObjectPath();
}

void UJointTextSyncSubsystem::UpdateWatchedDirectories()
{
	if (!bActive) return;

	//Watching is recursive: one watch on JointScripts covers its documents. Documents elsewhere get a watch on their folder.
	const FString ScriptsDirectory = FJointTextSync::NormalizePath(UJointScriptingLibrary::GetJointScriptsDirectory());

	TSet<FString> Needed;
	for (const TPair<FString, FSoftObjectPath>& Pair : FileToManager)
	{
		Needed.Add(Pair.Key.StartsWith(ScriptsDirectory + TEXT("/")) ? ScriptsDirectory : FPaths::GetPath(Pair.Key));

	}

	FDirectoryWatcherModule& WatcherModule = FModuleManager::LoadModuleChecked<FDirectoryWatcherModule>("DirectoryWatcher");
	IDirectoryWatcher* Watcher = WatcherModule.Get();
	if (!Watcher) return;

	for (auto It = WatchedDirectories.CreateIterator(); It; ++It)
	{
		if (Needed.Contains(It->Key)) continue;
		Watcher->UnregisterDirectoryChangedCallback_Handle(It->Key, It->Value);
		It.RemoveCurrent();
	}

	for (const FString& Directory : Needed)
	{
		if (WatchedDirectories.Contains(Directory)) continue;

		if (!IFileManager::Get().DirectoryExists(*Directory))
		{
			IFileManager::Get().MakeDirectory(*Directory, true);
		}

		FDelegateHandle Handle;
		if (Watcher->RegisterDirectoryChangedCallback_Handle(Directory, IDirectoryWatcher::FDirectoryChanged::CreateUObject(this, &UJointTextSyncSubsystem::OnDirectoryChanged), Handle))
		{
			WatchedDirectories.Add(Directory, Handle);
		}
		else
		{
			UE_LOG(LogJointEditor, Warning, TEXT("Joint text sync: can't watch [%s]. Changes of its documents are not applied automatically."), *Directory);
		}
	}
}

void UJointTextSyncSubsystem::OnDirectoryChanged(const TArray<FFileChangeData>& Changes)
{
	TArray<FString> ChangedDocuments;

	for (const FFileChangeData& Change : Changes)
	{
		if (Change.Action != FFileChangeData::FCA_Added && Change.Action != FFileChangeData::FCA_Modified) continue;
		if (!Change.Filename.EndsWith(JointTextSyncSubsystemHelpers::DocumentExtension)) continue;

		const FString Document = FJointTextSync::NormalizePath(Change.Filename);
		if (FileToManager.Contains(Document)) ChangedDocuments.AddUnique(Document);
	}

	for (const FString& Document : ChangedDocuments)
	{
		HandleDocumentChanged(Document);
	}
}

EJointTextSyncAction UJointTextSyncSubsystem::HandleDocumentChanged(const FString& FilePath)
{
	using namespace JointTextSyncSubsystemHelpers;

	const FString Document = FJointTextSync::NormalizePath(FilePath);
	const FSoftObjectPath ManagerPath = FindLinkedManager(Document);

	if (ManagerPath.IsNull()) return EJointTextSyncAction::NotLinked;

	//Removed, or still being written. A complete write raises another event.
	if (!IFileManager::Get().FileExists(*Document)) return EJointTextSyncAction::Unchanged;

	FString Text;
	if (!FFileHelper::LoadFileToString(Text, *Document)) return EJointTextSyncAction::Unchanged;

	//Our own exports, and documents applied before.
	if (FJointTextSync::HashText(Text) == FJointTextSync::GetRecordedHash(ManagerPath, Document, true)) return EJointTextSyncAction::Unchanged;

	UJointManager* Manager = Cast<UJointManager>(ManagerPath.TryLoad());

	if (!Manager || FJointTextSync::GetLinkedFile(Manager) != Document)
	{
		return EJointTextSyncAction::NotLinked;
	}

	FString Backup;
	if (Manager->GetPackage()->IsDirty())
	{
		Backup = WriteBackup(Manager);
		if (Backup.IsEmpty())
		{
			const FString Message = FString::Printf(TEXT("Could not back up the unsaved changes in [%s]. The document was not applied."), *Manager->GetName());
			UE_LOG(LogJointEditor, Warning, TEXT("Joint text sync: %s"), *Message);
			Notify(LOCTEXT("BackupFailedTitle", "Joint text backup failed"), Message, EJointMDAdmonitionType::Error);
			return EJointTextSyncAction::ApplyFailed;
		}
	}

	FString Plan;
	const FJointScriptResult Result = UJointScriptingLibrary::ApplyTextToJointManager(Manager, Text, FJointTextApplyOptions(), Plan);
	const int32 OperationCount = CountOperations(Plan);

	if (Result.bSucceeded) FJointTextSync::RecordSyncedIfLinked(Manager, Document, Text);

	const FString BackupNote = Backup.IsEmpty() ? FString() : FString::Printf(TEXT("\nIts unsaved changes were backed up to [%s]."), *Backup);

	if (!Result.bSucceeded)
	{
		const FString Message = FString::Printf(TEXT("[%s] was not applied to [%s]: %s\n%s%s"),
			*FPaths::GetCleanFilename(Document), *Manager->GetName(), *Result.Message, *FirstErrors(Result), *BackupNote);

		UE_LOG(LogJointEditor, Warning, TEXT("Joint text sync: %s"), *Message);
		Notify(LOCTEXT("ApplyFailedTitle", "Joint text document not applied"), Message, EJointMDAdmonitionType::Error);

		return EJointTextSyncAction::ApplyFailed;
	}

	if (OperationCount > 0)
	{
		const FString Message = FString::Printf(TEXT("Applied %d change(s) of [%s] to [%s]. Save the asset to keep them; Undo reverts them.%s"),
			OperationCount, *FPaths::GetCleanFilename(Document), *Manager->GetName(), *BackupNote);

		UE_LOG(LogJointEditor, Display, TEXT("Joint text sync: %s"), *Message);
		Notify(LOCTEXT("AppliedTitle", "Joint text document applied"), Message, EJointMDAdmonitionType::Info);
	}

	return EJointTextSyncAction::Applied;
}

FString UJointTextSyncSubsystem::WriteBackup(UJointManager* Manager) const
{
	FString Text;
	const FJointScriptResult ExportResult = UJointScriptingLibrary::ExportJointManagerToText(Manager, FJointTextExportOptions(), Text);
	if (!ExportResult.bSucceeded || ExportResult.CountMessages(EJointScriptMessageSeverity::Error) > 0) return FString();

	FString Name = Manager->GetPackage()->GetName();
	Name.RemoveFromStart(TEXT("/"));
	Name.ReplaceCharInline(TEXT('/'), TEXT('_'));

	const FString BackupDirectory = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("JointText/Backup"));
	if (!IFileManager::Get().MakeDirectory(*BackupDirectory, true)) return FString();

	const FString BackupFile = BackupDirectory / FString::Printf(TEXT("%s-%s-%s%s"), *Name,
		*FDateTime::Now().ToString(TEXT("%Y%m%d-%H%M%S")), *FGuid::NewGuid().ToString(EGuidFormats::Digits),
		JointTextSyncSubsystemHelpers::DocumentExtension);

	return FFileHelper::SaveStringToFile(Text, *BackupFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM) ? BackupFile : FString();
}

void UJointTextSyncSubsystem::OnPackageSaved(const FString& Filename, UPackage* Package, FObjectPostSaveContext Context)
{
	if (!Package || Context.IsProceduralSave() || (Context.GetSaveFlags() & SAVE_FromAutosave)) return;

	UJointManager* Manager = FindObject<UJointManager>(Package, *FPackageName::GetShortName(Package));
	if (!Manager) return;

	//Objects can't be created while a package is being saved, and the export check may need to. Export on the next tick.
	SavedManagers.AddUnique(Manager);

	if (!SavedManagersTicker.IsValid())
	{
		SavedManagersTicker = FTSTicker::GetCoreTicker().AddTicker(FTickerDelegate::CreateUObject(this, &UJointTextSyncSubsystem::ProcessSavedManagers));
	}
}

bool UJointTextSyncSubsystem::ProcessSavedManagers(float DeltaTime)
{
	SavedManagersTicker.Reset();

	TArray<TWeakObjectPtr<UJointManager>> Managers = MoveTemp(SavedManagers);
	SavedManagers.Reset();

	for (const TWeakObjectPtr<UJointManager>& Manager : Managers)
	{
		if (!Manager.IsValid() || Manager->GetPackage()->IsDirty()) continue;

		UpdateLink(Manager.Get());
		ExportSavedManager(Manager.Get());
	}

	//Run once.
	return false;
}

EJointTextSyncAction UJointTextSyncSubsystem::ExportSavedManager(UJointManager* Manager)
{
	using namespace JointTextSyncSubsystemHelpers;

	const FString Document = FJointTextSync::GetLinkedFile(Manager);
	if (Document.IsEmpty()) return EJointTextSyncAction::NotLinked;

	const FSoftObjectPath ManagerPath(Manager);
	const FSoftObjectPath Owner = FindLinkedManager(Document);
	if (!Owner.IsNull() && Owner != ManagerPath)
	{
		return EJointTextSyncAction::Conflict;
	}

	if (FJointTextSync::IsReadOnlyDocument(Manager, Document)) return CheckSavedReadOnlyManager(Manager, Document);

	FString Text;

	if (FFileHelper::LoadFileToString(Text, *Document) && FJointTextSync::HashText(Text) != FJointTextSync::GetRecordedHash(ManagerPath, Document)
		&& !FJointTextSync::MatchesPendingSync(Manager, Document, Text))
	{
		//The document changed since the last recorded sync. Preserve changes that are missing from the manager.
		FJointTextApplyOptions DryRun;
		DryRun.bDryRun = true;

		FString Plan;
		const FJointScriptResult Check = UJointScriptingLibrary::ApplyTextToJointManager(Manager, Text, DryRun, Plan);

		if (!Check.bSucceeded || CountOperations(Plan) > 0)
		{
			const FString Message = FString::Printf(TEXT("[%s] has changes that are not in [%s], so the save did not overwrite it. ")
				TEXT("Apply the document to the asset, or export the asset over it."), *FPaths::GetCleanFilename(Document), *Manager->GetName());

			UE_LOG(LogJointEditor, Warning, TEXT("Joint text sync: %s"), *Message);
			Notify(LOCTEXT("ConflictTitle", "Joint text document not exported"), Message, EJointMDAdmonitionType::Warning);

			return EJointTextSyncAction::Conflict;
		}
	}

	const FJointScriptResult Result = UJointScriptingLibrary::ExportJointManagerToFile(Manager, Document, FJointTextExportOptions());

	if (!Result.bSucceeded)
	{
		UE_LOG(LogJointEditor, Warning, TEXT("Joint text sync: exporting [%s] failed: %s"), *Manager->GetName(), *Result.Message);
		Notify(LOCTEXT("ExportFailedTitle", "Joint text document not exported"), Result.Message, EJointMDAdmonitionType::Error);
		return EJointTextSyncAction::ApplyFailed;
	}

	return EJointTextSyncAction::Exported;
}

EJointTextSyncAction UJointTextSyncSubsystem::CheckSavedReadOnlyManager(UJointManager* Manager, const FString& Document)
{
	using namespace JointTextSyncSubsystemHelpers;

	FString Text;

	if (FFileHelper::LoadFileToString(Text, *Document))
	{
		FJointTextApplyOptions DryRun;
		DryRun.bDryRun = true;

		FString Plan;
		const FJointScriptResult Check = UJointScriptingLibrary::ApplyTextToJointManager(Manager, Text, DryRun, Plan);

		if (Check.bSucceeded && CountOperations(Plan) == 0)
		{
			FJointTextSync::RecordSyncedIfLinked(Manager, Document, Text);
			return EJointTextSyncAction::Unchanged;
		}
	}

	//Keep the state of the manager where its edits can be ported from.
	FString Name = Manager->GetPackage()->GetName();
	Name.RemoveFromStart(TEXT("/"));
	Name.ReplaceCharInline(TEXT('/'), TEXT('_'));

	const FString ExportFile = FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("JointText/Exports") / Name + DocumentExtension);
	const FJointScriptResult ExportResult = UJointScriptingLibrary::ExportJointManagerToFile(Manager, ExportFile, FJointTextExportOptions());

	FString Message = FString::Printf(TEXT("[%s] differs from its read only document [%s]. The next change of the document overwrites the asset, so port the edits to the source of the document."),
		*Manager->GetName(), *FPaths::GetCleanFilename(Document));
	if (ExportResult.bSucceeded) Message += FString::Printf(TEXT(" The asset was exported to [%s] for reference."), *ExportFile);

	UE_LOG(LogJointEditor, Warning, TEXT("Joint text sync: %s"), *Message);
	Notify(LOCTEXT("ReadOnlyConflictTitle", "Joint asset differs from its read only document"), Message, EJointMDAdmonitionType::Warning);

	return EJointTextSyncAction::Conflict;
}

void UJointTextSyncSubsystem::OnAssetRemoved(const FAssetData& AssetData)
{
	const FSoftObjectPath AssetPath = AssetData.ToSoftObjectPath();
	if (!ManagerToFile.Contains(AssetPath) && !JointTextSyncSubsystemHelpers::IsJointManager(AssetData)) return;

	SetLink(AssetPath, FString());
	FJointTextSync::UpdateManagerPath(AssetPath, FSoftObjectPath(), FString());
	UpdateWatchedDirectories();
}

void UJointTextSyncSubsystem::OnAssetRenamed(const FAssetData& AssetData, const FString& OldObjectPath)
{
	const FString FilePath = FJointTextSync::GetLinkedFile(AssetData);
	const FSoftObjectPath OldAssetPath(OldObjectPath);
	const FSoftObjectPath AssetPath = AssetData.ToSoftObjectPath();
	if (FilePath.IsEmpty() && !ManagerToFile.Contains(OldAssetPath) && !JointTextSyncSubsystemHelpers::IsJointManager(AssetData)) return;

	const bool bRetainsLink = !FilePath.IsEmpty() && FindLinkedManager(FilePath) == OldAssetPath;
	if (OldAssetPath != AssetPath) SetLink(OldAssetPath, FString());
	SetLink(AssetPath, FilePath);

	if (OldAssetPath != AssetPath)
	{
		const FString RetainedFile = bRetainsLink && FindLinkedManager(FilePath) == AssetPath ? FilePath : FString();
		FJointTextSync::UpdateManagerPath(OldAssetPath, AssetPath, RetainedFile);
	}
	UpdateWatchedDirectories();
}

#undef LOCTEXT_NAMESPACE
