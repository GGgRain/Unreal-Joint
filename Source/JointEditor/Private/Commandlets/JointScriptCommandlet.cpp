//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Commandlets/JointScriptCommandlet.h"

#include "JointEditorLogChannels.h"
#include "JointEdUtils.h"
#include "JointManager.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor/Script/JointFileFormat.h"
#include "Editor/Script/JointScriptCall.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointTextDocument.h"
#include "Editor/Text/JointTextSync.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "UObject/Package.h"
#include "UObject/UObjectIterator.h"

namespace JointScriptCommandletHelpers
{
	constexpr int32 ReportVersion = 2;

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
	int32 GetExitCode(const FJointScriptResult& Result)
	{
		if (Result.bSucceeded) return ExitCodes::Success;

		switch (Result.ErrorCode)
		{
		case EJointScriptErrorCode::InvalidInput:
		case EJointScriptErrorCode::Drift:
		case EJointScriptErrorCode::FormatChanged:
		case EJointScriptErrorCode::Conflict:
			return ExitCodes::Validation;
		case EJointScriptErrorCode::ApplyFailed:
		case EJointScriptErrorCode::CompileFailed:
		case EJointScriptErrorCode::SaveFailed:
			return ExitCodes::Apply;
		default:
			return ExitCodes::Environment;
		}
	}

	template <typename EnumType>
	FString EnumName(const EnumType Value)
	{
		return StaticEnum<EnumType>()->GetNameStringByValue(static_cast<int64>(Value));
	}

	FString CamelCase(FString Name)
	{
		if (!Name.IsEmpty()) Name[0] = FChar::ToLower(Name[0]);
		return Name;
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
		//A stored path under a root whose folder is unknown stays as it is: the operation reports RootMissing.
		if (FJointFileRoots::HasRoot(Path))
		{
			const FString File = FJointFileRoots::ToFile(Path);
			return File.IsEmpty() ? Path : File;
		}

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
	 * One processed file or asset.
	 */
	struct FEntry
	{
		FString Asset;
		FString File;
		FString Status;
		FJointScriptResult Result;
		int32 ExitCode = ExitCodes::Success;

		TSharedRef<FJsonObject> ToJson() const
		{
			TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
			if (!Asset.IsEmpty()) Object->SetStringField(TEXT("asset"), Asset);
			if (!File.IsEmpty())
			{
				Object->SetStringField(TEXT("file"), File);

				//The file as a link stores it, and its root.
				const FString StoredPath = FJointFileRoots::HasRoot(File) ? File : FJointFileRoots::MakeStoredPathOrAbsolute(File);
				Object->SetStringField(TEXT("storedPath"), StoredPath);
				const FString Root = FJointFileRoots::Resolve(StoredPath).Root;
				if (!Root.IsEmpty()) Object->SetStringField(TEXT("root"), Root);
			}
			Object->SetStringField(TEXT("status"), Status);
			Object->SetBoolField(TEXT("succeeded"), ExitCode == ExitCodes::Success);
			if (Result.ErrorCode != EJointScriptErrorCode::None) Object->SetStringField(TEXT("errorCode"), EnumName(Result.ErrorCode));
			if (Result.State != EJointLinkState::None) Object->SetStringField(TEXT("state"), CamelCase(EnumName(Result.State)));
			Object->SetStringField(TEXT("message"), Result.Message);

			if (Result.Manager)
			{
				const FJointFileLink Link = UJointScriptingLibrary::GetLink(Result.Manager);
				if (Link.IsLinked()) Object->SetStringField(TEXT("format"), Link.Format.ToString());
			}

			TArray<TSharedPtr<FJsonValue>> Messages;
			for (const FJointScriptMessage& Message : Result.Messages)
			{
				TSharedRef<FJsonObject> MessageObject = MakeShared<FJsonObject>();
				MessageObject->SetStringField(TEXT("severity"), SeverityToString(Message.Severity));
				MessageObject->SetStringField(TEXT("message"), Message.Message);
				if (Message.NodeGuid.IsValid()) MessageObject->SetStringField(TEXT("nodeGuid"), Message.NodeGuid.ToString(EGuidFormats::DigitsWithHyphens));
				if (!Message.File.IsEmpty()) MessageObject->SetStringField(TEXT("file"), Message.File);
				if (Message.Line > 0) MessageObject->SetNumberField(TEXT("line"), Message.Line);
				if (Message.Column > 0) MessageObject->SetNumberField(TEXT("column"), Message.Column);
				Messages.Add(MakeShared<FJsonValueObject>(MessageObject));
			}
			if (Messages.Num() > 0) Object->SetArrayField(TEXT("messages"), Messages);

			TArray<TSharedPtr<FJsonValue>> Dependencies;
			for (const FString& Dependency : Result.Dependencies) Dependencies.Add(MakeShared<FJsonValueString>(Dependency));
			if (Dependencies.Num() > 0) Object->SetArrayField(TEXT("dependencies"), Dependencies);

			TSharedPtr<FJsonObject> Plan;
			if (!Result.Plan.IsEmpty() && FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Result.Plan), Plan) && Plan.IsValid()
				&& Plan->HasTypedField<EJson::Array>(TEXT("operations")))
			{
				Object->SetArrayField(TEXT("operations"), Plan->GetArrayField(TEXT("operations")));
			}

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
				if (!Report.EndsWith(TEXT(".json")))
				{
					Fail(FString::Printf(TEXT("The report path [%s] must have the .json extension."), *Report));
					return Finish();
				}
				ReportFile = FJointTextSync::NormalizePath(ToProjectPath(Report));
			}

