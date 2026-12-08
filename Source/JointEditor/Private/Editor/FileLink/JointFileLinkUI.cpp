//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "JointFileLinkUI.h"
#include "Editor/JointEngineCompat.h"

#include "ISourceCodeAccessModule.h"
#include "ISourceCodeAccessor.h"
#include "JointEdUtils.h"
#include "JointManager.h"
#include "Dom/JsonObject.h"
#include "Editor/FileLink/JointFileRoots.h"
#include "Editor/Script/JointFileFormat.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformProcess.h"
#include "Markdown/SJointMDSlate_Admonitions.h"
#include "Misc/MessageDialog.h"
#include "MessageLogModule.h"
#include "Logging/MessageLog.h"
#include "Logging/TokenizedMessage.h"
#include "Misc/Paths.h"
#include "Modules/ModuleManager.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#define LOCTEXT_NAMESPACE "JointFileLinkUI"

const FName FJointFileLinkUI::MessageLogName(TEXT("JointFiles"));

void FJointFileLinkUI::RegisterMessageLog()
{
	FMessageLogModule& MessageLogModule = FModuleManager::LoadModuleChecked<FMessageLogModule>("MessageLog");

	FMessageLogInitializationOptions Options;
	Options.bShowFilters = true;
	Options.bAllowClear = true;
	Options.bShowPages = true;
	MessageLogModule.RegisterLogListing(MessageLogName, LOCTEXT("MessageLogLabel", "Joint Files"), Options);
}

void FJointFileLinkUI::UnregisterMessageLog()
{
	if (FMessageLogModule* MessageLogModule = FModuleManager::GetModulePtr<FMessageLogModule>("MessageLog"))
	{
		MessageLogModule->UnregisterLogListing(MessageLogName);
	}
}

void FJointFileLinkUI::LogResult(const FText& Title, const FJointScriptResult& Result)
{
	if (!FModuleManager::Get().IsModuleLoaded("MessageLog")) return;

	//The callers write the output log themselves; an echo would also turn expected failures into errors of automation tests.
	FMessageLog Log(MessageLogName);
	Log.SuppressLoggingToOutputLog(true);
	Log.NewPage(Title);
	Log.AddMessage(FTokenizedMessage::Create(Result.bSucceeded ? EMessageSeverity::Info : EMessageSeverity::Error, FText::FromString(Result.Message)));

	for (const FJointScriptMessage& Message : Result.Messages)
	{
		const EMessageSeverity::Type Severity = Message.Severity == EJointScriptMessageSeverity::Error ? EMessageSeverity::Error
			: Message.Severity == EJointScriptMessageSeverity::Warning ? EMessageSeverity::Warning : EMessageSeverity::Info;

		const TSharedRef<FTokenizedMessage> Line = FTokenizedMessage::Create(Severity);

		//A position is a link that opens the file there.
		if (!Message.File.IsEmpty())
		{
			const FString File = Message.File;
			const int32 LineNumber = Message.Line;
			const int32 Column = Message.Column;

			Line->AddToken(FActionToken::Create(
				FText::FromString(FString::Printf(TEXT("%s:%d:%d"), *FPaths::GetCleanFilename(File), LineNumber, Column)),
				FText::Format(LOCTEXT("OpenPositionTooltip", "Open {0} at line {1}"), FText::FromString(File), FText::AsNumber(LineNumber)),
				FOnActionTokenExecuted::CreateLambda([File, LineNumber, Column]() { OpenFile(File, LineNumber, Column); })));
		}

		Line->AddToken(FTextToken::Create(FText::FromString(Message.Message)));
		Log.AddMessage(Line);
	}
}

FString FJointFileLinkUI::FormatMessage(const FJointScriptMessage& Message)
{
	const TCHAR* Severity = Message.Severity == EJointScriptMessageSeverity::Error ? TEXT("error") : Message.Severity == EJointScriptMessageSeverity::Warning ? TEXT("warning") : TEXT("info");
	const FString Position = Message.File.IsEmpty() ? FString() : FString::Printf(TEXT("%s:%d:%d: "), *FPaths::GetCleanFilename(Message.File), Message.Line, Message.Column);
	return FString::Printf(TEXT("%s%s: %s"), *Position, Severity, *Message.Message);
}

