//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Text/JointTextSync.h"

#include "JointEdGraph.h"
#include "JointManager.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointTextDocument.h"
#include "HAL/FileManager.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Misc/SecureHash.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#if !UE_VERSION_OLDER_THAN(5, 4, 0)
#include "UObject/AssetRegistryTagsContext.h"
#endif
#include "UObject/UObjectIterator.h"

const FName FJointTextSync::AssetRegistryTag(TEXT("JointTextSource"));

namespace JointTextSyncHelpers
{
	TOptional<UObject::FAssetRegistryTag> GetSourceTag(const UObject* Object)
	{
		const UJointManager* Manager = Cast<UJointManager>(Object);
		const UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
		if (!RootGraph || RootGraph->TextSource.IsEmpty()) return {};

		return UObject::FAssetRegistryTag(FJointTextSync::AssetRegistryTag, RootGraph->TextSource, UObject::FAssetRegistryTag::TT_Alphabetical);
	}

	FString GetProjectDirectory()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	}

	FString ToAbsolute(const FString& ProjectRelativePath)
	{
		return ProjectRelativePath.IsEmpty() ? FString() : FJointTextSync::NormalizePath(GetProjectDirectory() / ProjectRelativePath);
	}

	FString GetStateFile()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectSavedDir() / TEXT("JointText/SyncState.json"));
	}

	struct FPendingSync
	{
		FString DocumentHash;
		FString GraphHash;
	};

	/** The sync record, keyed by the document path relative to the project directory. */
	struct FState
	{
		FCriticalSection Lock;
		bool bLoaded = false;
		TMap<FString, FString> SavedHashes;
		TMap<FString, FPendingSync> PendingSyncs;

		void RecordSaved(const FString& Key, const FString& Hash)
		{
			PendingSyncs.Remove(Key);
			if (const FString* Existing = SavedHashes.Find(Key); Existing && *Existing == Hash) return;
			SavedHashes.Add(Key, Hash);
			Save();
		}

		void LoadIfNeeded()
		{
			if (bLoaded) return;
			bLoaded = true;

			FString Text;
			if (!FFileHelper::LoadFileToString(Text, *GetStateFile())) return;

			TSharedPtr<FJsonObject> Root;
			if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid()) return;

			const TSharedPtr<FJsonObject>* Documents;
			if (!Root->TryGetObjectField(TEXT("documents"), Documents)) return;

			for (const auto& Pair : (*Documents)->Values)
			{
				FString Hash;
				if (Pair.Value->TryGetString(Hash)) SavedHashes.Add(FString(*Pair.Key), Hash);
			}
		}

		void Save() const
		{
			TArray<FString> Keys;
			SavedHashes.GetKeys(Keys);
			Keys.Sort();

			TSharedRef<FJsonObject> Documents = MakeShared<FJsonObject>();
			for (const FString& Key : Keys) Documents->SetStringField(Key, SavedHashes[Key]);

			TSharedRef<FJsonObject> Root = MakeShared<FJsonObject>();
			Root->SetStringField(TEXT("format"), TEXT("joint-text-sync-state"));
			Root->SetNumberField(TEXT("version"), 1);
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
		const FJointScriptResult Result = UJointScriptingLibrary::ExportJointManagerToText(Manager, FJointTextExportOptions(), Text);
		return Result.bSucceeded && Result.CountMessages(EJointScriptMessageSeverity::Error) == 0 ? FJointTextSync::HashText(Text) : FString();
	}

	FString FindConflictingLink(const UJointManager* Manager, const FString& FilePath)
	{
		TSet<FString> LoadedPackages;
		for (TObjectIterator<UJointManager> It; It; ++It)
		{
			if (It->HasAnyFlags(RF_ClassDefaultObject)) continue;

			const FString Package = It->GetPackage()->GetName();
			LoadedPackages.Add(Package);
			if (*It != Manager && FJointTextSync::GetLinkedFile(*It) == FilePath) return Package;
		}

		//A loaded manager's live link takes precedence over its saved Asset Registry tag.
		for (const TPair<FString, FString>& Link : UJointScriptingLibrary::GetLinkedJointManagers())
		{
			if (!LoadedPackages.Contains(Link.Key) && Link.Value == FilePath) return Link.Key;
		}

		return FString();
	}

	FString ToStateKey(const FString& FilePath)
	{
		FString Path = FJointTextSync::NormalizePath(FilePath);
		FPaths::MakePathRelativeTo(Path, *(GetProjectDirectory() / TEXT("")));
		return Path;
	}
}

FString FJointTextSync::NormalizePath(const FString& FilePath)
{
	FString Path = FPaths::ConvertRelativePathToFull(FilePath);
	FPaths::NormalizeFilename(Path);
	FPaths::CollapseRelativeDirectories(Path);
	return Path;
}

FString FJointTextSync::GetLinkedFile(const UJointManager* Manager)
{
	const UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
	return RootGraph ? JointTextSyncHelpers::ToAbsolute(RootGraph->TextSource) : FString();
}

FString FJointTextSync::GetLinkedFile(const FAssetData& AssetData)
{
	FString TextSource;
	return AssetData.GetTagValue(AssetRegistryTag, TextSource) ? JointTextSyncHelpers::ToAbsolute(TextSource) : FString();
}

