//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Script/JointScriptingLibrary.h"

#include "FileHelpers.h"
#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointEdUtils.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Editor/Text/JointCatalogExporter.h"
#include "Editor/Text/JointTextApplier.h"
#include "Editor/Text/JointTextReader.h"
#include "Editor/Text/JointTextSync.h"
#include "Editor/Text/JointTextSyncSubsystem.h"
#include "Editor.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Editor/Text/JointPropertyCodec.h"
#include "Editor/Text/JointTextDocument.h"
#include "Editor/Text/JointTextWriter.h"
#include "HAL/FileManager.h"
#include "Logging/TokenizedMessage.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Node/JointNodeBase.h"
#include "UObject/Package.h"

namespace JointScriptErrorCodes
{
	const FName InvalidArgument(TEXT("InvalidArgument"));
	const FName MissingGraph(TEXT("MissingGraph"));
	const FName CompileFailed(TEXT("CompileFailed"));
	const FName TransientPackage(TEXT("TransientPackage"));
	const FName SaveFailed(TEXT("SaveFailed"));
	const FName FileWriteFailed(TEXT("FileWriteFailed"));
	const FName FileReadFailed(TEXT("FileReadFailed"));
	const FName InvalidText(TEXT("InvalidText"));
	const FName AssetMismatch(TEXT("AssetMismatch"));
	const FName Unsupported(TEXT("Unsupported"));
	const FName ApplyFailed(TEXT("ApplyFailed"));
	const FName AssetExists(TEXT("AssetExists"));
}

FJointScriptResult FJointScriptResult::Success(const FString& InMessage)
{
	FJointScriptResult Result;
	Result.bSucceeded = true;
	Result.Message = InMessage;
	return Result;
}

FJointScriptResult FJointScriptResult::Failure(const FName& InErrorCode, const FString& InMessage)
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
			return FJointScriptResult::Failure(JointScriptErrorCodes::FileWriteFailed, FString::Printf(TEXT("Failed to write [%s]."), *FilePath));
		}

		return FJointScriptResult::Success(FString::Printf(TEXT("Wrote [%s]."), *FilePath));
	}

	/**
	 * Let the editor's text sync follow a link change before the manager is saved.
	 */
	void NotifyLinkChanged(UJointManager* Manager)
	{
		if (UJointTextSyncSubsystem* SyncSubsystem = GEditor ? GEditor->GetEditorSubsystem<UJointTextSyncSubsystem>() : nullptr)
		{
			SyncSubsystem->UpdateLink(Manager);
		}
	}

	FString GetJointScriptsDirectory()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("JointScripts"));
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
}

FJointScriptResult UJointScriptingLibrary::CompileJointManager(UJointManager* TargetJointManager)
{
	if (!TargetJointManager)
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, TEXT("Target Joint manager is null."));
	}

	UJointEdGraph* RootGraph = TargetJointManager->GetJointGraphAs<UJointEdGraph>();

	if (!RootGraph)
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::MissingGraph,
			FString::Printf(TEXT("Joint manager [%s] has no Joint graph."), *TargetJointManager->GetPathName()));
	}

	const TArray<UJointEdGraph*> Graphs = UJointEdGraph::GetAllGraphsFrom(TargetJointManager);

	//The editor compile only runs when the root graph has its message log (created by an opened Joint editor).
	//Use it when available so the opened editor shows the same result, and compile the nodes directly otherwise.
	const bool bUseEditorCompile = RootGraph->CompileResultPtr.IsValid();

	if (bUseEditorCompile)
	{
		RootGraph->CompileAllJointGraphFromRoot();
	}

	FJointScriptResult Result = FJointScriptResult::Success();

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

	Result.Message = FString::Printf(TEXT("Compiled [%s]: %d error(s), %d warning(s)."), *TargetJointManager->GetPathName(), ErrorCount, WarningCount);

	if (ErrorCount > 0)
	{
		Result.bSucceeded = false;
		Result.ErrorCode = JointScriptErrorCodes::CompileFailed;
	}

	return Result;
}

