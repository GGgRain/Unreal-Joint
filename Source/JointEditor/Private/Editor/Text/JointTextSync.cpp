//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Text/JointTextSync.h"

#include "JointEdGraph.h"
#include "JointManager.h"
#include "AssetRegistry/AssetData.h"
#include "Editor/JointEngineCompat.h"
#include "Dom/JsonObject.h"
#include "Editor/FileLink/JointFileRoots.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointTextDocument.h"
#include "HAL/FileManager.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Misc/SecureHash.h"
#include "Node/JointNodeBase.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#if !UE_VERSION_OLDER_THAN(5, 4, 0)
#include "UObject/AssetRegistryTagsContext.h"
#endif
#include "UObject/ObjectSaveContext.h"
#include "UObject/Package.h"
#include "UObject/SoftObjectPath.h"
#include "UObject/UObjectIterator.h"

const FName FJointTextSync::AssetRegistryTag(TEXT("JointFileLink"));
const FName FJointTextSync::SyncRecordTag(TEXT("JointFileSync"));

namespace JointTextSyncHelpers
{
	/** hash|dependency=hash|..., the dependencies sorted. */
	FString FormatSyncRecord(const FJointSyncRecord& Record)
	{
		TArray<FString> Keys;
		Record.Dependencies.GetKeys(Keys);
		Keys.Sort();

		FString Value = Record.Hash;
		for (const FString& Key : Keys) Value += TEXT("|") + Key + TEXT("=") + Record.Dependencies[Key];
		return Value;
	}

	FJointSyncRecord ParseSyncRecord(const FString& Value)
	{
		TArray<FString> Parts;
		Value.ParseIntoArray(Parts, TEXT("|"), false);

		FJointSyncRecord Record;
		if (Parts.Num() == 0) return Record;

		Record.Hash = Parts[0];
		for (int32 Index = 1; Index < Parts.Num(); ++Index)
		{
			FString Dependency;
			FString Hash;
			if (Parts[Index].Split(TEXT("="), &Dependency, &Hash, ESearchCase::CaseSensitive, ESearchDir::FromEnd)) Record.Dependencies.Add(Dependency, Hash);
		}
		return Record;
	}

	TArray<UObject::FAssetRegistryTag> GetLinkTags(const UObject* Object)
	{
		const UJointManager* Manager = Cast<UJointManager>(Object);
		const UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
		if (!RootGraph || !RootGraph->FileLink.IsLinked()) return {};

		const FJointFileLink& Link = RootGraph->FileLink;
		TArray<UObject::FAssetRegistryTag> Tags{
			UObject::FAssetRegistryTag(FJointTextSync::AssetRegistryTag, Link.File + TEXT("|") + Link.Format.ToString(), UObject::FAssetRegistryTag::TT_Alphabetical)
		};

		if (!Link.SyncedHash.IsEmpty())
		{
			Tags.Add(UObject::FAssetRegistryTag(FJointTextSync::SyncRecordTag, FormatSyncRecord({Link.SyncedHash, Link.SyncedDependencies}), UObject::FAssetRegistryTag::TT_Hidden));
		}
		return Tags;
	}

