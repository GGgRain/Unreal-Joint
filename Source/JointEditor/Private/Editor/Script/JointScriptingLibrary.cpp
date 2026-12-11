//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/JointEngineCompat.h"
#include "Editor/Layout/JointGraphArranger.h"
#include "Editor/Script/JointScriptCall.h"
#include "Editor/Setting/JointFileRootSettings.h"

#include "Editor.h"
#include "FileHelpers.h"
#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointEdUtils.h"
#include "JointEditorFunctionLibrary.h"
#include "JointEditorSettings.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonObject.h"
#include "Editor/Text/JointCatalogExporter.h"
#include "Editor/Text/JointPinNames.h"
#include "Editor/Text/JointPropertyCodec.h"
#include "Editor/Text/JointTextApplier.h"
#include "Editor/Text/JointTextDocument.h"
#include "Editor/Text/JointTextReader.h"
#include "Editor/Text/JointTextSync.h"
#include "Editor/Text/JointTextSyncSubsystem.h"
#include "Editor/Text/JointTextWriter.h"
#include "HAL/FileManager.h"
#include "Logging/TokenizedMessage.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Node/JointFragment.h"
#include "Node/JointNodeBase.h"
#include "ScopedTransaction.h"
#include "UObject/CoreRedirects.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

FJointScriptResult FJointScriptResult::Success(const FString& InMessage)
{
	FJointScriptResult Result;
	Result.bSucceeded = true;
	Result.Message = InMessage;
	return Result;
}

FJointScriptResult FJointScriptResult::Failure(const EJointScriptErrorCode InErrorCode, const FString& InMessage)
{
	FJointScriptResult Result;
	Result.bSucceeded = false;
	Result.ErrorCode = InErrorCode;
	Result.Message = InMessage;
	return Result;
}

int32 FJointScriptResult::CountMessages(const EJointScriptMessageSeverity Severity) const
{
	return Messages.FilterByPredicate([Severity](const FJointScriptMessage& Msg) { return Msg.Severity == Severity; }).Num();
}

int32 FJointScriptResult::CountOperations() const
{
	if (Plan.IsEmpty()) return 0;

	TSharedPtr<FJsonObject> PlanObject;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Plan), PlanObject) || !PlanObject.IsValid()) return 0;

	const TArray<TSharedPtr<FJsonValue>>* Operations;
	return PlanObject->TryGetArrayField(TEXT("operations"), Operations) ? Operations->Num() : 0;
}

namespace JointScriptingLibraryHelpers
{
	EJointScriptMessageSeverity ToScriptSeverity(const EMessageSeverity::Type Severity)
	{
		//EMessageSeverity orders from the most severe to the least severe.
		if (Severity <= EMessageSeverity::Error) return EJointScriptMessageSeverity::Error;
		if (Severity <= EMessageSeverity::Warning) return EJointScriptMessageSeverity::Warning;
		return EJointScriptMessageSeverity::Info;
	}

	/**
	 * Write the text as UTF-8 without BOM. Skips the write when the file already holds the same text, so file watchers don't see a change.
	 */
	FJointScriptResult WriteTextFile(const FString& FilePath, const FString& Text)
	{
		FString ExistingText;

		if (FFileHelper::LoadFileToString(ExistingText, *FilePath) && ExistingText.Equals(Text, ESearchCase::CaseSensitive))
		{
			return FJointScriptResult::Success(FString::Printf(TEXT("Unchanged [%s]."), *FilePath));
		}

		IFileManager::Get().MakeDirectory(*FPaths::GetPath(FilePath), true);

		if (!FFileHelper::SaveStringToFile(Text, *FilePath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
		{
			return FJointScriptResult::Failure(EJointScriptErrorCode::Environment, FString::Printf(TEXT("Failed to write [%s]."), *FilePath));
		}

		return FJointScriptResult::Success(FString::Printf(TEXT("Wrote [%s]."), *FilePath));
	}

	/**
	 * Let the editor's sync follow a link change before the manager is saved.
	 */
	void NotifyLinkChanged(UJointManager* Manager)
	{
		if (UJointTextSyncSubsystem* SyncSubsystem = GEditor ? GEditor->GetEditorSubsystem<UJointTextSyncSubsystem>() : nullptr)
		{
			SyncSubsystem->UpdateLink(Manager);
		}
	}

	void CollectCompileMessages(UJointEdGraphNode* Node, TArray<FJointScriptMessage>& OutMessages)
	{
		const UJointNodeBase* NodeInstance = Node->GetCastedNodeInstance();
		const FGuid NodeGuid = NodeInstance ? NodeInstance->GetNodeGuid() : FGuid();

		for (const TSharedPtr<FTokenizedMessage>& CompileMessage : Node->CompileMessages)
		{
			if (!CompileMessage.IsValid()) continue;

			OutMessages.Emplace(ToScriptSeverity(CompileMessage->GetSeverity()), CompileMessage->ToText().ToString(), NodeGuid);
		}
	}

	FJointScriptResult NullManager()
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("The Joint manager is null."));
	}

	UJointManager* LoadManager(const FString& PackageName)
	{
		if (PackageName.IsEmpty()) return nullptr;
		if (!FindPackage(nullptr, *PackageName) && !FPackageName::DoesPackageExist(PackageName)) return nullptr;

		const FString ObjectPath = PackageName + TEXT(".") + FPackageName::GetShortName(PackageName);
		return LoadObject<UJointManager>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}