			if (Op == TEXT("create")) RunCreate();
			else if (Op == TEXT("compile")) RunAssets();
			else if (Op == TEXT("export")) RunAssets();
			else if (Op == TEXT("apply")) RunFiles();
			else if (Op == TEXT("status")) RunFiles();
			else if (Op == TEXT("validate")) RunFiles();
			else if (Op == TEXT("catalog")) RunCatalog();
			else if (Op == TEXT("link")) RunLink(true);
			else if (Op == TEXT("unlink")) RunLink(false);
			else Fail(FString::Printf(TEXT("Unknown -op=%s. Use create, compile, export, apply, validate, status, catalog, link or unlink."), *Op));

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
		 * Record a failure that is not about a single file or asset (ex, invalid arguments).
		 */
		void Fail(const FString& Message)
		{
			FEntry& Entry = Entries.AddDefaulted_GetRef();
			Entry.Status = TEXT("failed");
			Entry.Result = FJointScriptResult::Failure(EJointScriptErrorCode::Environment, Message);
			Entry.ExitCode = ExitCodes::Environment;
		}

		bool CheckReportPath(const FString& Path)
		{
			if (ReportFile.IsEmpty() || Path.IsEmpty() || !FPaths::IsSamePath(ReportFile, Path)) return true;

			bReportPathCollision = true;
			Fail(FString::Printf(TEXT("The report path [%s] overlaps a Joint file input or output."), *ReportFile));
			return false;
		}

		FEntry& AddEntry(const FString& Asset, const FString& File, const FJointScriptResult& Result, const FString& Status)
		{
			FEntry& Entry = Entries.AddDefaulted_GetRef();
			Entry.Asset = Asset;
			Entry.File = File.IsEmpty() ? Result.File : File;
			Entry.Result = Result;
			Entry.ExitCode = GetExitCode(Result);
			Entry.Status = Result.bSucceeded ? Status : TEXT("failed");
			return Entry;
		}

		/**
		 * Directory of the default documents: -root, or <Project>/JointScripts.
		 */
		FString GetDocumentRoot() const
		{
			const FString Root = GetParam(TEXT("root"));
			return Root.IsEmpty() ? UJointScriptingLibrary::GetScriptsDirectory() : ToProjectPath(Root);
		}

		/**
		 * File of a package: its linked file when the asset is linked, else the default document under the root.
		 */
		FString GetAssetFile(const FString& PackageName) const
		{
			if (const FString* LinkedFile = GetLinkedManagers().Find(PackageName)) return *LinkedFile;

			FString RelativePath = PackageName;
			RelativePath.RemoveFromStart(TEXT("/"));
			return FJointTextSync::NormalizePath(GetDocumentRoot() / RelativePath + TEXT(".joint.json"));
		}

		/**
		 * Linked Joint managers from the asset registry: package name -> file.
		 */
		const TMap<FString, FString>& GetLinkedManagers() const
		{
			if (!LinkedManagers.IsSet())
			{
				TMap<FString, FString> Map;
				//A link under a root that has no folder here keeps its stored path, and its operation reports RootMissing.
				for (const FJointLinkedManager& Linked : UJointScriptingLibrary::FindLinkedManagers(FString())) Map.Add(Linked.Asset, Linked.File.IsEmpty() ? Linked.StoredFile : Linked.File);
				LinkedManagers = MoveTemp(Map);
			}
			return LinkedManagers.GetValue();
		}

		TArray<FString> GetAssetParam() const
		{
			TArray<FString> Assets;
			for (const FString& Asset : SplitList(GetParam(TEXT("asset")))) Assets.AddUnique(ToPackageName(Asset));
			return Assets;
		}

	private:

