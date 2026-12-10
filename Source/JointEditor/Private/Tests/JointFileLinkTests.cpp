//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "AssetRegistry/AssetData.h"
#include "Editor/Script/JointFileFormat.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointTextSync.h"
#include "Editor/Text/JointTextSyncSubsystem.h"
#include "ContentBrowserMenuContexts.h"
#include "Editor/JointEngineCompat.h"
#include "ToolMenus.h"
#include "JointManagerActions.h"
#include "Editor/FileLink/JointFileLinkActions.h"
#include "Editor/FileLink/SJointFileLinksTab.h"
#include "Editor/FileLink/JointFileLinkUI.h"
#include "IMessageLogListing.h"
#include "MessageLogModule.h"
#include "Logging/TokenizedMessage.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Misc/PackageName.h"
#include "UObject/UObjectGlobals.h"
#include "Editor.h"
#include "PackageTools.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Node/JointNodeBase.h"
#include "Node/Derived/JN_Foundation.h"
#include "Tests/JointScriptingTestTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace JointFileLinkTests
{
	UJointManager* CreateManager(const FString& Name)
	{
		UPackage* Package = CreatePackage(*(TEXT("/Game/JointScriptingTests/") + Name));
		UJointManager* Manager = NewObject<UJointManager>(Package, *Name, RF_Public | RF_Standalone | RF_Transactional);
		UJointManagerFactory::CreateDefaultRootGraphForJointManager(Manager);
		return Manager;
	}

	void DestroyManager(UJointManager* Manager)
	{
		if (!Manager) return;

		UPackage* Package = Manager->GetPackage();
		Manager->ClearFlags(RF_Public | RF_Standalone);
		Manager->MarkAsGarbage();
		Package->SetDirtyFlag(false);
		Package->MarkAsGarbage();
	}

	FString GetDocumentDirectory()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Saved/JointScriptingTests"));
	}

	FString GetFile(const FString& Name)
	{
		return FJointTextSync::NormalizePath(GetDocumentDirectory() / Name);
	}

	/** Write the manager's joint-text document to the file, whatever its extension. */
	void WriteDocument(UJointManager* Manager, const FString& File)
	{
		FString Text;
		UJointScriptingLibrary::ExportText(Manager, FJointExportOptions(), Text);
		FFileHelper::SaveStringToFile(Text, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	/** Link with the default options, or with the given format. */
	FJointScriptResult LinkFile(UJointManager* Manager, const FString& File, UClass* Format = nullptr)
	{
		FJointLinkOptions Options;
		Options.Format = Format;
		return UJointScriptingLibrary::Link(Manager, File, Options);
	}

	/** The linked file is never written from the manager: the link is read only or its format can't write it. */
	bool IsReadOnly(const UJointManager* Manager)
	{
		return FJointTextSync::IsReadOnlyDocument(Manager, FJointTextSync::GetLinkedFile(Manager));
	}

	bool HasMessage(const FJointScriptResult& Result, const FString& Text)
	{
		return Result.Message.Contains(Text) || Result.Messages.ContainsByPredicate([&Text](const FJointScriptMessage& Message) { return Message.Message.Contains(Text); });
	}

	FJointScriptResult ApplyLinkedFile(UJointManager* Manager)
	{
		return UJointScriptingLibrary::Apply(Manager, FString(), FJointApplyOptions());
	}

	/** A joint-text document of the asset with one node per line: the manager on line 2, the given nodes from line 3. */
	FString MakeDocument(const FString& Asset, const FString& Nodes = FString())
	{
		return FString::Printf(TEXT("{ \"format\": \"joint-text\", \"version\": 1, \"asset\": \"%s\", \"graphs\": [{ \"id\": \"root\", \"nodes\": [\n")
			TEXT("\t{ \"id\": \"manager\", \"kind\": \"manager\" }%s%s\n] }] }\n"), *Asset, Nodes.IsEmpty() ? TEXT("") : TEXT(",\n\t"), *Nodes);
	}

	FString FoundationNode(const FString& Id, const FString& Fragments = FString())
	{
		return FString::Printf(TEXT("{ \"id\": \"%s\", \"class\": \"%s\"%s }"), *Id, *UJN_Foundation::StaticClass()->GetPathName(),
			Fragments.IsEmpty() ? TEXT("") : *FString::Printf(TEXT(", \"fragments\": [ %s ]"), *Fragments));
	}

	void WriteText(const FString& File, const FString& Text)
	{
		FFileHelper::SaveStringToFile(Text, *File, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	FString ReadText(const FString& File)
	{
		FString Text;
		FFileHelper::LoadFileToString(Text, *File);
		return Text;
	}

	FString ExportText(UJointManager* Manager)
	{
		FString Text;
		UJointScriptingLibrary::ExportText(Manager, FJointExportOptions(), Text);
		return Text;
	}

	/** The editor node guid of the node with the document id. */
	FGuid FindNodeGuid(const UJointManager* Manager, const FString& Id)
	{
		const UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;
		if (!RootGraph) return FGuid();

		for (const TPair<FGuid, FJointNodeRecord>& Pair : RootGraph->NodeRecords)
		{
			if (Pair.Value.Id == Id) return Pair.Key;
		}
		return FGuid();
	}

	void CleanUp()
	{
		IFileManager::Get().DeleteDirectory(*GetDocumentDirectory(), false, false);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileLinkRegistryTagTest, "Joint.Editor.Scripting.Links.RegistryTag", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointFileLinkRegistryTagTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_LinkTagTest"));
	const FString File = GetFile(TEXT("JM_LinkTagTest.jointtest"));
	WriteDocument(Manager, File);

	if (!TestTrue(TEXT("Link succeeds"), LinkFile(Manager, File, UJointScriptingTestFormat_B::StaticClass()).bSucceeded))
	{
		DestroyManager(Manager);
		return false;
	}

	const FAssetData AssetData(Manager);
	const FJointFileLink TagLink = FJointTextSync::GetLink(AssetData);
	const FJointFileLink Link = UJointScriptingLibrary::GetLink(Manager);

	FString Tag;
	TestTrue(TEXT("The JointFileLink tag is written"), AssetData.GetTagValue(FJointTextSync::AssetRegistryTag, Tag));
	TestEqual(TEXT("The tag's file"), TagLink.File, Link.File);
	TestTrue(TEXT("The tag's format"), TagLink.Format == Link.Format);
	TestEqual(TEXT("The linked file from the tag"), FJointTextSync::GetLinkedFile(AssetData), File);

	FString LegacyTag;
	TestFalse(TEXT("The old JointTextSource tag is no longer written"), AssetData.GetTagValue(FName(TEXT("JointTextSource")), LegacyTag));

	UJointScriptingLibrary::Unlink(Manager);
	TestFalse(TEXT("No tag when unlinked"), FAssetData(Manager).GetTagValue(FJointTextSync::AssetRegistryTag, Tag));

	IFileManager::Get().Delete(*File, false, true, true);
	DestroyManager(Manager);
	CleanUp();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileLinkFormatStoredTest, "Joint.Editor.Scripting.Links.FormatStored", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointFileLinkFormatStoredTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_LinkFormatTest"));
	const FString Document = GetFile(TEXT("JM_LinkFormatTest.joint.json"));
	const FString TestFile = GetFile(TEXT("JM_LinkFormatTest.jointtest"));
	IFileManager::Get().Delete(*Document, false, true, true);

	//The only format of the extension is stored.
	TestTrue(TEXT("Link without a format"), LinkFile(Manager, Document).bSucceeded);
	FJointFileLink Link = UJointScriptingLibrary::GetLink(Manager);
	TestTrue(TEXT("The joint-text format is stored"), Link.Format == TSoftClassPtr<UJointFileFormat>(UJointFileFormat_JointText::StaticClass()));
	TestEqual(TEXT("Its version is stored"), Link.FormatVersion, GetDefault<UJointFileFormat_JointText>()->FormatVersion);
	TestFalse(TEXT("A joint-text link is writable"), IsReadOnly(Manager));

	//Afterwards the link names the format: the file is read by it, not by its extension.
	WriteDocument(Manager, TestFile);
	TestTrue(TEXT("Link with format A"), LinkFile(Manager, TestFile, UJointScriptingTestFormat_A::StaticClass()).bSucceeded);
	FJointScriptResult Applied = ApplyLinkedFile(Manager);
	TestTrue(TEXT("A reads the file"), Applied.bSucceeded && !HasMessage(Applied, UJointScriptingTestFormat_B::ReadMessage));

	TestTrue(TEXT("Link the same file with format B"), LinkFile(Manager, TestFile, UJointScriptingTestFormat_B::StaticClass()).bSucceeded);
	Applied = ApplyLinkedFile(Manager);
	TestTrue(TEXT("B reads the file"), Applied.bSucceeded && HasMessage(Applied, UJointScriptingTestFormat_B::ReadMessage));

	TestTrue(TEXT("Relinking without a format keeps it"), LinkFile(Manager, TestFile).bSucceeded);
	TestTrue(TEXT("Still B"), UJointScriptingLibrary::GetLink(Manager).Format == TSoftClassPtr<UJointFileFormat>(UJointScriptingTestFormat_B::StaticClass()));

	//A read only format makes the link read only, and never writes the file.
	TestTrue(TEXT("A format that can't write is read only"), IsReadOnly(Manager));
	FString Before;
	FFileHelper::LoadFileToString(Before, *TestFile);
	TestFalse(TEXT("Export refuses the file"), UJointScriptingLibrary::Export(Manager, TestFile, FJointExportOptions()).bSucceeded);
	FString After;
	FFileHelper::LoadFileToString(After, *TestFile);
	TestEqual(TEXT("The file is unchanged"), After, Before);

	UJointScriptingLibrary::Unlink(Manager);
	const FString Missing = GetFile(TEXT("JM_LinkFormatMissing.jointtest"));
	const FJointScriptResult MissingResult = LinkFile(Manager, Missing, UJointScriptingTestFormat_A::StaticClass());
	TestTrue(TEXT("A missing file of a read only format links with a warning"), MissingResult.bSucceeded && MissingResult.CountMessages(EJointScriptMessageSeverity::Warning) > 0);
	TestFalse(TEXT("and is not written"), IFileManager::Get().FileExists(*Missing));

	TestFalse(TEXT("A class that is not a format is refused"),
		LinkFile(Manager, Document, UJointFileFormat::StaticClass()).bSucceeded);

	//The editor sync watches the folder of a link. Unlink before the folder is deleted.
	UJointScriptingLibrary::Unlink(Manager);
	IFileManager::Get().Delete(*Document, false, true, true);
	IFileManager::Get().Delete(*TestFile, false, true, true);
	DestroyManager(Manager);
	CleanUp();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileLinkAmbiguousExtensionTest, "Joint.Editor.Scripting.Links.AmbiguousExtension", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointFileLinkAmbiguousExtensionTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_LinkAmbiguousTest"));
	const FString TestFile = GetFile(TEXT("JM_LinkAmbiguousTest.jointtest"));
	WriteDocument(Manager, TestFile);

	const TArray<UClass*> Candidates = UJointFileFormat::FindFormatsForFile(TestFile);
	TestTrue(TEXT("Both test formats read the extension"),
		Candidates.Contains(UJointScriptingTestFormat_A::StaticClass()) && Candidates.Contains(UJointScriptingTestFormat_B::StaticClass()));

	const FJointScriptResult Ambiguous = LinkFile(Manager, TestFile);
	TestFalse(TEXT("Linking without a format fails"), Ambiguous.bSucceeded);
	TestTrue(TEXT("The error lists both formats"),
		HasMessage(Ambiguous, UJointScriptingTestFormat_A::StaticClass()->GetPathName()) && HasMessage(Ambiguous, UJointScriptingTestFormat_B::StaticClass()->GetPathName()));
	TestFalse(TEXT("Nothing is linked"), UJointScriptingLibrary::GetLink(Manager).IsLinked());

	TestTrue(TEXT("Linking with a format succeeds"), LinkFile(Manager, TestFile, UJointScriptingTestFormat_A::StaticClass()).bSucceeded);
	TestTrue(TEXT("That format is stored"), UJointScriptingLibrary::GetLink(Manager).Format == TSoftClassPtr<UJointFileFormat>(UJointScriptingTestFormat_A::StaticClass()));

	const FString Unknown = GetFile(TEXT("JM_LinkAmbiguousTest.unknownformat"));
	UJointScriptingLibrary::Unlink(Manager);
	TestFalse(TEXT("A file no format reads can't be linked without a format"), LinkFile(Manager, Unknown).bSucceeded);

	IFileManager::Get().Delete(*TestFile, false, true, true);
	DestroyManager(Manager);
	CleanUp();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileLinkFormatCheckTest, "Joint.Editor.Scripting.Links.FormatChecked", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointFileLinkFormatCheckTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_LinkCheckTest"));
	UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();
	const FString TestFile = GetFile(TEXT("JM_LinkCheckTest.jointtest"));
	WriteDocument(Manager, TestFile);

	TestTrue(TEXT("Link"), LinkFile(Manager, TestFile, UJointScriptingTestFormat_A::StaticClass()).bSucceeded);
	TestTrue(TEXT("Applies with the recorded version"), ApplyLinkedFile(Manager).bSucceeded);

	//A version the format no longer reads without review.
	Graph->FileLink.FormatVersion = 0;
	FJointScriptResult Result = ApplyLinkedFile(Manager);
	TestFalse(TEXT("An incompatible version is not applied"), Result.bSucceeded);
	TestTrue(TEXT("FormatChanged"), Result.ErrorCode == EJointScriptErrorCode::FormatChanged);
	Graph->FileLink.FormatVersion = GetDefault<UJointScriptingTestFormat_A>()->FormatVersion;

	//A format class that doesn't exist (ex, its plugin was removed).
	Graph->FileLink.Format = TSoftClassPtr<UJointFileFormat>(FSoftObjectPath(TEXT("/Script/JointEditor.JointScriptingTestFormat_Missing")));
	Result = ApplyLinkedFile(Manager);
	TestFalse(TEXT("A missing format reads nothing"), Result.bSucceeded);
	TestTrue(TEXT("Environment"), Result.ErrorCode == EJointScriptErrorCode::Environment);
	TestTrue(TEXT("A missing format is never written"), IsReadOnly(Manager));

	UJointScriptingLibrary::Unlink(Manager);
	IFileManager::Get().Delete(*TestFile, false, true, true);
	DestroyManager(Manager);
	CleanUp();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingValidateTest, "Joint.Editor.Scripting.Interface.Validate", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptingValidateTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_ValidateTest"));
	const FString Asset = Manager->GetPackage()->GetName();
	const FString File = GetFile(TEXT("JM_ValidateTest.joint.json"));
	const FString ManagerText = ExportText(Manager);
	Manager->GetPackage()->SetDirtyFlag(false);

	auto TestUnchanged = [&](const FString& What, const FString& FileText)
	{
		TestEqual(What + TEXT(": the graph is unchanged"), ExportText(Manager), ManagerText);
		TestFalse(What + TEXT(": the package stays clean"), Manager->GetPackage()->IsDirty());
		TestEqual(What + TEXT(": the file is unchanged"), ReadText(File), FileText);
		TestEqual(What + TEXT(": no node record is written"), Manager->GetJointGraphAs<UJointEdGraph>()->NodeRecords.Num(), 0);
	};

	//A document that doesn't compile.
	const FString Broken = MakeDocument(Asset, FoundationNode(TEXT("a"),
		FString::Printf(TEXT("{ \"id\": \"a.broken\", \"class\": \"%s\" }"), *UJointScriptingTestFragment_CompileError::StaticClass()->GetPathName())));
	WriteText(File, Broken);

	FJointScriptResult Result = UJointScriptingLibrary::Validate(Manager, File);
	TestTrue(TEXT("A compile error fails the validation"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::CompileFailed);
	TestUnchanged(TEXT("Compile error"), Broken);

	//A valid document: planned and compiled, nothing changed.
	const FString Valid = MakeDocument(Asset, FoundationNode(TEXT("a")));
	WriteText(File, Valid);

	Result = UJointScriptingLibrary::Validate(Manager, File);
	TestTrue(TEXT("A valid document validates"), Result.bSucceeded);
	TestTrue(TEXT("The message says it is valid"), Result.Message.StartsWith(TEXT("Valid: ")));
	TestEqual(TEXT("The creation is planned"), Result.CountOperations(), 1);
	TestUnchanged(TEXT("Valid"), Valid);

	//A linked file: no sync is recorded.
	TestTrue(TEXT("Link"), LinkFile(Manager, File).bSucceeded);
	Manager->GetPackage()->SetDirtyFlag(false);
	const FString RecordedHash = FJointTextSync::GetRecordedHash(FSoftObjectPath(Manager), File, true);

	Result = UJointScriptingLibrary::Validate(Manager, FString());
	TestTrue(TEXT("The linked file validates"), Result.bSucceeded);
	TestEqual(TEXT("No sync is recorded"), FJointTextSync::GetRecordedHash(FSoftObjectPath(Manager), File, true), RecordedHash);
	TestUnchanged(TEXT("Linked"), Valid);

	//A Joint manager that doesn't exist is checked against an empty one, and not created.
	const FString MissingFile = GetFile(TEXT("JM_ValidateMissing.joint.json"));
	WriteText(MissingFile, MakeDocument(TEXT("/Game/JointScriptingTests/JM_ValidateMissing"), FoundationNode(TEXT("a"))));
	Result = UJointScriptingLibrary::Validate(nullptr, MissingFile);
	TestTrue(TEXT("A document of a missing manager validates"), Result.bSucceeded);
	TestNull(TEXT("The manager is not created"), FindObject<UJointManager>(nullptr, TEXT("/Game/JointScriptingTests/JM_ValidateMissing.JM_ValidateMissing")));

	UJointScriptingLibrary::Unlink(Manager);
	IFileManager::Get().Delete(*File, false, true, true);
	IFileManager::Get().Delete(*MissingFile, false, true, true);
	DestroyManager(Manager);
	CleanUp();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptingNoSilentOverwriteTest, "Joint.Editor.Scripting.Interface.NoSilentOverwrite", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptingNoSilentOverwriteTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_OverwriteTest"));
	UJointManager* Other = CreateManager(TEXT("JM_OverwriteOther"));
	const FString File = GetFile(TEXT("JM_OverwriteTest.joint.json"));
	const FString Foreign = GetFile(TEXT("JM_OverwriteForeign.joint.json"));
	IFileManager::Get().Delete(*File, false, true, true);

	FJointExportOptions Overwrite;
	Overwrite.bOverwrite = true;

	TestTrue(TEXT("Export creates a file"), UJointScriptingLibrary::Export(Manager, File, FJointExportOptions()).bSucceeded);
	TestTrue(TEXT("Export writes over its own document"), UJointScriptingLibrary::Export(Manager, File, FJointExportOptions()).bSucceeded);

	//A file that is not a document of the manager.
	WriteText(Foreign, TEXT("not a Joint document"));
	FJointScriptResult Result = UJointScriptingLibrary::Export(Manager, Foreign, FJointExportOptions());
	TestTrue(TEXT("Another file is not overwritten"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::Conflict);
	TestEqual(TEXT("It is unchanged"), ReadText(Foreign), FString(TEXT("not a Joint document")));
	TestTrue(TEXT("bOverwrite writes over it"), UJointScriptingLibrary::Export(Manager, Foreign, Overwrite).bSucceeded);

	Result = UJointScriptingLibrary::Export(Other, File, FJointExportOptions());
	TestTrue(TEXT("A document of another manager is not overwritten"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::Conflict);

	//A file linked to another manager is never written.
	TestTrue(TEXT("Link"), LinkFile(Manager, File).bSucceeded);
	const FString Linked = ReadText(File);
	Result = UJointScriptingLibrary::Export(Other, File, Overwrite);
	TestTrue(TEXT("A file linked to another manager is refused even with bOverwrite"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::Conflict);
	TestEqual(TEXT("It is unchanged"), ReadText(File), Linked);

	//A linked file with changes the manager doesn't have.
	const FString Edited = MakeDocument(Manager->GetPackage()->GetName(), TEXT("{ \"id\": \"note\", \"kind\": \"comment\" }"));
	WriteText(File, Edited);
	Result = UJointScriptingLibrary::Export(Manager, File, FJointExportOptions());
	TestTrue(TEXT("Changes of the file are not overwritten"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::Conflict);
	TestEqual(TEXT("It is unchanged"), ReadText(File), Edited);
	TestTrue(TEXT("bOverwrite writes over them"), UJointScriptingLibrary::Export(Manager, File, Overwrite).bSucceeded);
	TestTrue(TEXT("The file is the manager's document"), UJointScriptingLibrary::Status(Manager, File).State == EJointLinkState::InSync);

	UJointScriptingLibrary::Unlink(Manager);
	IFileManager::Get().Delete(*File, false, true, true);
	IFileManager::Get().Delete(*Foreign, false, true, true);
	DestroyManager(Manager);
	DestroyManager(Other);
	CleanUp();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileFormatOptionsTest, "Joint.Editor.Scripting.Formats.OptionsDiffOnly", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointFileFormatOptionsTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_OptionsTest"));
	const FString File = GetFile(TEXT("JM_OptionsTest.jointopt"));
	WriteDocument(Manager, File);

	FJointLinkOptions Options;
	Options.Format = UJointScriptingTestFormat_Options::StaticClass();
	Options.FormatOptions.Add(TEXT("Marker"), TEXT("0"));
	Options.FormatOptions.Add(TEXT("bReportSources"), TEXT("False"));
	TestTrue(TEXT("Link with default options"), UJointScriptingLibrary::Link(Manager, File, Options).bSucceeded);
	TestEqual(TEXT("Default values are not stored"), UJointScriptingLibrary::GetLink(Manager).FormatOptions.Num(), 0);

	//Linking the same file with the same format again updates the options.
	Options.FormatOptions.Reset();
	Options.FormatOptions.Add(TEXT("Marker"), TEXT("7"));
	TestTrue(TEXT("Link again with an option"), UJointScriptingLibrary::Link(Manager, File, Options).bSucceeded);
	FJointFileLink Link = UJointScriptingLibrary::GetLink(Manager);
	TestTrue(TEXT("Only the changed option is stored"), Link.FormatOptions.Num() == 1 && Link.FormatOptions.FindRef(TEXT("Marker")) == TEXT("7"));

	FJointScriptResult Result = ApplyLinkedFile(Manager);
	TestTrue(TEXT("The format reads with the options"), Result.bSucceeded && HasMessage(Result, UJointScriptingTestFormat_Options::MarkerMessage(7)));

	//Options that are not editable on an instance, or not properties, are refused and change nothing.
	Options.FormatOptions.Reset();
	Options.FormatOptions.Add(TEXT("DefaultsOnly"), TEXT("3"));
	Result = UJointScriptingLibrary::Link(Manager, File, Options);
	TestTrue(TEXT("A property that is not an option is refused"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);

	Options.FormatOptions.Reset();
	Options.FormatOptions.Add(TEXT("NoSuchOption"), TEXT("1"));
	Result = UJointScriptingLibrary::Link(Manager, File, Options);
	TestTrue(TEXT("An unknown option is refused"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);
	TestTrue(TEXT("The link keeps its options"), UJointScriptingLibrary::GetLink(Manager).FormatOptions.FindRef(TEXT("Marker")) == TEXT("7"));

	//The format of a file that is not linked.
	FJointExportOptions ExportOptions;
	ExportOptions.Format = UJointScriptingTestFormat_Options::StaticClass();
	const FString Created = GetFile(TEXT("JM_OptionsCreated.jointopt"));
	IFileManager::Get().Delete(*Created, false, true, true);
	TestTrue(TEXT("A format that can create writes a new file"), UJointScriptingLibrary::Export(Manager, Created, ExportOptions).bSucceeded);
	Result = UJointScriptingLibrary::Export(Manager, Created, ExportOptions);
	TestTrue(TEXT("but doesn't update it"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);

	ExportOptions.Format = UJointScriptingTestFormat_A::StaticClass();
	Result = UJointScriptingLibrary::Export(Manager, GetFile(TEXT("JM_OptionsA.jointtest")), ExportOptions);
	TestTrue(TEXT("A format that can't write is refused"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);

	Result = UJointScriptingLibrary::Export(Manager, File, ExportOptions);
	TestTrue(TEXT("A linked file is written only by the format of its link"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);

	Result = UJointScriptingLibrary::Export(Manager, GetFile(TEXT("JM_OptionsAmbiguous.jointtest")), FJointExportOptions());
	TestTrue(TEXT("Several formats of the extension need a format"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput
		&& HasMessage(Result, UJointScriptingTestFormat_A::StaticClass()->GetPathName()));

	UJointScriptingLibrary::Unlink(Manager);
	IFileManager::Get().Delete(*File, false, true, true);
	IFileManager::Get().Delete(*Created, false, true, true);
	DestroyManager(Manager);
	CleanUp();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointNodeSourceTest, "Joint.Editor.Scripting.Records.WrittenOnApply", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Every apply records its nodes: id, origin (file, format, version); the position comes from the file as it is now. */
bool FJointNodeSourceTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_SourcesTest"));
	const FString Asset = Manager->GetPackage()->GetName();
	const FString File = GetFile(TEXT("JM_SourcesTest.jointopt"));
	WriteText(File, MakeDocument(Asset, FoundationNode(TEXT("a"))));

	FJointLinkOptions Options;
	Options.Format = UJointScriptingTestFormat_Options::StaticClass();
	Options.FormatOptions.Add(TEXT("bReportSources"), TEXT("True"));
	TestTrue(TEXT("Link"), UJointScriptingLibrary::Link(Manager, File, Options).bSucceeded);
	TestTrue(TEXT("Apply"), ApplyLinkedFile(Manager).bSucceeded);

	const FGuid NodeGuid = FindNodeGuid(Manager, TEXT("a"));
	TestTrue(TEXT("The node was created"), NodeGuid.IsValid());

	const FJointNodeRecordInfo Record = UJointScriptingLibrary::GetNodeRecord(Manager, NodeGuid);
	TestTrue(TEXT("The node has a record from a file"), Record.HasSource());
	TestTrue(TEXT("Its file"), Record.Origin.File.EndsWith(TEXT("JM_SourcesTest.jointopt")));
	TestTrue(TEXT("Its format"), Record.Origin.Format == TSoftClassPtr<UJointFileFormat>(UJointScriptingTestFormat_Options::StaticClass()));
	TestEqual(TEXT("Its format version"), Record.Origin.FormatVersion, GetDefault<UJointScriptingTestFormat_Options>()->FormatVersion);
	TestEqual(TEXT("Its id"), Record.Id, FString(TEXT("a")));
	TestEqual(TEXT("Its line, from the source map"), Record.Location.Line, 3);
	TestEqual(TEXT("One origin for all the nodes"), Manager->GetJointGraphAs<UJointEdGraph>()->NodeOrigins.Num(), 1);

	//A line inserted above the node moves it in the file, not in the document: the position follows without an apply.
	Manager->GetPackage()->SetDirtyFlag(false);
	WriteText(File, TEXT("\n") + MakeDocument(Asset, FoundationNode(TEXT("a"))));
	TestEqual(TEXT("The position is where the node is now"), UJointScriptingLibrary::GetNodeRecord(Manager, NodeGuid).Location.Line, 4);
	TestFalse(TEXT("Asking doesn't change the asset"), Manager->GetPackage()->IsDirty());

	//The guid of the node instance finds the same source.
	for (UEdGraphNode* Node : Manager->GetJointGraphAs<UJointEdGraph>()->Nodes)
	{
		const UJointEdGraphNode* JointNode = Cast<UJointEdGraphNode>(Node);
		if (!JointNode || JointNode->NodeGuid != NodeGuid) continue;

		const UJointNodeBase* Instance = JointNode->GetCastedNodeInstance();
		TestTrue(TEXT("The node instance guid finds it"), Instance && UJointScriptingLibrary::GetNodeRecord(Manager, Instance->GetNodeGuid()).Id == TEXT("a"));
	}

	TestFalse(TEXT("An unknown guid has none"), UJointScriptingLibrary::GetNodeRecord(Manager, FGuid::NewGuid()).bHasRecord);

	//The record of a removed node goes. The manager's record stays.
	WriteText(File, MakeDocument(Asset));
	TestTrue(TEXT("Apply the removal"), ApplyLinkedFile(Manager).bSucceeded);
	TestFalse(TEXT("The removed node has no record"), UJointScriptingLibrary::GetNodeRecord(Manager, NodeGuid).bHasRecord);
	TestEqual(TEXT("Only the manager's record is left"), Manager->GetJointGraphAs<UJointEdGraph>()->NodeRecords.Num(), 1);

	//A node made in the editor has no record, and an apply from text records no file.
	TestTrue(TEXT("Apply text"), UJointScriptingLibrary::ApplyText(Manager, MakeDocument(Asset, FoundationNode(TEXT("b"))), FJointApplyOptions()).bSucceeded);
	const FJointNodeRecordInfo FromText = UJointScriptingLibrary::GetNodeRecord(Manager, FindNodeGuid(Manager, TEXT("b")));
	TestTrue(TEXT("Applied from text: a record without a file"), FromText.bHasRecord && !FromText.HasSource());

	UJointScriptingLibrary::Unlink(Manager);
	IFileManager::Get().Delete(*File, false, true, true);
	DestroyManager(Manager);
	CleanUp();
	return true;
}


IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileDependenciesTest, "Joint.Editor.Scripting.Formats.Dependencies", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointFileDependenciesTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_DepsTest"));
	const FSoftObjectPath Owner(Manager);
	const FString Asset = Manager->GetPackage()->GetName();
	const FString Include = GetFile(TEXT("JM_DepsTest.nodes.txt"));
	const FString File = GetFile(TEXT("JM_DepsTest.jointinc"));
	const FString NodeA = FoundationNode(TEXT("a"));
	const FString NodesAB = NodeA + TEXT(",\n\t") + FoundationNode(TEXT("b"));

	WriteText(Include, NodeA);
	WriteText(File, TEXT("#include JM_DepsTest.nodes.txt\n") + MakeDocument(Asset, TEXT("%INCLUDE%")));

	FJointLinkOptions Options;
	Options.Format = UJointScriptingTestFormat_Include::StaticClass();
	TestTrue(TEXT("Link"), UJointScriptingLibrary::Link(Manager, File, Options).bSucceeded);

	FJointScriptResult Result = UJointScriptingLibrary::Apply(Manager, FString(), FJointApplyOptions());
	TestTrue(TEXT("Apply"), Result.bSucceeded);
	TestTrue(TEXT("The result lists the include, absolute"), Result.Dependencies.Num() == 1 && Result.Dependencies[0] == Include);
	TestTrue(TEXT("The included node exists"), FindNodeGuid(Manager, TEXT("a")).IsValid());

	TArray<FString> Recorded = FJointTextSync::GetRecordedDependencies(Owner, File, true);
	TestTrue(TEXT("The sync records the include"), Recorded.Num() == 1 && Recorded[0] == Include);
	TestEqual(TEXT("Nothing changed yet"), FJointTextSync::GetChangedDependencies(Owner, File, true).Num(), 0);
	TestTrue(TEXT("In sync"), UJointScriptingLibrary::Status(Manager, FString()).State == EJointLinkState::InSync);

	//Only the dependency changes.
	WriteText(Include, NodesAB);
	TArray<FString> Changed = FJointTextSync::GetChangedDependencies(Owner, File, true);
	TestTrue(TEXT("The changed include is found by its hash"), Changed.Num() == 1 && Changed[0] == Include);
	TestTrue(TEXT("Status reports drift when only a dependency changed"), UJointScriptingLibrary::Status(Manager, FString()).State == EJointLinkState::Drift);

	UJointTextSyncSubsystem* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UJointTextSyncSubsystem>() : nullptr;
	if (Subsystem)
	{
		Subsystem->UpdateLink(Manager);
		TestTrue(TEXT("The sync knows the document that uses the include"), Subsystem->FindDependentDocuments(Include).Contains(File));
		TestTrue(TEXT("A changed dependency applies the document"), Subsystem->HandleFileChanged(Include) == EJointTextSyncAction::Applied);
		TestTrue(TEXT("Again: nothing to do"), Subsystem->HandleFileChanged(Include) == EJointTextSyncAction::Unchanged);
	}
	else
	{
		TestTrue(TEXT("Apply the changed dependency"), UJointScriptingLibrary::Apply(Manager, FString(), FJointApplyOptions()).bSucceeded);
	}

	TestTrue(TEXT("The node of the changed include exists"), FindNodeGuid(Manager, TEXT("b")).IsValid());
	TestEqual(TEXT("The apply recorded the new hash"), FJointTextSync::GetChangedDependencies(Owner, File, true).Num(), 0);

	//A change of the dependency that doesn't change the document: in sync, and recorded.
	WriteText(Include, NodesAB + TEXT("\n\n"));
	TestEqual(TEXT("The hash changed"), FJointTextSync::GetChangedDependencies(Owner, File, true).Num(), 1);
	TestTrue(TEXT("Still in sync"), UJointScriptingLibrary::Status(Manager, FString()).State == EJointLinkState::InSync);
	TestEqual(TEXT("Status recorded the new hash"), FJointTextSync::GetChangedDependencies(Owner, File, true).Num(), 0);

	//A removed dependency is a change, and the file can't be read without it.
	IFileManager::Get().Delete(*Include, false, true, true);
	TestEqual(TEXT("A removed dependency is changed"), FJointTextSync::GetChangedDependencies(Owner, File, true).Num(), 1);
	TestFalse(TEXT("and the file is not applied"), UJointScriptingLibrary::Apply(Manager, FString(), FJointApplyOptions()).bSucceeded);

	UJointScriptingLibrary::Unlink(Manager);
	if (Subsystem) Subsystem->UpdateLink(Manager);
	IFileManager::Get().Delete(*File, false, true, true);
	DestroyManager(Manager);
	CleanUp();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointSyncRecordTest, "Joint.Editor.Scripting.Records.SyncRecord", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** The sync record is written onto the link when the asset is saved in sync with its file, and checked from the tags without loading. */
bool FJointSyncRecordTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_SyncRecordTest"));
	const FString Asset = Manager->GetPackage()->GetName();
	const FString Include = GetFile(TEXT("JM_SyncRecordTest.nodes.txt"));
	const FString File = GetFile(TEXT("JM_SyncRecordTest.jointinc"));
	const FString NodeA = FoundationNode(TEXT("a"));
	const FString FileText = TEXT("#include JM_SyncRecordTest.nodes.txt\n") + MakeDocument(Asset, TEXT("%INCLUDE%"));
	WriteText(Include, NodeA);
	WriteText(File, FileText);
	FAssetRegistryModule::AssetCreated(Manager);

	FJointLinkOptions Options;
	Options.Format = UJointScriptingTestFormat_Include::StaticClass();
	TestTrue(TEXT("Link"), UJointScriptingLibrary::Link(Manager, File, Options).bSucceeded);
	TestTrue(TEXT("Apply"), ApplyLinkedFile(Manager).bSucceeded);

	TestFalse(TEXT("An apply doesn't write the record: the save does"), FJointTextSync::GetSyncRecord(Manager).IsSet());
	TestFalse(TEXT("A save would store the sync"), FJointTextSync::IsSyncRecordStored(Manager));

	//As the save does, just before it.
	FJointTextSync::StoreSyncRecord(Manager);
	const FJointSyncRecord Record = FJointTextSync::GetSyncRecord(Manager);
	TestEqual(TEXT("The record has the hash of the file"), Record.Hash, FJointTextSync::HashFile(File));
	TestTrue(TEXT("and of its dependency, stored like the link"), Record.Dependencies.Num() == 1
		&& FPaths::IsRelative(Record.Dependencies.begin()->Key) && Record.Dependencies.begin()->Value == FJointTextSync::HashFile(Include));
	TestTrue(TEXT("The sync is stored"), FJointTextSync::IsSyncRecordStored(Manager));
	TestTrue(TEXT("The tag has the record"), FJointTextSync::GetSyncRecord(FAssetData(Manager)) == Record);
	TestTrue(TEXT("In sync from the tags"), FJointTextSync::IsRecordedInSync(FAssetData(Manager)));

	//The tags tell a changed file or dependency.
	WriteText(File, FileText + TEXT("\n"));
	TestFalse(TEXT("A changed file is not in sync with the record"), FJointTextSync::IsRecordedInSync(FAssetData(Manager)));
	WriteText(File, FileText);
	WriteText(Include, NodeA + TEXT("\n"));
	TestFalse(TEXT("A changed dependency is not in sync with the record"), FJointTextSync::IsRecordedInSync(FAssetData(Manager)));
	WriteText(Include, NodeA);
	TestTrue(TEXT("Back in sync"), FJointTextSync::IsRecordedInSync(FAssetData(Manager)));

	//A status never writes the record, nor marks the asset dirty.
	Manager->GetPackage()->SetDirtyFlag(false);
	WriteText(Include, NodeA + TEXT("\n\n"));
	TestTrue(TEXT("A dependency change that doesn't change the document is in sync"), UJointScriptingLibrary::Status(Manager, FString()).State == EJointLinkState::InSync);
	TestTrue(TEXT("The status didn't write the record"), FJointTextSync::GetSyncRecord(Manager) == Record);
	TestFalse(TEXT("The status didn't mark the asset dirty"), Manager->GetPackage()->IsDirty());
	WriteText(Include, NodeA);

	//The check of the linked files: in sync from the record; a changed file differs, and nothing is applied.
	if (UJointTextSyncSubsystem* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UJointTextSyncSubsystem>() : nullptr)
	{
		auto FindDrift = [&Subsystem, &Asset]()
		{
			const TArray<FJointLinkDrift> Drifts = Subsystem->CheckLinkedFiles(false);
			const FJointLinkDrift* Drift = Drifts.FindByPredicate([&Asset](const FJointLinkDrift& Each) { return Each.Asset == Asset; });
			return Drift ? Drift->State : EJointLinkState::InSync;
		};

		TestTrue(TEXT("The check finds it in sync"), FindDrift() == EJointLinkState::InSync);

		WriteText(Include, NodeA + TEXT(",\n\t") + FoundationNode(TEXT("b")));
		TestTrue(TEXT("The check finds the changed dependency"), FindDrift() == EJointLinkState::Drift);
		TestFalse(TEXT("The check applies nothing"), FindNodeGuid(Manager, TEXT("b")).IsValid());
		TestFalse(TEXT("The check doesn't mark the asset dirty"), Manager->GetPackage()->IsDirty());
		WriteText(Include, NodeA);
	}

	//An edit that is not in the file: the saved asset differs from its file, so the save clears the record.
	TestTrue(TEXT("Apply other text"), UJointScriptingLibrary::ApplyText(Manager, MakeDocument(Asset, FoundationNode(TEXT("c"))), FJointApplyOptions()).bSucceeded);
	FJointTextSync::StoreSyncRecord(Manager);
	TestFalse(TEXT("No record for an asset that differs from its file"), FJointTextSync::GetSyncRecord(Manager).IsSet());
	TestFalse(TEXT("and no tag"), FJointTextSync::GetSyncRecord(FAssetData(Manager)).IsSet());

	//A new link starts without a record.
	TestTrue(TEXT("Apply the file again"), ApplyLinkedFile(Manager).bSucceeded);
	FJointTextSync::StoreSyncRecord(Manager);
	TestTrue(TEXT("Recorded again"), FJointTextSync::GetSyncRecord(Manager).IsSet());
	UJointScriptingLibrary::Unlink(Manager);
	TestFalse(TEXT("Unlinking drops the record"), FJointTextSync::GetSyncRecord(Manager).IsSet());

	FAssetRegistryModule::AssetDeleted(Manager);
	IFileManager::Get().Delete(*File, false, true, true);
	IFileManager::Get().Delete(*Include, false, true, true);
	DestroyManager(Manager);
	CleanUp();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointUnlinkedFileFormatTest, "Joint.Editor.Scripting.Formats.UnlinkedFileFormat", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointUnlinkedFileFormatTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_UnlinkedFormatTest"));
	const FString Asset = Manager->GetPackage()->GetName();

	//A file that is not linked is read by the only format of its extension.
	const FString Options = GetFile(TEXT("JM_UnlinkedFormatTest.jointopt"));
	WriteText(Options, MakeDocument(Asset, FoundationNode(TEXT("a"))));
	FJointScriptResult Result = UJointScriptingLibrary::Validate(Manager, Options);
	TestTrue(TEXT("The only format of the extension reads it"), Result.bSucceeded && HasMessage(Result, UJointScriptingTestFormat_Options::MarkerMessage(0)));

	//Several formats: the file must be linked with one.
	const FString Ambiguous = GetFile(TEXT("JM_UnlinkedFormatTest.jointtest"));
	WriteText(Ambiguous, MakeDocument(Asset));
	Result = UJointScriptingLibrary::Validate(Manager, Ambiguous);
	TestTrue(TEXT("Several formats are refused"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput
		&& HasMessage(Result, UJointScriptingTestFormat_B::StaticClass()->GetPathName()));

	const FString Unknown = GetFile(TEXT("JM_UnlinkedFormatTest.unknownformat"));
	WriteText(Unknown, MakeDocument(Asset));
	Result = UJointScriptingLibrary::Status(Manager, Unknown);
	TestTrue(TEXT("No format is refused"), !Result.bSucceeded && Result.ErrorCode == EJointScriptErrorCode::InvalidInput);

	for (const FString& File : {Options, Ambiguous, Unknown}) IFileManager::Get().Delete(*File, false, true, true);
	DestroyManager(Manager);
	CleanUp();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileLinkUiListTest, "Joint.Editor.Scripting.Ui.ListsWithoutLoading", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** The File Links tab lists the saved links from the asset registry, without loading the Joint managers. */
bool FJointFileLinkUiListTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	const FString PackageName = TEXT("/Game/JointScriptingTests/JM_UiListTest");
	const FString ObjectPath = PackageName + TEXT(".JM_UiListTest");
	const FString File = GetFile(TEXT("JM_UiListTest.joint.json"));
	const FString PackageFile = FPackageName::LongPackageNameToFilename(PackageName, FPackageName::GetAssetPackageExtension());
	IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();

	UJointManager* Manager = CreateManager(TEXT("JM_UiListTest"));
	TestTrue(TEXT("Link"), LinkFile(Manager, File).bSucceeded);
	TestTrue(TEXT("Save"), UJointScriptingLibrary::Save(Manager).bSucceeded);
	AssetRegistry.ScanFilesSynchronous({PackageFile}, true);

	//Unload the Joint manager as the editor does: only the saved package and its asset registry tags are left.
	UPackage* Package = Manager->GetPackage();
	Package->SetDirtyFlag(false);
	UPackageTools::UnloadPackages({Package});
	Manager = nullptr;
	CollectGarbage(GARBAGE_COLLECTION_KEEPFLAGS);

	if (TestNull(TEXT("The Joint manager is unloaded"), FindPackage(nullptr, *PackageName)))
	{
		const TArray<TSharedPtr<FJointFileLinkRow>> Rows = SJointFileLinksTab::GatherRows();
		const TSharedPtr<FJointFileLinkRow>* Row = Rows.FindByPredicate([&PackageName](const TSharedPtr<FJointFileLinkRow>& Item) { return Item->Linked.Asset == PackageName; });

		if (TestNotNull(TEXT("The link is listed"), Row))
		{
			TestTrue(TEXT("With its file"), FPaths::IsSamePath((*Row)->Linked.File, File));
			TestTrue(TEXT("With its format"), (*Row)->Linked.Format == TSoftClassPtr<UJointFileFormat>(UJointFileFormat_JointText::StaticClass()));
			TestFalse(TEXT("Not checked yet"), (*Row)->bChecked);
		}

		TestNull(TEXT("Listing loads no Joint manager"), FindPackage(nullptr, *PackageName));
	}

	//Remove the test asset from the asset registry and the disk.
	if (UJointManager* Loaded = LoadObject<UJointManager>(nullptr, *ObjectPath))
	{
		FAssetRegistryModule::AssetDeleted(Loaded);
		ResetLoaders(Loaded->GetPackage());
		DestroyManager(Loaded);
	}

	IFileManager::Get().Delete(*PackageFile, false, true, true);
	IFileManager::Get().DeleteDirectory(*FPaths::GetPath(PackageFile), false, false);
	IFileManager::Get().Delete(*File, false, true, true);
	CleanUp();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileLinkUiPositionsTest, "Joint.Editor.Scripting.Ui.MessagesKeepPositions", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** Messages with a position show it in notifications, and the Joint Files Message Log keeps it as a link. */
bool FJointFileLinkUiPositionsTest::RunTest(const FString& Parameters)
{
	FJointScriptMessage Message(EJointScriptMessageSeverity::Warning, TEXT("unknown name [hots]."));
	Message.File = TEXT("C:/Project/JointScripts/JM_Positions.jdsl");
	Message.Line = 3;
	Message.Column = 5;

	TestEqual(TEXT("A message with a position"), FJointFileLinkUI::FormatMessage(Message), FString(TEXT("JM_Positions.jdsl:3:5: warning: unknown name [hots].")));
	TestEqual(TEXT("A message without one"), FJointFileLinkUI::FormatMessage(FJointScriptMessage(EJointScriptMessageSeverity::Info, TEXT("done"))), FString(TEXT("info: done")));

	FJointScriptResult Result = FJointScriptResult::Success(TEXT("Checked."));
	Result.Messages.Add(Message);
	TestTrue(TEXT("Describe keeps the position"), FJointFileLinkUI::Describe(Result).Contains(TEXT("JM_Positions.jdsl:3:5")));

	FJointFileLinkUI::LogResult(FText::FromString(TEXT("Positions test")), Result);

	const TSharedRef<IMessageLogListing> Listing = FModuleManager::LoadModuleChecked<FMessageLogModule>("MessageLog").GetLogListing(FJointFileLinkUI::MessageLogName);
	TestTrue(TEXT("The Message Log has the message with its position"), Listing->GetFilteredMessages().ContainsByPredicate([](const TSharedRef<FTokenizedMessage>& Logged)
	{
		return Logged->ToText().ToString().Contains(TEXT("JM_Positions.jdsl:3:5")) && Logged->ToText().ToString().Contains(TEXT("unknown name"));
	}));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileLinkUiAssetMenuTest, "Joint.Editor.Scripting.Ui.AssetMenu", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * The asset menu of a Joint manager. The Content Browser runs the legacy GetActions of the asset type inside its own section, where
 * no section can begin (BeginSection asserted there); the "Joint File Link" section is a tool menu section with the file link entries.
 */
bool FJointFileLinkUiAssetMenuTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_UiAssetMenuTest"));
	const FString File = GetFile(TEXT("JM_UiAssetMenuTest.joint.json"));
	TestTrue(TEXT("Link"), LinkFile(Manager, File).bSucceeded);

	//As the Content Browser calls it.
	const TSharedRef<FJointManagerActions> AssetActions = MakeShared<FJointManagerActions>(EAssetTypeCategories::Misc);
	FMenuBuilder Builder(true, nullptr);
	Builder.BeginSection("GetAssetActions");
	AssetActions->GetActions(TArray<UObject*>{Manager}, Builder);
	Builder.EndSection();

	UContentBrowserAssetContextMenuContext* MenuContextObject = NewObject<UContentBrowserAssetContextMenuContext>();
	JointEngineCompat::AddSelectedAsset(MenuContextObject, Manager);

	const FName MenuName = JointEngineCompat::ExtendAssetContextMenu(UJointManager::StaticClass())->GetMenuName();
	UToolMenu* Menu = UToolMenus::Get()->GenerateMenu(MenuName, FToolMenuContext(MenuContextObject));
	const FToolMenuSection* Section = Menu ? Menu->FindSection(TEXT("JointFileLink")) : nullptr;

	if (TestNotNull(TEXT("The Joint File Link section"), Section))
	{
		const auto Has = [Section](const TCHAR* Name) { return Section->FindEntry(FName(Name)) != nullptr; };
		TestTrue(TEXT("Link to File..."), Has(TEXT("JointLinkToFile")));
		TestTrue(TEXT("Export to File..."), Has(TEXT("JointExportToFile")));
		TestTrue(TEXT("Apply Linked File... for a linked Joint manager"), Has(TEXT("JointApplyLinkedFile")));
		TestTrue(TEXT("Unlink File for a linked Joint manager"), Has(TEXT("JointUnlinkFile")));
	}

	DestroyManager(Manager);
	IFileManager::Get().Delete(*File, false, true, true);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileLinkUiPluginActionsTest, "Joint.Editor.Scripting.Ui.PluginActions", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** The actions that plugins register: their places, the format filter of the linked Joint managers, the order, replacing and removing them. */
bool FJointFileLinkUiPluginActionsTest::RunTest(const FString& Parameters)
{
	const FName Owner(TEXT("JointFileLinkTests"));
	FJointFileLinkActions::UnregisterOwner(Owner);

	int32 Changes = 0;
	const FDelegateHandle Handle = FJointFileLinkActions::OnActionsChanged().AddLambda([&Changes]() { ++Changes; });

	const auto Names = [&Owner](const EJointFileLinkActionPlace Place, const FJointFileLinkActionContext& Context)
	{
		TArray<FString> Result;
		for (const FJointFileLinkAction& Action : FJointFileLinkActions::GetActions(Place, Context))
		{
			if (Action.Owner == Owner) Result.Add(Action.Name.ToString());
		}
		return Result;
	};

	FString Ran;

	FJointFileLinkAction Tab;
	Tab.Name = TEXT("Tab");
	Tab.Owner = Owner;
	Tab.Places = EJointFileLinkActionPlace::FileLinksTab | EJointFileLinkActionPlace::ContentBrowserFolder;
	Tab.Execute = [&Ran](const FJointFileLinkActionContext& Context) { Ran = Context.PackagePath; };
	FJointFileLinkActions::Register(Tab);

	FJointFileLinkAction ForA;
	ForA.Name = TEXT("ForA");
	ForA.Owner = Owner;
	ForA.Places = EJointFileLinkActionPlace::LinkedManager;
	ForA.Format = UJointScriptingTestFormat_A::StaticClass();
	ForA.Execute = [](const FJointFileLinkActionContext&) {};
	ForA.CanExecute = [](const FJointFileLinkActionContext& Context) { return Context.Manager != nullptr; };
	FJointFileLinkActions::Register(ForA);

	FJointFileLinkAction ForAll;
	ForAll.Name = TEXT("ForAll");
	ForAll.Owner = Owner;
	ForAll.Places = EJointFileLinkActionPlace::LinkedManager;
	ForAll.Execute = [](const FJointFileLinkActionContext&) {};
	FJointFileLinkActions::Register(ForAll);

	TestEqual(TEXT("Each registration is announced"), Changes, 3);

	FJointFileLinkActionContext Folder;
	Folder.PackagePath = TEXT("/Game/Narrative");
	TestEqual(TEXT("The tab shows the tab actions"), Names(EJointFileLinkActionPlace::FileLinksTab, Folder), TArray<FString>{TEXT("Tab")});
	TestEqual(TEXT("The folder menu too"), Names(EJointFileLinkActionPlace::ContentBrowserFolder, Folder), TArray<FString>{TEXT("Tab")});

	const TArray<FJointFileLinkAction> TabActions = FJointFileLinkActions::GetActions(EJointFileLinkActionPlace::FileLinksTab, Folder);
	TestTrue(TEXT("Joint's own actions come first"), TabActions.Num() > 0 && TabActions[0].Owner == FJointFileLinkActions::JointOwner);

	FJointFileLinkActions::Execute(Tab, Folder);
	TestEqual(TEXT("An action runs with its context"), Ran, FString(TEXT("/Game/Narrative")));

	FJointFileLinkActionContext LinkB;
	LinkB.Link.File = TEXT("JointScripts/JM_B.b");
	LinkB.Link.Format = UJointScriptingTestFormat_B::StaticClass();
	TestEqual(TEXT("A child format matches the action's format"), Names(EJointFileLinkActionPlace::LinkedManager, LinkB), (TArray<FString>{TEXT("ForA"), TEXT("ForAll")}));

	FJointFileLinkActionContext LinkText;
	LinkText.Link.File = TEXT("JointScripts/JM_T.joint.json");
	LinkText.Link.Format = UJointFileFormat_JointText::StaticClass();
	TestEqual(TEXT("Another format only gets the actions for every format"), Names(EJointFileLinkActionPlace::LinkedManager, LinkText), TArray<FString>{TEXT("ForAll")});

	TestFalse(TEXT("CanExecute is asked"), FJointFileLinkActions::CanExecute(ForA, LinkB));

	Tab.Label = FText::FromString(TEXT("Replaced"));
	FJointFileLinkActions::Register(Tab);
	const TArray<FJointFileLinkAction> Replaced = FJointFileLinkActions::GetActions(EJointFileLinkActionPlace::FileLinksTab, Folder).FilterByPredicate([&Owner](const FJointFileLinkAction& Action) { return Action.Owner == Owner; });
	TestTrue(TEXT("The same name replaces the action"), Replaced.Num() == 1 && Replaced[0].Label.ToString() == TEXT("Replaced"));

	FJointFileLinkActions::UnregisterOwner(Owner);
	TestEqual(TEXT("Unregistering removes every action of the owner"), Names(EJointFileLinkActionPlace::LinkedManager, LinkB).Num(), 0);
	TestEqual(TEXT("And is announced"), Changes, 5);

	FJointFileLinkActions::OnActionsChanged().Remove(Handle);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointNodeMetaTest, "Joint.Editor.Scripting.Records.Meta", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/** A node's meta is kept in its record and written back on export; a change of it is an update. Joint never reads it. */
bool FJointNodeMetaTest::RunTest(const FString& Parameters)
{
	using namespace JointFileLinkTests;

	UJointManager* Manager = CreateManager(TEXT("JM_MetaTest"));
	const FString Asset = Manager->GetPackage()->GetName();

	auto WithMeta = [&](const FString& Meta)
	{
		return MakeDocument(Asset, FString::Printf(TEXT("{ \"id\": \"a\", \"class\": \"%s\", \"meta\": %s }"), *UJN_Foundation::StaticClass()->GetPathName(), *Meta));
	};

	TestTrue(TEXT("Apply"), UJointScriptingLibrary::ApplyText(Manager, WithMeta(TEXT("{ \"row\": \"Greeting_01\" }")), FJointApplyOptions()).bSucceeded);

	const FJointNodeRecordInfo Record = UJointScriptingLibrary::GetNodeRecord(Manager, FindNodeGuid(Manager, TEXT("a")));
	TestEqual(TEXT("The record keeps it"), Record.Meta.FindRef(TEXT("row")), FString(TEXT("Greeting_01")));
	TestTrue(TEXT("The export writes it back"), ExportText(Manager).Contains(TEXT("\"row\": \"Greeting_01\"")));

	FJointApplyOptions DryRun;
	DryRun.bDryRun = true;

	TestEqual(TEXT("The same meta plans nothing"), UJointScriptingLibrary::ApplyText(Manager, WithMeta(TEXT("{ \"row\": \"Greeting_01\" }")), DryRun).CountOperations(), 0);

	const FJointScriptResult Changed = UJointScriptingLibrary::ApplyText(Manager, WithMeta(TEXT("{ \"row\": \"Greeting_02\" }")), DryRun);
	TestTrue(TEXT("A changed meta is an update of the node"), Changed.CountOperations() == 1 && Changed.Plan.Contains(TEXT("\"meta\"")));

	TestEqual(TEXT("No meta is the same as an empty one: an update"), UJointScriptingLibrary::ApplyText(Manager, MakeDocument(Asset, FoundationNode(TEXT("a"))), DryRun).CountOperations(), 1);
	TestFalse(TEXT("Meta values are strings"), UJointScriptingLibrary::ApplyText(Manager, WithMeta(TEXT("{ \"row\": 1 }")), DryRun).bSucceeded);

	DestroyManager(Manager);
	return true;
}

#endif
