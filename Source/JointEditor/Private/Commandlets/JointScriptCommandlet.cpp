//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Commandlets/JointScriptCommandlet.h"

#include "JointEditorLogChannels.h"
#include "JointEdUtils.h"
#include "JointManager.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointTextApplier.h"
#include "Editor/Text/JointTextDocument.h"
#include "Editor/Text/JointTextReader.h"
#include "Editor/Text/JointTextSync.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace JointScriptCommandletHelpers
{
	constexpr int32 ReportVersion = 1;

	namespace ExitCodes
	{
		constexpr int32 Success = 0;
		constexpr int32 Validation = 1;
		constexpr int32 Apply = 2;
		constexpr int32 Environment = 3;
	}

	/**
	 * Exit code of a failed result. The codes are ordered by severity, and the run returns the highest one.
	 */
	int32 GetExitCode(const FJointScriptResult& Result, const bool bCompileIsValidation)
	{
		if (Result.bSucceeded) return ExitCodes::Success;

		const FName& Code = Result.ErrorCode;

		if (Code == JointScriptErrorCodes::InvalidText
			|| Code == JointScriptErrorCodes::AssetMismatch
			|| Code == JointScriptErrorCodes::Unsupported)
		{
			return ExitCodes::Validation;
		}

		if (Code == JointScriptErrorCodes::CompileFailed)
		{
			return bCompileIsValidation ? ExitCodes::Validation : ExitCodes::Apply;
		}

		if (Code == JointScriptErrorCodes::ApplyFailed
			|| Code == JointScriptErrorCodes::SaveFailed
			|| Code == JointScriptErrorCodes::FileWriteFailed)
		{
			return ExitCodes::Apply;
		}

		return ExitCodes::Environment;
	}

	const TCHAR* SeverityToString(const EJointScriptMessageSeverity Severity)
	{
		switch (Severity)
		{
		case EJointScriptMessageSeverity::Error: return TEXT("error");
		case EJointScriptMessageSeverity::Warning: return TEXT("warning");
		default: return TEXT("info");
		}
	}

	FString ToProjectPath(const FString& Path)
	{
		return FPaths::IsRelative(Path)
			? FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / Path)
			: FPaths::ConvertRelativePathToFull(Path);
	}

	TArray<FString> SplitList(const FString& Value)
	{
		TArray<FString> Items;
		Value.ParseIntoArray(Items, TEXT(","), true);
		for (FString& Item : Items) Item.TrimStartAndEndInline();
		Items.RemoveAll([](const FString& Item) { return Item.IsEmpty(); });
		return Items;
	}

	/**
	 * Accepts both the package name (/Game/Foo/JM_Bar) and the object path (/Game/Foo/JM_Bar.JM_Bar).
	 */
	FString ToPackageName(const FString& AssetPath)
	{
		return FPackageName::ObjectPathToPackageName(AssetPath);
	}

	UJointManager* LoadManager(const FString& PackageName)
	{
		if (!FPackageName::DoesPackageExist(PackageName) && !FindPackage(nullptr, *PackageName)) return nullptr;

		const FString ObjectPath = PackageName + TEXT(".") + FPackageName::GetShortName(PackageName);
		return LoadObject<UJointManager>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
	}

	/**
	 * One processed document or asset.
	 */
	struct FEntry
	{
		FString Asset;
		FString File;
		FString Status;
		FJointScriptResult Result;
		TSharedPtr<FJsonObject> Plan;
		int32 ExitCode = ExitCodes::Success;

		TSharedRef<FJsonObject> ToJson() const
		{
			TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
			if (!Asset.IsEmpty()) Object->SetStringField(TEXT("asset"), Asset);
			if (!File.IsEmpty()) Object->SetStringField(TEXT("file"), File);
			Object->SetStringField(TEXT("status"), Status);
			Object->SetBoolField(TEXT("succeeded"), ExitCode == ExitCodes::Success);
			if (!Result.ErrorCode.IsNone()) Object->SetStringField(TEXT("errorCode"), Result.ErrorCode.ToString());
			Object->SetStringField(TEXT("message"), Result.Message);

			TArray<TSharedPtr<FJsonValue>> Messages;
			for (const FJointScriptMessage& Message : Result.Messages)
			{
				TSharedRef<FJsonObject> MessageObject = MakeShared<FJsonObject>();
				MessageObject->SetStringField(TEXT("severity"), SeverityToString(Message.Severity));
				MessageObject->SetStringField(TEXT("message"), Message.Message);
				if (Message.NodeGuid.IsValid()) MessageObject->SetStringField(TEXT("nodeGuid"), Message.NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
				Messages.Add(MakeShared<FJsonValueObject>(MessageObject));
			}
			if (Messages.Num() > 0) Object->SetArrayField(TEXT("messages"), Messages);

			if (Plan.IsValid()) Object->SetArrayField(TEXT("operations"), Plan->GetArrayField(TEXT("operations")));

			return Object;
		}
	};

	class FRunner
	{
	public:

		FRunner(const FString& InOp, const TArray<FString>& InSwitches, const TMap<FString, FString>& InParams)
			: Op(InOp)
			, Switches(InSwitches)
			, Params(InParams)
		{
		}

		int32 Run()
		{
			const FString Report = GetParam(TEXT("report"));
			if (!Report.IsEmpty())
			{
				if (!CheckJsonOutput(Report)) return Finish();
				ReportFile = FJointTextSync::NormalizePath(ToProjectPath(Report));
			}

			if (Op == TEXT("export")) RunExport();
			else if (Op == TEXT("apply")) RunDocuments();
			else if (Op == TEXT("validate")) RunDocuments();
			else if (Op == TEXT("status")) RunDocuments();
			else if (Op == TEXT("catalog")) RunCatalog();
			else if (Op == TEXT("link")) RunLink(true);
			else if (Op == TEXT("unlink")) RunLink(false);
			else
			{
				Fail(JointScriptErrorCodes::InvalidArgument,
					FString::Printf(TEXT("Unknown -op=%s. Use export, apply, validate, status, catalog, link or unlink."), *Op), ExitCodes::Environment);
			}

			return Finish();
		}

	private:

		bool HasSwitch(const TCHAR* Name) const
		{
			return Switches.ContainsByPredicate([Name](const FString& Switch) { return Switch.Equals(Name, ESearchCase::IgnoreCase); });
		}

		FString GetParam(const TCHAR* Name) const
		{
			for (const TPair<FString, FString>& Pair : Params)
			{
				if (Pair.Key.Equals(Name, ESearchCase::IgnoreCase)) return Pair.Value.TrimQuotes();
			}
			return FString();
		}

		/**
		 * Record a failure that is not about a single document or asset (ex, invalid arguments).
		 */
		void Fail(const FName& ErrorCode, const FString& Message, const int32 ExitCode)
		{
			FEntry& Entry = Entries.AddDefaulted_GetRef();
			Entry.Status = TEXT("failed");
			Entry.Result = FJointScriptResult::Failure(ErrorCode, Message);
			Entry.ExitCode = ExitCode;
		}

		bool CheckJsonOutput(const FString& Path)
		{
			if (Path.EndsWith(TEXT(".json"))) return true;

			Fail(JointScriptErrorCodes::InvalidArgument,
				FString::Printf(TEXT("The JSON output path [%s] must have the .json extension."), *Path), ExitCodes::Environment);
			return false;
		}

		bool CheckReportPath(const FString& Path)
		{
			if (ReportFile.IsEmpty() || Path.IsEmpty() || !FPaths::IsSamePath(ReportFile, Path)) return true;

			bReportPathCollision = true;
			Fail(JointScriptErrorCodes::InvalidArgument,
				FString::Printf(TEXT("The report path [%s] overlaps a Joint text input or output."), *ReportFile), ExitCodes::Environment);
			return false;
		}

		void SetPlan(FEntry& Entry, const FString& PlanText)
		{
			if (PlanText.IsEmpty()) return;

			TSharedPtr<FJsonObject> Plan;
			if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(PlanText), Plan) && Plan.IsValid() && Plan->HasTypedField<EJson::Array>(TEXT("operations")))
			{
				Entry.Plan = Plan;
			}
		}

		/**
		 * Directory of the documents: -root, or <Project>/JointScripts.
		 */
		FString GetDocumentRoot() const
		{
			const FString Root = GetParam(TEXT("root"));
			return Root.IsEmpty() ? UJointScriptingLibrary::GetJointScriptsDirectory() : ToProjectPath(Root);
		}

		/**
		 * Default document of a package: <root>/<package path>.joint.json - the same layout as UJointScriptingLibrary::GetDefaultTextFilePath.
		 */
		FString GetDefaultDocumentFile(const FString& PackageName) const
		{
			FString RelativePath = PackageName;
			RelativePath.RemoveFromStart(TEXT("/"));
			return GetDocumentRoot() / RelativePath + TEXT(".joint.json");
		}

		/**
		 * Document of a package: its linked document when the asset is linked, else the default document under the root.
		 */
		FString GetDocumentFile(const FString& PackageName) const
		{
			const FString* LinkedFile = GetLinkedManagers().Find(PackageName);
			return LinkedFile ? *LinkedFile : GetDefaultDocumentFile(PackageName);
		}

		/**
		 * Linked managers from the asset registry: package name -> document.
		 */
		const TMap<FString, FString>& GetLinkedManagers() const
		{
			if (!LinkedManagers.IsSet()) LinkedManagers = UJointScriptingLibrary::GetLinkedJointManagers();
			return LinkedManagers.GetValue();
		}

		static int32 CountOperations(const FEntry& Entry)
		{
			return Entry.Plan.IsValid() ? Entry.Plan->GetArrayField(TEXT("operations")).Num() : 0;
		}

	private:

		void RunCatalog()
		{
			const FString Out = GetParam(TEXT("out"));
			const FString OutputDirectory = Out.IsEmpty() ? GetDocumentRoot() / TEXT("_schema") : ToProjectPath(Out);
			if (!CheckReportPath(OutputDirectory) || !CheckReportPath(OutputDirectory / TEXT("joint-catalog.json"))
				|| !CheckReportPath(OutputDirectory / TEXT("joint-text.schema.json"))) return;

			FEntry& Entry = Entries.AddDefaulted_GetRef();
			Entry.File = OutputDirectory;
			Entry.Result = UJointScriptingLibrary::ExportCatalog(Entry.File);
			Entry.Status = Entry.Result.bSucceeded ? TEXT("exported") : TEXT("failed");
			Entry.ExitCode = GetExitCode(Entry.Result, false);
		}

		/**
		 * Package names of the Joint managers to export: -asset, the linked managers with -linked, or every Joint manager with -all (optionally under -under).
		 */
		TArray<FString> CollectExportAssets()
		{
			TArray<FString> Assets;
			for (const FString& Asset : SplitList(GetParam(TEXT("asset")))) Assets.AddUnique(ToPackageName(Asset));

			if (HasSwitch(TEXT("linked")))
			{
				for (const TPair<FString, FString>& Pair : GetLinkedManagers()) Assets.AddUnique(Pair.Key);
			}

			if (HasSwitch(TEXT("all")))
			{
				TArray<FAssetData> AssetDatas;
				FJointEdUtils::GetAssetOfType<UJointManager>(AssetDatas, true);

				const TArray<FString> Roots = SplitList(GetParam(TEXT("under")));

				for (const FAssetData& AssetData : AssetDatas)
				{
					const FString PackageName = AssetData.PackageName.ToString();

					//Engine and transient content is never authored as text.
					if (PackageName.StartsWith(TEXT("/Engine/")) || PackageName.StartsWith(TEXT("/Temp/"))) continue;

					if (Roots.Num() > 0 && !Roots.ContainsByPredicate([&PackageName](const FString& Root)
					{
						return PackageName.StartsWith(Root.EndsWith(TEXT("/")) ? Root : Root + TEXT("/"));
					}))
					{
						continue;
					}

					Assets.AddUnique(PackageName);
				}

				Assets.Sort();
			}

			return Assets;
		}

		void RunExport()
		{
			const TArray<FString> Assets = CollectExportAssets();

			if (Assets.Num() == 0)
			{
				Fail(JointScriptErrorCodes::InvalidArgument, TEXT("Nothing to export. Pass -asset=<package>[,..], -linked or -all."), ExitCodes::Environment);
				return;
			}

			const FString OutPath = GetParam(TEXT("out"));

			if (!OutPath.IsEmpty() && Assets.Num() != 1)
			{
				Fail(JointScriptErrorCodes::InvalidArgument, TEXT("-out can only be used with a single asset."), ExitCodes::Environment);
				return;
			}

			FJointTextExportOptions Options;
			Options.bIncludeLayout = !HasSwitch(TEXT("nolayout"));

			for (const FString& Asset : Assets)
			{
				const FString Document = OutPath.IsEmpty() ? GetDocumentFile(Asset) : ToProjectPath(OutPath);
				if (!CheckJsonOutput(Document) || !CheckReportPath(Document)) return;
			}

			for (const FString& Asset : Assets)
			{
				FEntry& Entry = Entries.AddDefaulted_GetRef();
				Entry.Asset = Asset;

				UJointManager* Manager = LoadManager(Asset);

				if (!Manager)
				{
					Entry.Status = TEXT("failed");
					Entry.Result = FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, FString::Printf(TEXT("[%s] is not a Joint manager asset."), *Asset));
					Entry.ExitCode = ExitCodes::Environment;
					continue;
				}

				const FString LinkedFile = FJointTextSync::GetLinkedFile(Manager);
				Entry.File = !OutPath.IsEmpty() ? ToProjectPath(OutPath) : !LinkedFile.IsEmpty() ? LinkedFile : GetDefaultDocumentFile(Asset);
				if (!CheckJsonOutput(Entry.File) || !CheckReportPath(Entry.File)) return;

				//The document is the source of its asset: there is nothing to export.
				if (OutPath.IsEmpty() && FJointTextSync::IsReadOnlyDocument(Manager, Entry.File))
				{
					Entry.Status = TEXT("skipped");
					Entry.Result = FJointScriptResult::Success(TEXT("The asset is linked to a read only document; it is not exported."));
					continue;
				}

				FString Before;
				const bool bExisted = FFileHelper::LoadFileToString(Before, *Entry.File);

				Entry.Result = UJointScriptingLibrary::ExportJointManagerToFile(Manager, Entry.File, Options);
				Entry.ExitCode = GetExitCode(Entry.Result, false);

				FString After;
				const bool bChanged = !bExisted || !FFileHelper::LoadFileToString(After, *Entry.File) || !After.Equals(Before, ESearchCase::CaseSensitive);

				Entry.Status = !Entry.Result.bSucceeded ? TEXT("failed") : bChanged ? TEXT("exported") : TEXT("unchanged");
			}
		}

		/**
		 * Document files to work on: -path (files or directories), -asset (their document), the documents of the linked managers with -linked,
		 * or every document under JointScripts with -all.
		 */
		TArray<FString> CollectDocumentFiles(TMap<FString, TArray<FString>>& ExpectedAssets)
		{
			TArray<FString> Files;
			TArray<FString> Directories;

			for (const FString& Path : SplitList(GetParam(TEXT("path"))))
			{
				const FString FullPath = FJointTextSync::NormalizePath(ToProjectPath(Path));

				if (IFileManager::Get().DirectoryExists(*FullPath)) Directories.Add(FullPath);
				else Files.AddUnique(FullPath);
			}

			auto AddAssetDocument = [&Files, &ExpectedAssets](const FString& File, const FString& Asset)
			{
				const FString Normalized = FJointTextSync::NormalizePath(File);
				Files.AddUnique(Normalized);
				ExpectedAssets.FindOrAdd(Normalized).AddUnique(Asset);
			};

			for (const FString& Asset : SplitList(GetParam(TEXT("asset"))))
			{
				const FString PackageName = ToPackageName(Asset);
				AddAssetDocument(GetDocumentFile(PackageName), PackageName);
			}

			if (HasSwitch(TEXT("linked")))
			{
				for (const TPair<FString, FString>& Pair : GetLinkedManagers()) AddAssetDocument(Pair.Value, Pair.Key);
			}

			if (HasSwitch(TEXT("all"))) Directories.Add(GetDocumentRoot());

			for (const FString& Directory : Directories)
			{
				TArray<FString> Found;
				IFileManager::Get().FindFilesRecursive(Found, *Directory, TEXT("*.joint.json"), true, false);
				Found.Sort();

				for (FString& File : Found)
				{
					File = FJointTextSync::NormalizePath(File);

					//The schema folder holds the catalog and schema.
					if (File.Contains(TEXT("/_schema/"))) continue;

					Files.AddUnique(File);
				}
			}

			return Files;
		}

		void RunDocuments()
		{
			TMap<FString, TArray<FString>> ExpectedAssets;
			const TArray<FString> Files = CollectDocumentFiles(ExpectedAssets);

			if (Files.Num() == 0)
			{
				Fail(JointScriptErrorCodes::InvalidArgument, TEXT("No document found. Pass -path=<file or dir>[,..], -asset=<package>[,..], -linked or -all."), ExitCodes::Environment);
				return;
			}

			const bool bWillRewriteDocuments = Op == TEXT("apply") && !HasSwitch(TEXT("dryrun")) && !HasSwitch(TEXT("noexport"));
			for (const FString& File : Files)
			{
				if ((bWillRewriteDocuments && !CheckJsonOutput(File)) || !CheckReportPath(File)) return;
			}

			for (const FString& File : Files)
			{
				FEntry& Entry = Entries.AddDefaulted_GetRef();
				Entry.File = File;

				if (const TArray<FString>* Assets = ExpectedAssets.Find(File))
				{
					if (Assets->Num() > 1)
					{
						Entry.Result = FJointScriptResult::Failure(JointScriptErrorCodes::AssetMismatch,
							FString::Printf(TEXT("[%s] was selected for several assets: %s."), *File, *FString::Join(*Assets, TEXT(", "))));
						Entry.Status = TEXT("failed");
						Entry.ExitCode = ExitCodes::Validation;
						continue;
					}

					Entry.Asset = (*Assets)[0];
				}

				ProcessDocument(Entry);
			}
		}

		void ProcessDocument(FEntry& Entry)
		{
			const bool bIsApply = Op == TEXT("apply");
			const bool bIsValidate = Op == TEXT("validate");
			const bool bIsStatus = Op == TEXT("status");

			auto SetFailure = [&Entry, bIsApply](const FJointScriptResult& Result)
			{
				Entry.Result = Result;
				Entry.Status = TEXT("failed");
				Entry.ExitCode = GetExitCode(Result, !bIsApply);
			};

			FString Text;
			const FJointScriptResult ReadResult = UJointScriptingLibrary::ReadDocumentFile(Entry.File, Text);

			if (!ReadResult.bSucceeded)
			{
				SetFailure(ReadResult);
				return;
			}

			FJointTextDocument Document;
			TArray<FJointScriptMessage> ReadMessages;

			if (!FJointTextReader::Read(Text, Document, ReadMessages))
			{
				FJointScriptResult Result = FJointScriptResult::Failure(JointScriptErrorCodes::InvalidText, TEXT("The text is not a valid Joint text document."));
				Result.Messages = MoveTemp(ReadMessages);
				SetFailure(Result);
				return;
			}

			const FString DocumentAsset = ToPackageName(Document.Asset);
			if (!Entry.Asset.IsEmpty() && Entry.Asset != DocumentAsset)
			{
				SetFailure(FJointScriptResult::Failure(JointScriptErrorCodes::AssetMismatch,
					FString::Printf(TEXT("[%s] names [%s], but the selected asset is [%s]."), *Entry.File, *DocumentAsset, *Entry.Asset)));
				return;
			}

			Entry.Asset = DocumentAsset;

			UJointManager* Manager = LoadManager(Entry.Asset);
			bool bCreated = false;

			if (!Manager)
			{
				if (bIsStatus)
				{
					Entry.Status = TEXT("assetMissing");
					Entry.Result = FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, FString::Printf(TEXT("[%s] doesn't exist."), *Entry.Asset));
					Entry.ExitCode = ExitCodes::Validation;
					return;
				}

				const bool bDryRun = bIsValidate || HasSwitch(TEXT("dryrun"));

				if (!bDryRun && !HasSwitch(TEXT("create")))
				{
					SetFailure(FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument,
						FString::Printf(TEXT("[%s] doesn't exist. Pass -create to create it."), *Entry.Asset)));
					return;
				}

				//Validation and dry runs work on a manager that only lives in memory. It is never saved.
				FJointScriptResult CreateResult;
				Manager = UJointScriptingLibrary::CreateJointManager(Entry.Asset, CreateResult);

				if (!Manager)
				{
					SetFailure(CreateResult);
					return;
				}

				bCreated = true;
			}

			FJointTextApplyOptions Options;
			Options.bCompile = true;
			Options.bDryRun = bIsStatus || (bIsValidate && !HasSwitch(TEXT("compile"))) || (bIsApply && HasSwitch(TEXT("dryrun")));

			FString PlanText;
			const bool bValidateCompile = bIsValidate && HasSwitch(TEXT("compile"));
			const FJointScriptResult ApplyResult = FJointTextApplier::Apply(Manager, Document, Options, PlanText, bValidateCompile);
			SetPlan(Entry, PlanText);

			if (!ApplyResult.bSucceeded)
			{
				SetFailure(ApplyResult);
				return;
			}

			Entry.Result = ApplyResult;
			Entry.Result.Messages.Insert(ReadResult.Messages, 0);
			const int32 OperationCount = CountOperations(Entry);

			if (bIsStatus)
			{
				Entry.Status = OperationCount == 0 ? TEXT("inSync") : TEXT("drift");
				Entry.ExitCode = OperationCount == 0 ? ExitCodes::Success : ExitCodes::Validation;

				if (OperationCount == 0) FJointTextSync::RecordSyncedIfLinked(Manager, Entry.File, Text);
				return;
			}

			if (bIsValidate)
			{
				Entry.Status = TEXT("valid");
				return;
			}

			if (Options.bDryRun)
			{
				Entry.Status = OperationCount == 0 ? TEXT("upToDate") : TEXT("planned");
				return;
			}

			if (OperationCount == 0 && !bCreated)
			{
				Entry.Status = TEXT("upToDate");
			}
			else
			{
				//The apply has compiled the manager already when it changed anything.
				const FJointScriptResult SaveResult = UJointScriptingLibrary::SaveJointManager(Manager, OperationCount == 0);

				if (!SaveResult.bSucceeded)
				{
					FJointScriptResult Result = SaveResult;
					Result.Messages.Insert(ApplyResult.Messages, 0);
					SetFailure(Result);
					return;
				}

				Entry.Status = bCreated ? TEXT("created") : TEXT("applied");
			}

			//The saved manager holds what the document holds, so the editor won't apply it again or refuse to export over it.
			FJointTextSync::RecordSyncedIfLinked(Manager, Entry.File, Text);

			//Text first: write the document back in the canonical form, with the guids and text keys the apply has decided.
			//A read only document stays as it was written.
			if (!HasSwitch(TEXT("noexport")) && !FJointTextSync::IsReadOnlyDocument(Manager, Entry.File))
			{
				const FJointScriptResult ExportResult = UJointScriptingLibrary::ExportJointManagerToFile(Manager, Entry.File, FJointTextExportOptions());

				if (!ExportResult.bSucceeded)
				{
					FJointScriptResult Result = ExportResult;
					Result.Message = (Entry.Status == TEXT("upToDate") ? FString(TEXT("The asset was up to date. ")) : FString(TEXT("The asset was saved. ")))
						+ TEXT("The canonical document could not be written. ") + ExportResult.Message;
					Result.Messages.Insert(Entry.Result.Messages, 0);
					SetFailure(Result);
					Entry.Status = TEXT("documentWriteFailed");
					Entry.ExitCode = ExitCodes::Apply;
				}
			}
		}

		/**
		 * Link the -asset managers to their documents (-path for a single asset, else the default document), or unlink them. Saves the managers.
		 */
		void RunLink(const bool bLink)
		{
			TArray<FString> Assets;
			for (const FString& Asset : SplitList(GetParam(TEXT("asset")))) Assets.AddUnique(ToPackageName(Asset));

			if (Assets.Num() == 0)
			{
				Fail(JointScriptErrorCodes::InvalidArgument, TEXT("Pass -asset=<package>[,..]."), ExitCodes::Environment);
				return;
			}

			const FString Path = GetParam(TEXT("path"));

			if (!Path.IsEmpty() && Assets.Num() != 1)
			{
				Fail(JointScriptErrorCodes::InvalidArgument, TEXT("-path can only be used with a single asset."), ExitCodes::Environment);
				return;
			}

			for (const FString& Asset : Assets)
			{
				const FString Document = bLink ? (Path.IsEmpty() ? GetDefaultDocumentFile(Asset) : ToProjectPath(Path)) : GetLinkedManagers().FindRef(Asset);
				if (!CheckReportPath(Document)) return;
			}

			for (const FString& Asset : Assets)
			{
				FEntry& Entry = Entries.AddDefaulted_GetRef();
				Entry.Asset = Asset;

				UJointManager* Manager = LoadManager(Asset);

				if (!Manager)
				{
					Entry.Status = TEXT("failed");
					Entry.Result = FJointScriptResult::Failure(JointScriptErrorCodes::InvalidArgument, FString::Printf(TEXT("[%s] is not a Joint manager asset."), *Asset));
					Entry.ExitCode = ExitCodes::Environment;
					continue;
				}

				Entry.File = bLink ? (!Path.IsEmpty() ? ToProjectPath(Path) : GetDefaultDocumentFile(Asset)) : FJointTextSync::GetLinkedFile(Manager);
				if (!CheckReportPath(Entry.File)) return;

				const bool bReadOnly = bLink && HasSwitch(TEXT("readonly"));

				Entry.Result = bLink
					? UJointScriptingLibrary::LinkJointManagerToTextFile(Manager, Entry.File, !bReadOnly)
					: UJointScriptingLibrary::UnlinkJointManager(Manager);

				if (bReadOnly && Entry.Result.bSucceeded)
				{
					FJointScriptResult ReadOnlyResult = UJointScriptingLibrary::SetLinkedTextFileReadOnly(Manager, true);
					ReadOnlyResult.Messages.Insert(Entry.Result.Messages, 0);
					Entry.Result = ReadOnlyResult;
				}

				if (Entry.Result.bSucceeded && Manager->GetPackage()->IsDirty())
				{
					const FJointScriptResult SaveResult = UJointScriptingLibrary::SaveJointManager(Manager, false);

					if (!SaveResult.bSucceeded)
					{
						FJointScriptResult Result = SaveResult;
						Result.Messages.Insert(Entry.Result.Messages, 0);
						Entry.Result = Result;
					}
					else if (bLink)
					{
						FJointTextSync::RecordSavedLink(Manager);
					}
				}

				Entry.ExitCode = GetExitCode(Entry.Result, false);
				Entry.Status = !Entry.Result.bSucceeded ? TEXT("failed") : bLink ? TEXT("linked") : TEXT("unlinked");
			}
		}

		int32 Finish()
		{
			int32 ExitCode = ExitCodes::Success;
			int32 FailedCount = 0;

			TArray<TSharedPtr<FJsonValue>> Results;

			for (const FEntry& Entry : Entries)
			{
				ExitCode = FMath::Max(ExitCode, Entry.ExitCode);
				if (Entry.ExitCode != ExitCodes::Success) ++FailedCount;

				Results.Add(MakeShared<FJsonValueObject>(Entry.ToJson()));

				const FString Target = !Entry.Asset.IsEmpty() ? Entry.Asset : Entry.File;
				const int32 OperationCount = CountOperations(Entry);

				//Failures are warnings: an error log would make the engine replace the exit code with 1.
				if (Entry.ExitCode == ExitCodes::Success)
				{
					UE_LOG(LogJointEditor, Display, TEXT("JointScript %s [%s] %s%s %s"), *Op, *Target, *Entry.Status,
						OperationCount > 0 ? *FString::Printf(TEXT(" (%d operation(s))"), OperationCount) : TEXT(""), *Entry.Result.Message);
				}
				else
				{
					const FString Code = Entry.Result.ErrorCode.IsNone() ? FString() : TEXT(" ") + Entry.Result.ErrorCode.ToString();
					UE_LOG(LogJointEditor, Warning, TEXT("JointScript %s [%s] %s%s: %s"), *Op, *Target, *Entry.Status, *Code, *Entry.Result.Message);
				}

				for (const FJointScriptMessage& Message : Entry.Result.Messages)
				{
					if (Message.Severity == EJointScriptMessageSeverity::Info) continue;
					UE_LOG(LogJointEditor, Warning, TEXT("    %s: %s"), SeverityToString(Message.Severity), *Message.Message);
				}
			}

			TSharedRef<FJsonObject> Report = MakeShared<FJsonObject>();
			Report->SetStringField(TEXT("format"), TEXT("joint-script-report"));
			Report->SetNumberField(TEXT("version"), ReportVersion);
			Report->SetStringField(TEXT("op"), Op);
			Report->SetNumberField(TEXT("exitCode"), ExitCode);
			Report->SetArrayField(TEXT("results"), Results);

			if (!ReportFile.IsEmpty() && !bReportPathCollision)
			{
				IFileManager::Get().MakeDirectory(*FPaths::GetPath(ReportFile), true);

				if (!FFileHelper::SaveStringToFile(JointTextFormat::SerializeCanonical(Report), *ReportFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
				{
					UE_LOG(LogJointEditor, Warning, TEXT("JointScript: failed to write the report [%s]."), *ReportFile);
					ExitCode = FMath::Max(ExitCode, ExitCodes::Environment);
				}
			}

			UE_LOG(LogJointEditor, Display, TEXT("JointScript %s finished: %d item(s), %d failed, exit code %d."), *Op, Entries.Num(), FailedCount, ExitCode);

			return ExitCode;
		}

	private:

		FString Op;
		TArray<FString> Switches;
		TMap<FString, FString> Params;
		TArray<FEntry> Entries;
		FString ReportFile;
		bool bReportPathCollision = false;
		mutable TOptional<TMap<FString, FString>> LinkedManagers;
	};
}