	/**
	 * A Joint manager with an empty root graph in the transient package: never saved, not in the content browser. Dry runs of documents whose asset doesn't exist use it.
	 */
	UJointManager* CreateTransientManager()
	{
		UJointManager* Manager = NewObject<UJointManager>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UJointManager::StaticClass(), TEXT("JointManager_Transient")), RF_Transactional);
		UJointManagerFactory::CreateDefaultRootGraphForJointManager(Manager);
		return Manager;
	}

	/**
	 * Remove a Joint manager the operation created, when the operation failed after creating it.
	 */
	void DeleteCreatedManager(UJointManager* Manager)
	{
		if (!Manager) return;

		UPackage* Package = Manager->GetPackage();
		FAssetRegistryModule::AssetDeleted(Manager);
		Manager->ClearFlags(RF_Public | RF_Standalone);
		Manager->MarkAsGarbage();
		Package->SetDirtyFlag(false);
		Package->MarkAsGarbage();
	}

	/**
	 * The file of an operation: the given one, else the linked file of the manager, else its default document.
	 */
	FString ResolveFile(const UJointManager* Manager, const FString& File)
	{
		if (!File.IsEmpty()) return FJointFileRoots::HasRoot(File) ? FJointFileRoots::ToFile(File) : FJointTextSync::NormalizePath(File);
		if (!Manager) return FString();

		const FJointFileLink Link = FJointTextSync::GetLink(Manager);
		if (Link.IsLinked()) return FJointTextSync::GetLinkedFile(Manager);
		return FJointTextSync::GetDefaultFile(Manager->GetPackage()->GetName());
	}

	/**
	 * Fails with RootMissing when the file of the operation (the given one, else the linked file) is under a root that can't be used on this machine.
	 * @return true when the file can be resolved.
	 */
	bool CheckRoot(const UJointManager* Manager, const FString& File, FJointScriptResult& OutResult)
	{
		const FString StoredPath = !File.IsEmpty() ? File : FJointTextSync::GetLink(Manager).File;
		if (StoredPath.IsEmpty() || !FJointFileRoots::HasRoot(StoredPath) || !FJointFileRoots::ToFile(StoredPath).IsEmpty()) return true;

		OutResult = FJointScriptResult::Failure(EJointScriptErrorCode::RootMissing, FJointFileRoots::DescribeUnresolved(StoredPath));
		OutResult.File = StoredPath;
		OutResult.Manager = const_cast<UJointManager*>(Manager);
		return false;
	}

	/**
	 * The Joint manager linked to the file: a loaded one by its live link first, else a saved one from the asset registry.
	 */
	UJointManager* FindManagerLinkedTo(const FString& File)
	{
		TSet<FString> LoadedPackages;
		for (TObjectIterator<UJointManager> It; It; ++It)
		{
			//Joint actors play a duplicate of their manager, which carries the link of its source. Only assets own a file.
			if (!It->IsAsset()) continue;

			LoadedPackages.Add(It->GetPackage()->GetName());
			if (FJointTextSync::IsLinkedFile(*It, File)) return *It;
		}

		for (const FJointLinkedManager& Linked : UJointScriptingLibrary::FindLinkedManagers(File))
		{
			if (!LoadedPackages.Contains(Linked.Asset)) return LoadManager(Linked.Asset);
		}

		return nullptr;
	}

	/**
	 * The package the joint-text document names in its "asset", or empty.
	 */
	FString GetDocumentPackage(const FString& Text)
	{
		TSharedPtr<FJsonObject> Root;
		FString Asset;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid() || !Root->TryGetStringField(TEXT("asset"), Asset)) return FString();
		return FPackageName::ObjectPathToPackageName(Asset);
	}

	/**
	 * Apply a joint-text document. The core of Apply, ApplyText and Validate.
	 * @param File The file the document was read from, or empty.
	 * @param Read How the file was read (its text on disk, its format and source map), or null for a document in memory.
	 */
	FJointScriptResult ApplyDocument(UJointManager* Manager, const FString& Text, const FJointApplyOptions& Options, const FString& File, const FJointFileRead* Read)
	{
		const FString FileText = Read ? Read->FileText : FString();

		FJointTextDocument Document;
		TArray<FJointScriptMessage> ReadMessages;

		if (!FJointTextReader::Read(Text, Document, ReadMessages))
		{
			FJointScriptResult Result = FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("The text is not a valid Joint text document. Nothing was changed."));
			Result.Messages = MoveTemp(ReadMessages);
			Result.File = File;
			return Result;
		}

		FJointTextApplyOptions TextOptions;
		TextOptions.bAllowAssetMismatch = Options.bAllowAssetMismatch;
		TextOptions.bCompile = true;

		bool bCreated = false;
		bool bTransient = false;
		const FString DocumentPackage = FPackageName::ObjectPathToPackageName(Document.Asset);

		if (!Manager)
		{
			if (DocumentPackage.IsEmpty())
			{
				FJointScriptResult Result = FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("The document has no \"asset\". Give the Joint manager to apply it to."));
				Result.File = File;
				return Result;
			}

			Manager = LoadManager(DocumentPackage);

			if (!Manager)
			{
				if (!Options.bCreateMissing)
				{
					FJointScriptResult Result = FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput,
						FString::Printf(TEXT("[%s] doesn't exist. Set bCreateMissing (-create) to create it."), *DocumentPackage));
					Result.File = File;
					return Result;
				}

				if (Options.bDryRun)
				{
					//No unsaved asset may appear at the real path for a dry run.
					Manager = CreateTransientManager();
					TextOptions.bAllowAssetMismatch = true;
					bTransient = true;
				}
				else
				{
					FJointScriptResult CreateResult;
					Manager = UJointScriptingLibrary::CreateManager(DocumentPackage, CreateResult);
					if (!Manager)
					{
						CreateResult.File = File;
						return CreateResult;
					}
					bCreated = true;
				}
			}
		}

		const FString Target = bTransient ? DocumentPackage : Manager->GetPathName();

		//A dry run applies, compiles and restores in one transaction that leaves the undo history as it was.
		//The nodes' records name the file, format and version they were read from.
		if (Read && !File.IsEmpty()) TextOptions.Origin = FJointTextSync::MakeNodeOrigin(Manager, File, Read->Format);

		FString Plan;
		FJointScriptResult Result = FJointTextApplier::Apply(Manager, Document, TextOptions, Plan, Options.bDryRun);
		Result.Messages.Insert(ReadMessages, 0);
		Result.Plan = Plan;
		Result.File = File;
		Result.Manager = bTransient ? nullptr : Manager;

		if (!Result.bSucceeded)
		{
			if (bCreated)
			{
				DeleteCreatedManager(Manager);
				Result.Manager = nullptr;
			}
			return Result;
		}

		const int32 OperationCount = Result.CountOperations();

		if (Options.bDryRun)
		{
			Result.Message = FString::Printf(TEXT("Dry run: %d operation(s) planned for [%s], and the result compiles. Nothing was changed."), OperationCount, *Target);
			return Result;
		}

		if (!File.IsEmpty() && FJointTextSync::IsLinkedFile(Manager, File)) FJointTextSync::RecordFormatVersion(Manager);

		//The manager now holds what the file holds, so the editor won't apply it again or refuse to export over it.
		if (!File.IsEmpty()) FJointTextSync::RecordSyncedIfLinked(Manager, File, FileText, Read ? &Read->Dependencies : nullptr);

		//Write the canonical document back with the guids and text keys the apply decided. An unsaved apply leaves it to the save of the asset.
		//The file is written over only when it is still what was applied, and only by a format that updates its files: a format that
		//only creates them (a DSL whose text is the source) keeps the file as it is, also for a manager the apply just created and linked.
		const bool bFormatUpdatesFiles = !Read || !Read->Format || Read->Format->GetDefaultObject<UJointFileFormat>()->WriteSupport == EJointFormatWrite::Full;
		if (Options.bSave && Options.bWriteBack && Read && bFormatUpdatesFiles && !FJointTextSync::IsReadOnlyDocument(Manager, File))
		{
			FString CurrentText;
			const bool bUnchanged = FFileHelper::LoadFileToString(CurrentText, *File) && CurrentText.Equals(FileText, ESearchCase::CaseSensitive);

			FJointExportOptions WriteOptions;
			WriteOptions.bOverwrite = bUnchanged;

			const FJointScriptResult WriteResult = bUnchanged ? UJointScriptingLibrary::Export(Manager, File, WriteOptions)
				: FJointScriptResult::Failure(EJointScriptErrorCode::Conflict, FString::Printf(TEXT("[%s] changed during the apply."), *File));

			if (!WriteResult.bSucceeded)
			{
				Result.bSucceeded = false;
				Result.ErrorCode = WriteResult.ErrorCode;
				Result.Message += TEXT(" The canonical document could not be written back: ") + WriteResult.Message;
				Result.Messages.Append(WriteResult.Messages);
			}
		}

		//Saved after the write back, so the asset records the file as written. An asset that holds its file already is saved when its record is not stored yet.
		if (Options.bSave && (OperationCount > 0 || bCreated || Manager->GetPackage()->IsDirty() || !FJointTextSync::IsSyncRecordStored(Manager)))
		{
			FJointScriptResult SaveResult = UJointScriptingLibrary::Save(Manager);
			if (!SaveResult.bSucceeded)
			{
				SaveResult.Messages.Insert(Result.Messages, 0);
				SaveResult.Plan = Result.Plan;
				SaveResult.File = File;
				SaveResult.Manager = Manager;
				return SaveResult;
			}
		}

		Result.bCreated = bCreated;
		if (bCreated && Result.bSucceeded) Result.Message = FString::Printf(TEXT("Created [%s]. %s"), *Manager->GetPathName(), *Result.Message);
		return Result;
	}
}