FJointScriptResult UJointScriptingLibrary::SaveJointManager(UJointManager* TargetJointManager, const bool bRequireCompileSuccess)
{
	if (!TargetJointManager)
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, TEXT("Target Joint manager is null."));
	}

	UPackage* Package = TargetJointManager->GetPackage();

	if (!Package || Package == GetTransientPackage() || Package->HasAnyFlags(RF_Transient))
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::TransientPackage,
			FString::Printf(TEXT("Joint manager [%s] is not in a savable package."), *TargetJointManager->GetPathName()));
	}

	FJointScriptResult Result = FJointScriptResult::Success();

	if (bRequireCompileSuccess)
	{
		Result = CompileJointManager(TargetJointManager);

		if (!Result.bSucceeded)
		{
			Result.Message = FString::Printf(TEXT("Save skipped. %s"), *Result.Message);
			return Result;
		}
	}

	if (!UEditorLoadingAndSavingUtils::SavePackages({Package}, false))
	{
		Result.bSucceeded = false;
		Result.ErrorCode = JointScriptErrorCodes::SaveFailed;
		Result.Message = FString::Printf(TEXT("Failed to save package [%s]."), *Package->GetName());
		return Result;
	}

	Result.Message = FString::Printf(TEXT("Saved [%s]."), *Package->GetName());

	return Result;
}

FJointScriptResult UJointScriptingLibrary::ExportJointManagerToText(UJointManager* TargetJointManager, const FJointTextExportOptions& Options, FString& OutText)
{
	OutText.Reset();

	if (!TargetJointManager)
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, TEXT("Target Joint manager is null."));
	}

	FJointTextExportContext Context;
	FJointTextDocument Document;

	if (!FJointTextWriter::BuildDocument(TargetJointManager, Options, Context, Document))
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::MissingGraph,
			FString::Printf(TEXT("Joint manager [%s] has no Joint graph."), *TargetJointManager->GetPathName()));
	}

	OutText = Document.ToJsonString();

	FJointScriptResult Result = FJointScriptResult::Success();
	Result.Messages = MoveTemp(Context.Messages);
	Result.Message = FString::Printf(TEXT("Exported [%s]: %d warning(s), %d error(s)."),
		*TargetJointManager->GetPathName(),
		Result.CountMessages(EJointScriptMessageSeverity::Warning),
		Result.CountMessages(EJointScriptMessageSeverity::Error));

	return Result;
}

FJointScriptResult UJointScriptingLibrary::ExportJointManagerToFile(UJointManager* TargetJointManager, const FString& FilePath, const FJointTextExportOptions& Options)
{
	const FString FinalPath = FilePath.IsEmpty() ? GetTextFilePath(TargetJointManager) : FPaths::ConvertRelativePathToFull(FilePath);

	//Never write JSON over a file of another format. (ex, the source that a document is generated from)
	if (!FinalPath.EndsWith(TEXT(".json")))
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument,
			FString::Printf(TEXT("[%s] can't be written: Joint text documents must have the .json extension."), *FinalPath));
	}

	if (FJointTextSync::IsReadOnlyDocument(TargetJointManager, FinalPath))
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::Unsupported,
			FString::Printf(TEXT("[%s] is linked read only, so it is never written from its asset."), *FinalPath));
	}

	FString Text;
	FJointScriptResult Result = ExportJointManagerToText(TargetJointManager, Options, Text);

	if (!Result.bSucceeded) return Result;

	const FJointScriptResult WriteResult = JointScriptingLibraryHelpers::WriteTextFile(FinalPath, Text);

	if (WriteResult.bSucceeded) FJointTextSync::RecordSyncedIfLinked(TargetJointManager, FinalPath, Text);

	Result.bSucceeded = WriteResult.bSucceeded;
	Result.ErrorCode = WriteResult.ErrorCode;
	Result.Message = WriteResult.Message;

	return Result;
}