UJointScriptCommandlet::UJointScriptCommandlet()
{
	IsClient = false;
	IsServer = false;
	IsEditor = true;
	LogToConsole = true;

	//Each failure is logged with its messages already. The summary would repeat them.
	ShowErrorCount = false;

	HelpDescription = TEXT("Export, apply, validate and check the Joint text documents (JointScripts) without opening the editor.");
	HelpUsage = TEXT("-run=JointScript -op=<export|apply|validate|status|catalog|link|unlink> [-asset=<package>[,..]|-path=<file or dir>[,..]|-linked|-all] [-dryrun] [-create] [-compile] [-report=<file>]");
}

int32 UJointScriptCommandlet::Main(const FString& Params)
{
	using namespace JointScriptCommandletHelpers;

	TArray<FString> Tokens;
	TArray<FString> Switches;
	TMap<FString, FString> ParamValues;
	ParseCommandLine(*Params, Tokens, Switches, ParamValues);

	const FString* Op = ParamValues.Find(TEXT("op"));

	//The asset registry is not scanned on commandlet startup. Blueprint node classes and -all need it.
	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
	AssetRegistry.SearchAllAssets(true);

	FRunner Runner(Op ? Op->ToLower() : FString(), Switches, ParamValues);
	return Runner.Run();
}