UJointManager* UJointScriptingLibrary::CreateManager(const FString& PackagePath, FJointScriptResult& OutResult)
{
	FText Reason;

	if (!FPackageName::IsValidLongPackageName(PackagePath, false, &Reason))
	{
		OutResult = FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("[%s] is not a valid package path: %s"), *PackagePath, *Reason.ToString()));
		return nullptr;
	}

	if (FindPackage(nullptr, *PackagePath) || FPackageName::DoesPackageExist(PackagePath))
	{
		OutResult = FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("An asset already exists at [%s]."), *PackagePath));
		return nullptr;
	}

	UPackage* Package = CreatePackage(*PackagePath);
	UJointManager* Manager = NewObject<UJointManager>(Package, *FPackageName::GetShortName(PackagePath), RF_Public | RF_Standalone | RF_Transactional);
	UJointManagerFactory::CreateDefaultRootGraphForJointManager(Manager);

	FAssetRegistryModule::AssetCreated(Manager);
	Package->MarkPackageDirty();

	OutResult = FJointScriptResult::Success(FString::Printf(TEXT("Created [%s]."), *Manager->GetPathName()));
	OutResult.Manager = Manager;
	return Manager;
}

FJointScriptResult UJointScriptingLibrary::Compile(UJointManager* Manager)
{
	if (!Manager) return JointScriptingLibraryHelpers::NullManager();

	UJointEdGraph* RootGraph = Manager->GetJointGraphAs<UJointEdGraph>();

	if (!RootGraph)
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput,
			FString::Printf(TEXT("Joint manager [%s] has no Joint graph."), *Manager->GetPathName()));
	}

	const TArray<UJointEdGraph*> Graphs = UJointEdGraph::GetAllGraphsFrom(Manager);

	//The editor compile only runs when the root graph has its message log (created by an opened Joint editor).
	//Use it when available so the opened editor shows the same result, and compile the nodes directly otherwise.
	const bool bUseEditorCompile = RootGraph->CompileResultPtr.IsValid();

	if (bUseEditorCompile)
	{
		RootGraph->CompileAllJointGraphFromRoot();
	}

	FJointScriptResult Result = FJointScriptResult::Success();
	Result.Manager = Manager;

	for (UJointEdGraph* Graph : Graphs)
	{
		if (!Graph) continue;

		for (UEdGraphNode* EdGraphNode : Graph->Nodes)
		{
			UJointEdGraphNode* CastedNode = Cast<UJointEdGraphNode>(EdGraphNode);

			if (!CastedNode) continue;

			TArray<UJointEdGraphNode*> NodesToCollect = {CastedNode};
			NodesToCollect.Append(CastedNode->GetAllSubNodesInHierarchy());

			for (UJointEdGraphNode* Node : NodesToCollect)
			{
				if (!Node) continue;

				if (!bUseEditorCompile) Node->CompileNode(nullptr);

				JointScriptingLibraryHelpers::CollectCompileMessages(Node, Result.Messages);
			}
		}
	}

	const int32 ErrorCount = Result.CountMessages(EJointScriptMessageSeverity::Error);
	const int32 WarningCount = Result.CountMessages(EJointScriptMessageSeverity::Warning);

	Result.Message = FString::Printf(TEXT("Compiled [%s]: %d error(s), %d warning(s)."), *Manager->GetPathName(), ErrorCount, WarningCount);

	if (ErrorCount > 0)
	{
		Result.bSucceeded = false;
		Result.ErrorCode = EJointScriptErrorCode::CompileFailed;
	}

	return Result;
}

FJointScriptResult UJointScriptingLibrary::Save(UJointManager* Manager)
{
	if (!Manager) return JointScriptingLibraryHelpers::NullManager();

	UPackage* Package = Manager->GetPackage();

	if (!Package || Package == GetTransientPackage() || Package->HasAnyFlags(RF_Transient))
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput,
			FString::Printf(TEXT("Joint manager [%s] is not in a savable package."), *Manager->GetPathName()));
	}

	FJointScriptResult Result = Compile(Manager);

	if (!Result.bSucceeded)
	{
		Result.Message = FString::Printf(TEXT("Not saved. %s"), *Result.Message);
		return Result;
	}

	if (!UEditorLoadingAndSavingUtils::SavePackages({Package}, false))
	{
		Result.bSucceeded = false;
		Result.ErrorCode = EJointScriptErrorCode::SaveFailed;
		Result.Message = FString::Printf(TEXT("Failed to save package [%s]."), *Package->GetName());
		return Result;
	}

	//The save stored the sync record on the link (FJointTextSync::StoreSyncRecord). Mirror it for the tools outside the engine.
	FJointTextSync::RecordSavedLink(Manager);

	Result.Message = FString::Printf(TEXT("Saved [%s]."), *Package->GetName());
	return Result;
}

FJointScriptResult UJointScriptingLibrary::ExportText(UJointManager* Manager, const FJointExportOptions& Options, FString& OutText)
{
	OutText.Reset();

	if (!Manager) return JointScriptingLibraryHelpers::NullManager();

	FJointTextExportOptions TextOptions;
	TextOptions.bIncludeLayout = Options.bIncludeLayout;

	FJointTextExportContext Context;
	FJointTextDocument Document;

	if (!FJointTextWriter::BuildDocument(Manager, TextOptions, Context, Document))
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput,
			FString::Printf(TEXT("Joint manager [%s] has no Joint graph."), *Manager->GetPathName()));
	}

	OutText = Document.ToJsonString();

	FJointScriptResult Result = FJointScriptResult::Success();
	Result.Manager = Manager;
	Result.Messages = MoveTemp(Context.Messages);
	Result.Message = FString::Printf(TEXT("Exported [%s]: %d warning(s), %d error(s)."),
		*Manager->GetPathName(),
		Result.CountMessages(EJointScriptMessageSeverity::Warning),
		Result.CountMessages(EJointScriptMessageSeverity::Error));

	return Result;
}

FJointScriptResult UJointScriptingLibrary::ApplyText(UJointManager* Manager, const FString& Text, const FJointApplyOptions& Options)
{
	return JointScriptingLibraryHelpers::ApplyDocument(Manager, Text, Options, FString(), nullptr);
}

