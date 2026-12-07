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
#include "UObject/SoftObjectPath.h"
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

	struct FRecordedSync
	{
		FSoftObjectPath Owner;
		FString DocumentHash;
	};

	struct FPendingSync
	{
		FRecordedSync Record;
		FString GraphHash;
	};

	/** Records indexed by project-relative document path and checked against the linked manager. */
	struct FState
	{
		static constexpr int32 Version = 2;

		FCriticalSection Lock;
		bool bLoaded = false;
		TMap<FString, FRecordedSync> SavedSyncs;
		TMap<FString, FPendingSync> PendingSyncs;

		void ForgetPending(const FSoftObjectPath& Owner, const FString& Key)
		{
			const FPendingSync* Pending = PendingSyncs.Find(Key);
			if (Pending && Pending->Record.Owner == Owner) PendingSyncs.Remove(Key);
		}

		bool ForgetSaved(const FSoftObjectPath& Owner, const FString& Key)
		{
			const FRecordedSync* Saved = SavedSyncs.Find(Key);
			return Saved && Saved->Owner == Owner && SavedSyncs.Remove(Key) > 0;
		}

		void RecordSaved(const FString& Key, const FSoftObjectPath& Owner, const FString& Hash)
		{
			PendingSyncs.Remove(Key);
			const FRecordedSync* Existing = SavedSyncs.Find(Key);
			if (Existing && Existing->Owner == Owner && Existing->DocumentHash == Hash) return;

			SavedSyncs.Add(Key, {Owner, Hash});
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
				if (!Owner.IsNull() && !Hash.IsEmpty()) SavedSyncs.Add(FString(*Pair.Key), {Owner, Hash});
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
		const FJointScriptResult Result = UJointScriptingLibrary::ExportJointManagerToText(Manager, FJointTextExportOptions(), Text);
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

	const FString PreviousFile = JointTextSyncHelpers::ToAbsolute(RootGraph->TextSource);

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
	RootGraph->TextSource = TextSource;
	//The mode belongs to the link. A new link is writable.
	RootGraph->bTextSourceReadOnly = false;
	Manager->MarkPackageDirty();

	return true;
}

bool FJointTextSync::IsReadOnlyDocument(const UJointManager* Manager, const FString& FilePath)
{
	const UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
	if (!RootGraph || !RootGraph->bTextSourceReadOnly) return false;

	const FString LinkedFile = GetLinkedFile(Manager);
	return !LinkedFile.IsEmpty() && FPaths::IsSamePath(LinkedFile, FilePath);
}

bool FJointTextSync::SetLinkReadOnly(UJointManager* Manager, const bool bReadOnly, FString& OutError)
{
	UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;

	if (!RootGraph || RootGraph->TextSource.IsEmpty())
	{
		OutError = TEXT("The Joint manager is not linked to a document.");
		return false;
	}

	if (RootGraph->bTextSourceReadOnly == bReadOnly) return true;

	RootGraph->Modify();
	RootGraph->bTextSourceReadOnly = bReadOnly;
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

FString FJointTextSync::GetRecordedHash(const FSoftObjectPath& Owner, const FString& FilePath, const bool bIncludeUnsaved)
{
	JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
	FScopeLock ScopeLock(&State.Lock);

	State.LoadIfNeeded();
	const FString Key = JointTextSyncHelpers::ToStateKey(FilePath);
	if (bIncludeUnsaved)
	{
		const JointTextSyncHelpers::FPendingSync* Pending = State.PendingSyncs.Find(Key);
		if (Pending && Pending->Record.Owner == Owner) return Pending->Record.DocumentHash;
	}

	const JointTextSyncHelpers::FRecordedSync* Saved = State.SavedSyncs.Find(Key);
	return Saved && Saved->Owner == Owner ? Saved->DocumentHash : FString();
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
	const FSoftObjectPath Owner(Manager);
	const FString Hash = HashText(Text);
	if (bUnsaved) State.PendingSyncs.Add(Key, {{Owner, Hash}, GraphHash});
	else State.RecordSaved(Key, Owner, Hash);
}

bool FJointTextSync::MatchesPendingSync(UJointManager* Manager, const FString& FilePath, const FString& Text)
{
	FString ExpectedGraphHash;
	{
		JointTextSyncHelpers::FState& State = JointTextSyncHelpers::GetState();
		FScopeLock ScopeLock(&State.Lock);

		const JointTextSyncHelpers::FPendingSync* Pending = State.PendingSyncs.Find(JointTextSyncHelpers::ToStateKey(FilePath));
		if (!Pending || Pending->Record.Owner != FSoftObjectPath(Manager) || Pending->Record.DocumentHash != HashText(Text)) return false;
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