void FJointFileLinkUI::OpenFile(const FString& File, const int32 Line, const int32 Column)
{
	//A stored path: relative to the project, {Root}/..., or absolute.
	const FString FullPath = FJointFileRoots::ToFile(File);

	if (FullPath.IsEmpty())
	{
		FJointEdUtils::FireNotification(LOCTEXT("OpenFileTitle", "Open File"), FText::FromString(FJointFileRoots::DescribeUnresolved(File)), EJointMDAdmonitionType::Warning);
		return;
	}

	if (!IFileManager::Get().FileExists(*FullPath))
	{
		FJointEdUtils::FireNotification(LOCTEXT("OpenFileTitle", "Open File"),
			FText::Format(LOCTEXT("OpenFileMissing", "[{0}] doesn't exist."), FText::FromString(FullPath)), EJointMDAdmonitionType::Warning);
		return;
	}

	if (Line > 0)
	{
		ISourceCodeAccessModule& SourceCodeAccess = FModuleManager::LoadModuleChecked<ISourceCodeAccessModule>("SourceCodeAccess");
		ISourceCodeAccessor& Accessor = SourceCodeAccess.GetAccessor();
		if (Accessor.CanAccessSourceCode() && Accessor.OpenFileAtLine(FullPath, Line, FMath::Max(Column, 1))) return;
	}

	FPlatformProcess::LaunchFileInDefaultExternalApplication(*FullPath);
}

void FJointFileLinkUI::OpenLinkedFile(const UJointManager* Manager)
{
	const FJointFileLink Link = UJointScriptingLibrary::GetLink(Manager);
	if (Link.IsLinked()) OpenFile(Link.File);
}

void FJointFileLinkUI::ApplyWithPreview(UJointManager* Manager)
{
	if (!Manager) return;

	const FText Title = FText::Format(LOCTEXT("ApplyTitle", "Apply the File of {0}"), FText::FromString(Manager->GetName()));

	FJointApplyOptions DryRun;
	DryRun.bDryRun = true;

	const FJointScriptResult Preview = UJointScriptingLibrary::Apply(Manager, FString(), DryRun);

	if (!Preview.bSucceeded)
	{
		Notify(Title, Preview);
		return;
	}

	const int32 Operations = Preview.CountOperations();

	if (Operations == 0)
	{
		FJointEdUtils::FireNotification(Title, LOCTEXT("ApplyUpToDate", "The Joint manager already holds what the file says."), EJointMDAdmonitionType::Info);
		return;
	}

	const FText Question = FText::Format(
		LOCTEXT("ApplyQuestion", "Applying [{0}] changes [{1}] with {2} operation(s):\n\n{3}\n\nApply them? It is one undo step, and the Joint manager is not saved."),
		FText::FromString(Preview.File), FText::FromString(Manager->GetName()), FText::AsNumber(Operations), FText::FromString(DescribePlan(Preview.Plan)));

	if (JointEngineCompat::OpenMessageDialog(EAppMsgType::YesNo, Question, Title) != EAppReturnType::Yes) return;

	Notify(Title, UJointScriptingLibrary::Apply(Manager, FString(), FJointApplyOptions()));
}

void FJointFileLinkUI::ExportLinkedFile(UJointManager* Manager)
{
	if (!Manager) return;

	const FText Title = FText::Format(LOCTEXT("ExportTitle", "Export {0}"), FText::FromString(Manager->GetName()));
	FJointScriptResult Result = UJointScriptingLibrary::Export(Manager, FString(), FJointExportOptions());

	if (!Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::Conflict)
	{
		const FText Question = FText::Format(LOCTEXT("ExportConflict", "{0}\n\nWrite over the file? Its changes that the Joint manager doesn't have are lost."), FText::FromString(Result.Message));
		if (JointEngineCompat::OpenMessageDialog(EAppMsgType::YesNo, Question, Title) != EAppReturnType::Yes) return;

		FJointExportOptions Overwrite;
		Overwrite.bOverwrite = true;
		Result = UJointScriptingLibrary::Export(Manager, FString(), Overwrite);
	}

	Notify(Title, Result);
}