FJointScriptResult UJointScriptingLibrary::Export(UJointManager* Manager, const FString& File, const FJointExportOptions& Options)
{
	using namespace JointScriptingLibraryHelpers;

	if (!Manager) return NullManager();

	FJointScriptResult RootResult;
	if (!CheckRoot(Manager, File, RootResult)) return RootResult;

	const FString FinalPath = ResolveFile(Manager, File);

	auto Fail = [&FinalPath, Manager](const EJointScriptErrorCode Code, const FString& Message)
	{
		FJointScriptResult Result = FJointScriptResult::Failure(Code, Message);
		Result.File = FinalPath;
		Result.Manager = Manager;
		return Result;
	};

	const bool bLinkedFile = FJointTextSync::IsLinkedFile(Manager, FinalPath);

	UClass* RequestedFormat = nullptr;
	if (!Options.Format.IsNull())
	{
		RequestedFormat = Options.Format.LoadSynchronous();
		if (!RequestedFormat || !RequestedFormat->IsChildOf(UJointFileFormat::StaticClass()) || RequestedFormat->HasAnyClassFlags(CLASS_Abstract))
		{
			return Fail(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("[%s] is not a Joint file format that can be used."), *Options.Format.ToString()));
		}
	}

	//The format that writes a file that is not linked: the given one, joint-text for .json, else the only one that matches the file.
	UClass* UnlinkedFormat = nullptr;

	if (bLinkedFile)
	{
		if (RequestedFormat && FJointTextSync::GetLink(Manager).Format != TSoftClassPtr<UJointFileFormat>(RequestedFormat))
		{
			return Fail(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("[%s] is linked with [%s]. Link it again to change its format."),
				*FinalPath, *FJointTextSync::GetLink(Manager).Format.ToString()));
		}

		FString Reason;
		if (!FJointTextSync::CanWriteFile(Manager, FinalPath, Reason)) return Fail(EJointScriptErrorCode::InvalidInput, Reason);
	}
	else
	{
		const FString OtherManager = FJointTextSync::FindOtherLinkedManager(Manager, FinalPath);
		if (!OtherManager.IsEmpty())
		{
			return Fail(EJointScriptErrorCode::Conflict, FString::Printf(TEXT("[%s] is linked to [%s], so it is not written from [%s]."), *FinalPath, *OtherManager, *Manager->GetName()));
		}

		FString FormatError;
		UnlinkedFormat = RequestedFormat ? RequestedFormat : FJointTextSync::FindUnlinkedFormat(FinalPath, FormatError);
		if (!UnlinkedFormat) return Fail(EJointScriptErrorCode::InvalidInput, FormatError);

		const EJointFormatWrite WriteSupport = UnlinkedFormat->GetDefaultObject<UJointFileFormat>()->WriteSupport;
		if (WriteSupport == EJointFormatWrite::None || (WriteSupport == EJointFormatWrite::CreateOnly && IFileManager::Get().FileExists(*FinalPath)))
		{
			return Fail(EJointScriptErrorCode::InvalidInput, WriteSupport == EJointFormatWrite::None
				? FString::Printf(TEXT("[%s] can't write files."), *UnlinkedFormat->GetName())
				: FString::Printf(TEXT("[%s] can only create [%s], not update it."), *UnlinkedFormat->GetName(), *FinalPath));
		}
	}

	FString Text;
	FJointScriptResult Result = ExportText(Manager, Options, Text);
	Result.File = FinalPath;

	if (!Result.bSucceeded) return Result;

	//Never overwrite silently.
	FString ExistingText;
	if (!Options.bOverwrite && FFileHelper::LoadFileToString(ExistingText, *FinalPath) && !ExistingText.TrimStartAndEnd().IsEmpty())
	{
		if (bLinkedFile)
		{
			//The file changed since the last sync: it may have changes the manager doesn't have.
			if (FJointTextSync::HashText(ExistingText) != FJointTextSync::GetRecordedHash(FSoftObjectPath(Manager), FinalPath)
				&& !FJointTextSync::MatchesPendingSync(Manager, FinalPath, ExistingText)
				&& Status(Manager, FinalPath).State != EJointLinkState::InSync)
			{
				return Fail(EJointScriptErrorCode::Conflict, FString::Printf(
					TEXT("[%s] has changes that are not in [%s], so it was not overwritten. Apply it to the asset, or export with bOverwrite (-force)."),
					*FinalPath, *Manager->GetName()));
			}
		}
		else if (UnlinkedFormat == UJointFileFormat_JointText::StaticClass()
			? GetDocumentPackage(ExistingText) != Manager->GetPackage()->GetName()
			: true)
		{
			//A file that is not linked is written over only when it is a joint-text document of this manager.
			return Fail(EJointScriptErrorCode::Conflict, FString::Printf(
				TEXT("[%s] exists and is not a document of [%s], so it was not overwritten. Export with bOverwrite (-force) to replace it."),
				*FinalPath, *Manager->GetName()));
		}
	}

	if (Options.bDryRun)
	{
		Result.Message = FString::Printf(TEXT("Dry run: [%s] can be written. Nothing was written."), *FinalPath);
		return Result;
	}

	FString FileText;
	const FJointScriptResult WriteResult = FJointTextSync::WriteFile(Manager, FinalPath, Text, FileText, UnlinkedFormat);

	if (WriteResult.bSucceeded) FJointTextSync::RecordSyncedIfLinked(Manager, FinalPath, FileText);

	Result.bSucceeded = WriteResult.bSucceeded;
	Result.ErrorCode = WriteResult.ErrorCode;
	Result.Message = WriteResult.Message;
	Result.Messages.Append(WriteResult.Messages);

	return Result;
}

FJointScriptResult UJointScriptingLibrary::Apply(UJointManager* Manager, const FString& File, const FJointApplyOptions& Options)
{
	using namespace JointScriptingLibraryHelpers;

	if (!Manager && File.IsEmpty())
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("Give a Joint manager, a file, or both."));
	}

	FJointScriptResult RootResult;
	if (!CheckRoot(Manager, File, RootResult)) return RootResult;

	const FString FinalPath = ResolveFile(Manager, File);
	if (!Manager) Manager = FindManagerLinkedTo(FinalPath);

	UClass* UnlinkedFormat = nullptr;
	if (!Options.Format.IsNull())
	{
		UnlinkedFormat = Options.Format.LoadSynchronous();
		if (!UnlinkedFormat) return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("The format [%s] doesn't exist."), *Options.Format.ToString()));
	}

	FJointFileRead Read;
	FJointScriptResult ReadResult = FJointTextSync::ReadFile(Manager, FinalPath, Read, Options.bAcceptFormatChange, UnlinkedFormat);

	if (!ReadResult.bSucceeded)
	{
		ReadResult.File = FinalPath;
		ReadResult.Manager = Manager;
		return ReadResult;
	}

	FJointScriptResult Result = ApplyDocument(Manager, Read.Document, Options, FinalPath, &Read);
	Result.Messages.Insert(ReadResult.Messages, 0);
	Result.Dependencies = Read.Dependencies;
	return Result;
}

FJointScriptResult UJointScriptingLibrary::Validate(UJointManager* Manager, const FString& File)
{
	FJointApplyOptions Options;
	Options.bDryRun = true;
	Options.bCreateMissing = true;

	FJointScriptResult Result = Apply(Manager, File, Options);
	if (Result.bSucceeded) Result.Message.ReplaceInline(TEXT("Dry run: "), TEXT("Valid: "), ESearchCase::CaseSensitive);
	return Result;
}

FJointScriptResult UJointScriptingLibrary::Status(UJointManager* Manager, const FString& File)
{
	using namespace JointScriptingLibraryHelpers;

	if (!Manager && File.IsEmpty())
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("Give a Joint manager, a file, or both."));
	}

	FJointScriptResult RootResult;
	if (!CheckRoot(Manager, File, RootResult))
	{
		RootResult.State = EJointLinkState::Error;
		return RootResult;
	}

	const FString FinalPath = ResolveFile(Manager, File);
	if (!Manager) Manager = FindManagerLinkedTo(FinalPath);

	FJointFileRead Read;

	auto Finish = [&FinalPath, &Read](FJointScriptResult Result, const EJointLinkState State, UJointManager* InManager)
	{
		Result.State = State;
		Result.File = FinalPath;
		Result.Manager = InManager;
		Result.Dependencies = Read.Dependencies;
		return Result;
	};

	if (!IFileManager::Get().FileExists(*FinalPath))
	{
		return Finish(FJointScriptResult::Success(FString::Printf(TEXT("[%s] doesn't exist."), *FinalPath)), EJointLinkState::MissingFile, Manager);
	}

	const FJointScriptResult ReadResult = FJointTextSync::ReadFile(Manager, FinalPath, Read);
	const FString& FileText = Read.FileText;
	const FString& DocumentText = Read.Document;

	if (!ReadResult.bSucceeded)
	{
		return Finish(ReadResult, ReadResult.ErrorCode == EJointScriptErrorCode::FormatChanged ? EJointLinkState::FormatChanged : EJointLinkState::Error, Manager);
	}

	FJointTextDocument Document;
	TArray<FJointScriptMessage> DocumentMessages;

	if (!FJointTextReader::Read(DocumentText, Document, DocumentMessages))
	{
		FJointScriptResult Result = FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("The file is not a valid Joint text document."));
		Result.Messages = MoveTemp(DocumentMessages);
		return Finish(Result, EJointLinkState::Error, Manager);
	}

	if (!Manager)
	{
		const FString PackageName = FPackageName::ObjectPathToPackageName(Document.Asset);
		Manager = LoadManager(PackageName);

		if (!Manager)
		{
			return Finish(FJointScriptResult::Success(FString::Printf(TEXT("[%s] doesn't exist."), *PackageName)), EJointLinkState::MissingAsset, nullptr);
		}
	}

	//Only plan: a status changes nothing.
	FJointTextApplyOptions PlanOptions;
	PlanOptions.bDryRun = true;
	PlanOptions.bCompile = false;

	FString Plan;
	FJointScriptResult Result = FJointTextApplier::Apply(Manager, Document, PlanOptions, Plan);
	Result.Messages.Insert(ReadResult.Messages, 0);
	Result.Messages.Insert(DocumentMessages, 0);
	Result.Plan = Plan;

	if (!Result.bSucceeded) return Finish(Result, EJointLinkState::Error, Manager);

	const int32 OperationCount = Result.CountOperations();

	if (OperationCount == 0)
	{
		FJointTextSync::RecordSyncedIfLinked(Manager, FinalPath, FileText, &Read.Dependencies);
		Result.Message = FString::Printf(TEXT("[%s] is in sync with [%s]."), *Manager->GetPathName(), *FinalPath);
		return Finish(Result, EJointLinkState::InSync, Manager);
	}

	Result.Message = FString::Printf(TEXT("[%s] differs from [%s]: %d operation(s) would apply the file."), *Manager->GetPathName(), *FinalPath, OperationCount);
	return Finish(Result, EJointLinkState::Drift, Manager);
}

