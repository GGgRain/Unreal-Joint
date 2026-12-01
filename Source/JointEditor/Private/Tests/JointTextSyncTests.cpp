//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor.h"
#include "JointEdGraph.h"
#include "JointEditorFunctionLibrary.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "AssetRegistry/AssetData.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointTextDocument.h"
#include "Editor/Text/JointTextSync.h"
#include "Editor/Text/JointTextSyncSubsystem.h"
#include "HAL/FileManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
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
	const FString Document = FJointTextSync::NormalizePath(GetDocumentDirectory() / TEXT("JM_SyncLinkTest.joint.json"));
	IFileManager::Get().Delete(*Document, false, true, true);

	TestTrue(TEXT("Not linked at first"), UJointScriptingLibrary::GetLinkedTextFilePath(Manager).IsEmpty());
	TestEqual(TEXT("Unlinked manager uses the default document"), UJointScriptingLibrary::GetTextFilePath(Manager), UJointScriptingLibrary::GetDefaultTextFilePath(Manager));

	const FJointScriptResult LinkResult = UJointScriptingLibrary::LinkJointManagerToTextFile(Manager, Document, true);
	if (!TestTrue(TEXT("Link succeeds"), LinkResult.bSucceeded))
	{
		DestroyManager(Manager);
		return false;
	}
	TestEqual(TEXT("Linked document"), UJointScriptingLibrary::GetLinkedTextFilePath(Manager), Document);
	TestEqual(TEXT("Linked manager uses its document"), UJointScriptingLibrary::GetTextFilePath(Manager), Document);
	TestTrue(TEXT("The link is stored relative to the project"), FPaths::IsRelative(Manager->GetJointGraphAs<UJointEdGraph>()->TextSource));
	TestTrue(TEXT("Missing document is exported"), IFileManager::Get().FileExists(*Document));
	TestEqual(TEXT("The watcher recognizes its export"), FJointTextSync::GetRecordedHash(Document, true), FJointTextSync::HashText(ReadFile(Document)));
	TestTrue(TEXT("An unsaved export is not recorded on disk"), FJointTextSync::GetRecordedHash(Document).IsEmpty());
	TestTrue(TEXT("Linking marks the manager dirty"), Manager->GetPackage()->IsDirty());

	TestEqual(TEXT("Asset registry tag"), FJointTextSync::GetLinkedFile(FAssetData(Manager)), Document);

	if (UJointTextSyncSubsystem* Subsystem = GEditor ? GEditor->GetEditorSubsystem<UJointTextSyncSubsystem>() : nullptr)
	{
		TestEqual(TEXT("The editor sync follows the new link"), Subsystem->FindLinkedManager(Document), FSoftObjectPath(Manager));
	}

	UJointManager* Other = CreateManager(TEXT("JM_DuplicateLinkTest"));
	TestFalse(TEXT("A second manager cannot claim the document"),
		UJointScriptingLibrary::LinkJointManagerToTextFile(Other, Document, false).bSucceeded);
	TestTrue(TEXT("The duplicate manager remains unlinked"), UJointScriptingLibrary::GetLinkedTextFilePath(Other).IsEmpty());
	DestroyManager(Other);

	//An existing document that differs is neither overwritten nor applied.
	const FString Changed = JointTextSyncTests::AddNode(ReadFile(Document), TEXT("added"));
	WriteFile(Document, Changed);
	UJointScriptingLibrary::UnlinkJointManager(Manager);
	const int32 NodeCount = CountGraphNodes(Manager);

	const FJointScriptResult RelinkResult = UJointScriptingLibrary::LinkJointManagerToTextFile(Manager, Document, true);
	TestTrue(TEXT("Relink succeeds"), RelinkResult.bSucceeded);
	TestTrue(TEXT("Relink warns about the different document"), RelinkResult.CountMessages(EJointScriptMessageSeverity::Warning) > 0);
	TestEqual(TEXT("Relink doesn't overwrite the document"), ReadFile(Document), Changed);
	TestEqual(TEXT("Relink doesn't apply the document"), CountGraphNodes(Manager), NodeCount);
	TestNotEqual(TEXT("The different document is not recorded as synced"), FJointTextSync::GetRecordedHash(Document), FJointTextSync::HashText(Changed));

	TestTrue(TEXT("Unlink succeeds"), UJointScriptingLibrary::UnlinkJointManager(Manager).bSucceeded);
	TestTrue(TEXT("Unlinked"), UJointScriptingLibrary::GetLinkedTextFilePath(Manager).IsEmpty());
	TestTrue(TEXT("No tag when unlinked"), FJointTextSync::GetLinkedFile(FAssetData(Manager)).IsEmpty());
	TestTrue(TEXT("Unlink keeps the document"), IFileManager::Get().FileExists(*Document));

	const FJointScriptResult OutsideResult = UJointScriptingLibrary::LinkJointManagerToTextFile(Manager, FPaths::RootDir() / TEXT("../JM_Outside.joint.json"), false);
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
	const FString Document = FJointTextSync::NormalizePath(GetDocumentDirectory() / TEXT("JM_SyncHandlersTest.joint.json"));
	IFileManager::Get().Delete(*Document, false, true, true);

	if (!TestTrue(TEXT("Link succeeds"), UJointScriptingLibrary::LinkJointManagerToTextFile(Manager, Document, true).bSucceeded))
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
	TestNotEqual(TEXT("The unapplied saved asset does not claim the changed document"), FJointTextSync::GetRecordedHash(Document), FJointTextSync::HashText(WithNode));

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

	UJointScriptingLibrary::UnlinkJointManager(Manager);
	TestTrue(TEXT("Unlinked document is ignored"), Subsystem->HandleDocumentChanged(Document) == EJointTextSyncAction::NotLinked);
	TestTrue(TEXT("Unlinking forgets the sync record"), FJointTextSync::GetRecordedHash(Document).IsEmpty());

	IFileManager::Get().Delete(*Document, false, true, true);
	DestroyManager(Manager);
	CleanUp(BackupsBefore);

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

	UJointScriptingLibrary::LinkJointManagerToTextFile(Manager, State->Document, true);
	State->NodeCount = CountGraphNodes(Manager);

	//1. A document written on disk reaches the manager through the directory watcher.
	WriteFile(State->Document, AddNode(ReadFile(State->Document), TEXT("from_disk")));
	State->StartTime = FPlatformTime::Seconds();

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		const bool bApplied = State->Manager.IsValid() && CountGraphNodes(State->Manager.Get()) == State->NodeCount + 1;
		if (!bApplied && FPlatformTime::Seconds() - State->StartTime < Timeout) return false;

		TestTrue(TEXT("The watcher applies a changed document"), bApplied);

		//2. Saving the manager exports it on the next tick.
		if (State->Manager.IsValid())
		{
			const FJointScriptResult SaveResult = UJointScriptingLibrary::SaveJointManager(State->Manager.Get(), false);
			TestTrue(TEXT("Save succeeds"), SaveResult.bSucceeded);
		}

		State->StartTime = FPlatformTime::Seconds();
		return true;
	}));

	ADD_LATENT_AUTOMATION_COMMAND(FFunctionLatentCommand([this, State]()
	{
		const FString Text = ReadFile(State->Document);
		const bool bExported = Text.Contains(TEXT("\"guid\"")) && Text.Contains(TEXT("from_disk"))
			&& FJointTextSync::GetRecordedHash(State->Document) == FJointTextSync::HashText(Text);

		if (!bExported && FPlatformTime::Seconds() - State->StartTime < Timeout) return false;

		TestTrue(TEXT("Saving exports the manager to its document"), bExported);

		//The saved package carries the tag, so the link is found without loading the asset.
		TestEqual(TEXT("Saved link is in the asset registry"),
			UJointScriptingLibrary::GetLinkedJointManagers().FindRef(TEXT("/Game/JointScriptingTests/JM_SyncEventsTest")), State->Document);

		if (State->Manager.IsValid())
		{
			UJointScriptingLibrary::UnlinkJointManager(State->Manager.Get());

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
