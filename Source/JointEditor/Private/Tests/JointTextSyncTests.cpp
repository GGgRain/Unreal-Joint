//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor.h"
#include "JointEdGraph.h"
#include "JointEditorFunctionLibrary.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor/JointEngineCompat.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointTextDocument.h"
#include "Editor/Text/JointTextSync.h"
#include "Editor/Text/JointTextSyncSubsystem.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeExit.h"
#include "Node/Derived/JN_Foundation.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Tests/JointScriptingTestTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace JointTextSyncTests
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

	/**
	 * Documents of the tests live in Saved, inside the project directory as links require.
	 */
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

	/** The linked file of a saved manager, from the asset registry. */
	FString FindLinkedFile(const FString& PackageName)
	{
		for (const FJointLinkedManager& Linked : UJointScriptingLibrary::FindLinkedManagers(FString()))
		{
			if (Linked.Asset == PackageName) return Linked.File;
		}
		return FString();
	}

	/** The file Export writes when it isn't given one. */
	FString GetExportFile(UJointManager* Manager)
	{
		FJointExportOptions Options;
		Options.bDryRun = true;
		return UJointScriptingLibrary::Export(Manager, FString(), Options).File;
	}

	FString GetDocumentDirectory()
	{
		return FPaths::ConvertRelativePathToFull(FPaths::ProjectDir() / TEXT("Saved/JointScriptingTests"));
	}

	FString ReadFile(const FString& Path)
	{
		FString Text;
		FFileHelper::LoadFileToString(Text, *Path);
		return Text;
	}

	void WriteFile(const FString& Path, const FString& Text)
	{
		FFileHelper::SaveStringToFile(Text, *Path, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
	}

	/**
	 * The document with one more foundation node in the root graph.
	 */
	FString AddNode(const FString& DocumentText, const FString& NodeId, bool bAddShorthandText = false)
	{
		TSharedPtr<FJsonObject> Document;
		FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(DocumentText), Document);

		TArray<TSharedPtr<FJsonValue>> Graphs = Document->GetArrayField(TEXT("graphs"));
		const TSharedPtr<FJsonObject> RootGraph = Graphs[0]->AsObject();
		TArray<TSharedPtr<FJsonValue>> Nodes = RootGraph->GetArrayField(TEXT("nodes"));

		TSharedRef<FJsonObject> Node = MakeShared<FJsonObject>();
		Node->SetStringField(TEXT("id"), NodeId);
		Node->SetStringField(TEXT("class"), UJN_Foundation::StaticClass()->GetPathName());
		if (bAddShorthandText)
		{
			TSharedRef<FJsonObject> Fragment = MakeShared<FJsonObject>();
			Fragment->SetStringField(TEXT("id"), NodeId + TEXT(".line"));
			Fragment->SetStringField(TEXT("class"), UJointScriptingTestFragment_Properties::StaticClass()->GetPathName());

			TSharedRef<FJsonObject> Props = MakeShared<FJsonObject>();
			Props->SetStringField(TEXT("LocalizedText"), TEXT("Shorthand line"));
			Fragment->SetObjectField(TEXT("props"), Props);
			Node->SetArrayField(TEXT("fragments"), {MakeShared<FJsonValueObject>(Fragment)});
		}
		Nodes.Add(MakeShared<FJsonValueObject>(Node));

		RootGraph->SetArrayField(TEXT("nodes"), Nodes);
		return JointTextFormat::SerializeCanonical(Document.ToSharedRef());
	}

	int32 CountGraphNodes(const UJointManager* Manager)
	{
		const UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();
		return Graph ? Graph->Nodes.Num() : 0;
	}

	FString GetBackupDirectory()
	{
		return FPaths::ProjectSavedDir() / TEXT("JointText/Backup");
	}

	TArray<FString> GetBackups()
	{
		TArray<FString> Files;
		IFileManager::Get().FindFiles(Files, *(GetBackupDirectory() / TEXT("*.joint.json")), true, false);
		return Files;
	}

	int32 CountBackups()
	{
		return GetBackups().Num();
	}

	/**
	 * Delete the backups the test made, and the document folder when it is empty.
	 */
	void CleanUp(const TArray<FString>& BackupsBefore)
	{
		for (const FString& Backup : GetBackups())
		{
			if (!BackupsBefore.Contains(Backup)) IFileManager::Get().Delete(*(GetBackupDirectory() / Backup), false, true, true);
		}

		IFileManager::Get().DeleteDirectory(*GetDocumentDirectory(), false, false);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextSyncLinkTest, "Joint.Editor.Scripting.Sync.Link", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextSyncLinkTest::RunTest(const FString& Parameters)
{
	using namespace JointTextSyncTests;

	UJointManager* Manager = CreateManager(TEXT("JM_SyncLinkTest"));
	const FSoftObjectPath ManagerPath(Manager);
	const FString Document = FJointTextSync::NormalizePath(GetDocumentDirectory() / TEXT("JM_SyncLinkTest.joint.json"));
	IFileManager::Get().Delete(*Document, false, true, true);

	TestTrue(TEXT("Not linked at first"), FJointTextSync::GetLinkedFile(Manager).IsEmpty());
	TestEqual(TEXT("Unlinked manager uses the default document"), GetExportFile(Manager), FJointTextSync::GetDefaultFile(Manager->GetPackage()->GetName()));

	const FJointScriptResult LinkResult = LinkFile(Manager, Document);
	if (!TestTrue(TEXT("Link succeeds"), LinkResult.bSucceeded))
	{
		DestroyManager(Manager);
		return false;
	}
	TestEqual(TEXT("Linked document"), FJointTextSync::GetLinkedFile(Manager), Document);
	TestEqual(TEXT("Linked manager uses its document"), GetExportFile(Manager), Document);
	TestTrue(TEXT("The link is stored relative to the project"), FPaths::IsRelative(Manager->GetJointGraphAs<UJointEdGraph>()->FileLink.File));
	TestTrue(TEXT("Missing document is exported"), IFileManager::Get().FileExists(*Document));
	TestEqual(TEXT("The watcher recognizes its export"), FJointTextSync::GetRecordedHash(ManagerPath, Document, true), FJointTextSync::HashText(ReadFile(Document)));
	TestTrue(TEXT("An unsaved export is not recorded on disk"), FJointTextSync::GetRecordedHash(ManagerPath, Document).IsEmpty());
	TestTrue(TEXT("Linking marks the manager dirty"), Manager->GetPackage()->IsDirty());

	TestEqual(TEXT("Asset registry tag"), FJointTextSync::GetLinkedFile(FAssetData(Manager)), Document);

	if (UJointTextSyncSubsystem* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UJointTextSyncSubsystem>() : nullptr)
	{
		TestEqual(TEXT("The editor sync follows the new link"), Subsystem->FindLinkedManager(Document), FSoftObjectPath(Manager));
	}

	UJointManager* Other = CreateManager(TEXT("JM_DuplicateLinkTest"));
	TestFalse(TEXT("A second manager cannot claim the document"),
		LinkFile(Other, Document).bSucceeded);
	TestTrue(TEXT("The duplicate manager remains unlinked"), FJointTextSync::GetLinkedFile(Other).IsEmpty());
	DestroyManager(Other);

	//A Joint actor plays a duplicate of its manager, outered to the actor. It must not block the link of the asset.
	UJointManager* RuntimeOwner = NewObject<UJointManager>(GetTransientPackage(), NAME_None, RF_Transactional);
	UJointManagerFactory::CreateDefaultRootGraphForJointManager(RuntimeOwner);
	UJointManager* RuntimeCopy = DuplicateObject<UJointManager>(Manager, RuntimeOwner);
	TestEqual(TEXT("The runtime duplicate carries the link"), FJointTextSync::GetLinkedFile(RuntimeCopy), Document);
	TestTrue(TEXT("A runtime duplicate doesn't block linking"), LinkFile(Manager, Document).bSucceeded);
	RuntimeCopy->MarkAsGarbage();
	RuntimeOwner->MarkAsGarbage();

	const FString SourceFile = GetDocumentDirectory() / TEXT("JM_SyncLinkTest.jdsl");
	WriteFile(SourceFile, TEXT("source"));
	TestFalse(TEXT("Only .json files are written"), UJointScriptingLibrary::Export(Manager, SourceFile, FJointExportOptions()).bSucceeded);
	TestEqual(TEXT("A file of another format is kept"), ReadFile(SourceFile), FString(TEXT("source")));
	IFileManager::Get().Delete(*SourceFile, false, true, true);

	//An existing document that differs is neither overwritten nor applied.
	const FString Changed = JointTextSyncTests::AddNode(ReadFile(Document), TEXT("added"));
	WriteFile(Document, Changed);
	UJointScriptingLibrary::Unlink(Manager);
	const int32 NodeCount = CountGraphNodes(Manager);

	const FJointScriptResult RelinkResult = LinkFile(Manager, Document);
	TestTrue(TEXT("Relink succeeds"), RelinkResult.bSucceeded);
	TestTrue(TEXT("Relink warns about the different document"), RelinkResult.CountMessages(EJointScriptMessageSeverity::Warning) > 0);
	TestEqual(TEXT("Relink doesn't overwrite the document"), ReadFile(Document), Changed);
	TestEqual(TEXT("Relink doesn't apply the document"), CountGraphNodes(Manager), NodeCount);
	TestNotEqual(TEXT("The different document is not recorded as synced"), FJointTextSync::GetRecordedHash(ManagerPath, Document), FJointTextSync::HashText(Changed));

	TestTrue(TEXT("Unlink succeeds"), UJointScriptingLibrary::Unlink(Manager).bSucceeded);
	TestTrue(TEXT("Unlinked"), FJointTextSync::GetLinkedFile(Manager).IsEmpty());
	TestTrue(TEXT("No tag when unlinked"), FJointTextSync::GetLinkedFile(FAssetData(Manager)).IsEmpty());
	TestTrue(TEXT("Unlink keeps the document"), IFileManager::Get().FileExists(*Document));

	const FJointScriptResult OutsideResult = LinkFile(Manager, FPaths::RootDir() / TEXT("../JM_Outside.joint.json"));
	TestFalse(TEXT("A document outside the project can't be linked"), OutsideResult.bSucceeded);

	IFileManager::Get().Delete(*Document, false, true, true);
	DestroyManager(Manager);
	CleanUp({});

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextSyncHandlersTest, "Joint.Editor.Scripting.Sync.DocumentChangesAndSaves", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextSyncHandlersTest::RunTest(const FString& Parameters)
{
	using namespace JointTextSyncTests;

	UJointTextSyncSubsystem* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UJointTextSyncSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("Sync subsystem"), Subsystem)) return false;

	const TArray<FString> BackupsBefore = GetBackups();
	UJointManager* Manager = CreateManager(TEXT("JM_SyncHandlersTest"));
	const FSoftObjectPath ManagerPath(Manager);
	const FString Document = FJointTextSync::NormalizePath(GetDocumentDirectory() / TEXT("JM_SyncHandlersTest.joint.json"));
	IFileManager::Get().Delete(*Document, false, true, true);

	if (!TestTrue(TEXT("Link succeeds"), LinkFile(Manager, Document).bSucceeded))
	{
		DestroyManager(Manager);
		return false;
	}
	Manager->GetPackage()->SetDirtyFlag(false);

	TestTrue(TEXT("Unknown document is not linked"), Subsystem->HandleDocumentChanged(GetDocumentDirectory() / TEXT("Other.joint.json")) == EJointTextSyncAction::NotLinked);
	TestTrue(TEXT("Own export is ignored"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::Unchanged);

	//A changed document is applied.
	const int32 NodeCount = CountGraphNodes(Manager);
	const FString WithNode = AddNode(ReadFile(Document), TEXT("added"), true);
	WriteFile(Document, WithNode);

	TestTrue(TEXT("Changed document is applied"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::Applied);
	TestEqual(TEXT("Applied node"), CountGraphNodes(Manager), NodeCount + 1);
	TestTrue(TEXT("The same document again is ignored"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::Unchanged);
	TestEqual(TEXT("The document is not rewritten by the apply"), ReadFile(Document), WithNode);
	TestNotEqual(TEXT("The unapplied saved asset does not claim the changed document"), FJointTextSync::GetRecordedHash(ManagerPath, Document), FJointTextSync::HashText(WithNode));

	//Saving exports, which writes the canonical form with the decided guid.
	Manager->GetPackage()->SetDirtyFlag(false);
	TestTrue(TEXT("Saved manager is exported"), Subsystem->ExportSavedManager(Manager) == EJointTextSyncAction::Exported);
	TestTrue(TEXT("Export writes the decided guid"), ReadFile(Document).Contains(TEXT("\"guid\"")) && ReadFile(Document) != WithNode);
	TestTrue(TEXT("A pending shorthand text edit is written in canonical form on save"), ReadFile(Document).Contains(TEXT("\"$text\": \"Shorthand line\"")));

	//An edit made in the editor wins when the document didn't change since the last sync.
	UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJN_Foundation::StaticClass(), FVector2D(0, 600));
	const FString BeforeEditorExport = ReadFile(Document);
	Manager->GetPackage()->SetDirtyFlag(false);
	TestTrue(TEXT("Editor edit is exported"), Subsystem->ExportSavedManager(Manager) == EJointTextSyncAction::Exported);
	TestNotEqual(TEXT("Editor edit reaches the document"), ReadFile(Document), BeforeEditorExport);

	//A document with changes that are not in the manager is not overwritten.
	const FString Unapplied = AddNode(ReadFile(Document), TEXT("unapplied"));
	WriteFile(Document, Unapplied);
	AddExpectedError(TEXT("did not overwrite"), EAutomationExpectedErrorFlags::Contains, 0);
	TestTrue(TEXT("Conflict is reported"), Subsystem->ExportSavedManager(Manager) == EJointTextSyncAction::Conflict);
	TestEqual(TEXT("Conflicting document is kept"), ReadFile(Document), Unapplied);

	//Unsaved changes are backed up before a document is applied.
	Manager->GetPackage()->SetDirtyFlag(true);
	const int32 BackupCount = CountBackups();
	TestTrue(TEXT("Document applied over unsaved changes"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::Applied);
	TestEqual(TEXT("Unsaved changes are backed up"), CountBackups(), BackupCount + 1);

	//A broken document changes nothing.
	const int32 NodesBeforeBroken = CountGraphNodes(Manager);
	WriteFile(Document, TEXT("{ \"format\": \"joint-text\", \"version\": 1, \"asset\": \"/Game/JointScriptingTests/JM_SyncHandlersTest\", \"graphs\": [] }"));
	AddExpectedError(TEXT("was not applied"), EAutomationExpectedErrorFlags::Contains, 0);
	TestTrue(TEXT("Broken document fails"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::ApplyFailed);
	TestEqual(TEXT("Broken document changes nothing"), CountGraphNodes(Manager), NodesBeforeBroken);

	UJointScriptingLibrary::Unlink(Manager);
	TestTrue(TEXT("Unlinked document is ignored"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::NotLinked);
	TestTrue(TEXT("Unlinking forgets the sync record"), FJointTextSync::GetRecordedHash(ManagerPath, Document).IsEmpty());

	IFileManager::Get().Delete(*Document, false, true, true);
	DestroyManager(Manager);
	CleanUp(BackupsBefore);

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextSyncReadOnlyTest, "Joint.Editor.Scripting.Sync.ReadOnlyDocument", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextSyncReadOnlyTest::RunTest(const FString& Parameters)
{
	using namespace JointTextSyncTests;

	UJointTextSyncSubsystem* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UJointTextSyncSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("Sync subsystem"), Subsystem)) return false;

	const TArray<FString> BackupsBefore = GetBackups();
	UJointManager* Manager = CreateManager(TEXT("JM_SyncReadOnlyTest"));
	const FString Document = FJointTextSync::NormalizePath(GetDocumentDirectory() / TEXT("JM_SyncReadOnlyTest.joint.json"));
	const FString OtherDocument = FJointTextSync::NormalizePath(GetDocumentDirectory() / TEXT("JM_SyncReadOnlyOther.joint.json"));
	const FString ExportFile = FPaths::ProjectSavedDir() / TEXT("JointText/Exports/Game_JointScriptingTests_JM_SyncReadOnlyTest.joint.json");

	ON_SCOPE_EXIT
	{
		UJointScriptingLibrary::Unlink(Manager);
		IFileManager::Get().Delete(*Document, false, true, true);
		IFileManager::Get().Delete(*OtherDocument, false, true, true);
		IFileManager::Get().Delete(*ExportFile, false, true, true);
		DestroyManager(Manager);
		CleanUp(BackupsBefore);
	};

	if (!TestTrue(TEXT("Link succeeds"), LinkFile(Manager, Document).bSucceeded)) return false;
	TestFalse(TEXT("A new link is writable"), IsReadOnly(Manager));

	Manager->GetPackage()->SetDirtyFlag(false);
	FJointLinkOptions ReadOnlyOptions;
	ReadOnlyOptions.bReadOnly = true;
	TestTrue(TEXT("Link the same document read only"), UJointScriptingLibrary::Link(Manager, Document, ReadOnlyOptions).bSucceeded);
	TestTrue(TEXT("Read only"), IsReadOnly(Manager));
	TestTrue(TEXT("Changing the mode marks the manager dirty"), Manager->GetPackage()->IsDirty());
	TestTrue(TEXT("Linking the same document read only again succeeds"), UJointScriptingLibrary::Link(Manager, Document, ReadOnlyOptions).bSucceeded);
	TestTrue(TEXT("Linking with the read only option keeps it read only"), IsReadOnly(Manager));

	//A changed document is applied and stays as it was written, also on the save.
	const int32 NodeCount = CountGraphNodes(Manager);
	const FString Generated = AddNode(ReadFile(Document), TEXT("generated"), true);
	WriteFile(Document, Generated);
	TestTrue(TEXT("A changed document is applied"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::Applied);
	TestEqual(TEXT("Applied node"), CountGraphNodes(Manager), NodeCount + 1);

	Manager->GetPackage()->SetDirtyFlag(false);
	TestTrue(TEXT("Saving a matching manager writes nothing"), Subsystem->ExportSavedManager(Manager) == EJointTextSyncAction::Unchanged);
	TestEqual(TEXT("The document is kept"), ReadFile(Document), Generated);

	//Editor edits are reported instead of written.
	UJointEditorFunctionLibrary::AddBaseNode(Manager, nullptr, UJN_Foundation::StaticClass(), FVector2D(0, 600));
	Manager->GetPackage()->SetDirtyFlag(false);
	AddExpectedError(TEXT("differs from its read only document"), EAutomationExpectedErrorFlags::Contains, 0);
	TestTrue(TEXT("Editor edits are reported"), Subsystem->ExportSavedManager(Manager) == EJointTextSyncAction::Conflict);
	TestEqual(TEXT("Editor edits don't reach the document"), ReadFile(Document), Generated);
	TestTrue(TEXT("The manager is exported for reference"), IFileManager::Get().FileExists(*ExportFile));

	const FJointScriptResult ExportResult = UJointScriptingLibrary::Export(Manager, FString(), FJointExportOptions());
	TestTrue(TEXT("An explicit export is refused"), !ExportResult.bSucceeded && ExportResult.ErrorCode == EJointScriptErrorCode::InvalidInput);
	TestEqual(TEXT("A refused export keeps the document"), ReadFile(Document), Generated);

	//A missing document is not written either.
	IFileManager::Get().Delete(*Document, false, true, true);
	TestTrue(TEXT("A missing document is reported"), Subsystem->ExportSavedManager(Manager) == EJointTextSyncAction::Conflict);
	TestFalse(TEXT("A missing document is not written"), IFileManager::Get().FileExists(*Document));

	TestTrue(TEXT("Relink to another document"), LinkFile(Manager, OtherDocument).bSucceeded);
	TestFalse(TEXT("A link without the read only option is writable"), IsReadOnly(Manager));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextSyncOwnershipTransferTest, "Joint.Editor.Scripting.Sync.OwnershipTransfer", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextSyncOwnershipTransferTest::RunTest(const FString& Parameters)
{
	using namespace JointTextSyncTests;

	UJointTextSyncSubsystem* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UJointTextSyncSubsystem>() : nullptr;
	if (!TestNotNull(TEXT("Sync subsystem"), Subsystem)) return false;

	const FString Suffix = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	const FString Directory = GetDocumentDirectory() / Suffix;
	if (!TestTrue(TEXT("Create an isolated document directory"), IFileManager::Get().MakeDirectory(*Directory, true))) return false;

	const FString Document = FJointTextSync::NormalizePath(Directory / TEXT("Transfer.joint.json"));
	const FString NewDocument = FJointTextSync::NormalizePath(Directory / TEXT("Moved.joint.json"));
	UJointManager* Original = CreateManager(TEXT("JM_SyncOriginal_") + Suffix);
	UJointManager* Recipient = CreateManager(TEXT("JM_SyncRecipient_") + Suffix);
	UPackage* OriginalRecipientPackage = Recipient->GetPackage();
	const FSoftObjectPath OriginalPath(Original);
	const FSoftObjectPath RecipientPath(Recipient);
	bool bOriginalDeleted = false;

	ON_SCOPE_EXIT
	{
		if (!bOriginalDeleted) FAssetRegistryModule::AssetDeleted(Original);
		FAssetRegistryModule::AssetDeleted(Recipient);
		IFileManager::Get().Delete(*Document, false, true, true);
		IFileManager::Get().Delete(*NewDocument, false, true, true);
		IFileManager::Get().DeleteDirectory(*Directory, false, false);
		if (Recipient->GetPackage() != OriginalRecipientPackage)
		{
			OriginalRecipientPackage->SetDirtyFlag(false);
			OriginalRecipientPackage->MarkAsGarbage();
		}
		DestroyManager(Recipient);
		DestroyManager(Original);
	};

	if (!TestTrue(TEXT("Link the original manager"), LinkFile(Original, Document).bSucceeded)) return false;

	FString RecipientText;
	if (!TestTrue(TEXT("Export the recipient as a base for document edits"),
		UJointScriptingLibrary::ExportText(Recipient, FJointExportOptions(), RecipientText).bSucceeded)) return false;

	//Manual apply supports sharing a document with a differently named manager.
	const FString SavedText = AddNode(RecipientText, TEXT("saved_node"));
	WriteFile(Document, SavedText);
	FJointApplyOptions ApplyOptions;
	ApplyOptions.bAllowAssetMismatch = true;
	if (!TestTrue(TEXT("Apply the document to the original manager"), UJointScriptingLibrary::Apply(Original, Document, ApplyOptions).bSucceeded)) return false;
	//As a save does: the record before, the mirror after.
	FJointTextSync::StoreSyncRecord(Original);
	Original->GetPackage()->SetDirtyFlag(false);
	FJointTextSync::RecordSavedLink(Original);

	const FString PendingText = AddNode(SavedText, TEXT("pending_node"));
	WriteFile(Document, PendingText);
	if (!TestTrue(TEXT("Apply another edit without saving the original manager"),
		UJointScriptingLibrary::Apply(Original, Document, ApplyOptions).bSucceeded)) return false;

	TestEqual(TEXT("The original manager has a saved hash"), FJointTextSync::GetRecordedHash(OriginalPath, Document), FJointTextSync::HashText(SavedText));
	TestEqual(TEXT("The original manager has a pending hash"), FJointTextSync::GetRecordedHash(OriginalPath, Document, true), FJointTextSync::HashText(PendingText));
	TestTrue(TEXT("The recipient has no saved hash"), FJointTextSync::GetRecordedHash(RecipientPath, Document).IsEmpty());
	TestTrue(TEXT("The recipient has no pending hash"), FJointTextSync::GetRecordedHash(RecipientPath, Document, true).IsEmpty());
	TestTrue(TEXT("The watcher skips a duplicate notification for the original manager"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::Unchanged);

	if (!TestTrue(TEXT("Relink the original manager to another document"),
		LinkFile(Original, NewDocument).bSucceeded)) return false;
	TestEqual(TEXT("An unsaved relink retains the original manager's saved baseline"),
		FJointTextSync::GetRecordedHash(OriginalPath, Document, true), FJointTextSync::HashText(SavedText));

	if (!TestTrue(TEXT("Link the recipient to the original document"),
		LinkFile(Recipient, Document).bSucceeded)) return false;
	TestEqual(TEXT("The recipient owns the document"), Subsystem->FindLinkedManager(Document), RecipientPath);

	Recipient->GetPackage()->SetDirtyFlag(false);
	WriteFile(Document, SavedText);
	const FString ConflictMessage = Recipient->GetName() + TEXT("\\], so the save did not overwrite it\\.");
	AddExpectedError(ConflictMessage, EAutomationExpectedErrorFlags::Contains, 2);
	TestTrue(TEXT("Saving the recipient checks changes in the document"), Subsystem->ExportSavedManager(Recipient) == EJointTextSyncAction::Conflict);
	TestEqual(TEXT("The save preserves the document"), ReadFile(Document), SavedText);

	const int32 NodeCount = CountGraphNodes(Recipient);
	WriteFile(Document, PendingText);
	TestTrue(TEXT("The watcher processes the document for its new owner"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::Applied);
	TestEqual(TEXT("The recipient receives both nodes"), CountGraphNodes(Recipient), NodeCount + 2);
	TestTrue(TEXT("The watcher skips a duplicate notification for the recipient"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::Unchanged);

	UJointScriptingLibrary::Unlink(Original);
	FAssetRegistryModule::AssetDeleted(Original);
	bOriginalDeleted = true;
	TestTrue(TEXT("Deleting the unlinked original manager clears its historical saved baseline"), FJointTextSync::GetRecordedHash(OriginalPath, Document).IsEmpty());
	TestEqual(TEXT("Deleting the original manager preserves the recipient's pending hash"),
		FJointTextSync::GetRecordedHash(RecipientPath, Document, true), FJointTextSync::HashText(PendingText));

	FJointTextSync::StoreSyncRecord(Recipient);
	Recipient->GetPackage()->SetDirtyFlag(false);
	FJointTextSync::RecordSavedLink(Recipient);
	const FString RenamedRecipient = TEXT("JM_SyncRenamed_") + Suffix;
	UPackage* RenamedPackage = CreatePackage(*(TEXT("/Game/JointScriptingTests/") + RenamedRecipient));
	if (!TestTrue(TEXT("Rename the recipient"), Recipient->Rename(*RenamedRecipient, RenamedPackage, REN_DontCreateRedirectors | REN_NonTransactional)))
	{
		RenamedPackage->MarkAsGarbage();
		return false;
	}
	FAssetRegistryModule::AssetRenamed(Recipient, RecipientPath.ToString());
	const FSoftObjectPath RenamedPath(Recipient);

	TestEqual(TEXT("The watcher tracks the renamed asset"), Subsystem->FindLinkedManager(Document), RenamedPath);
	TestTrue(TEXT("The old asset path loses its baseline"), FJointTextSync::GetRecordedHash(RecipientPath, Document, true).IsEmpty());
	TestEqual(TEXT("The renamed asset retains its saved baseline"), FJointTextSync::GetRecordedHash(RenamedPath, Document), FJointTextSync::HashText(PendingText));
	TestTrue(TEXT("The watcher skips a duplicate notification after rename"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::Unchanged);

	Recipient->GetPackage()->SetDirtyFlag(false);
	TestTrue(TEXT("Saving the renamed asset exports its new path"), Subsystem->ExportSavedManager(Recipient) == EJointTextSyncAction::Exported);
	TestTrue(TEXT("The exported document names the renamed asset"), ReadFile(Document).Contains(RenamedPackage->GetName()));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointTextSyncEventsTest, "Joint.Editor.Scripting.Sync.WatcherAndSaveEvents", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointTextSyncEventsTest::RunTest(const FString& Parameters)
{
	using namespace JointTextSyncTests;

	struct FState
	{
		TWeakObjectPtr<UJointManager> Manager;
		FString Document;
		FString PackageFile;
		int32 NodeCount = 0;
		double StartTime = 0;
		TArray<FString> BackupsBefore;
	};

	const TSharedRef<FState> State = MakeShared<FState>();
	constexpr double Timeout = 20.0;

	State->BackupsBefore = GetBackups();
	UJointManager* Manager = CreateManager(TEXT("JM_SyncEventsTest"));
	State->Manager = Manager;
	State->Document = FJointTextSync::NormalizePath(GetDocumentDirectory() / TEXT("JM_SyncEventsTest.joint.json"));
	State->PackageFile = FPackageName::LongPackageNameToFilename(Manager->GetPackage()->GetName(), FPackageName::GetAssetPackageExtension());
	IFileManager::Get().Delete(*State->Document, false, true, true);

	LinkFile(Manager, State->Document);
	State->NodeCount = CountGraphNodes(Manager);

	//1. A document written on disk reaches the manager through the directory watcher.
	WriteFile(State->Document, AddNode(ReadFile(State->Document), TEXT("from_disk")));
	State->StartTime = FPlatformTime::Seconds();

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Timeout]()
	{
		const bool bApplied = State->Manager.IsValid() && CountGraphNodes(State->Manager.Get()) == State->NodeCount + 1;
		if (!bApplied && FPlatformTime::Seconds() - State->StartTime < Timeout) return false;

		TestTrue(TEXT("The watcher applies a changed document"), bApplied);

		//2. Saving the manager exports it just before the save.
		if (State->Manager.IsValid())
		{
			const FJointScriptResult SaveResult = UJointScriptingLibrary::Save(State->Manager.Get());
			TestTrue(TEXT("Save succeeds"), SaveResult.bSucceeded);
		}

		State->StartTime = FPlatformTime::Seconds();
		return true;
	}));

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State, Timeout]()
	{
		const FString Text = ReadFile(State->Document);
		const bool bExported = Text.Contains(TEXT("\"guid\"")) && Text.Contains(TEXT("from_disk"))
			&& FJointTextSync::GetRecordedHash(FSoftObjectPath(State->Manager.Get()), State->Document) == FJointTextSync::HashText(Text);

		if (!bExported && FPlatformTime::Seconds() - State->StartTime < Timeout) return false;

		TestTrue(TEXT("Saving exports the manager to its document"), bExported);

		//The saved package carries the tag, so the link is found without loading the asset.
		TestEqual(TEXT("Saved link is in the asset registry"),
			FindLinkedFile(TEXT("/Game/JointScriptingTests/JM_SyncEventsTest")), State->Document);

		if (State->Manager.IsValid())
		{
			UJointManager* Saved = State->Manager.Get();
			const FJointSyncRecord Record = FJointTextSync::GetSyncRecord(Saved);
			TestEqual(TEXT("The save stored the record of the file it wrote"), Record.Hash, FJointTextSync::HashText(Text));
			TestFalse(TEXT("The record is saved with the asset"), Saved->GetPackage()->IsDirty());

			const FAssetData AssetData = JointEngineCompat::GetAssetByObjectPath(Saved->GetPathName());
			TestTrue(TEXT("The asset registry has the record"), FJointTextSync::GetSyncRecord(AssetData) == Record);
			TestTrue(TEXT("In sync from the tags"), FJointTextSync::IsRecordedInSync(AssetData));

			//An edit made in the editor reaches the file before the save, so the saved record is of the file with the edit.
			UJointEditorFunctionLibrary::AddBaseNode(Saved, nullptr, UJN_Foundation::StaticClass(), FVector2D(0, 600));
			TestTrue(TEXT("Save the edit"), UJointScriptingLibrary::Save(Saved).bSucceeded);
			TestNotEqual(TEXT("The save wrote the edit to the file"), ReadFile(State->Document), Text);
			TestEqual(TEXT("and recorded that file"), FJointTextSync::GetSyncRecord(Saved).Hash, FJointTextSync::HashFile(State->Document));
			TestTrue(TEXT("The registry has the new record"), FJointTextSync::IsRecordedInSync(JointEngineCompat::GetAssetByObjectPath(Saved->GetPathName())));

			UJointScriptingLibrary::Unlink(State->Manager.Get());

			//Release the saved package file before deleting it.
			ResetLoaders(State->Manager->GetPackage());
			DestroyManager(State->Manager.Get());
		}

		IFileManager::Get().Delete(*State->Document, false, true, true);
		TestTrue(TEXT("The saved test package is deleted"), IFileManager::Get().Delete(*State->PackageFile, false, true, true));
		IFileManager::Get().DeleteDirectory(*FPaths::GetPath(State->PackageFile), false, false);
		CleanUp(State->BackupsBefore);
		return true;
	}));

	return true;
}

#endif