FJointScriptResult UJointScriptingLibrary::Link(UJointManager* Manager, const FString& File, const FJointLinkOptions& Options)
{
	if (!Manager) return JointScriptingLibraryHelpers::NullManager();

	UClass* Format = nullptr;
	if (!Options.Format.IsNull())
	{
		Format = Options.Format.LoadSynchronous();
		if (!Format)
		{
			return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("The format [%s] doesn't exist."), *Options.Format.ToString()));
		}
	}

	if (!File.IsEmpty() && FJointFileRoots::HasRoot(File) && FJointFileRoots::ToFile(File).IsEmpty())
	{
		FJointScriptResult Result = FJointScriptResult::Failure(EJointScriptErrorCode::RootMissing, FJointFileRoots::DescribeUnresolved(File));
		Result.File = File;
		return Result;
	}

	const FString FinalPath = File.IsEmpty()
		? FJointTextSync::GetDefaultFile(Manager->GetPackage()->GetName())
		: FJointFileRoots::HasRoot(File) ? FJointFileRoots::ToFile(File) : FJointTextSync::NormalizePath(File);

	FString Error;
	if (!FJointTextSync::SetLink(Manager, FinalPath, Error, Format, &Options.FormatOptions))
	{
		FJointScriptResult Result = FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, Error);
		Result.File = FinalPath;
		return Result;
	}

	if (FJointTextSync::GetLink(Manager).bReadOnly != Options.bReadOnly) FJointTextSync::SetLinkReadOnly(Manager, Options.bReadOnly, Error);

	JointScriptingLibraryHelpers::NotifyLinkChanged(Manager);

	const FJointFileLink NewLink = GetLink(Manager);
	FJointScriptResult Result = FJointScriptResult::Success(FString::Printf(TEXT("Linked [%s] to [%s] with [%s] version %d%s."),
		*Manager->GetPathName(), *FinalPath, *NewLink.Format.GetAssetName(), NewLink.FormatVersion, NewLink.bReadOnly ? TEXT(", read only") : TEXT("")));
	Result.File = FinalPath;
	Result.Manager = Manager;

	if (!IFileManager::Get().FileExists(*FinalPath))
	{
		FString Reason;
		if (!FJointTextSync::CanWriteFile(Manager, FinalPath, Reason))
		{
			Result.Messages.Emplace(EJointScriptMessageSeverity::Warning, TEXT("The file doesn't exist and was not written: ") + Reason);
			return Result;
		}

		const FJointScriptResult ExportResult = Export(Manager, FinalPath, FJointExportOptions());
		Result.Messages = ExportResult.Messages;

		if (!ExportResult.bSucceeded)
		{
			Result.bSucceeded = false;
			Result.ErrorCode = ExportResult.ErrorCode;
			Result.Message += TEXT(" ") + ExportResult.Message;
		}

		return Result;
	}

	//Linking never overwrites or applies an existing file. It is recorded as synced only when it matches the manager.
	const FJointScriptResult StatusResult = Status(Manager, FinalPath);

	if (StatusResult.State != EJointLinkState::InSync)
	{
		Result.Messages.Emplace(EJointScriptMessageSeverity::Warning,
			FJointTextSync::IsReadOnlyDocument(Manager, FinalPath)
				? TEXT("The read only file differs from the manager. Apply it to the manager.")
				: TEXT("The file differs from the manager. Apply it to the manager, or export the manager over it."));
		if (!StatusResult.bSucceeded) Result.Messages.Emplace(EJointScriptMessageSeverity::Warning, StatusResult.Message);
		Result.Messages.Append(StatusResult.Messages);
	}

	return Result;
}

FJointScriptResult UJointScriptingLibrary::Unlink(UJointManager* Manager)
{
	if (!Manager) return JointScriptingLibraryHelpers::NullManager();

	FString Error;
	if (!FJointTextSync::SetLink(Manager, FString(), Error))
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, Error);
	}

	JointScriptingLibraryHelpers::NotifyLinkChanged(Manager);

	FJointScriptResult Result = FJointScriptResult::Success(FString::Printf(TEXT("Unlinked [%s]."), *Manager->GetPathName()));
	Result.Manager = Manager;
	return Result;
}

FJointScriptResult UJointScriptingLibrary::ArrangeNodes(UJointManager* Manager)
{
	if (!Manager) return JointScriptingLibraryHelpers::NullManager();

	int32 NodeCount = 0;
	int32 GraphCount = 0;
	for (UJointEdGraph* Graph : UJointEdGraph::GetAllGraphsFrom(Manager))
	{
		NodeCount += FJointGraphArranger::ArrangeNodes(Graph);
		++GraphCount;
	}

	FJointScriptResult Result = FJointScriptResult::Success(FString::Printf(TEXT("Arranged %d node(s) in %d graph(s) of [%s]."), NodeCount, GraphCount, *Manager->GetPathName()));
	Result.Manager = Manager;
	return Result;
}

FJointFileLink UJointScriptingLibrary::GetLink(const UJointManager* Manager)
{
	return FJointTextSync::GetLink(Manager);
}

FJointNodeRecordInfo UJointScriptingLibrary::GetNodeRecord(const UJointManager* Manager, const FGuid& NodeGuid)
{
	return FJointTextSync::GetNodeRecord(Manager, NodeGuid, true);
}

TArray<FJointLinkedManager> UJointScriptingLibrary::FindLinkedManagers(const FString& File)
{
	//Commandlets (ex, a Python script run headless) don't scan the assets on startup.
	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	if (IsRunningCommandlet()) AssetRegistry.SearchAllAssets(true);
	AssetRegistry.WaitForCompletion();

	TArray<FAssetData> AssetDatas;
	FJointEdUtils::GetAssetOfType<UJointManager>(AssetDatas, true);

	const FString FilePath = File.IsEmpty() ? FString() : FJointFileRoots::HasRoot(File) ? FJointFileRoots::ToFile(File) : FJointTextSync::NormalizePath(File);
	const FString StoredPath = File.IsEmpty() ? FString() : FJointFileRoots::MakeStoredPathOrAbsolute(FilePath.IsEmpty() ? File : FilePath);
	TArray<FJointLinkedManager> Linked;

	for (const FAssetData& AssetData : AssetDatas)
	{
		const FJointFileLink Link = FJointTextSync::GetLink(AssetData);
		if (!Link.IsLinked()) continue;

		FJointLinkedManager& Entry = Linked.AddDefaulted_GetRef();
		Entry.Asset = AssetData.PackageName.ToString();
		Entry.File = FJointTextSync::GetLinkedFile(AssetData);
		Entry.StoredFile = Link.File;
		Entry.Format = Link.Format;

		const FJointResolvedPath Resolved = FJointFileRoots::Resolve(Link.File);
		Entry.Root = Resolved.Root;
		Entry.RootState = Resolved.State;

		//A link whose root has no folder here is matched by its stored path.
		if (File.IsEmpty()) continue;
		const bool bSameFile = Entry.File.IsEmpty() ? Link.File == StoredPath : !FilePath.IsEmpty() && FPaths::IsSamePath(Entry.File, FilePath);
		if (!bSameFile) Linked.Pop();
	}

	Linked.Sort([](const FJointLinkedManager& A, const FJointLinkedManager& B) { return A.Asset < B.Asset; });
	return Linked;
}