FString UJointScriptingLibrary::GetTextFilePath(const UJointManager* TargetJointManager)
{
	const FString LinkedFile = FJointTextSync::GetLinkedFile(TargetJointManager);
	return LinkedFile.IsEmpty() ? GetDefaultTextFilePath(TargetJointManager) : LinkedFile;
}

FString UJointScriptingLibrary::GetDefaultTextFilePath(const UJointManager* TargetJointManager)
{
	if (!TargetJointManager) return FString();

	return GetDefaultTextFilePathForPackage(TargetJointManager->GetPackage()->GetName());
}

FString UJointScriptingLibrary::GetDefaultTextFilePathForPackage(const FString& PackagePath)
{
	if (PackagePath.IsEmpty()) return FString();

	//Package names start with the mount point: /Game/..., /ShooterCore/...
	FString RelativePath = PackagePath;
	RelativePath.RemoveFromStart(TEXT("/"));

	return GetJointScriptsDirectory() / RelativePath + TEXT(".joint.json");
}

FString UJointScriptingLibrary::GetJointScriptsDirectory()
{
	return JointScriptingLibraryHelpers::GetJointScriptsDirectory();
}

FJointScriptResult UJointScriptingLibrary::ExportCatalog(const FString& OutputDirectory)
{
	const FString FinalDirectory = OutputDirectory.IsEmpty()
		? JointScriptingLibraryHelpers::GetJointScriptsDirectory() / TEXT("_schema")
		: FPaths::ConvertRelativePathToFull(OutputDirectory);

	const TSharedRef<FJsonObject> Catalog = FJointCatalogExporter::BuildCatalog();

	FString Schema = FJointCatalogExporter::GetTextSchema();
	//The schema literal keeps the line endings of the source file. The canonical text always uses LF.
	Schema.ReplaceInline(TEXT("\r\n"), TEXT("\n"), ESearchCase::CaseSensitive);

	FJointScriptResult Result = JointScriptingLibraryHelpers::WriteTextFile(FinalDirectory / TEXT("joint-catalog.json"), JointTextFormat::SerializeCanonical(Catalog));
	if (!Result.bSucceeded) return Result;

	Result = JointScriptingLibraryHelpers::WriteTextFile(FinalDirectory / TEXT("joint-text.schema.json"), Schema);
	if (!Result.bSucceeded) return Result;

	return FJointScriptResult::Success(FString::Printf(TEXT("Exported the catalog (%d node classes) to [%s]."),
		Catalog->GetArrayField(TEXT("classes")).Num(), *FinalDirectory));
}

FJointScriptResult UJointScriptingLibrary::ApplyTextToJointManager(UJointManager* TargetJointManager, const FString& Text, const FJointTextApplyOptions& Options, FString& OutPlan)
{
	OutPlan.Reset();

	if (!TargetJointManager)
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, TEXT("Target Joint manager is null."));
	}

	FJointTextDocument Document;
	TArray<FJointScriptMessage> ReadMessages;

	if (!FJointTextReader::Read(Text, Document, ReadMessages))
	{
		FJointScriptResult Result = FJointScriptResult::Failure(JointScriptErrorCodes::InvalidText, TEXT("The text is not a valid Joint text document. Nothing was changed."));
		Result.Messages = MoveTemp(ReadMessages);
		return Result;
	}

	return FJointTextApplier::Apply(TargetJointManager, Document, Options, OutPlan);
}