bool FJointTextSync::SetLink(UJointManager* Manager, const FString& FilePath, FString& OutError)
{
	UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;

	if (!RootGraph)
	{
		OutError = TEXT("The Joint manager has no root graph.");
		return false;
	}

	FString TextSource;

	if (!FilePath.IsEmpty())
	{
		if (!FilePath.EndsWith(TEXT(".joint.json")))
		{
			OutError = TEXT("Linked Joint text documents must have the .joint.json extension.");
			return false;
		}

		const FString ProjectDirectory = JointTextSyncHelpers::GetProjectDirectory() / TEXT("");
		const FString FullPath = NormalizePath(FilePath);
		TextSource = FullPath;

		//Links are stored relative to the project, so they work in every checkout.
		if (!TextSource.StartsWith(ProjectDirectory) || !FPaths::MakePathRelativeTo(TextSource, *ProjectDirectory))
		{
			OutError = FString::Printf(TEXT("[%s] is outside the project directory. Linked documents must be inside the project."), *FilePath);
			return false;
		}

		const FString OtherAsset = JointTextSyncHelpers::FindConflictingLink(Manager, FullPath);
		if (!OtherAsset.IsEmpty())
		{
			OutError = FString::Printf(TEXT("[%s] is already linked to [%s]."), *FilePath, *OtherAsset);
			return false;
		}
	}

	if (RootGraph->TextSource == TextSource) return true;

	RootGraph->Modify();
	RootGraph->TextSource = TextSource;
	Manager->MarkPackageDirty();

	return true;
}

FDelegateHandle FJointTextSync::RegisterAssetRegistryTags()
{
#if UE_VERSION_OLDER_THAN(5, 4, 0)
	return UObject::FAssetRegistryTag::OnGetExtraObjectTags.AddLambda([](const UObject* Object, TArray<UObject::FAssetRegistryTag>& Tags)
	{
		if (TOptional<UObject::FAssetRegistryTag> Tag = JointTextSyncHelpers::GetSourceTag(Object))
		{
			Tags.Add(MoveTemp(Tag.GetValue()));
		}
	});
#else
	return UObject::FAssetRegistryTag::OnGetExtraObjectTagsWithContext.AddLambda([](FAssetRegistryTagsContext Context)
	{
		if (TOptional<UObject::FAssetRegistryTag> Tag = JointTextSyncHelpers::GetSourceTag(Context.GetObject()))
		{
			Context.AddTag(MoveTemp(Tag.GetValue()));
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

FString FJointTextSync::GetRecordedHash(const FString& FilePath, const bool bIncludeUnsaved)
{
	JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
	FScopeLock ScopeLock(&State.Lock);

	State.LoadIfNeeded();
	const FString Key = JointTextSyncHelpers::ToStateKey(FilePath);
	if (bIncludeUnsaved)
	{
		if (const JointTextSyncHelpers::FPendingSync* Pending = State.PendingSyncs.Find(Key)) return Pending->DocumentHash;
	}
	return State.SavedHashes.FindRef(Key);
}

void FJointTextSync::RecordSyncedIfLinked(UJointManager* Manager, const FString& FilePath, const FString& Text)
{
	const FString LinkedFile = GetLinkedFile(Manager);
	if (LinkedFile.IsEmpty() || LinkedFile != NormalizePath(FilePath)) return;

	const bool bUnsaved = Manager->GetPackage()->IsDirty();
	const FString GraphHash = bUnsaved ? JointTextSyncHelpers::GetCanonicalGraphHash(Manager) : FString();

	JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
	FScopeLock ScopeLock(&State.Lock);
	State.LoadIfNeeded();

	const FString Key = JointTextSyncHelpers::ToStateKey(FilePath);
	const FString Hash = HashText(Text);
	if (bUnsaved) State.PendingSyncs.Add(Key, {Hash, GraphHash});
	else State.RecordSaved(Key, Hash);
}

bool FJointTextSync::MatchesPendingSync(UJointManager* Manager, const FString& FilePath, const FString& Text)
{
	FString ExpectedGraphHash;
	{
		JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
		FScopeLock ScopeLock(&State.Lock);

		const JointTextSyncHelpers::FPendingSync* Pending = State.PendingSyncs.Find(JointTextSyncHelpers::ToStateKey(FilePath));
		if (!Pending || Pending->DocumentHash != HashText(Text)) return false;
		ExpectedGraphHash = Pending->GraphHash;
	}

	return !ExpectedGraphHash.IsEmpty() && ExpectedGraphHash == JointTextSyncHelpers::GetCanonicalGraphHash(Manager);
}

void FJointTextSync::RecordSavedLink(UJointManager* Manager)
{
	const FString FilePath = GetLinkedFile(Manager);
	if (FilePath.IsEmpty() || Manager->GetPackage()->IsDirty()) return;

	FString Text;
	if (FFileHelper::LoadFileToString(Text, *FilePath) && MatchesPendingSync(Manager, FilePath, Text))
	{
		RecordSyncedIfLinked(Manager, FilePath, Text);
	}
}

void FJointTextSync::ForgetSynced(const FString& FilePath)
{
	JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
	FScopeLock ScopeLock(&State.Lock);

	State.LoadIfNeeded();

	const FString Key = JointTextSyncHelpers::ToStateKey(FilePath);
	State.PendingSyncs.Remove(Key);
	if (State.SavedHashes.Remove(Key) > 0) State.Save();
}