		void RunCreate()
		{
			const TArray<FString> Assets = GetAssetParam();
			if (Assets.Num() == 0) return Fail(TEXT("Pass -asset=<package>[,..]."));

			for (const FString& Asset : Assets)
			{
				FJointScriptResult Result;
				if (UJointManager* Manager = UJointScriptingLibrary::CreateManager(Asset, Result))
				{
					FJointScriptResult SaveResult = UJointScriptingLibrary::Save(Manager);
					SaveResult.Message = Result.Message + TEXT(" ") + SaveResult.Message;
					Result = SaveResult;
				}
				AddEntry(Asset, FString(), Result, TEXT("created"));
			}
		}

		void RunCatalog()
		{
			const FString Path = GetParam(TEXT("path"));
			const FString OutputDirectory = Path.IsEmpty() ? GetDocumentRoot() / TEXT("_schema") : ToProjectPath(Path);
			if (!CheckReportPath(OutputDirectory / TEXT("joint-catalog.json")) || !CheckReportPath(OutputDirectory / TEXT("joint-text.schema.json"))) return;

			AddEntry(FString(), OutputDirectory, UJointScriptingLibrary::WriteCatalog(OutputDirectory), TEXT("exported"));
		}

		/**
		 * Package names of the Joint managers for compile and export: -asset, the linked managers with -linked, or every Joint manager with -all (optionally under -under).
		 */
		TArray<FString> CollectAssets()
		{
			TArray<FString> Assets = GetAssetParam();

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

		void RunAssets()
		{
			const bool bExport = Op == TEXT("export");
			const TArray<FString> Assets = CollectAssets();

			if (Assets.Num() == 0) return Fail(TEXT("No Joint manager selected. Pass -asset=<package>[,..], -linked or -all."));

			const FString Path = bExport ? GetParam(TEXT("path")) : FString();
			if (!Path.IsEmpty() && Assets.Num() != 1) return Fail(TEXT("-path can only be used with a single asset."));

			FJointExportOptions Options;
			Options.bIncludeLayout = !HasSwitch(TEXT("nolayout"));
			Options.bDryRun = HasSwitch(TEXT("dryrun"));
			Options.bOverwrite = HasSwitch(TEXT("force"));

			const FString Format = GetParam(TEXT("format"));
			if (!Format.IsEmpty()) Options.Format = TSoftClassPtr<UJointFileFormat>(FSoftObjectPath(Format));

			for (const FString& Asset : Assets)
			{
				if (bExport && !CheckReportPath(Path.IsEmpty() ? GetAssetFile(Asset) : ToProjectPath(Path))) return;
			}

			for (const FString& Asset : Assets)
			{
				UJointManager* Manager = LoadManager(Asset);

				if (!Manager)
				{
					AddEntry(Asset, FString(), FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("[%s] is not a Joint manager asset."), *Asset)), FString());
					continue;
				}

				if (!bExport)
				{
					AddEntry(Asset, FString(), UJointScriptingLibrary::Compile(Manager), TEXT("compiled"));
					continue;
				}

				const FString File = Path.IsEmpty() ? GetAssetFile(Asset) : ToProjectPath(Path);

				//The file is the source of its asset: there is nothing to export.
				if (Path.IsEmpty() && FJointTextSync::IsReadOnlyDocument(Manager, File))
				{
					AddEntry(Asset, File, FJointScriptResult::Success(TEXT("The asset is linked to a read only file; it is not exported.")), TEXT("skipped"));
					continue;
				}

				FString Before;
				const bool bExisted = FFileHelper::LoadFileToString(Before, *File);

				const FJointScriptResult Result = UJointScriptingLibrary::Export(Manager, File, Options);

				FString After;
				const bool bChanged = !bExisted || !FFileHelper::LoadFileToString(After, *File) || !After.Equals(Before, ESearchCase::CaseSensitive);

				AddEntry(Asset, File, Result, Options.bDryRun ? TEXT("planned") : bChanged ? TEXT("exported") : TEXT("unchanged"));
			}
		}

		/**
		 * Files for apply and status: -path (files or directories), -asset (their files), the linked files with -linked, or every document under the root with -all.
		 */
		TArray<FString> CollectFiles(TMap<FString, TArray<FString>>& ExpectedAssets)
		{
			TArray<FString> Files;
			TArray<FString> Directories;

			for (const FString& Path : SplitList(GetParam(TEXT("path"))))
			{
				const FString ProjectPath = ToProjectPath(Path);
				if (FJointFileRoots::HasRoot(ProjectPath))
				{
					Files.AddUnique(ProjectPath);
					continue;
				}

				const FString FullPath = FJointTextSync::NormalizePath(ProjectPath);

				if (IFileManager::Get().DirectoryExists(*FullPath)) Directories.Add(FullPath);
				else Files.AddUnique(FullPath);
			}

			auto AddAssetFile = [&Files, &ExpectedAssets](const FString& File, const FString& Asset)
			{
				const FString Normalized = FJointFileRoots::HasRoot(File) ? File : FJointTextSync::NormalizePath(File);
				Files.AddUnique(Normalized);
				ExpectedAssets.FindOrAdd(Normalized).AddUnique(Asset);
			};

			for (const FString& Asset : GetAssetParam()) AddAssetFile(GetAssetFile(Asset), Asset);

			if (HasSwitch(TEXT("linked")))
			{
				for (const TPair<FString, FString>& Pair : GetLinkedManagers()) AddAssetFile(Pair.Value, Pair.Key);
			}

			if (HasSwitch(TEXT("all"))) Directories.Add(GetDocumentRoot());

			//The files of a directory: the documents that a format reads (by its extensions, without the files it says are not documents).

			for (const FString& Directory : Directories)
			{
				TArray<FString> Found;
				IFileManager::Get().FindFilesRecursive(Found, *Directory, TEXT("*"), true, false);
				Found.Sort();

				for (FString& File : Found)
				{
					File = FJointTextSync::NormalizePath(File);

					//The schema folder holds the catalog and schema.
					if (File.Contains(TEXT("/_schema/"))) continue;
					if (!UJointFileFormat::IsDocumentOfAnyFormat(File)) continue;

					Files.AddUnique(File);
				}
			}

			return Files;
		}

		void RunFiles()
		{
			const bool bStatus = Op == TEXT("status");
			const bool bValidate = Op == TEXT("validate");

			TMap<FString, TArray<FString>> ExpectedAssets;
			const TArray<FString> Files = CollectFiles(ExpectedAssets);

			if (Files.Num() == 0) return Fail(TEXT("No file found. Pass -path=<file or dir>[,..], -asset=<package>[,..], -linked or -all."));

			for (const FString& File : Files)
			{
				if (!CheckReportPath(File)) return;
			}

			FJointApplyOptions Options;
			Options.bDryRun = HasSwitch(TEXT("dryrun"));
			Options.bSave = true;
			Options.bCreateMissing = HasSwitch(TEXT("create"));
			Options.bAllowAssetMismatch = HasSwitch(TEXT("allowmismatch"));
			Options.bAcceptFormatChange = HasSwitch(TEXT("acceptformat"));
			Options.bWriteBack = !HasSwitch(TEXT("noexport"));

			const FString Format = GetParam(TEXT("format"));
			if (!Format.IsEmpty()) Options.Format = TSoftClassPtr<UJointFileFormat>(FSoftObjectPath(Format));

			for (const FString& File : Files)
			{
				FString Asset;

				if (const TArray<FString>* Assets = ExpectedAssets.Find(File))
				{
					if (Assets->Num() > 1)
					{
						AddEntry(FString(), File, FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput,
							FString::Printf(TEXT("[%s] was selected for several assets: %s."), *File, *FString::Join(*Assets, TEXT(", ")))), FString());
						continue;
					}

					Asset = (*Assets)[0];
				}

				UJointManager* Manager = Asset.IsEmpty() ? nullptr : LoadManager(Asset);

				if (bStatus)
				{
					RecordStatus(Asset, File, UJointScriptingLibrary::Status(Manager, File));
					continue;
				}

				if (bValidate)
				{
					//Check and compile only: nothing is applied, saved, written or recorded.
					const FJointScriptResult Result = UJointScriptingLibrary::Validate(Manager, File);
					AddEntry(Result.Manager ? Result.Manager->GetPackage()->GetName() : Asset, File, Result, TEXT("valid"));
					continue;
				}

				const FJointScriptResult Result = UJointScriptingLibrary::Apply(Manager, File, Options);
				const FString ResultAsset = Result.Manager ? Result.Manager->GetPackage()->GetName() : Asset;
				const int32 OperationCount = Result.CountOperations();

				AddEntry(ResultAsset, File, Result, Options.bDryRun
					? (OperationCount == 0 ? TEXT("upToDate") : TEXT("planned"))
					: Result.bCreated ? TEXT("created") : OperationCount == 0 ? TEXT("upToDate") : TEXT("applied"));
			}
		}

		void RecordStatus(const FString& Asset, const FString& File, const FJointScriptResult& Result)
		{
			const FString ResultAsset = Result.Manager ? Result.Manager->GetPackage()->GetName() : Asset;
			FEntry& Entry = AddEntry(ResultAsset, File, Result, CamelCase(EnumName(Result.State)));

			//A comparison that found a difference is a validation failure.
			if (Result.bSucceeded && Result.State != EJointLinkState::InSync)
			{
				Entry.ExitCode = ExitCodes::Validation;
				Entry.Status = Result.State == EJointLinkState::MissingAsset ? TEXT("assetMissing") : CamelCase(EnumName(Result.State));
			}
			else if (!Result.bSucceeded && Result.State == EJointLinkState::FormatChanged)
			{
				Entry.Status = TEXT("formatChanged");
			}
		}

		/**
		 * Link the -asset managers to their files (-path for a single asset, else the default document), or unlink them. Saves the managers.
		 */
		void RunLink(const bool bLink)
		{
			const TArray<FString> Assets = GetAssetParam();
			if (Assets.Num() == 0) return Fail(TEXT("Pass -asset=<package>[,..]."));

			const FString Path = GetParam(TEXT("path"));
			if (!Path.IsEmpty() && Assets.Num() != 1) return Fail(TEXT("-path can only be used with a single asset."));

			FJointLinkOptions Options;
			Options.bReadOnly = HasSwitch(TEXT("readonly"));
			const FString Format = GetParam(TEXT("format"));
			if (!Format.IsEmpty()) Options.Format = TSoftClassPtr<UJointFileFormat>(FSoftObjectPath(Format));

			for (const FString& Asset : Assets)
			{
				UJointManager* Manager = LoadManager(Asset);

				if (!Manager)
				{
					AddEntry(Asset, FString(), FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, FString::Printf(TEXT("[%s] is not a Joint manager asset."), *Asset)), FString());
					continue;
				}

				const FString File = bLink ? (Path.IsEmpty() ? GetAssetFile(Asset) : ToProjectPath(Path)) : FJointTextSync::GetLinkedFile(Manager);
				if (!CheckReportPath(File)) return;

				FJointScriptResult Result = bLink ? UJointScriptingLibrary::Link(Manager, File, Options) : UJointScriptingLibrary::Unlink(Manager);

				if (Result.bSucceeded && Manager->GetPackage()->IsDirty())
				{
					FJointScriptResult SaveResult = UJointScriptingLibrary::Save(Manager);

					if (!SaveResult.bSucceeded)
					{
						SaveResult.Messages.Insert(Result.Messages, 0);
						Result = SaveResult;
					}
					else if (bLink)
					{
						FJointTextSync::RecordSavedLink(Manager);
					}
				}

				AddEntry(Asset, File, Result, bLink ? TEXT("linked") : TEXT("unlinked"));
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
				const int32 OperationCount = Entry.Result.CountOperations();

				//Failures are warnings: an error log would make the engine replace the exit code with 1.
				if (Entry.ExitCode == ExitCodes::Success)
				{
					UE_LOG(LogJointEditor, Display, TEXT("JointScript %s [%s] %s%s %s"), *Op, *Target, *Entry.Status,
						OperationCount > 0 ? *FString::Printf(TEXT(" (%d operation(s))"), OperationCount) : TEXT(""), *Entry.Result.Message);
				}
				else
				{
					const FString Code = Entry.Result.ErrorCode == EJointScriptErrorCode::None ? FString() : TEXT(" ") + EnumName(Entry.Result.ErrorCode);
					UE_LOG(LogJointEditor, Warning, TEXT("JointScript %s [%s] %s%s: %s"), *Op, *Target, *Entry.Status, *Code, *Entry.Result.Message);
				}

				for (const FJointScriptMessage& Message : Entry.Result.Messages)
				{
					if (Message.Severity == EJointScriptMessageSeverity::Info) continue;

					const FString Position = Message.File.IsEmpty() ? FString() : FString::Printf(TEXT("%s:%d:%d: "), *Message.File, Message.Line, Message.Column);
					UE_LOG(LogJointEditor, Warning, TEXT("    %s: %s%s"), SeverityToString(Message.Severity), *Position, *Message.Message);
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

namespace JointScriptCommandletHelpers
{
	/**
	 * Calls by name (-call, -batch) and the list of the functions (-list): the tunnel to the scripting libraries (FJointScriptCall).
	 */
	class FCallRunner
	{
	public:

		FCallRunner(const TArray<FString>& InSwitches, const TMap<FString, FString>& InParams)
			: Switches(InSwitches)
			, Params(InParams)
		{
		}

		int32 Run()
		{
			const FString Report = GetParam(TEXT("report"));
			if (!Report.IsEmpty()) ReportFile = FJointTextSync::NormalizePath(ToProjectPath(Report));

			if (HasSwitch(TEXT("list")) || Params.Contains(TEXT("list")))
			{
				Op = TEXT("list");
				RunList();
			}
			else if (!GetParam(TEXT("batch")).IsEmpty())
			{
				Op = TEXT("batch");
				RunBatch();
			}
			else
			{
				Op = TEXT("call");
				RunCall();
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

		void Fail(const FString& Message)
		{
			Errors.Add(Message);
			ExitCode = FMath::Max(ExitCode, ExitCodes::Environment);
		}

		bool ReadJsonFile(const FString& Path, TSharedPtr<FJsonValue>& OutValue)
		{
			FString Text;
			if (!FFileHelper::LoadFileToString(Text, *ToProjectPath(Path)))
			{
				Fail(FString::Printf(TEXT("Failed to read [%s]."), *Path));
				return false;
			}

			if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), OutValue) || !OutValue.IsValid())
			{
				Fail(FString::Printf(TEXT("[%s] is not JSON."), *Path));
				return false;
			}
			return true;
		}

		void RunList()
		{
			TSharedPtr<FJsonObject> Functions;
			FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(FJointScriptCall::DescribeFunctions()), Functions);

			//-list=<text>: the functions whose library or name contains it.
			const FString Filter = GetParam(TEXT("list"));
			TArray<TSharedPtr<FJsonValue>> Listed;
			for (const TSharedPtr<FJsonValue>& Function : Functions->GetArrayField(TEXT("functions")))
			{
				const TSharedPtr<FJsonObject> Object = Function->AsObject();
				const FString Name = Object->GetStringField(TEXT("library")) + TEXT(".") + Object->GetStringField(TEXT("name"));
				if (!Filter.IsEmpty() && !Name.Contains(Filter)) continue;
				Listed.Add(Function);
				UE_LOG(LogJointEditor, Display, TEXT("JointScript function %s"), *Name);
			}

			ReportFields.Add(TEXT("functions"), MakeShared<FJsonValueArray>(Listed));
		}

		void RunCall()
		{
			const FString Name = GetParam(TEXT("call"));
			if (Name.IsEmpty()) return Fail(TEXT("Pass -call=<function> with -args=<json> or -argsfile=<file.json>, -batch=<file.json>, or -list."));

			TSharedPtr<FJsonValue> Arguments;
			const FString ArgsFile = GetParam(TEXT("argsfile"));
			const FString ArgsText = GetParam(TEXT("args"));

			if (!ArgsFile.IsEmpty())
			{
				if (!ReadJsonFile(ArgsFile, Arguments)) return;
			}
			else if (!ArgsText.IsEmpty())
			{
				if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(ArgsText), Arguments) || !Arguments.IsValid())
				{
					return Fail(TEXT("-args is not JSON. The command line often drops its quotes: write the arguments to a file and pass -argsfile=<file.json>."));
				}
			}

			if (Arguments.IsValid() && Arguments->Type != EJson::Object) return Fail(TEXT("The arguments are a JSON object: {\"Parameter\": value, ...}."));

			RunStep(Name, Arguments.IsValid() ? Arguments->AsObject() : nullptr, FString());
			SaveChangedManagers();
		}

		void RunBatch()
		{
			TSharedPtr<FJsonValue> Batch;
			if (!ReadJsonFile(GetParam(TEXT("batch")), Batch)) return;

			const TArray<TSharedPtr<FJsonValue>>* Steps = nullptr;
			if (!Batch->TryGetArray(Steps))
			{
				return Fail(TEXT("A batch is a JSON array of {\"call\": <function>, \"args\": {...}, \"as\": <name>}."));
			}

			const bool bContinue = HasSwitch(TEXT("continue"));

			for (int32 Index = 0; Index < Steps->Num(); ++Index)
			{
				const TSharedPtr<FJsonObject> Step = (*Steps)[Index]->AsObject();
				FString Name;
				if (!Step.IsValid() || !Step->TryGetStringField(TEXT("call"), Name))
				{
					Fail(FString::Printf(TEXT("Step %d has no \"call\"."), Index));
					if (!bContinue) break;
					continue;
				}

				FString Label;
				Step->TryGetStringField(TEXT("as"), Label);

				//{"$ref": "<as>"} or {"$ref": "<as>.<output>[.<field>..]"}: an output of an earlier step.
				TSharedPtr<FJsonValue> Arguments = Step->TryGetField(TEXT("args"));
				FString RefError;
				if (Arguments.IsValid()) Arguments = ResolveRefs(Arguments, RefError);
				if (!RefError.IsEmpty())
				{
					Fail(FString::Printf(TEXT("Step %d (%s): %s"), Index, *Name, *RefError));
					if (!bContinue) break;
					continue;
				}

				if (Arguments.IsValid() && Arguments->Type != EJson::Object)
				{
					Fail(FString::Printf(TEXT("Step %d (%s): \"args\" is a JSON object."), Index, *Name));
					if (!bContinue) break;
					continue;
				}

				const bool bSucceeded = RunStep(Name, Arguments.IsValid() ? Arguments->AsObject() : nullptr, Label);
				if (!bSucceeded && !bContinue) break;
			}

			SaveChangedManagers();
		}

		TSharedPtr<FJsonValue> ResolveRefs(const TSharedPtr<FJsonValue>& Value, FString& OutError) const
		{
			if (!Value.IsValid()) return Value;

			if (Value->Type == EJson::Array)
			{
				TArray<TSharedPtr<FJsonValue>> Items;
				for (const TSharedPtr<FJsonValue>& Item : Value->AsArray()) Items.Add(ResolveRefs(Item, OutError));
				return MakeShared<FJsonValueArray>(Items);
			}

			if (Value->Type != EJson::Object) return Value;

			const TSharedPtr<FJsonObject> Object = Value->AsObject();
			FString Ref;
			if (Object->Values.Num() == 1 && Object->TryGetStringField(TEXT("$ref"), Ref))
			{
				TArray<FString> Parts;
				Ref.ParseIntoArray(Parts, TEXT("."));
				const TSharedPtr<FJsonObject>* Outputs = Parts.Num() > 0 ? Labels.Find(Parts[0]) : nullptr;
				if (!Outputs)
				{
					OutError = FString::Printf(TEXT("No earlier step is named [%s] (\"as\")."), Parts.Num() > 0 ? *Parts[0] : *Ref);
					return Value;
				}

				//"<as>" alone is the return value.
				TSharedPtr<FJsonValue> Current = Parts.Num() == 1 ? (*Outputs)->TryGetField(TEXT("returnValue")) : TSharedPtr<FJsonValue>(MakeShared<FJsonValueObject>(*Outputs));
				for (int32 Index = 1; Index < Parts.Num(); ++Index)
				{
					const TSharedPtr<FJsonObject>* Field = nullptr;
					if (!Current.IsValid() || !Current->TryGetObject(Field) || !(*Field)->HasField(Parts[Index]))
					{
						OutError = FString::Printf(TEXT("[%s] has no [%s]."), *Ref, *Parts[Index]);
						return Value;
					}
					Current = (*Field)->TryGetField(Parts[Index]);
				}

				if (!Current.IsValid()) OutError = FString::Printf(TEXT("[%s] has no value."), *Ref);
				return Current;
			}

			TSharedRef<FJsonObject> Resolved = MakeShared<FJsonObject>();
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Object->Values) Resolved->SetField(Pair.Key, ResolveRefs(Pair.Value, OutError));
			return MakeShared<FJsonValueObject>(Resolved);
		}

		bool RunStep(const FString& Name, const TSharedPtr<FJsonObject>& Arguments, const FString& Label)
		{
			const FJointScriptCallResult Result = FJointScriptCall::Call(Name, Arguments);

			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("call"), Result.Function.IsEmpty() ? Name : Result.Function);
			if (!Label.IsEmpty()) Entry->SetStringField(TEXT("as"), Label);
			Entry->SetBoolField(TEXT("succeeded"), Result.Succeeded());
			if (!Result.Error.IsEmpty()) Entry->SetStringField(TEXT("error"), Result.Error);
			if (Result.Outputs.IsValid()) Entry->SetObjectField(TEXT("outputs"), Result.Outputs);
			Calls.Add(MakeShared<FJsonValueObject>(Entry));

			if (!Label.IsEmpty() && Result.Outputs.IsValid()) Labels.Add(Label, Result.Outputs);

			int32 StepExitCode = ExitCodes::Success;
			if (!Result.bCalled) StepExitCode = ExitCodes::Environment;
			else if (Result.ScriptResult.IsSet()) StepExitCode = GetExitCode(Result.ScriptResult.GetValue());
			ExitCode = FMath::Max(ExitCode, StepExitCode);

			if (Result.Succeeded())
			{
				UE_LOG(LogJointEditor, Display, TEXT("JointScript call %s: %s"), *Entry->GetStringField(TEXT("call")),
					Result.ScriptResult.IsSet() ? *Result.ScriptResult->Message : TEXT("done"));
			}
			else
			{
				UE_LOG(LogJointEditor, Warning, TEXT("JointScript call %s failed: %s"), *Entry->GetStringField(TEXT("call")),
					!Result.Error.IsEmpty() ? *Result.Error : Result.ScriptResult.IsSet() ? *Result.ScriptResult->Message : TEXT(""));
			}

			return Result.Succeeded();
		}

		/**
		 * Save the Joint managers the calls changed (their packages are dirty), unless -nosave: a commandlet's changes are gone when it ends.
		 * Saving compiles them first (UJointScriptingLibrary::Save).
		 */
		void SaveChangedManagers()
		{
			TArray<UJointManager*> Changed;
			for (TObjectIterator<UJointManager> It; It; ++It)
			{
				if (It->IsAsset() && It->GetPackage() && It->GetPackage()->IsDirty()) Changed.Add(*It);
			}

			if (Changed.Num() == 0) return;

			if (HasSwitch(TEXT("nosave")))
			{
				for (const UJointManager* Manager : Changed) UE_LOG(LogJointEditor, Display, TEXT("JointScript: [%s] changed, not saved (-nosave)."), *Manager->GetPackage()->GetName());
				return;
			}

			for (UJointManager* Manager : Changed)
			{
				const FJointScriptResult Result = UJointScriptingLibrary::Save(Manager);

				TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
				Entry->SetStringField(TEXT("asset"), Manager->GetPackage()->GetName());
				Entry->SetBoolField(TEXT("succeeded"), Result.bSucceeded);
				Entry->SetStringField(TEXT("message"), Result.Message);
				Saved.Add(MakeShared<FJsonValueObject>(Entry));

				ExitCode = FMath::Max(ExitCode, GetExitCode(Result));
				UE_LOG(LogJointEditor, Display, TEXT("JointScript: %s"), *Result.Message);
			}
		}

		int32 Finish()
		{
			TSharedRef<FJsonObject> Report = MakeShared<FJsonObject>();
			Report->SetStringField(TEXT("format"), TEXT("joint-script-report"));
			Report->SetNumberField(TEXT("version"), ReportVersion);
			Report->SetStringField(TEXT("op"), Op);
			Report->SetNumberField(TEXT("exitCode"), ExitCode);
			if (Calls.Num() > 0 || Op != TEXT("list")) Report->SetArrayField(TEXT("calls"), Calls);
			if (Saved.Num() > 0) Report->SetArrayField(TEXT("saved"), Saved);
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : ReportFields) Report->SetField(Pair.Key, Pair.Value);

			if (Errors.Num() > 0)
			{
				TArray<TSharedPtr<FJsonValue>> ErrorValues;
				for (const FString& Error : Errors)
				{
					ErrorValues.Add(MakeShared<FJsonValueString>(Error));
					UE_LOG(LogJointEditor, Warning, TEXT("JointScript %s: %s"), *Op, *Error);
				}
				Report->SetArrayField(TEXT("errors"), ErrorValues);
			}

			const FString Text = JointTextFormat::SerializeCanonical(Report);

			if (!ReportFile.IsEmpty())
			{
				IFileManager::Get().MakeDirectory(*FPaths::GetPath(ReportFile), true);
				if (!FFileHelper::SaveStringToFile(Text, *ReportFile, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
				{
					UE_LOG(LogJointEditor, Warning, TEXT("JointScript: failed to write the report [%s]."), *ReportFile);
					ExitCode = FMath::Max(ExitCode, ExitCodes::Environment);
				}
			}
			else if (Op != TEXT("list"))
			{
				//Without -report, the report is in the log.
				UE_LOG(LogJointEditor, Display, TEXT("JointScript report: %s"), *Text.Replace(TEXT("\n"), TEXT(" ")));
			}

			UE_LOG(LogJointEditor, Display, TEXT("JointScript %s finished: %d call(s), exit code %d."), *Op, Calls.Num(), ExitCode);
			return ExitCode;
		}

	private:

		FString Op;
		TArray<FString> Switches;
		TMap<FString, FString> Params;
		FString ReportFile;
		int32 ExitCode = ExitCodes::Success;

		TArray<TSharedPtr<FJsonValue>> Calls;
		TArray<TSharedPtr<FJsonValue>> Saved;
		TArray<FString> Errors;
		TMap<FString, TSharedPtr<FJsonValue>> ReportFields;

		//The outputs of the batch steps by their "as".
		TMap<FString, TSharedPtr<FJsonObject>> Labels;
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

	HelpDescription = TEXT("Run the Joint scripting operations (create, compile, export, apply, status, catalog, link, unlink) without opening the editor.");
	HelpUsage = TEXT("-run=JointScript -op=<create|compile|export|apply|validate|status|catalog|link|unlink> [-asset=<package>[,..]|-path=<file or dir>[,..]|-linked|-all] [-dryrun] [-create] [-format=<class>] [-force] [-report=<file>]")
		TEXT(" | -call=<function> [-args=<json>|-argsfile=<file.json>] [-nosave] [-report=<file>] | -batch=<file.json> [-continue] [-nosave] [-report=<file>] | -list[=<text>] [-report=<file>]");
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

	//Calls by name: every function of the scripting libraries.
	const bool bCall = ParamValues.Contains(TEXT("call")) || ParamValues.Contains(TEXT("batch")) || ParamValues.Contains(TEXT("list"))
		|| Switches.ContainsByPredicate([](const FString& Switch) { return Switch.Equals(TEXT("list"), ESearchCase::IgnoreCase); });
	if (bCall && !Op)
	{
		FCallRunner CallRunner(Switches, ParamValues);
		return CallRunner.Run();
	}

	FRunner Runner(Op ? Op->ToLower() : FString(), Switches, ParamValues);
	return Runner.Run();
}