	FString GetProjectDirectory()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	}

	/** The file of a stored path (relative to the project, {Root}/..., or absolute). Empty when its root can't be used on this machine. */
	FString ToAbsolute(const FString& StoredPath)
	{
		return FJointFileRoots::ToFile(StoredPath);
	}

	FString GetStateFile()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("JointText/SyncState.json"));
	}

	struct FRecordedSync
	{
		FSoftObjectPath Owner;
		FString DocumentHash;
		//Dependency (state key) -> hash of its text, or "missing".
		TMap<FString, FString> Dependencies;
	};

	struct FPendingSync
	{
		FRecordedSync Record;
		FString GraphHash;
	};

	/**
	 * The syncs of this session, and the mirror of the saved records (SavedSyncs, Saved/JointText/SyncState.json), all keyed by the stored path of the file.
	 * - CleanSyncs: made while the manager had no unsaved changes, so its saved asset holds the file too.
	 * - PendingSyncs: made while it had unsaved changes. Newer than its clean sync.
	 * The mirror is read only to be written again: the asset holds the record.
	 */
	struct FState
	{
		static constexpr int32 Version = 2;

		FCriticalSection Lock;
		bool bLoaded = false;
		TMap<FString, FRecordedSync> SavedSyncs;
		TMap<FString, FPendingSync> CleanSyncs;
		TMap<FString, FPendingSync> PendingSyncs;

		void ForgetPending(const FSoftObjectPath& Owner, const FString& Key)
		{
			const FPendingSync* Pending = PendingSyncs.Find(Key);
			if (Pending && Pending->Record.Owner == Owner) PendingSyncs.Remove(Key);
		}

		/** Forget the clean sync and the mirrored record. @return Whether the mirror changed. */
		bool ForgetSaved(const FSoftObjectPath& Owner, const FString& Key)
		{
			const FPendingSync* Clean = CleanSyncs.Find(Key);
			if (Clean && Clean->Record.Owner == Owner) CleanSyncs.Remove(Key);

			const FRecordedSync* Saved = SavedSyncs.Find(Key);
			return Saved && Saved->Owner == Owner && SavedSyncs.Remove(Key) > 0;
		}

		const FPendingSync* FindClean(const FSoftObjectPath& Owner, const FString& Key) const
		{
			const FPendingSync* Clean = CleanSyncs.Find(Key);
			return Clean && Clean->Record.Owner == Owner ? Clean : nullptr;
		}

		/** The last sync of this session: the pending one, else the clean one. */
		const FPendingSync* FindLatest(const FSoftObjectPath& Owner, const FString& Key) const
		{
			const FPendingSync* Pending = FindPending(Owner, Key);
			return Pending ? Pending : FindClean(Owner, Key);
		}

		void Mirror(const FString& Key, const FRecordedSync& Record)
		{
			const FRecordedSync* Existing = SavedSyncs.Find(Key);
			if (Existing && Existing->Owner == Record.Owner && Existing->DocumentHash == Record.DocumentHash
				&& Existing->Dependencies.OrderIndependentCompareEqual(Record.Dependencies)) return;

			SavedSyncs.Add(Key, Record);
			Save();
		}

		const FPendingSync* FindPending(const FSoftObjectPath& Owner, const FString& Key) const
		{
			const FPendingSync* Pending = PendingSyncs.Find(Key);
			return Pending && Pending->Record.Owner == Owner ? Pending : nullptr;
		}

		void LoadIfNeeded()
		{
			if (bLoaded) return;
			bLoaded = true;

			FString Text;
			if (!FFileHelper::LoadFileToString(Text, *GetStateFile())) return;

			TSharedPtr<FJsonObject> Root;
			if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid()) return;

			//Older records have no owner. Let the next successful sync establish a new baseline.
			double StateVersion;
			if (!Root->TryGetNumberField(TEXT("version"), StateVersion) || StateVersion != Version) return;

			const TSharedPtr<FJsonObject>* Documents;
			if (!Root->TryGetObjectField(TEXT("documents"), Documents)) return;

			for (const auto& Pair : (*Documents)->Values)
			{
				const TSharedPtr<FJsonObject>* Document;
				if (!Pair.Value->TryGetObject(Document)) continue;

				FString OwnerPath;
				FString Hash;
				if (!(*Document)->TryGetStringField(TEXT("owner"), OwnerPath)
					|| !(*Document)->TryGetStringField(TEXT("hash"), Hash)) continue;

				const FSoftObjectPath Owner(OwnerPath);
				if (Owner.IsNull() || Hash.IsEmpty()) continue;

				FRecordedSync Record{Owner, Hash};

				const TSharedPtr<FJsonObject>* Dependencies;
				if ((*Document)->TryGetObjectField(TEXT("dependencies"), Dependencies))
				{
					for (const auto& Dependency : (*Dependencies)->Values)
					{
						FString DependencyHash;
						if (Dependency.Value->TryGetString(DependencyHash)) Record.Dependencies.Add(FString(*Dependency.Key), DependencyHash);
					}
				}

				SavedSyncs.Add(FString(*Pair.Key), MoveTemp(Record));
			}
		}

		void Save() const
		{
			TArray<FString> Keys;
			SavedSyncs.GetKeys(Keys);
			Keys.Sort();

			TSharedRef<FJsonObject> Documents = MakeShared<FJsonObject>();
			for (const FString& Key : Keys)
			{
				const FRecordedSync& Record = SavedSyncs[Key];
				const TSharedRef<FJsonObject> Document = MakeShared<FJsonObject>();
				Document->SetStringField(TEXT("owner"), Record.Owner.ToString());
				Document->SetStringField(TEXT("hash"), Record.DocumentHash);

				if (Record.Dependencies.Num() > 0)
				{
					const TSharedRef<FJsonObject> Dependencies = MakeShared<FJsonObject>();
					for (const TPair<FString, FString>& Dependency : Record.Dependencies) Dependencies->SetStringField(Dependency.Key, Dependency.Value);
					Document->SetObjectField(TEXT("dependencies"), Dependencies);
				}
				Documents->SetObjectField(Key, Document);
			}

			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetStringField(TEXT("format"), TEXT("joint-text-sync-state"));
			Root->SetNumberField(TEXT("version"), Version);
			Root->SetObjectField(TEXT("documents"), Documents);

			const FString StateFile = GetStateFile();
			IFileManager::Get().MakeDirectory(*FPaths::GetPath(StateFile), true);
			FFileHelper::SaveStringToFile(JointTextFormat::SerializeCanonical(Root), *StateFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		}
	};

	FState& GetState()
	{
		static FState State;
		return State;
	}

	FString GetCanonicalGraphHash(UJointManager* Manager)
	{
		FString Text;
		const FJointScriptResult Result = UJointScriptingLibrary::ExportText(Manager, FJointExportOptions(), Text);
		return Result.bSucceeded && Result.CountMessages(EJointScriptMessageSeverity::Error) == 0 ? FJointTextSync::HashText(Text) : FString();
	}

	FString FindConflictingLink(const UJointManager* Manager, const FString& FilePath)
	{
		TSet<FString> LoadedPackages;
		for (TObjectIterator<UJointManager> It; It; ++It)
		{
			//Joint actors play a duplicate of their manager, and a duplicate carries the link of its source. Only assets own a document.
			if (!It->IsAsset()) continue;

			const FString Package = It->GetPackage()->GetName();
			LoadedPackages.Add(Package);
			if (*It == Manager) continue;

			//A link whose root has no folder here is compared by its stored path.
			const FString LinkedFile = FJointTextSync::GetLinkedFile(*It);
			if (LinkedFile.IsEmpty() ? FJointTextSync::GetLink(*It).File == FJointFileRoots::MakeStoredPathOrAbsolute(FilePath) : LinkedFile == FilePath) return Package;
		}

		//A loaded manager's live link takes precedence over its saved Asset Registry tag.
		for (const FJointLinkedManager& Linked : UJointScriptingLibrary::FindLinkedManagers(FilePath))
		{
			if (!LoadedPackages.Contains(Linked.Asset)) return Linked.Asset;
		}

		return FString();
	}

	/** The key of a file in the sync record: relative to the project inside it (as in 2.14.0), else its stored path under a root, else absolute. */
	FString ToStateKey(const FString& FilePath)
	{
		FString Path = FJointTextSync::NormalizePath(FilePath);
		const FString ProjectDirectory = GetProjectDirectory() / TEXT("");
		if (Path.StartsWith(ProjectDirectory) && FPaths::MakePathRelativeTo(Path, *ProjectDirectory)) return Path;
		return FJointFileRoots::MakeStoredPathOrAbsolute(Path);
	}

	/**
	 * The sync of the file for the owner: the one of this session when asked and present, else the record the asset was saved with
	 * (on its link when it is loaded, else from its tag), when its link is to the file.
	 */
	TOptional<FRecordedSync> FindRecordedSync(const FSoftObjectPath& Owner, const FString& Key, const bool bIncludeUnsaved)
	{
		if (Owner.IsNull()) return {};

		{
			FState& State = GetState();
			FScopeLock ScopeLock(&State.Lock);
			if (const FPendingSync* Sync = bIncludeUnsaved ? State.FindLatest(Owner, Key) : State.FindClean(Owner, Key)) return Sync->Record;
		}

		FJointFileLink Link;
		FJointSyncRecord Record;
		if (const UJointManager* Manager = Cast<UJointManager>(Owner.ResolveObject()))
		{
			Link = FJointTextSync::GetLink(Manager);
			Record = FJointTextSync::GetSyncRecord(Manager);
		}
		else
		{
			const FAssetData AssetData = JointEngineCompat::GetAssetByObjectPath(Owner.ToString());
			if (!AssetData.IsValid()) return {};
			Link = FJointTextSync::GetLink(AssetData);
			Record = FJointTextSync::GetSyncRecord(AssetData);
		}

		if (!Record.IsSet() || !Link.IsLinked()) return {};

		//A link under a root this machine can't resolve is compared by its stored path.
		const FString LinkedFile = ToAbsolute(Link.File);
		if ((LinkedFile.IsEmpty() ? Link.File : ToStateKey(LinkedFile)) != Key) return {};

		return FRecordedSync{Owner, Record.Hash, Record.Dependencies};
	}
}

