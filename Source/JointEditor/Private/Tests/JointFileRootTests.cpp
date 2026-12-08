//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "JointEdGraph.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "AssetRegistry/AssetData.h"
#include "Editor/FileLink/JointFileRoots.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Setting/JointFileRootSettings.h"
#include "Editor/Text/JointTextSync.h"
#include "HAL/FileManager.h"
#include "HAL/PlatformMisc.h"
#include "HAL/PlatformProcess.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace JointFileRootTests
{
	const TCHAR* const RootName = TEXT("JointTestRoot");
	const TCHAR* const InsideRootName = TEXT("JointTestInside");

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

	FString Normalize(const FString& Path)
	{
		return FJointTextSync::NormalizePath(Path);
	}

	/** A folder outside the project. */
	FString GetOutsideFolder()
	{
		return Normalize(FPaths::Combine(FPlatformProcess::UserTempDir(), TEXT("JointFileRootTests")));
	}

	/** A folder inside the project. */
	FString GetInsideFolder()
	{
		return Normalize(FPaths::ProjectSavedDir() / TEXT("JointFileRootTests"));
	}

	FString ReadFile(const FString& Path)
	{
		FString Text;
		FFileHelper::LoadFileToString(Text, *Path);
		return Text;
	}

	FJointFileRootDeclaration MakeDeclaration(const FString& Name)
	{
		FJointFileRootDeclaration Declaration;
		Declaration.Name = FName(*Name);
		Declaration.Description = FText::FromString(TEXT("A root of the Joint file root tests."));
		return Declaration;
	}

	/**
	 * Declares the test roots and sets their folders in memory, and restores the settings when it goes out of scope. Nothing is saved to config files.
	 */
	struct FScopedRoots
	{
		TArray<FJointFileRootDeclaration> PreviousRoots;
		TMap<FName, FDirectoryPath> PreviousFolders;

		FScopedRoots()
		{
			UJointFileRootSettings* Settings = GetMutableDefault<UJointFileRootSettings>();
			UJointFileRootUserSettings* UserSettings = GetMutableDefault<UJointFileRootUserSettings>();
			PreviousRoots = Settings->Roots;
			PreviousFolders = UserSettings->Folders;

			FJointFileRootDeclaration Outside = MakeDeclaration(RootName);
			Outside.Aliases.Add(TEXT("JointTestOldRoot"));
			Settings->Roots.Add(Outside);
			Settings->Roots.Add(MakeDeclaration(InsideRootName));

			SetFolder(RootName, GetOutsideFolder());
			SetFolder(InsideRootName, GetInsideFolder() / TEXT("Inside"));

			IFileManager::Get().MakeDirectory(*GetOutsideFolder(), true);
			IFileManager::Get().MakeDirectory(*(GetInsideFolder() / TEXT("Inside")), true);
		}

		~FScopedRoots()
		{
			GetMutableDefault<UJointFileRootSettings>()->Roots = PreviousRoots;
			GetMutableDefault<UJointFileRootUserSettings>()->Folders = PreviousFolders;

			IFileManager::Get().DeleteDirectory(*GetOutsideFolder(), false, true);
			IFileManager::Get().DeleteDirectory(*GetInsideFolder(), false, true);
		}

		static void SetFolder(const FString& Name, const FString& Folder)
		{
			UJointFileRootUserSettings* UserSettings = GetMutableDefault<UJointFileRootUserSettings>();
			if (Folder.IsEmpty())
			{
				UserSettings->Folders.Remove(FName(*Name));
				return;
			}

			FDirectoryPath Path;
			Path.Path = Folder;
			UserSettings->Folders.Add(FName(*Name), Path);
		}

		static FJointFileRootDeclaration& GetDeclaration(const FString& Name)
		{
			return *GetMutableDefault<UJointFileRootSettings>()->Roots.FindByPredicate([&Name](const FJointFileRootDeclaration& Declaration) { return Declaration.Name == FName(*Name); });
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileRootResolveTest, "Joint.Editor.Scripting.FileRoots.Resolve", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointFileRootResolveTest::RunTest(const FString& Parameters)
{
	using namespace JointFileRootTests;

	FScopedRoots Roots;
	const FString ProjectDirectory = Normalize(FPaths::ProjectDir());

	//The forms of 2.14.0.
	const FJointResolvedPath Relative = FJointFileRoots::Resolve(TEXT("JointScripts/Game/JM_A.joint.json"));
	TestEqual(TEXT("A relative path is under the project"), Relative.File, ProjectDirectory / TEXT("JointScripts/Game/JM_A.joint.json"));
	TestEqual(TEXT("Its root is Project"), Relative.Root, FJointFileRoots::ProjectRoot);
	TestEqual(TEXT("{Project} is the project"), FJointFileRoots::ToFile(TEXT("{Project}/JointScripts/JM_A.joint.json")), ProjectDirectory / TEXT("JointScripts/JM_A.joint.json"));

	//A declared root.
	const FJointResolvedPath Declared = FJointFileRoots::Resolve(FString::Printf(TEXT("{%s}/Act1/Intro.joint.json"), RootName));
	TestEqual(TEXT("A declared root resolves to its folder"), Declared.File, GetOutsideFolder() / TEXT("Act1/Intro.joint.json"));
	TestEqual(TEXT("Its folder comes from the editor preferences"), Declared.FolderSource, FString(TEXT("editor preferences")));
	TestEqual(TEXT("Root names are case-insensitive"), FJointFileRoots::ToFile(TEXT("{jointtestroot}/a.joint.json")), GetOutsideFolder() / TEXT("a.joint.json"));
	TestEqual(TEXT("An alias resolves to its root"), FJointFileRoots::ToFile(TEXT("{JointTestOldRoot}/a.joint.json")), GetOutsideFolder() / TEXT("a.joint.json"));

	//The environment comes before the editor preferences.
	const FString EnvironmentFolder = GetInsideFolder() / TEXT("FromEnvironment");
	FPlatformMisc::SetEnvironmentVar(TEXT("JOINT_ROOT_JOINTTESTROOT"), *EnvironmentFolder);
	const FJointResolvedPath FromEnvironment = FJointFileRoots::Resolve(FString::Printf(TEXT("{%s}/a.joint.json"), RootName));
	FPlatformMisc::SetEnvironmentVar(TEXT("JOINT_ROOT_JOINTTESTROOT"), TEXT(""));
	TestEqual(TEXT("The environment wins over the preferences"), FromEnvironment.File, EnvironmentFolder / TEXT("a.joint.json"));
	TestEqual(TEXT("The source is the environment"), FromEnvironment.FolderSource, FString(TEXT("environment")));
	TestEqual(TEXT("A folder that doesn't exist is reported"), FromEnvironment.State, EJointFileRootState::FolderMissing);

	//The project default, relative to the project.
	FScopedRoots::SetFolder(InsideRootName, FString());
	FScopedRoots::GetDeclaration(InsideRootName).DefaultFolder = TEXT("Saved/JointFileRootTests/Inside");
	const FJointResolvedPath FromDefault = FJointFileRoots::Resolve(FString::Printf(TEXT("{%s}/a.joint.json"), InsideRootName));
	TestEqual(TEXT("A relative default folder is relative to the project"), FromDefault.File, GetInsideFolder() / TEXT("Inside/a.joint.json"));
	TestEqual(TEXT("The source is the project default"), FromDefault.FolderSource, FString(TEXT("project default")));
	TestEqual(TEXT("The root can be used"), FromDefault.State, EJointFileRootState::Ok);

	//A root without a folder, and a root that is not declared.
	FScopedRoots::GetDeclaration(InsideRootName).DefaultFolder.Reset();
	const FString MissingPath = FString::Printf(TEXT("{%s}/a.joint.json"), InsideRootName);
	const FJointResolvedPath Missing = FJointFileRoots::Resolve(MissingPath);
	TestTrue(TEXT("A root without a folder resolves to nothing"), Missing.File.IsEmpty());
	TestEqual(TEXT("It is missing"), Missing.State, EJointFileRootState::Missing);
	TestTrue(TEXT("The message names the root and how to set it"),
		FJointFileRoots::DescribeUnresolved(MissingPath).Contains(InsideRootName) && FJointFileRoots::DescribeUnresolved(MissingPath).Contains(TEXT("-JointRoot=")));

	const FJointResolvedPath Unknown = FJointFileRoots::Resolve(TEXT("{JointNoSuchRoot}/a.joint.json"));
	TestTrue(TEXT("An unknown root resolves to nothing"), Unknown.File.IsEmpty());
	TestEqual(TEXT("It is unknown"), Unknown.State, EJointFileRootState::Unknown);

	//Plugin roots.
	const TSharedPtr<IPlugin> JointPlugin = IPluginManager::Get().FindPlugin(TEXT("Joint"));
	if (TestTrue(TEXT("The Joint plugin is enabled"), JointPlugin.IsValid()))
	{
		const FString PluginFile = FJointFileRoots::ToFile(TEXT("{Plugin:Joint}/Joint.uplugin"));
		TestEqual(TEXT("A plugin root is the plugin's folder"), PluginFile, Normalize(JointPlugin->GetBaseDir() / TEXT("Joint.uplugin")));
		TestTrue(TEXT("The file is there"), IFileManager::Get().FileExists(*PluginFile));
	}
	TestEqual(TEXT("A plugin that isn't enabled is unknown"), FJointFileRoots::Resolve(TEXT("{Plugin:JointNoSuchPlugin}/a")).State, EJointFileRootState::Unknown);

	//The stored form of files.
	FString StoredPath;
	FString Root;
	TestTrue(TEXT("A file outside the project under a root has a stored form"), FJointFileRoots::MakeStoredPath(GetOutsideFolder() / TEXT("Act1/Intro.joint.json"), StoredPath, Root));
	TestEqual(TEXT("It is stored under the root"), StoredPath, FString::Printf(TEXT("{%s}/Act1/Intro.joint.json"), RootName));
	TestEqual(TEXT("The root is named"), Root, FString(RootName));

	TestTrue(TEXT("A file of the project has a stored form"), FJointFileRoots::MakeStoredPath(ProjectDirectory / TEXT("JointScripts/Game/JM_A.joint.json"), StoredPath, Root));
	TestEqual(TEXT("It is relative to the project, as in 2.14.0"), StoredPath, FString(TEXT("JointScripts/Game/JM_A.joint.json")));

	FScopedRoots::SetFolder(InsideRootName, GetInsideFolder() / TEXT("Inside"));
	TestTrue(TEXT("A file under a root inside the project has a stored form"), FJointFileRoots::MakeStoredPath(GetInsideFolder() / TEXT("Inside/a.joint.json"), StoredPath, Root));
	TestEqual(TEXT("The deepest root wins"), StoredPath, FString::Printf(TEXT("{%s}/a.joint.json"), InsideRootName));

	if (JointPlugin.IsValid())
	{
		TestTrue(TEXT("A file of a plugin has a stored form"), FJointFileRoots::MakeStoredPath(JointPlugin->GetBaseDir() / TEXT("Docs/JointAgentGuide.md"), StoredPath, Root));
		TestEqual(TEXT("It is stored under the plugin"), StoredPath, FString(TEXT("{Plugin:Joint}/Docs/JointAgentGuide.md")));
	}

	TestFalse(TEXT("A file outside every root has no stored form"),
		FJointFileRoots::MakeStoredPath(Normalize(FPlatformProcess::UserTempDir()) / TEXT("JointNoRoot/a.joint.json"), StoredPath, Root));

	//Names.
	TestTrue(TEXT("A root name of letters, digits and _"), FJointFileRoots::IsValidRootName(TEXT("Dialogue_2")));
	TestFalse(TEXT("Project is reserved"), FJointFileRoots::IsValidRootName(TEXT("project")));
	TestFalse(TEXT("Plugin roots are built in"), FJointFileRoots::IsValidRootName(TEXT("Plugin:Joint")));
	TestFalse(TEXT("No path separators"), FJointFileRoots::IsValidRootName(TEXT("A/B")));

	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileRootLinkTest, "Joint.Editor.Scripting.FileRoots.Link", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointFileRootLinkTest::RunTest(const FString& Parameters)
{
	using namespace JointFileRootTests;

	FScopedRoots Roots;

	UJointManager* Manager = CreateManager(TEXT("JM_FileRootLinkTest"));
	const FString File = GetOutsideFolder() / TEXT("Act1/JM_FileRootLinkTest.joint.json");
	const FString StoredPath = FString::Printf(TEXT("{%s}/Act1/JM_FileRootLinkTest.joint.json"), RootName);

	//Linking a file outside the project, under a root.
	const FJointScriptResult LinkResult = UJointScriptingLibrary::Link(Manager, File, FJointLinkOptions());
	if (!TestTrue(TEXT("Link succeeds"), LinkResult.bSucceeded))
	{
		AddError(LinkResult.Message);
		DestroyManager(Manager);
		return false;
	}

	TestEqual(TEXT("The link stores the root and the path under it"), Manager->GetJointGraphAs<UJointEdGraph>()->FileLink.File, StoredPath);
	TestEqual(TEXT("The linked file is the file on this machine"), FJointTextSync::GetLinkedFile(Manager), File);
	TestEqual(TEXT("The asset registry tag has the stored path"), FJointTextSync::GetLink(FAssetData(Manager)).File, StoredPath);
	TestTrue(TEXT("The file is written"), IFileManager::Get().FileExists(*File));

	const FJointScriptResult InSync = UJointScriptingLibrary::Status(Manager, FString());
	TestEqual(TEXT("The file is in sync"), InSync.State, EJointLinkState::InSync);
	TestEqual(TEXT("A stored path can be given to an operation"), UJointScriptingLibrary::Status(Manager, StoredPath).State, EJointLinkState::InSync);

	//Linking the same file again, by its stored path, changes nothing.
	TestTrue(TEXT("Relink by the stored path"), UJointScriptingLibrary::Link(Manager, StoredPath, FJointLinkOptions()).bSucceeded);
	TestEqual(TEXT("The link is the same"), Manager->GetJointGraphAs<UJointEdGraph>()->FileLink.File, StoredPath);

	//Another Joint manager can't link the same file, by any of its paths.
	UJointManager* Other = CreateManager(TEXT("JM_FileRootOtherTest"));
	TestFalse(TEXT("Not by its path"), UJointScriptingLibrary::Link(Other, File, FJointLinkOptions()).bSucceeded);
	TestFalse(TEXT("Not by an alias"), UJointScriptingLibrary::Link(Other, TEXT("{JointTestOldRoot}/Act1/JM_FileRootLinkTest.joint.json"), FJointLinkOptions()).bSucceeded);
	DestroyManager(Other);

	//A read only root.
	FScopedRoots::GetDeclaration(RootName).bReadOnly = true;
	FString Reason;
	TestTrue(TEXT("A file under a read only root is read only"), FJointTextSync::IsReadOnlyDocument(Manager, File));
	TestFalse(TEXT("It can't be written"), FJointTextSync::CanWriteFile(Manager, File, Reason));
	FScopedRoots::GetDeclaration(RootName).bReadOnly = false;

	//The root has no folder on this machine: nothing is read or written.
	const FString Text = ReadFile(File);
	FScopedRoots::SetFolder(RootName, FString());

	TestTrue(TEXT("The linked file can't be found"), FJointTextSync::GetLinkedFile(Manager).IsEmpty());
	TestEqual(TEXT("The link is kept"), Manager->GetJointGraphAs<UJointEdGraph>()->FileLink.File, StoredPath);

	const FJointScriptResult ExportResult = UJointScriptingLibrary::Export(Manager, FString(), FJointExportOptions());
	TestEqual(TEXT("Export fails with RootMissing"), ExportResult.ErrorCode, EJointScriptErrorCode::RootMissing);
	TestTrue(TEXT("The message names the root"), ExportResult.Message.Contains(RootName));

	const FJointScriptResult ApplyResult = UJointScriptingLibrary::Apply(Manager, FString(), FJointApplyOptions());
	TestEqual(TEXT("Apply fails with RootMissing"), ApplyResult.ErrorCode, EJointScriptErrorCode::RootMissing);

	const FJointScriptResult StatusResult = UJointScriptingLibrary::Status(Manager, FString());
	TestEqual(TEXT("Status fails with RootMissing"), StatusResult.ErrorCode, EJointScriptErrorCode::RootMissing);

	TestEqual(TEXT("Apply of a stored path fails with RootMissing"), UJointScriptingLibrary::Apply(nullptr, StoredPath, FJointApplyOptions()).ErrorCode, EJointScriptErrorCode::RootMissing);
	TestEqual(TEXT("Link to a stored path fails with RootMissing"), UJointScriptingLibrary::Link(Manager, StoredPath, FJointLinkOptions()).ErrorCode, EJointScriptErrorCode::RootMissing);
	TestEqual(TEXT("The file is not touched"), ReadFile(File), Text);

	//The folder is set again: the link works, and no asset changed.
	FScopedRoots::SetFolder(RootName, GetOutsideFolder());
	TestEqual(TEXT("The link follows the folder"), FJointTextSync::GetLinkedFile(Manager), File);
	TestEqual(TEXT("And is in sync again"), UJointScriptingLibrary::Status(Manager, FString()).State, EJointLinkState::InSync);

	//The folder moves: the link follows it.
	const FString MovedFolder = GetInsideFolder() / TEXT("Moved");
	IFileManager::Get().Copy(*(MovedFolder / TEXT("Act1/JM_FileRootLinkTest.joint.json")), *File);
	FScopedRoots::SetFolder(RootName, MovedFolder);
	TestEqual(TEXT("The link follows a moved folder"), FJointTextSync::GetLinkedFile(Manager), MovedFolder / TEXT("Act1/JM_FileRootLinkTest.joint.json"));
	TestEqual(TEXT("The moved file is in sync"), UJointScriptingLibrary::Status(Manager, FString()).State, EJointLinkState::InSync);
	FScopedRoots::SetFolder(RootName, GetOutsideFolder());

	//Files outside every root are still refused.
	const FJointScriptResult OutsideResult = UJointScriptingLibrary::Link(Manager, Normalize(FPlatformProcess::UserTempDir()) / TEXT("JointNoRoot/a.joint.json"), FJointLinkOptions());
	TestFalse(TEXT("A file outside every root can't be linked"), OutsideResult.bSucceeded);
	TestTrue(TEXT("The message says how to declare a root"), OutsideResult.Message.Contains(TEXT("Joint File Roots")));

	UJointScriptingLibrary::Unlink(Manager);
	DestroyManager(Manager);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileRootCompatibilityTest, "Joint.Editor.Scripting.FileRoots.Compatibility", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointFileRootCompatibilityTest::RunTest(const FString& Parameters)
{
	using namespace JointFileRootTests;

	FScopedRoots Roots;

	//A link of 2.14.0 to a file that a root declared later contains keeps its form when the file is linked again.
	UJointManager* Manager = CreateManager(TEXT("JM_FileRootCompatibilityTest"));
	const FString File = GetInsideFolder() / TEXT("Inside/JM_FileRootCompatibilityTest.joint.json");
	FString ProjectRelative = File;
	FPaths::MakePathRelativeTo(ProjectRelative, *(Normalize(FPaths::ProjectDir()) / TEXT("")));

	TestTrue(TEXT("Link"), UJointScriptingLibrary::Link(Manager, File, FJointLinkOptions()).bSucceeded);
	UJointEdGraph* RootGraph = Manager->GetJointGraphAs<UJointEdGraph>();
	TestEqual(TEXT("A new link uses the deepest root"), RootGraph->FileLink.File, FString::Printf(TEXT("{%s}/JM_FileRootCompatibilityTest.joint.json"), InsideRootName));

	RootGraph->FileLink.File = ProjectRelative;
	TestEqual(TEXT("The 2.14.0 form resolves"), FJointTextSync::GetLinkedFile(Manager), File);
	TestTrue(TEXT("Relink"), UJointScriptingLibrary::Link(Manager, File, FJointLinkOptions()).bSucceeded);
	TestEqual(TEXT("Relinking the same file keeps the stored form"), RootGraph->FileLink.File, ProjectRelative);

	UJointScriptingLibrary::Unlink(Manager);
	DestroyManager(Manager);
	return true;
}

namespace JointFileRootTests
{
	/** Keeps the bytes of a config file, and puts them back (or deletes the file it didn't exist) when it goes out of scope. */
	struct FScopedConfigFile
	{
		FString Path;
		TArray<uint8> Bytes;
		bool bExisted = false;

		explicit FScopedConfigFile(const FString& InPath)
			: Path(InPath)
		{
			bExisted = FFileHelper::LoadFileToArray(Bytes, *Path, FILEREAD_Silent);
		}

		~FScopedConfigFile()
		{
			if (bExisted) FFileHelper::SaveArrayToFile(Bytes, *Path);
			else IFileManager::Get().Delete(*Path, false, true, true);
		}
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointFileRootManageTest, "Joint.Editor.Scripting.FileRoots.Manage", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointFileRootManageTest::RunTest(const FString& Parameters)
{
	using namespace JointFileRootTests;

	FScopedRoots Roots;
	const FString ConfigFile = GetDefault<UJointFileRootSettings>()->GetDefaultConfigFilename();
	FScopedConfigFile ConfigBackup(ConfigFile);

	const FString Missing = TEXT("JointTestMissing");
	FString Error;

	//A root name that links use and nobody declares: unknown until it is redirected.
	TestEqual(TEXT("An undeclared root is unknown"), FJointFileRoots::GetRoot(Missing).State, EJointFileRootState::Unknown);

	//Redirect: the name becomes an alias of the declared root, and resolves under its folder.
	TestTrue(TEXT("A missing root redirects to a declared root"), FJointFileRoots::AddAlias(RootName, Missing, Error));
	TestEqual(TEXT("The redirected name resolves to the root"), FJointFileRoots::GetRoot(Missing).Name, FString(RootName));
	TestEqual(TEXT("The redirected path is under the root's folder"), FJointFileRoots::Resolve(FString::Printf(TEXT("{%s}/Lines/a.jdsl"), *Missing)).File, GetOutsideFolder() / TEXT("Lines/a.jdsl"));
	TestTrue(TEXT("The alias is in the project config file"), ReadFile(ConfigFile).Contains(Missing));
	TestTrue(TEXT("Redirecting again changes nothing"), FJointFileRoots::AddAlias(RootName, Missing, Error));
	TestEqual(TEXT("The alias is added once"), Roots.GetDeclaration(RootName).Aliases.FilterByPredicate([&Missing](const FName& Alias) { return Alias == FName(*Missing); }).Num(), 1);

	TestFalse(TEXT("A declared root's name can't redirect"), FJointFileRoots::AddAlias(RootName, InsideRootName, Error));
	TestFalse(TEXT("An undeclared root can't be the target"), FJointFileRoots::AddAlias(TEXT("JointTestNoSuchRoot"), TEXT("JointTestOther"), Error));
	TestFalse(TEXT("Project can't be an alias"), FJointFileRoots::AddAlias(RootName, FJointFileRoots::ProjectRoot, Error));

	//Remove: the declaration, its aliases with it, and this machine's folder.
	TestTrue(TEXT("A declared root is removed"), FJointFileRoots::RemoveRoot(RootName, Error));
	TestEqual(TEXT("The removed root is unknown"), FJointFileRoots::GetRoot(RootName).State, EJointFileRootState::Unknown);
	TestEqual(TEXT("Its aliases are unknown"), FJointFileRoots::GetRoot(Missing).State, EJointFileRootState::Unknown);
	TestFalse(TEXT("Its folder of this machine is cleared"), GetDefault<UJointFileRootUserSettings>()->Folders.Contains(FName(RootName)));
	TestFalse(TEXT("It is gone from the project config file"), ReadFile(ConfigFile).Contains(RootName) || ReadFile(ConfigFile).Contains(Missing));
	TestEqual(TEXT("The other root stays"), FJointFileRoots::GetRoot(InsideRootName).State, EJointFileRootState::Ok);

	TestFalse(TEXT("A removed root can't be removed again"), FJointFileRoots::RemoveRoot(RootName, Error));
	TestFalse(TEXT("Project can't be removed"), FJointFileRoots::RemoveRoot(FJointFileRoots::ProjectRoot, Error));
	TestFalse(TEXT("A plugin root can't be removed"), FJointFileRoots::RemoveRoot(TEXT("Plugin:Joint"), Error));

	//The roots were written to the user config by the removal: write the restored ones back.
	GetMutableDefault<UJointFileRootUserSettings>()->Folders = Roots.PreviousFolders;
	GetMutableDefault<UJointFileRootUserSettings>()->SaveConfig();
	return true;
}

#endif