namespace JointScriptingLibraryGraphHelpers
{
	FString DescribeNode(const UEdGraphNode* Node)
	{
		if (!Node) return TEXT("None");

		const UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(Node);
		const UJointNodeBase* Instance = JointEdNode ? JointEdNode->GetCastedNodeInstance() : nullptr;
		return Instance ? FString::Printf(TEXT("%s (%s)"), *Instance->GetClass()->GetName(), *Instance->GetNodeGuid().ToString(EGuidFormats::DigitsWithHyphens)) : Node->GetName();
	}

	FString DescribePins(UEdGraphNode* Node, const EEdGraphPinDirection Direction)
	{
		TArray<FString> Names;
		for (UEdGraphPin* Pin : FJointPinNames::GetPins(Node))
		{
			if (Pin->Direction == Direction) Names.Add(FJointPinNames::GetPinName(Pin));
		}
		return Names.IsEmpty() ? FString(TEXT("none")) : FString::Join(Names, TEXT(", "));
	}

	/** The output pin From.FromPin and the input pin To.ToPin of the same graph, or a failure that says why not. */
	bool ResolveLinkPins(UEdGraphNode* From, const FString& FromPin, UEdGraphNode* To, const FString& ToPin, UEdGraphPin*& OutFrom, UEdGraphPin*& OutTo, FJointScriptResult& OutFailure)
	{
		if (!From || !To)
		{
			OutFailure = FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("Both nodes are needed."));
			return false;
		}

		auto Resolve = [&OutFailure](UEdGraphNode* Node, const FString& PinName, const EEdGraphPinDirection Direction) -> UEdGraphPin*
		{
			FString Error;
			if (UEdGraphPin* Pin = FJointPinNames::ResolvePin(Node, PinName, Direction, &Error)) return Pin;

			const TCHAR* Side = Direction == EGPD_Output ? TEXT("output") : TEXT("input");
			OutFailure = FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, Error.IsEmpty()
				? FString::Printf(TEXT("[%s] has no %s pin [%s]. Its %s pins: %s."), *DescribeNode(Node), Side, *PinName, Side, *DescribePins(Node, Direction))
				: FString::Printf(TEXT("[%s]: %s"), *DescribeNode(Node), *Error));
			return nullptr;
		};

		OutFrom = Resolve(From, FromPin, EGPD_Output);
		if (!OutFrom) return false;

		OutTo = Resolve(To, ToPin, EGPD_Input);
		if (!OutTo) return false;

		if (OutFrom->GetOwningNode()->GetGraph() != OutTo->GetOwningNode()->GetGraph())
		{
			OutFailure = FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("[%s] and [%s] are in different graphs. Links stay in a graph: link through the tunnel nodes of a sub graph."),
				*DescribeNode(From), *DescribeNode(To)));
			return false;
		}

		return true;
	}

	UJointManager* GetManager(const UEdGraphNode* Node)
	{
		const UJointEdGraph* Graph = Node ? Cast<UJointEdGraph>(Node->GetGraph()) : nullptr;
		return Graph ? Graph->GetJointManager() : nullptr;
	}

	/** Every Joint editor node of the Joint manager, the fragments included. */
	TArray<UJointEdGraphNode*> GetAllNodes(UJointManager* Manager)
	{
		TArray<UJointEdGraphNode*> Nodes;
		for (UJointEdGraph* Graph : UJointEdGraph::GetAllGraphsFrom(Manager))
		{
			if (!Graph) continue;

			for (UEdGraphNode* EdNode : Graph->Nodes)
			{
				UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(EdNode);
				if (!JointEdNode) continue;

				Nodes.Add(JointEdNode);
				Nodes.Append(JointEdNode->GetAllSubNodesInHierarchy());
			}
		}
		return Nodes;
	}

	/** A node saved with a node class that can't be loaded. */
	bool HasMissingClass(UJointEdGraphNode* Node)
	{
		return Node && !Node->GetCastedNodeInstance() && !Node->NodeClassData.GetClassName().IsEmpty() && !Node->NodeClassData.GetClass(true);
	}
}

TArray<FJointScriptPin> UJointScriptingLibrary::GetNodePins(UEdGraphNode* Node)
{
	TArray<FJointScriptPin> Pins;

	for (UEdGraphPin* Pin : FJointPinNames::GetPins(Node))
	{
		FJointScriptPin& Entry = Pins.AddDefaulted_GetRef();
		Entry.Name = FJointPinNames::GetPinName(Pin);
		Entry.bIsOutput = Pin->Direction == EGPD_Output;

		for (const UEdGraphPin* Linked : Pin->LinkedTo)
		{
			if (!Linked) continue;

			FJointScriptPinLink& Link = Entry.Links.AddDefaulted_GetRef();
			Link.Node = FJointPinNames::GetDataOwner(Linked);
			Link.Pin = FJointPinNames::GetPinName(Linked);
		}
	}

	return Pins;
}

FJointScriptResult UJointScriptingLibrary::LinkNodes(UEdGraphNode* From, const FString& FromPin, UEdGraphNode* To, const FString& ToPin)
{
	using namespace JointScriptingLibraryGraphHelpers;

	UEdGraphPin* OutputPin = nullptr;
	UEdGraphPin* InputPin = nullptr;
	FJointScriptResult Failure;
	if (!ResolveLinkPins(From, FromPin, To, ToPin, OutputPin, InputPin, Failure)) return Failure;

	const FString Description = FString::Printf(TEXT("%s.%s -> %s.%s"), *DescribeNode(From), *FromPin, *DescribeNode(To), *ToPin);
	FJointScriptResult Result = FJointScriptResult::Success();
	Result.Manager = GetManager(From);

	if (OutputPin->LinkedTo.Contains(InputPin))
	{
		Result.Message = FString::Printf(TEXT("Already linked: %s."), *Description);
		return Result;
	}

	const FScopedTransaction Transaction(NSLOCTEXT("JointScripting", "LinkNodes", "Link Joint Nodes"));

	if (!UJointEditorFunctionLibrary::TryMakeConnectionBetweenPins(OutputPin, InputPin) || !OutputPin->LinkedTo.Contains(InputPin))
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("The graph doesn't allow the link %s."), *Description));
	}

	if (Result.Manager) Result.Manager->MarkPackageDirty();
	Result.Message = FString::Printf(TEXT("Linked %s."), *Description);
	return Result;
}