FString FJointTextSync::NormalizePath(const FString& FilePath)
{
	FString Path = FPaths::ConvertRelativePathToFull(FilePath);
	FPaths::NormalizeFilename(Path);
	FPaths::CollapseRelativeDirectories(Path);
	return Path;
}

FJointFileLink FJointTextSync::GetLink(const UJointManager* Manager)
{
	const UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
	return RootGraph ? RootGraph->FileLink : FJointFileLink();
}

FJointFileLink FJointTextSync::GetLink(const FAssetData& AssetData)
{
	FJointFileLink Link;

	FString Value;
	if (AssetData.GetTagValue(AssetRegistryTag, Value))
	{
		FString Format;
		if (!Value.Split(TEXT("|"), &Link.File, &Format, ESearchCase::CaseSensitive, ESearchDir::FromEnd)) Link.File = Value;
		Link.Format = TSoftClassPtr<UJointFileFormat>(FSoftObjectPath(Format));
	}

	return Link;
}

FString FJointTextSync::GetLinkedFile(const UJointManager* Manager)
{
	return JointTextSyncHelpers::ToAbsolute(GetLink(Manager).File);
}

FString FJointTextSync::GetLinkedFile(const FAssetData& AssetData)
{
	return JointTextSyncHelpers::ToAbsolute(GetLink(AssetData).File);
}

bool FJointTextSync::IsLinkedFile(const UJointManager* Manager, const FString& FilePath)
{
	const FString LinkedFile = GetLinkedFile(Manager);
	return !LinkedFile.IsEmpty() && !FilePath.IsEmpty() && FPaths::IsSamePath(LinkedFile, FilePath);
}

FString FJointTextSync::GetDefaultFile(const FString& PackageName)
{
	if (PackageName.IsEmpty()) return FString();

	//Package names start with the mount point: /Game/..., /ShooterCore/...
	FString RelativePath = PackageName;
	RelativePath.RemoveFromStart(TEXT("/"));
	return NormalizePath(UJointScriptingLibrary::GetScriptsDirectory() / RelativePath + TEXT(".joint.json"));
}

UClass* FJointTextSync::GetFormatClass(const FJointFileLink& Link)
{
	UClass* Class = Link.Format.Get();

	//Load a Blueprint format. A class that is gone is reported by the callers, without a load warning.
	if (!Class && !Link.Format.IsNull())
	{
		const FString Package = Link.Format.ToSoftObjectPath().GetLongPackageName();
		if (!FPackageName::IsScriptPackage(Package) && FPackageName::DoesPackageExist(Package)) Class = Link.Format.LoadSynchronous();
	}

	return Class && Class->IsChildOf(UJointFileFormat::StaticClass()) && !Class->HasAnyClassFlags(CLASS_Abstract) ? Class : nullptr;
}

FString FJointTextSync::FindOtherLinkedManager(const UJointManager* Manager, const FString& FilePath)
{
	return JointTextSyncHelpers::FindConflictingLink(Manager, NormalizePath(FilePath));
}