FJointScriptResult UJointScriptingLibrary::ApplyTextFileToJointManager(UJointManager* TargetJointManager, const FString& FilePath, const FJointTextApplyOptions& Options, FString& OutPlan)
{
	OutPlan.Reset();

	if (!TargetJointManager)
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, TEXT("Target Joint manager is null."));
	}

	const FString FinalPath = FilePath.IsEmpty() ? GetTextFilePath(TargetJointManager) : FPaths::ConvertRelativePathToFull(FilePath);

	FString Text;
	const FJointScriptResult ReadResult = ReadDocumentFile(FinalPath, Text);
	if (!ReadResult.bSucceeded) return ReadResult;

	FJointScriptResult Result = ApplyTextToJointManager(TargetJointManager, Text, Options, OutPlan);
	Result.Messages.Insert(ReadResult.Messages, 0);

	//The manager now holds what the file holds.
	if (Result.bSucceeded && !Options.bDryRun) FJointTextSync::RecordSyncedIfLinked(TargetJointManager, FinalPath, Text);

	return Result;
}

UJointManager* UJointScriptingLibrary::CreateJointManager(const FString& PackagePath, FJointScriptResult& OutResult)
{
	FText Reason;

	if (!FPackageName::IsValidLongPackageName(PackagePath, false, &Reason))
	{
		OutResult = FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, FString::Printf(TEXT("[%s] is not a valid package path: %s"), *PackagePath, *Reason.ToString()));
		return nullptr;
	}

	if (FindPackage(nullptr, *PackagePath) || FPackageName::DoesPackageExist(PackagePath))
	{
		OutResult = FJointScriptResult::Failure(JointScriptErrorCodes::AssetExists, FString::Printf(TEXT("An asset already exists at [%s]."), *PackagePath));
		return nullptr;
	}

	UPackage* Package = CreatePackage(*PackagePath);
	UJointManager* Manager = NewObject<UJointManager>(Package, *FPackageName::GetShortName(PackagePath), RF_Public | RF_Standalone | RF_Transactional);
	UJointManagerFactory::CreateDefaultRootGraphForJointManager(Manager);

	FAssetRegistryModule::AssetCreated(Manager);
	Package->MarkPackageDirty();

	OutResult = FJointScriptResult::Success(FString::Printf(TEXT("Created [%s]."), *Manager->GetPathName()));
	return Manager;
}

UJointManager* UJointScriptingLibrary::CreateTransientJointManager()
{
	UJointManager* Manager = NewObject<UJointManager>(GetTransientPackage(), MakeUniqueObjectName(GetTransientPackage(), UJointManager::StaticClass(), TEXT("JointManager_Transient")), RF_Transactional);
	UJointManagerFactory::CreateDefaultRootGraphForJointManager(Manager);
	return Manager;
}

FJointScriptResult UJointScriptingLibrary::LinkJointManagerToTextFile(UJointManager* TargetJointManager, const FString& FilePath, const bool bExportIfMissing)
{
	if (!TargetJointManager)
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, TEXT("Target Joint manager is null."));
	}

	const FString FinalPath = FJointTextSync::NormalizePath(FilePath.IsEmpty() ? GetDefaultTextFilePath(TargetJointManager) : FilePath);

	FString Error;
	if (!FJointTextSync::SetLink(TargetJointManager, FinalPath, Error))
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, Error);
	}

	JointScriptingLibraryHelpers::NotifyLinkChanged(TargetJointManager);

	FJointScriptResult Result = FJointScriptResult::Success(FString::Printf(TEXT("Linked [%s] to [%s]."), *TargetJointManager->GetPathName(), *FinalPath));

	if (!IFileManager::Get().FileExists(*FinalPath))
	{
		if (!bExportIfMissing) return Result;

		const FJointScriptResult ExportResult = ExportJointManagerToFile(TargetJointManager, FinalPath, FJointTextExportOptions());
		Result.Messages = ExportResult.Messages;

		if (!ExportResult.bSucceeded)
		{
			Result.bSucceeded = false;
			Result.ErrorCode = ExportResult.ErrorCode;
			Result.Message += TEXT(" ") + ExportResult.Message;
		}

		return Result;
	}

	//Linking never overwrites or applies an existing document. It is recorded as synced only when it matches the manager.
	FString Text;
	const FJointScriptResult ReadResult = ReadDocumentFile(FinalPath, Text);

	if (!ReadResult.bSucceeded)
	{
		Result.Messages.Emplace(EJointScriptMessageSeverity::Warning, TEXT("The document could not be read for comparison with the manager: ") + ReadResult.Message);
		Result.Messages.Append(ReadResult.Messages);
		return Result;
	}

	FJointTextApplyOptions DryRun;
	DryRun.bDryRun = true;

	FString Plan;
	const FJointScriptResult CheckResult = ApplyTextToJointManager(TargetJointManager, Text, DryRun, Plan);

	TSharedPtr<FJsonObject> PlanObject;
	const bool bInSync = CheckResult.bSucceeded
		&& FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Plan), PlanObject) && PlanObject.IsValid()
		&& PlanObject->GetArrayField(TEXT("operations")).Num() == 0;

	if (bInSync)
	{
		FJointTextSync::RecordSyncedIfLinked(TargetJointManager, FinalPath, Text);
	}
	else
	{
		Result.Messages.Emplace(EJointScriptMessageSeverity::Warning,
			IsLinkedTextFileReadOnly(TargetJointManager)
				? TEXT("The read only document differs from the manager. Apply it to the manager.")
				: TEXT("The document differs from the manager. Apply it to the manager, or export the manager over it."));
		Result.Messages.Append(CheckResult.Messages);
	}

	return Result;
}