void FJointFileLinkUI::Unlink(UJointManager* Manager)
{
	if (!Manager) return;

	const FJointFileLink Link = UJointScriptingLibrary::GetLink(Manager);
	if (!Link.IsLinked()) return;

	const FText Title = FText::Format(LOCTEXT("UnlinkTitle", "Unlink {0}"), FText::FromString(Manager->GetName()));
	const FText Question = FText::Format(LOCTEXT("UnlinkQuestion", "Unlink [{0}] from [{1}] and save it? The file is kept, and the editor stops syncing them."),
		FText::FromString(Manager->GetName()), FText::FromString(Link.File));

	if (JointEngineCompat::OpenMessageDialog(EAppMsgType::YesNo, Question, Title) != EAppReturnType::Yes) return;

	FJointScriptResult Result = UJointScriptingLibrary::Unlink(Manager);
	if (Result.bSucceeded) Result = UJointScriptingLibrary::Save(Manager);

	Notify(Title, Result);
}

void FJointFileLinkUI::Notify(const FText& Title, const FJointScriptResult& Result)
{
	const bool bWarnings = Result.CountMessages(EJointScriptMessageSeverity::Warning) > 0;

	FString Text = Describe(Result, 5);

	if (!Result.bSucceeded || bWarnings)
	{
		LogResult(Title, Result);
		Text += TEXT("\n(Message Log > Joint Files)");
	}

	FJointEdUtils::FireNotification(Title, FText::FromString(Text),
		!Result.bSucceeded ? EJointMDAdmonitionType::Error : bWarnings ? EJointMDAdmonitionType::Warning : EJointMDAdmonitionType::Info,
		Result.bSucceeded ? 5.f : 10.f);
}

FString FJointFileLinkUI::Describe(const FJointScriptResult& Result, const int32 MaxMessages)
{
	FString Text = Result.Message;
	int32 Count = 0;

	for (const FJointScriptMessage& Message : Result.Messages)
	{
		if (Count++ == MaxMessages)
		{
			Text += FString::Printf(TEXT("\n... %d more"), Result.Messages.Num() - MaxMessages);
			break;
		}

		Text += TEXT("\n") + FormatMessage(Message);
	}

	return Text;
}

FString FJointFileLinkUI::DescribePlan(const FString& Plan, const int32 MaxLines)
{
	TSharedPtr<FJsonObject> Root;
	const TArray<TSharedPtr<FJsonValue>>* Operations = nullptr;

	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Plan), Root) || !Root.IsValid() || !Root->TryGetArrayField(TEXT("operations"), Operations)) return FString();

	TArray<FString> Lines;

	for (const TSharedPtr<FJsonValue>& Value : *Operations)
	{
		if (Lines.Num() == MaxLines)
		{
			Lines.Add(FString::Printf(TEXT("... %d more"), Operations->Num() - MaxLines));
			break;
		}

		const TSharedPtr<FJsonObject> Operation = Value->AsObject();
		if (!Operation.IsValid()) continue;

		FString Op, Id, Detail;
		Operation->TryGetStringField(TEXT("op"), Op);
		Operation->TryGetStringField(TEXT("id"), Id);
		const TArray<TSharedPtr<FJsonValue>>* Fields = nullptr;
		if (Operation->TryGetArrayField(TEXT("fields"), Fields))
		{
			TArray<FString> Names;
			for (const TSharedPtr<FJsonValue>& Field : *Fields) Names.Add(Field->AsString());
			Detail = FString::Join(Names, TEXT(", "));
		}
		else
		{
			Operation->TryGetStringField(TEXT("class"), Detail);
		}

		Lines.Add(FString::Printf(TEXT("%s %s%s"), *Op, *Id, Detail.IsEmpty() ? TEXT("") : *(TEXT(" (") + Detail + TEXT(")"))));
	}

	return FString::Join(Lines, TEXT("\n"));
}

FText FJointFileLinkUI::GetFormatName(const UClass* FormatClass)
{
	return FormatClass ? FormatClass->GetDisplayNameText() : LOCTEXT("NoFormat", "None");
}

FString FJointFileLinkUI::GetFileFilter(const bool bWritableOnly)
{
	TArray<FString> Patterns;

	for (const UClass* FormatClass : UJointFileFormat::GetFormatClasses())
	{
		const UJointFileFormat* Format = FormatClass->GetDefaultObject<UJointFileFormat>();
		if (bWritableOnly && Format->WriteSupport == EJointFormatWrite::None) continue;

		for (const FString& Extension : Format->Extensions) Patterns.AddUnique(TEXT("*") + Extension);
	}

	const FString Joined = FString::Join(Patterns, TEXT(";"));
	return FString::Printf(TEXT("Joint files (%s)|%s|All files (*.*)|*.*"), *Joined, *Joined);
}

#undef LOCTEXT_NAMESPACE