bool FJointTextSync::SetLink(UJointManager* Manager, const FString& FilePath, FString& OutError, UClass* Format, const TMap<FName, FString>* FormatOptions)
{
	UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;

	if (!RootGraph)
	{
		OutError = TEXT("The Joint manager has no root graph.");
		return false;
	}

	FString TextSource;
	const FJointFileLink& CurrentLink = RootGraph->FileLink;

	if (Format && (!Format->IsChildOf(UJointFileFormat::StaticClass()) || Format->HasAnyClassFlags(CLASS_Abstract)))
	{
		OutError = FString::Printf(TEXT("[%s] is not a Joint file format that can be used."), *Format->GetPathName());
		return false;
	}

	if (!FilePath.IsEmpty())
	{
		const FString FullPath = NormalizePath(FilePath);

		//Links are stored relative to the project or to a file root, so they work in every checkout.
		//Relinking the file the link already points to keeps its stored form, so the asset doesn't change.
		FString Root;
		if (CurrentLink.IsLinked() && FPaths::IsSamePath(JointTextSyncHelpers::ToAbsolute(CurrentLink.File), FullPath))
		{
			TextSource = CurrentLink.File;
		}
		else if (!FJointFileRoots::MakeStoredPath(FullPath, TextSource, Root))
		{
			OutError = FString::Printf(TEXT("[%s] is outside the project and outside every Joint file root. Declare a root for its folder in Project Settings > Joint > Joint File Roots, then link it again."), *FilePath);
			return false;
		}

		const FString OtherAsset = JointTextSyncHelpers::FindConflictingLink(Manager, FullPath);
		if (!OtherAsset.IsEmpty())
		{
			OutError = FString::Printf(TEXT("[%s] is already linked to [%s]."), *FilePath, *OtherAsset);
			return false;
		}

		//Relinking the same file keeps its format unless another one is given. Only the options can change.
		if (CurrentLink.File == TextSource && (!Format || CurrentLink.Format == TSoftClassPtr<UJointFileFormat>(Format)))
		{
			if (!FormatOptions || (FormatOptions->Num() == 0 && CurrentLink.FormatOptions.Num() == 0)) return true;

			UClass* CurrentFormat = GetFormatClass(CurrentLink);
			if (!CurrentFormat)
			{
				OutError = FString::Printf(TEXT("The format of the link (%s) doesn't exist, so its options can't be checked."), *CurrentLink.Format.ToString());
				return false;
			}

			TMap<FName, FString> Options;
			if (!UJointFileFormat::NormalizeOptions(CurrentFormat, *FormatOptions, Options, OutError)) return false;
			if (Options.OrderIndependentCompareEqual(CurrentLink.FormatOptions)) return true;

			RootGraph->Modify();
			RootGraph->FileLink.FormatOptions = MoveTemp(Options);
			Manager->MarkPackageDirty();
			return true;
		}

		if (!Format)
		{
			const TArray<UClass*> Candidates = UJointFileFormat::FindFormatsForFile(FullPath);

			if (Candidates.Num() == 0)
			{
				OutError = FString::Printf(TEXT("No Joint file format reads [%s]. Give the format to link it with."), *FPaths::GetCleanFilename(FilePath));
				return false;
			}

			if (Candidates.Num() > 1)
			{
				TArray<FString> Names;
				for (const UClass* Candidate : Candidates) Names.Add(Candidate->GetPathName());
				OutError = FString::Printf(TEXT("Several Joint file formats read [%s]. Give the format to link it with: %s"),
					*FPaths::GetCleanFilename(FilePath), *FString::Join(Names, TEXT(", ")));
				return false;
			}

			Format = Candidates[0];
		}
	}
	else if (!CurrentLink.IsLinked())
	{
		return true;
	}

	//Options are checked before anything changes.
	TMap<FName, FString> NewOptions;
	if (!TextSource.IsEmpty() && FormatOptions && !UJointFileFormat::NormalizeOptions(Format, *FormatOptions, NewOptions, OutError)) return false;

	const FString PreviousFile = JointTextSyncHelpers::ToAbsolute(CurrentLink.File);

	//A relink is unsaved. The manager's previous saved baseline is still useful if the change is discarded.
	const FSoftObjectPath Owner(Manager);
	{
		JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
		FScopeLock ScopeLock(&State.Lock);
		State.LoadIfNeeded();

		bool bSavedStateChanged = false;
		if (!PreviousFile.IsEmpty())
		{
			const FString PreviousKey = JointTextSyncHelpers::ToStateKey(PreviousFile);
			State.ForgetPending(Owner, PreviousKey);
			if (TextSource.IsEmpty()) bSavedStateChanged = State.ForgetSaved(Owner, PreviousKey);
		}
		if (!TextSource.IsEmpty())
		{
			//An explicitly added link must establish its own baseline.
			State.ForgetPending(Owner, TextSource);
			bSavedStateChanged = State.ForgetSaved(Owner, TextSource);
		}
		if (bSavedStateChanged) State.Save();
	}

	RootGraph->Modify();
	FJointFileLink NewLink;
	if (!TextSource.IsEmpty())
	{
		NewLink.File = TextSource;
		NewLink.Format = Format;
		NewLink.FormatVersion = Format->GetDefaultObject<UJointFileFormat>()->FormatVersion;
		NewLink.FormatOptions = MoveTemp(NewOptions);
		//The mode belongs to the link. A new link is writable.
	}
	RootGraph->FileLink = MoveTemp(NewLink);
	Manager->MarkPackageDirty();

	return true;
}

bool FJointTextSync::IsReadOnlyDocument(const UJointManager* Manager, const FString& FilePath)
{
	const FJointFileLink Link = GetLink(Manager);
	if (!Link.IsLinked() || !FPaths::IsSamePath(JointTextSyncHelpers::ToAbsolute(Link.File), FilePath)) return false;
	if (Link.bReadOnly || FJointFileRoots::IsReadOnlyRoot(Link.File)) return true;

	const UClass* FormatClass = GetFormatClass(Link);
	return !FormatClass || FormatClass->GetDefaultObject<UJointFileFormat>()->WriteSupport != EJointFormatWrite::Full;
}

bool FJointTextSync::CanWriteFile(const UJointManager* Manager, const FString& FilePath, FString& OutReason)
{
	const FJointFileLink Link = GetLink(Manager);
	if (!Link.IsLinked() || !FPaths::IsSamePath(JointTextSyncHelpers::ToAbsolute(Link.File), FilePath)) return true;

	if (Link.bReadOnly)
	{
		OutReason = FString::Printf(TEXT("[%s] is linked read only, so it is never written from its asset."), *FilePath);
		return false;
	}

	if (FJointFileRoots::IsReadOnlyRoot(Link.File))
	{
		OutReason = FString::Printf(TEXT("[%s] is under a read only file root, so it is never written from its asset."), *FilePath);
		return false;
	}

	const UClass* FormatClass = GetFormatClass(Link);
	if (!FormatClass)
	{
		OutReason = FString::Printf(TEXT("The format of [%s] (%s) doesn't exist, so the file is neither read nor written."), *FilePath, *Link.Format.ToString());
		return false;
	}

	switch (FormatClass->GetDefaultObject<UJointFileFormat>()->WriteSupport)
	{
	case EJointFormatWrite::Full:
		return true;
	case EJointFormatWrite::CreateOnly:
		if (!IFileManager::Get().FileExists(*FilePath)) return true;
		OutReason = FString::Printf(TEXT("[%s] can only create [%s], not update it."), *FormatClass->GetName(), *FilePath);
		return false;
	default:
		OutReason = FString::Printf(TEXT("[%s] can't write [%s]."), *FormatClass->GetName(), *FilePath);
		return false;
	}
}

UClass* FJointTextSync::FindUnlinkedFormat(const FString& FilePath, FString& OutError)
{
	if (FilePath.EndsWith(TEXT(".json"), ESearchCase::IgnoreCase)) return UJointFileFormat_JointText::StaticClass();

	const TArray<UClass*> Candidates = UJointFileFormat::FindFormatsForFile(FilePath);
	if (Candidates.Num() == 1) return Candidates[0];

	TArray<FString> Names;
	for (const UClass* Candidate : Candidates) Names.Add(Candidate->GetPathName());

	OutError = Candidates.Num() == 0
		? FString::Printf(TEXT("No Joint file format reads [%s]. Give the format, or use a .json file for a joint-text document."), *FilePath)
		: FString::Printf(TEXT("Several Joint file formats read [%s]. Give the format: %s"), *FilePath, *FString::Join(Names, TEXT(", ")));
	return nullptr;
}