FJointScriptResult UJointScriptingLibrary::UnlinkNodes(UEdGraphNode* From, const FString& FromPin, UEdGraphNode* To, const FString& ToPin)
{
	using namespace JointScriptingLibraryGraphHelpers;

	UEdGraphPin* OutputPin = nullptr;
	UEdGraphPin* InputPin = nullptr;
	FJointScriptResult Failure;
	if (!ResolveLinkPins(From, FromPin, To, ToPin, OutputPin, InputPin, Failure)) return Failure;

	const FString Description = FString::Printf(TEXT("%s.%s -> %s.%s"), *DescribeNode(From), *FromPin, *DescribeNode(To), *ToPin);
	FJointScriptResult Result = FJointScriptResult::Success();
	Result.Manager = GetManager(From);

	if (!OutputPin->LinkedTo.Contains(InputPin))
	{
		Result.Message = FString::Printf(TEXT("Not linked: %s."), *Description);
		return Result;
	}

	const FScopedTransaction Transaction(NSLOCTEXT("JointScripting", "UnlinkNodes", "Unlink Joint Nodes"));

	OutputPin->GetOwningNode()->Modify();
	InputPin->GetOwningNode()->Modify();
	OutputPin->BreakLinkTo(InputPin);
	OutputPin->GetOwningNode()->NodeConnectionListChanged();
	InputPin->GetOwningNode()->NodeConnectionListChanged();

	if (Result.Manager) Result.Manager->MarkPackageDirty();
	Result.Message = FString::Printf(TEXT("Unlinked %s."), *Description);
	return Result;
}

TArray<FJointMissingNodeClass> UJointScriptingLibrary::GetMissingNodeClasses(UJointManager* Manager)
{
	using namespace JointScriptingLibraryGraphHelpers;

	TArray<UJointManager*> Managers;

	if (Manager)
	{
		Managers.Add(Manager);
	}
	else
	{
		IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
		if (IsRunningCommandlet()) AssetRegistry.SearchAllAssets(true);
		AssetRegistry.WaitForCompletion();

		TArray<FAssetData> AssetDatas;
		FJointEdUtils::GetAssetOfType<UJointManager>(AssetDatas, true);

		for (const FAssetData& AssetData : AssetDatas)
		{
			if (UJointManager* Loaded = Cast<UJointManager>(AssetData.GetAsset())) Managers.Add(Loaded);
		}
	}

	TArray<FJointMissingNodeClass> Missing;

	for (UJointManager* Each : Managers)
	{
		for (UJointEdGraphNode* Node : GetAllNodes(Each))
		{
			if (!HasMissingClass(Node)) continue;

			const FString ClassName = Node->NodeClassData.GetClassName();
			const FString PackageName = Node->NodeClassData.GetPackageName();

			FJointMissingNodeClass* Entry = Missing.FindByPredicate([&](const FJointMissingNodeClass& Other) { return Other.ClassName == ClassName && Other.PackageName == PackageName; });
			if (!Entry)
			{
				Entry = &Missing.AddDefaulted_GetRef();
				Entry->ClassName = ClassName;
				Entry->PackageName = PackageName;
			}

			++Entry->NodeCount;
			Entry->Managers.AddUnique(Each->GetPackage()->GetName());
		}
	}

	return Missing;
}

FJointScriptResult UJointScriptingLibrary::RedirectNodeClass(const FString& OldClass, TSubclassOf<UJointNodeBase> NewClass)
{
	if (!NewClass) return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("The new class is needed."));

	FString PackageName;
	FString ClassName = OldClass.TrimStartAndEnd();
	if (ClassName.Contains(TEXT(".")))
	{
		ClassName.Split(TEXT("."), &PackageName, &ClassName, ESearchCase::CaseSensitive, ESearchDir::FromEnd);
	}

	if (ClassName.IsEmpty() || !FName::IsValidXName(ClassName, INVALID_OBJECTNAME_CHARACTERS))
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("[%s] is not a class name or path."), *OldClass));
	}

	if (NewClass->GetName() == ClassName && (PackageName.IsEmpty() || NewClass->GetOutermost()->GetName() == PackageName))
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("The old and the new class are the same."));
	}

	UJointEditorSettings* Settings = UJointEditorSettings::Get();
	if (!Settings) return FJointScriptResult::Failure(EJointScriptErrorCode::Environment, TEXT("The Joint editor settings are not available."));

	const FCoreRedirectObjectName OldName(FName(*ClassName), NAME_None, PackageName.IsEmpty() ? NAME_None : FName(*PackageName));
	const FCoreRedirectObjectName NewName(NewClass);

	Settings->AddCoreRedirect(FJointCoreRedirect(OldName, NewName));

	//Packages loaded from now on use it.
	TArray<FCoreRedirect> Redirects = {FCoreRedirect(ECoreRedirectFlags::Type_Class, OldName, NewName)};
	FCoreRedirects::AddRedirectList(Redirects, TEXT("JointCoreRedirect"));

	return FJointScriptResult::Success(FString::Printf(TEXT("Redirected node class [%s] to [%s] (Joint editor settings). Joint managers loaded from now on use it; restart the editor, or run the commandlet again, for the ones already loaded."),
		*OldClass, *NewClass->GetPathName()));
}

FJointScriptResult UJointScriptingLibrary::ReplaceNodeClass(UJointManager* Manager, const FString& OldClass, TSubclassOf<UJointNodeBase> NewClass)
{
	using namespace JointScriptingLibraryGraphHelpers;

	if (!Manager) return JointScriptingLibraryHelpers::NullManager();
	if (!NewClass || NewClass->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated))
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("The new class must be a concrete Joint node class."));
	}

	const FString Old = OldClass.TrimStartAndEnd();
	auto Matches = [&Old](UJointEdGraphNode* Node)
	{
		if (const UJointNodeBase* Instance = Node->GetCastedNodeInstance())
		{
			const UClass* Class = Instance->GetClass();
			return Class->GetPathName() == Old || Class->GetName() == Old || (Old.StartsWith(TEXT("U")) && Class->GetName() == Old.Mid(1));
		}

		return HasMissingClass(Node) && (Node->NodeClassData.GetClassName() == Old || Node->NodeClassData.GetPackageName() + TEXT(".") + Node->NodeClassData.GetClassName() == Old);
	};

	TArray<UJointEdGraphNode*> Nodes;
	for (UJointEdGraphNode* Node : GetAllNodes(Manager))
	{
		if (Matches(Node)) Nodes.Add(Node);
	}

	if (Nodes.IsEmpty())
	{
		FJointScriptResult Result = FJointScriptResult::Success(FString::Printf(TEXT("No node of class [%s] in [%s]."), *Old, *Manager->GetPathName()));
		Result.Manager = Manager;
		return Result;
	}

	//Check every node first: nothing changes when one can't take the class.
	const bool bIsFragmentClass = NewClass->IsChildOf(UJointFragment::StaticClass());
	for (UJointEdGraphNode* Node : Nodes)
	{
		const bool bIsFragment = Node->ParentNode != nullptr;
		if (bIsFragment != bIsFragmentClass)
		{
			return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("[%s] is a %s, and [%s] is not a %s class."),
				*DescribeNode(Node), bIsFragment ? TEXT("fragment") : TEXT("top level node"), *NewClass->GetName(), bIsFragment ? TEXT("fragment") : TEXT("base node")));
		}

		if (!Node->CanReplaceNodeClass() || !Node->CanPerformReplaceNodeClassTo(NewClass))
		{
			return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("The editor node of [%s] (%s) doesn't take the class [%s]."),
				*DescribeNode(Node), *Node->GetClass()->GetName(), *NewClass->GetName()));
		}
	}

	int32 LostValues = 0;
	{
		const FScopedTransaction Transaction(NSLOCTEXT("JointScripting", "ReplaceNodeClass", "Replace Joint Node Class"));
		Manager->Modify();

		for (UJointEdGraphNode* Node : Nodes)
		{
			Node->Modify();
			if (!Node->GetCastedNodeInstance()) ++LostValues;

			Node->ReplaceNodeClassTo(NewClass);
			Node->UpdateNodeClassData();

			//A node whose class couldn't be loaded had no guid to copy.
			if (const UJointNodeBase* Instance = Node->GetCastedNodeInstance(); Instance && !Instance->GetNodeGuid().IsValid()) Node->SetNodeInstanceGuid(FGuid::NewGuid());
		}

		for (UJointEdGraph* Graph : UJointEdGraph::GetAllGraphsFrom(Manager))
		{
			if (Graph) Graph->NotifyGraphChanged();
		}

		Manager->MarkPackageDirty();
	}

	FJointScriptResult Result = Compile(Manager);
	const FString Replaced = FString::Printf(TEXT("Replaced the class of %d node(s) of [%s] with [%s]%s."), Nodes.Num(), *Manager->GetPathName(), *NewClass->GetName(),
		LostValues > 0 ? *FString::Printf(TEXT(" (%d had a class that can't be loaded: they have the defaults of the new class and new guids)"), LostValues) : TEXT(""));
	Result.Message = Replaced + TEXT(" ") + Result.Message;
	return Result;
}