FJointScriptResult UJointScriptingLibrary::UnlinkJointManager(UJointManager* TargetJointManager)
{
	if (!TargetJointManager)
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, TEXT("Target Joint manager is null."));
	}

	FString Error;
	if (!FJointTextSync::SetLink(TargetJointManager, FString(), Error))
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, Error);
	}

	JointScriptingLibraryHelpers::NotifyLinkChanged(TargetJointManager);

	return FJointScriptResult::Success(FString::Printf(TEXT("Unlinked [%s]."), *TargetJointManager->GetPathName()));
}

FJointScriptResult UJointScriptingLibrary::SetLinkedTextFileReadOnly(UJointManager* TargetJointManager, const bool bReadOnly)
{
	if (!TargetJointManager)
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, TEXT("Target Joint manager is null."));
	}

	FString Error;
	if (!FJointTextSync::SetLinkReadOnly(TargetJointManager, bReadOnly, Error))
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, Error);
	}

	return FJointScriptResult::Success(FString::Printf(TEXT("The document of [%s] is %s."), *TargetJointManager->GetPathName(), bReadOnly ? TEXT("read only") : TEXT("writable")));
}

bool UJointScriptingLibrary::IsLinkedTextFileReadOnly(const UJointManager* TargetJointManager)
{
	return FJointTextSync::IsReadOnlyDocument(TargetJointManager, FJointTextSync::GetLinkedFile(TargetJointManager));
}

FString UJointScriptingLibrary::GetLinkedTextFilePath(const UJointManager* TargetJointManager)
{
	return FJointTextSync::GetLinkedFile(TargetJointManager);
}

TMap<FString, FString> UJointScriptingLibrary::GetLinkedJointManagers()
{
	TArray<FAssetData> AssetDatas;
	FJointEdUtils::GetAssetOfType<UJointManager>(AssetDatas, true);

	TMap<FString, FString> Links;

	for (const FAssetData& AssetData : AssetDatas)
	{
		const FString LinkedFile = FJointTextSync::GetLinkedFile(AssetData);
		if (!LinkedFile.IsEmpty()) Links.Add(AssetData.PackageName.ToString(), LinkedFile);
	}

	Links.KeySort(TLess<FString>());
	return Links;
}

FJointScriptResult UJointScriptingLibrary::ReadDocumentFile(const FString& FilePath, FString& OutText)
{
	OutText.Reset();

	if (!FFileHelper::LoadFileToString(OutText, *FilePath))
	{
		return FJointScriptResult::Failure(JointScriptErrorCodes::FileReadFailed, FString::Printf(TEXT("Failed to read [%s]."), *FilePath));
	}

	return FJointScriptResult::Success();
}