namespace JointTextSyncHelpers
{
	/** The positions the last read of each file reported, with the hash of the text they were read from. For this session only. */
	struct FReadPositions
	{
		FString Hash;
		TMap<FString, FJointSourceLocation> SourceMap;
	};

	TMap<FString, FReadPositions>& GetReadPositions()
	{
		static TMap<FString, FReadPositions> ReadPositions;
		return ReadPositions;
	}

	FString PositionsKey(const FString& FilePath)
	{
		return FJointTextSync::NormalizePath(FilePath).ToLower();
	}
}

FJointScriptResult FJointTextSync::ReadFile(const UJointManager* Manager, const FString& FilePath, FJointFileRead& Out, const bool bAcceptFormatChange, UClass* UnlinkedFormat)
{
	Out = FJointFileRead();

	const FJointFileLink Link = GetLink(Manager);
	const bool bLinkedFile = Link.IsLinked() && FPaths::IsSamePath(JointTextSyncHelpers::ToAbsolute(Link.File), FilePath);

	UClass* FormatClass = nullptr;

	if (!bLinkedFile)
	{
		FString Error;
		FormatClass = UnlinkedFormat ? UnlinkedFormat : FindUnlinkedFormat(FilePath, Error);
		if (!FormatClass) return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, Error + TEXT(" Link the file with its format to read it."));
	}
	else
	{
		FormatClass = GetFormatClass(Link);

		if (!FormatClass)
		{
			return FJointScriptResult::Failure(EJointScriptErrorCode::Environment,
				FString::Printf(TEXT("The format of [%s] (%s) doesn't exist, so the file was not read. Restore the format, or link the file again."), *FilePath, *Link.Format.ToString()));
		}

		const UJointFileFormat* Defaults = FormatClass->GetDefaultObject<UJointFileFormat>();
		if (!bAcceptFormatChange && !Defaults->IsCompatibleWith(Link.FormatVersion))
		{
			return FJointScriptResult::Failure(EJointScriptErrorCode::FormatChanged,
				FString::Printf(TEXT("[%s] was linked with version %d of [%s], and version %d reads only links from version %d. The file was not read."),
					*FilePath, Link.FormatVersion, *FormatClass->GetName(), Defaults->FormatVersion, Defaults->CompatibleSinceVersion));
		}
	}

	Out.Format = FormatClass;

	if (!FFileHelper::LoadFileToString(Out.FileText, *FilePath))
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::Environment, FString::Printf(TEXT("Failed to read [%s]."), *FilePath));
	}

	if (FormatClass == UJointFileFormat_JointText::StaticClass() && Link.FormatOptions.Num() == 0)
	{
		Out.Document = Out.FileText;
		return FJointScriptResult::Success();
	}

	FString Error;
	UJointFileFormat* Format = UJointFileFormat::CreateFormat(FormatClass, bLinkedFile ? Link.FormatOptions : TMap<FName, FString>(), Error);
	if (!Format)
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("The options of the link of [%s] are invalid: %s"), *FilePath, *Error));
	}

	FJointFormatResult FormatResult = Format->Read(FilePath);

	if (!FormatResult.bSucceeded)
	{
		const EJointScriptErrorCode ErrorCode = FormatResult.ErrorCode == EJointScriptErrorCode::None ? EJointScriptErrorCode::InvalidInput : FormatResult.ErrorCode;
		FJointScriptResult Result = FJointScriptResult::Failure(ErrorCode,
			FString::Printf(TEXT("[%s] could not read [%s]. Nothing was changed."), *FormatClass->GetName(), *FilePath));
		Result.Messages = MoveTemp(FormatResult.Messages);
		return Result;
	}

	Out.Document = MoveTemp(FormatResult.Document);
	Out.SourceMap = MoveTemp(FormatResult.SourceMap);

	//Dependencies are absolute; a relative one is relative to the file.
	const FString Directory = FPaths::GetPath(NormalizePath(FilePath));
	for (const FString& Dependency : FormatResult.Dependencies)
	{
		if (Dependency.IsEmpty()) continue;

		const FString Path = NormalizePath(FPaths::IsRelative(Dependency) ? Directory / Dependency : Dependency);
		if (!FPaths::IsSamePath(Path, FilePath)) Out.Dependencies.AddUnique(Path);
	}
	Out.Dependencies.Sort();

	//The positions are kept for this session, so a node shows where it is written now (GetNodeRecord).
	JointTextSyncHelpers::FReadPositions& Positions = JointTextSyncHelpers::GetReadPositions().FindOrAdd(JointTextSyncHelpers::PositionsKey(FilePath));
	Positions.Hash = HashText(Out.FileText);
	Positions.SourceMap = Out.SourceMap;

	FJointScriptResult Result = FJointScriptResult::Success();
	Result.Messages = MoveTemp(FormatResult.Messages);
	return Result;
}

FJointScriptResult FJointTextSync::WriteFile(const UJointManager* Manager, const FString& FilePath, const FString& Document, FString& OutFileText, UClass* UnlinkedFormat)
{
	OutFileText.Reset();

	const FJointFileLink Link = GetLink(Manager);
	const bool bLinkedFile = Link.IsLinked() && FPaths::IsSamePath(JointTextSyncHelpers::ToAbsolute(Link.File), FilePath);
	UClass* FormatClass = bLinkedFile ? GetFormatClass(Link) : UnlinkedFormat ? UnlinkedFormat : UJointFileFormat_JointText::StaticClass();

	if (!FormatClass)
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::Environment,
			FString::Printf(TEXT("The format of [%s] (%s) doesn't exist, so the file was not written."), *FilePath, *Link.Format.ToString()));
	}

	FString Error;
	UJointFileFormat* Format = UJointFileFormat::CreateFormat(FormatClass, bLinkedFile ? Link.FormatOptions : TMap<FName, FString>(), Error);
	if (!Format)
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("The options of the link of [%s] are invalid: %s"), *FilePath, *Error));
	}

	FJointFormatResult FormatResult = Format->Write(Document, FilePath, !IFileManager::Get().FileExists(*FilePath));

	if (!FormatResult.bSucceeded)
	{
		const EJointScriptErrorCode ErrorCode = FormatResult.ErrorCode == EJointScriptErrorCode::None ? EJointScriptErrorCode::Environment : FormatResult.ErrorCode;
		FJointScriptResult Result = FJointScriptResult::Failure(ErrorCode,
			FString::Printf(TEXT("[%s] could not write [%s]."), *FormatClass->GetName(), *FilePath));
		Result.Messages = MoveTemp(FormatResult.Messages);
		return Result;
	}

	FFileHelper::LoadFileToString(OutFileText, *FilePath);
	FJointScriptResult Result = FJointScriptResult::Success(FString::Printf(TEXT("Wrote [%s]."), *FilePath));
	Result.Messages = MoveTemp(FormatResult.Messages);
	return Result;
}