TArray<FJointFileRootInfo> UJointScriptingLibrary::GetFileRoots()
{
	TArray<FString> StoredPaths;
	for (const FJointLinkedManager& Linked : FindLinkedManagers(FString())) StoredPaths.Add(Linked.StoredFile);
	return FJointFileRoots::GetRoots(StoredPaths);
}

FJointResolvedPath UJointScriptingLibrary::ResolveStoredPath(const FString& StoredPath)
{
	return FJointFileRoots::Resolve(StoredPath);
}

bool UJointScriptingLibrary::MakeStoredPath(const FString& File, FString& OutStoredPath, FString& OutRoot)
{
	return FJointFileRoots::MakeStoredPath(File, OutStoredPath, OutRoot);
}

FJointScriptResult UJointScriptingLibrary::RemoveFileRoot(const FString& Root)
{
	FString Error;
	if (!FJointFileRoots::RemoveRoot(Root, Error)) return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, Error);
	return FJointScriptResult::Success(FString::Printf(TEXT("Removed the file root {%s}. Links under it can't be resolved until it is declared again or another root takes it as an alias."), *Root));
}

FJointScriptResult UJointScriptingLibrary::AddFileRootAlias(const FString& Root, const FString& Alias)
{
	FString Error;
	if (!FJointFileRoots::AddAlias(Root, Alias, Error)) return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, Error);

	const FJointFileRootInfo Info = FJointFileRoots::GetRoot(Root);
	return FJointScriptResult::Success(FString::Printf(TEXT("Links under {%s} resolve under {%s} now%s."), *Alias, *Info.Name,
		Info.Folder.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(" ([%s] on this machine)"), *Info.Folder)));
}

FString UJointScriptingLibrary::GetCallableFunctions()
{
	return FJointScriptCall::DescribeFunctions();
}

FJointScriptResult UJointScriptingLibrary::CallFunction(const FString& Function, const FString& ArgumentsJson, FString& OutOutputsJson)
{
	OutOutputsJson = TEXT("{}");

	TSharedPtr<FJsonObject> Arguments;
	if (!ArgumentsJson.TrimStartAndEnd().IsEmpty() && (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ArgumentsJson), Arguments) || !Arguments.IsValid()))
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("The arguments are not a JSON object."));
	}

	const FJointScriptCallResult Result = FJointScriptCall::Call(Function, Arguments);
	if (!Result.bCalled) return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, Result.Error);

	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&OutOutputsJson);
	JointEngineCompat::SerializeJson(Result.Outputs.ToSharedRef(), Writer);

	return Result.ScriptResult.IsSet() ? Result.ScriptResult.GetValue() : FJointScriptResult::Success(FString::Printf(TEXT("Called %s."), *Result.Function));
}

FJointScriptResult UJointScriptingLibrary::DeclareFileRoot(const FString& Root, const FString& DefaultFolder, const FText& Description, const bool bReadOnly)
{
	FJointFileRootDeclaration Declaration;
	if (const FJointFileRootDeclaration* Existing = GetDefault<UJointFileRootSettings>()->Roots.FindByPredicate([&Root](const FJointFileRootDeclaration& Each) { return Each.Name.ToString().Equals(Root, ESearchCase::IgnoreCase); }))
	{
		Declaration = *Existing;
	}

	Declaration.Name = FName(*Root);
	Declaration.DefaultFolder = DefaultFolder;
	Declaration.Description = Description;
	Declaration.bReadOnly = bReadOnly;

	FString Error;
	if (!FJointFileRoots::DeclareRoot(Declaration, Error)) return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, Error);

	const FJointFileRootInfo Info = FJointFileRoots::GetRoot(Root);
	FJointScriptResult Result = FJointScriptResult::Success(FString::Printf(TEXT("Declared the file root {%s} in Config/DefaultJointEditorSettings.ini (commit it)%s."), *Info.Name,
		Info.Folder.IsEmpty() ? TEXT("; it has no folder on this machine yet") : *FString::Printf(TEXT("; it is [%s] on this machine"), *Info.Folder)));

	if (Info.State != EJointFileRootState::Ok) Result.Messages.Emplace(EJointScriptMessageSeverity::Warning, FJointFileRoots::DescribeUnresolved(FString::Printf(TEXT("{%s}/"), *Info.Name)));
	return Result;
}

FJointScriptResult UJointScriptingLibrary::SetFileRootFolder(const FString& Root, const FString& Folder)
{
	FString Error;
	if (!FJointFileRoots::SetFolder(Root, Folder, Error)) return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, Error);

	const FJointFileRootInfo Info = FJointFileRoots::GetRoot(Root);
	FJointScriptResult Result = FJointScriptResult::Success(Folder.IsEmpty()
		? FString::Printf(TEXT("Cleared the folder of the file root {%s} on this machine."), *Info.Name)
		: FString::Printf(TEXT("The file root {%s} is [%s] on this machine."), *Info.Name, *Info.Folder));

	if (Info.State == EJointFileRootState::FolderMissing) Result.Messages.Emplace(EJointScriptMessageSeverity::Warning, FJointFileRoots::DescribeUnresolved(FString::Printf(TEXT("{%s}/"), *Info.Name)));
	if (!Folder.IsEmpty() && Info.FolderSource != TEXT("editor preferences"))
	{
		Result.Messages.Emplace(EJointScriptMessageSeverity::Warning, FString::Printf(TEXT("The folder of {%s} is still taken from the %s, which comes before the editor preferences."), *Info.Name, *Info.FolderSource));
	}
	return Result;
}

FJointScriptResult UJointScriptingLibrary::WriteCatalog(const FString& Directory)
{
	const FString FinalDirectory = Directory.IsEmpty() ? GetScriptsDirectory() / TEXT("_schema") : FPaths::ConvertRelativePathToFull(Directory);

	const TSharedRef<FJsonObject> Catalog = FJointCatalogExporter::BuildCatalog();

	FString Schema = FJointCatalogExporter::GetTextSchema();
	//The schema literal keeps the line endings of the source file. The canonical text always uses LF.
	Schema.ReplaceInline(TEXT("\r\n"), TEXT("\n"), ESearchCase::CaseSensitive);

	FJointScriptResult Result = JointScriptingLibraryHelpers::WriteTextFile(FinalDirectory / TEXT("joint-catalog.json"), JointTextFormat::SerializeCanonical(Catalog));
	if (!Result.bSucceeded) return Result;

	Result = JointScriptingLibraryHelpers::WriteTextFile(FinalDirectory / TEXT("joint-text.schema.json"), Schema);
	if (!Result.bSucceeded) return Result;

	Result = FJointScriptResult::Success(FString::Printf(TEXT("Wrote the catalog (%d node classes) to [%s]."),
		Catalog->GetArrayField(TEXT("classes")).Num(), *FinalDirectory));
	Result.File = FinalDirectory;
	return Result;
}

FString UJointScriptingLibrary::GetScriptsDirectory()
{
	return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("JointScripts"));
}