FJointNodeOrigin FJointTextSync::MakeNodeOrigin(const UJointManager* Manager, const FString& FilePath, UClass* Format)
{
	FJointNodeOrigin Origin;
	if (FilePath.IsEmpty()) return Origin;

	//The file is stored like the link: the link's own path for the linked file, else relative to the project or to a root, else absolute.
	const FJointFileLink Link = GetLink(Manager);
	Origin.File = Link.IsLinked() && FPaths::IsSamePath(JointTextSyncHelpers::ToAbsolute(Link.File), FilePath)
		? Link.File
		: FJointFileRoots::MakeStoredPathOrAbsolute(FilePath);
	Origin.Format = Format;
	Origin.FormatVersion = Format ? Format->GetDefaultObject<UJointFileFormat>()->FormatVersion : 0;
	return Origin;
}


FJointNodeRecordInfo FJointTextSync::GetNodeRecord(const UJointManager* Manager, const FGuid& NodeGuid, const bool bReadIfChanged)
{
	FJointNodeRecordInfo Info;

	const UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
	if (!RootGraph || !NodeGuid.IsValid()) return Info;

	//The editor node guid, or a node instance guid: find its editor node.
	const FJointNodeRecord* Record = RootGraph->NodeRecords.Find(NodeGuid);

	for (UJointEdGraph* Graph : UJointEdGraph::GetAllGraphsFrom(Manager))
	{
		if (Record || !Graph) break;

		for (UEdGraphNode* Node : Graph->Nodes)
		{
			const UJointEdGraphNode* JointNode = Cast<UJointEdGraphNode>(Node);
			if (!JointNode) continue;

			TArray<UJointEdGraphNode*> Nodes = JointNode->GetAllSubNodesInHierarchy();
			Nodes.Add(const_cast<UJointEdGraphNode*>(JointNode));

			for (const UJointEdGraphNode* Candidate : Nodes)
			{
				const UJointNodeBase* Instance = Candidate ? Candidate->GetCastedNodeInstance() : nullptr;
				if (Instance && Instance->GetNodeGuid() == NodeGuid) Record = RootGraph->NodeRecords.Find(Candidate->NodeGuid);
				if (Record) break;
			}
			if (Record) break;
		}
	}

	if (!Record) return Info;

	Info.bHasRecord = true;
	Info.Id = Record->Id;
	Info.Meta = Record->Meta;
	if (RootGraph->NodeOrigins.IsValidIndex(Record->Origin)) Info.Origin = RootGraph->NodeOrigins[Record->Origin];
	if (!Info.Origin.IsSet()) return Info;

	//The position of the node in its file, as the file is now.
	using namespace JointTextSyncHelpers;
	const FString FilePath = ToAbsolute(Info.Origin.File);
	const FReadPositions* Positions = GetReadPositions().Find(PositionsKey(FilePath));

	if (bReadIfChanged && (!Positions || Positions->Hash != HashFile(FilePath)) && IFileManager::Get().FileExists(*FilePath))
	{
		UClass* Format = Info.Origin.Format.LoadSynchronous();
		FJointFileRead Read;
		ReadFile(Manager, FilePath, Read, false, Format);
		Positions = GetReadPositions().Find(PositionsKey(FilePath));
	}

	if (Positions)
	{
		if (const FJointSourceLocation* Location = Positions->SourceMap.Find(Info.Id)) Info.Location = *Location;
	}

	return Info;
}

void FJointTextSync::RecordFormatVersion(UJointManager* Manager)
{
	UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
	if (!RootGraph || !RootGraph->FileLink.IsLinked()) return;

	const UClass* FormatClass = GetFormatClass(RootGraph->FileLink);
	if (!FormatClass) return;

	const int32 Version = FormatClass->GetDefaultObject<UJointFileFormat>()->FormatVersion;
	if (RootGraph->FileLink.FormatVersion == Version) return;

	RootGraph->Modify();
	RootGraph->FileLink.FormatVersion = Version;
	Manager->MarkPackageDirty();
}

bool FJointTextSync::SetLinkReadOnly(UJointManager* Manager, const bool bReadOnly, FString& OutError)
{
	UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;

	if (!RootGraph || !RootGraph->FileLink.IsLinked())
	{
		OutError = TEXT("The Joint manager is not linked to a document.");
		return false;
	}

	if (RootGraph->FileLink.bReadOnly == bReadOnly) return true;

	RootGraph->Modify();
	RootGraph->FileLink.bReadOnly = bReadOnly;
	Manager->MarkPackageDirty();

	return true;
}

FDelegateHandle FJointTextSync::RegisterAssetRegistryTags()
{
#if UE_VERSION_OLDER_THAN(5, 4, 0)
	return UObject::FAssetRegistryTag::OnGetExtraObjectTags.AddLambda([](const UObject* Object, TArray<UObject::FAssetRegistryTag>& Tags)
	{
		Tags.Append(JointTextSyncHelpers::GetLinkTags(Object));
	});
#else
	return UObject::FAssetRegistryTag::OnGetExtraObjectTagsWithContext.AddLambda([](FAssetRegistryTagsContext Context)
	{
		for (UObject::FAssetRegistryTag& Tag : JointTextSyncHelpers::GetLinkTags(Context.GetObject()))
		{
			Context.AddTag(MoveTemp(Tag));
		}
	});
#endif
}

void FJointTextSync::UnregisterAssetRegistryTags(const FDelegateHandle Handle)
{
#if UE_VERSION_OLDER_THAN(5, 4, 0)
	UObject::FAssetRegistryTag::OnGetExtraObjectTags.Remove(Handle);
#else
	UObject::FAssetRegistryTag::OnGetExtraObjectTagsWithContext.Remove(Handle);
#endif
}

FString FJointTextSync::HashText(const FString& Text)
{
	FString Normalized = Text.Replace(TEXT("\r\n"), TEXT("\n"), ESearchCase::CaseSensitive);
	const FTCHARToUTF8 Utf8(*Normalized);
	return FMD5::HashBytes(reinterpret_cast<const uint8*>(Utf8.Get()), Utf8.Length());
}

FString FJointTextSync::GetRecordedHash(const FSoftObjectPath& Owner, const FString& FilePath, const bool bIncludeUnsaved)
{
	const TOptional<JointTextSyncHelpers::FRecordedSync> Record = JointTextSyncHelpers::FindRecordedSync(Owner, JointTextSyncHelpers::ToStateKey(FilePath), bIncludeUnsaved);
	return Record ? Record->DocumentHash : FString();
}

FString FJointTextSync::HashFile(const FString& FilePath)
{
	FString Text;
	return FFileHelper::LoadFileToString(Text, *FilePath) ? HashText(Text) : FString(TEXT("missing"));
}

TArray<FString> FJointTextSync::GetRecordedDependencies(const FSoftObjectPath& Owner, const FString& FilePath, const bool bIncludeUnsaved)
{
	TArray<FString> Dependencies;
	if (const TOptional<JointTextSyncHelpers::FRecordedSync> Record = JointTextSyncHelpers::FindRecordedSync(Owner, JointTextSyncHelpers::ToStateKey(FilePath), bIncludeUnsaved))
	{
		for (const TPair<FString, FString>& Dependency : Record->Dependencies) Dependencies.Add(JointTextSyncHelpers::ToAbsolute(Dependency.Key));
	}
	Dependencies.Sort();
	return Dependencies;
}

TArray<FString> FJointTextSync::GetChangedDependencies(const FSoftObjectPath& Owner, const FString& FilePath, const bool bIncludeUnsaved)
{
	const TOptional<JointTextSyncHelpers::FRecordedSync> Record = JointTextSyncHelpers::FindRecordedSync(Owner, JointTextSyncHelpers::ToStateKey(FilePath), bIncludeUnsaved);
	const TMap<FString, FString> Recorded = Record ? Record->Dependencies : TMap<FString, FString>();

	TArray<FString> Changed;
	for (const TPair<FString, FString>& Dependency : Recorded)
	{
		const FString Path = JointTextSyncHelpers::ToAbsolute(Dependency.Key);
		if (HashFile(Path) != Dependency.Value) Changed.Add(Path);
	}
	Changed.Sort();
	return Changed;
}

FOnJointSyncRecorded& FJointTextSync::OnSyncRecorded()
{
	static FOnJointSyncRecorded Delegate;
	return Delegate;
}

void FJointTextSync::RecordSyncedIfLinked(UJointManager* Manager, const FString& FilePath, const FString& Text, const TArray<FString>* Dependencies)
{
	const FString LinkedFile = GetLinkedFile(Manager);
	if (LinkedFile.IsEmpty() || LinkedFile != NormalizePath(FilePath)) return;

	const bool bUnsaved = Manager->GetPackage()->IsDirty();
	const FString GraphHash = JointTextSyncHelpers::GetCanonicalGraphHash(Manager);

	//Hash the dependencies before taking the lock.
	TMap<FString, FString> DependencyHashes;
	if (Dependencies)
	{
		for (const FString& Dependency : *Dependencies) DependencyHashes.Add(JointTextSyncHelpers::ToStateKey(Dependency), HashFile(Dependency));
	}

	const FString Key = JointTextSyncHelpers::ToStateKey(FilePath);
	const FSoftObjectPath Owner(Manager);
	{
		JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
		FScopeLock ScopeLock(&State.Lock);
		State.LoadIfNeeded();

		JointTextSyncHelpers::FRecordedSync Record{Owner, HashText(Text)};

		//A write reads no dependency: keep the ones of the last sync.
		if (Dependencies)
		{
			Record.Dependencies = MoveTemp(DependencyHashes);
		}
		else if (const JointTextSyncHelpers::FPendingSync* Previous = State.FindLatest(Owner, Key))
		{
			Record.Dependencies = Previous->Record.Dependencies;
		}
		else if (const UJointEdGraph* RootGraph = Manager->GetJointGraphAs<UJointEdGraph>())
		{
			Record.Dependencies = RootGraph->FileLink.SyncedDependencies;
		}

		if (bUnsaved)
		{
			State.PendingSyncs.Add(Key, {MoveTemp(Record), GraphHash});
		}
		else
		{
			//The saved asset holds what the file holds too: mirror it for the tools outside the engine.
			State.ForgetPending(Owner, Key);
			State.Mirror(Key, Record);
			State.CleanSyncs.Add(Key, {MoveTemp(Record), GraphHash});
		}
	}

	if (IsInGameThread()) OnSyncRecorded().Broadcast(Owner, LinkedFile);
}

bool FJointTextSync::MatchesPendingSync(UJointManager* Manager, const FString& FilePath, const FString& Text)
{
	FString ExpectedGraphHash;
	{
		JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
		FScopeLock ScopeLock(&State.Lock);

		const JointTextSyncHelpers::FPendingSync* Latest = State.FindLatest(FSoftObjectPath(Manager), JointTextSyncHelpers::ToStateKey(FilePath));
		if (!Latest || Latest->Record.DocumentHash != HashText(Text)) return false;
		ExpectedGraphHash = Latest->GraphHash;
	}

	return !ExpectedGraphHash.IsEmpty() && ExpectedGraphHash == JointTextSyncHelpers::GetCanonicalGraphHash(Manager);
}

void FJointTextSync::RecordSavedLink(UJointManager* Manager)
{
	const FString FilePath = GetLinkedFile(Manager);
	if (FilePath.IsEmpty() || Manager->GetPackage()->IsDirty()) return;

	const FJointSyncRecord Record = GetSyncRecord(Manager);
	const FString Key = JointTextSyncHelpers::ToStateKey(FilePath);
	const FSoftObjectPath Owner(Manager);

	JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
	FScopeLock ScopeLock(&State.Lock);
	State.LoadIfNeeded();

	//The last sync of the session is now the one the asset was saved with, or it didn't match the saved asset.
	const JointTextSyncHelpers::FPendingSync* Latest = State.FindLatest(Owner, Key);
	const bool bStored = Latest && Record == FJointSyncRecord{Latest->Record.DocumentHash, Latest->Record.Dependencies};
	if (bStored && Latest != State.FindClean(Owner, Key)) State.CleanSyncs.Add(Key, *Latest);
	State.ForgetPending(Owner, Key);

	if (Record.IsSet())
	{
		if (!bStored) State.CleanSyncs.Remove(Key);
		State.Mirror(Key, {Owner, Record.Hash, Record.Dependencies});
	}
	else if (State.ForgetSaved(Owner, Key))
	{
		State.Save();
	}
}

FJointSyncRecord FJointTextSync::GetSyncRecord(const FAssetData& AssetData)
{
	FString Value;
	return AssetData.GetTagValue(SyncRecordTag, Value) ? JointTextSyncHelpers::ParseSyncRecord(Value) : FJointSyncRecord();
}

FJointSyncRecord FJointTextSync::GetSyncRecord(const UJointManager* Manager)
{
	const FJointFileLink Link = GetLink(Manager);
	return Link.IsLinked() ? FJointSyncRecord{Link.SyncedHash, Link.SyncedDependencies} : FJointSyncRecord();
}

bool FJointTextSync::IsRecordedInSync(const FAssetData& AssetData)
{
	const FJointSyncRecord Record = GetSyncRecord(AssetData);
	const FString FilePath = GetLinkedFile(AssetData);
	if (!Record.IsSet() || FilePath.IsEmpty() || HashFile(FilePath) != Record.Hash) return false;

	for (const TPair<FString, FString>& Dependency : Record.Dependencies)
	{
		const FString Path = JointTextSyncHelpers::ToAbsolute(Dependency.Key);
		if (Path.IsEmpty() || HashFile(Path) != Dependency.Value) return false;
	}
	return true;
}

void FJointTextSync::StoreSyncRecord(UJointManager* Manager)
{
	UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
	if (!RootGraph || !RootGraph->FileLink.IsLinked() || !Manager->IsAsset()) return;

	//Only a sync that the manager and its file still match. Without one, the saved asset may differ from its file: no record.
	FJointSyncRecord Record;
	const FString FilePath = GetLinkedFile(Manager);
	FString Text;
	if (!FilePath.IsEmpty() && FFileHelper::LoadFileToString(Text, *FilePath) && MatchesPendingSync(Manager, FilePath, Text))
	{
		JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
		FScopeLock ScopeLock(&State.Lock);
		if (const JointTextSyncHelpers::FPendingSync* Latest = State.FindLatest(FSoftObjectPath(Manager), JointTextSyncHelpers::ToStateKey(FilePath)))
		{
			Record = {Latest->Record.DocumentHash, Latest->Record.Dependencies};
		}
	}

	FJointFileLink& Link = RootGraph->FileLink;
	Link.SyncedHash = MoveTemp(Record.Hash);
	Link.SyncedDependencies = MoveTemp(Record.Dependencies);
}

bool FJointTextSync::IsSyncRecordStored(const UJointManager* Manager)
{
	const FString FilePath = GetLinkedFile(Manager);
	if (FilePath.IsEmpty()) return true;

	JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
	FScopeLock ScopeLock(&State.Lock);
	const JointTextSyncHelpers::FPendingSync* Latest = State.FindLatest(FSoftObjectPath(Manager), JointTextSyncHelpers::ToStateKey(FilePath));
	return !Latest || GetSyncRecord(Manager) == FJointSyncRecord{Latest->Record.DocumentHash, Latest->Record.Dependencies};
}

FDelegateHandle FJointTextSync::RegisterSaveHook()
{
	return UPackage::PreSavePackageWithContextEvent.AddLambda([](UPackage* Package, FObjectPreSaveContext Context)
	{
		//An autosave is a copy elsewhere, and a procedural save (ex, a cook) is not the asset.
		if (!Package || Context.IsProceduralSave() || (Context.GetSaveFlags() & SAVE_FromAutosave)) return;

		if (UJointManager* Manager = FindObject<UJointManager>(Package, *FPackageName::GetShortName(Package))) StoreSyncRecord(Manager);
	});
}

void FJointTextSync::UnregisterSaveHook(const FDelegateHandle Handle)
{
	UPackage::PreSavePackageWithContextEvent.Remove(Handle);
}

void FJointTextSync::ForgetPendingSync(const FSoftObjectPath& Owner, const FString& FilePath)
{
	JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
	FScopeLock ScopeLock(&State.Lock);
	State.ForgetPending(Owner, JointTextSyncHelpers::ToStateKey(FilePath));
}

void FJointTextSync::UpdateManagerPath(const FSoftObjectPath& PreviousOwner, const FSoftObjectPath& NewOwner, const FString& RetainedFile)
{
	JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
	FScopeLock ScopeLock(&State.Lock);
	State.LoadIfNeeded();

	//The pending graph hash was computed using the old object path.
	for (auto It = State.PendingSyncs.CreateIterator(); It; ++It)
	{
		if (It.Value().Record.Owner == PreviousOwner) It.RemoveCurrent();
	}

	const FString RetainedKey = RetainedFile.IsEmpty() ? FString() : JointTextSyncHelpers::ToStateKey(RetainedFile);

	//A clean sync is kept for the retained link. Its graph hash names the old path: it can't be matched again.
	for (auto It = State.CleanSyncs.CreateIterator(); It; ++It)
	{
		if (It.Value().Record.Owner != PreviousOwner) continue;

		if (!NewOwner.IsNull() && It.Key() == RetainedKey)
		{
			It.Value().Record.Owner = NewOwner;
			It.Value().GraphHash.Reset();
		}
		else
		{
			It.RemoveCurrent();
		}
	}

	bool bSavedStateChanged = false;
	for (auto It = State.SavedSyncs.CreateIterator(); It; ++It)
	{
		if (It.Value().Owner != PreviousOwner) continue;

		if (!NewOwner.IsNull() && It.Key() == RetainedKey) It.Value().Owner = NewOwner;
		else It.RemoveCurrent();
		bSavedStateChanged = true;
	}
	if (bSavedStateChanged) State.Save();
}
