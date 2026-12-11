//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/FileLink/JointFileRoots.h"

#include "Editor/Setting/JointFileRootSettings.h"
#include "HAL/PlatformMisc.h"
#include "Interfaces/IPluginManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"

const FString FJointFileRoots::ProjectRoot(TEXT("Project"));
const FString FJointFileRoots::PluginPrefix(TEXT("Plugin:"));

namespace JointFileRootsHelpers
{
	const TCHAR* const SourceBuiltIn = TEXT("built-in");
	const TCHAR* const SourceCommandLine = TEXT("command line");
	const TCHAR* const SourceEnvironment = TEXT("environment");
	const TCHAR* const SourcePreferences = TEXT("editor preferences");
	const TCHAR* const SourceDefault = TEXT("project default");

	FString Normalize(const FString& Path)
	{
		FString Result = FPaths::ConvertRelativePathToFull(Path);
		FPaths::NormalizeFilename(Result);
		FPaths::CollapseRelativeDirectories(Result);
		while (Result.Len() > 1 && Result.EndsWith(TEXT("/")) && !Result.EndsWith(TEXT(":/"))) Result.LeftChopInline(1);
		return Result;
	}

	FString GetProjectDirectory()
	{
		return Normalize(FPaths::ProjectDir());
	}

	/** Whether the file is inside the folder (both normalized). Case-insensitive where the file system is. */
	bool IsInside(const FString& File, const FString& Folder)
	{
		if (Folder.IsEmpty() || File.Len() <= Folder.Len()) return false;
#if PLATFORM_WINDOWS || PLATFORM_MAC
		constexpr ESearchCase::Type Case = ESearchCase::IgnoreCase;
#else
		constexpr ESearchCase::Type Case = ESearchCase::CaseSensitive;
#endif
		return File.StartsWith(Folder, Case) && (Folder.EndsWith(TEXT("/")) || File[Folder.Len()] == TEXT('/'));
	}

	/** -JointRoot=<Name>=<Folder> of the command line, by name. */
	TMap<FString, FString> GetCommandLineFolders()
	{
		TMap<FString, FString> Folders;

		const TCHAR* Stream = FCommandLine::Get();
		FString Token;
		while (FParse::Token(Stream, Token, false))
		{
			Token.ReplaceInline(TEXT("\""), TEXT(""));
			static const FString Switch(TEXT("-JointRoot="));
			if (!Token.StartsWith(Switch, ESearchCase::IgnoreCase)) continue;

			FString Name;
			FString Folder;
			if (Token.Mid(Switch.Len()).Split(TEXT("="), &Name, &Folder) && !Name.IsEmpty() && !Folder.IsEmpty())
			{
				Folders.Add(Name.TrimStartAndEnd(), Folder.TrimStartAndEnd());
			}
		}

		return Folders;
	}

	const FString* FindIgnoreCase(const TMap<FString, FString>& Map, const FString& Key)
	{
		for (const TPair<FString, FString>& Pair : Map)
		{
			if (Pair.Key.Equals(Key, ESearchCase::IgnoreCase)) return &Pair.Value;
		}
		return nullptr;
	}

	const FJointFileRootDeclaration* FindDeclaration(const FString& Name)
	{
		const UJointFileRootSettings* Settings = GetDefault<UJointFileRootSettings>();
		if (!Settings) return nullptr;

		for (const FJointFileRootDeclaration& Declaration : Settings->Roots)
		{
			if (Declaration.Name.IsNone()) continue;
			if (Declaration.Name.ToString().Equals(Name, ESearchCase::IgnoreCase)) return &Declaration;
		}

		for (const FJointFileRootDeclaration& Declaration : Settings->Roots)
		{
			for (const FName& Alias : Declaration.Aliases)
			{
				if (!Alias.IsNone() && Alias.ToString().Equals(Name, ESearchCase::IgnoreCase)) return &Declaration;
			}
		}

		return nullptr;
	}

	FString GetPreferenceFolder(const FString& Name)
	{
		const UJointFileRootUserSettings* Settings = GetDefault<UJointFileRootUserSettings>();
		if (!Settings) return FString();

		for (const TPair<FName, FDirectoryPath>& Pair : Settings->Folders)
		{
			if (Pair.Key.ToString().Equals(Name, ESearchCase::IgnoreCase) && !Pair.Value.Path.IsEmpty()) return Pair.Value.Path;
		}
		return FString();
	}

	/** The folder of a declared root (or of a root only given a folder), and where it comes from. */
	bool FindFolder(const FString& Name, const TArray<FString>& Names, FString& OutFolder, FString& OutSource)
	{
		const TMap<FString, FString> CommandLine = GetCommandLineFolders();

		for (const FString& Candidate : Names)
		{
			if (const FString* Folder = FindIgnoreCase(CommandLine, Candidate))
			{
				OutFolder = *Folder;
				OutSource = SourceCommandLine;
				return true;
			}
		}

		for (const FString& Candidate : Names)
		{
			const FString Value = FPlatformMisc::GetEnvironmentVariable(*(TEXT("JOINT_ROOT_") + Candidate.ToUpper()));
			if (!Value.IsEmpty())
			{
				OutFolder = Value;
				OutSource = SourceEnvironment;
				return true;
			}
		}

		for (const FString& Candidate : Names)
		{
			const FString Folder = GetPreferenceFolder(Candidate);
			if (!Folder.IsEmpty())
			{
				OutFolder = Folder;
				OutSource = SourcePreferences;
				return true;
			}
		}

		if (const FJointFileRootDeclaration* Declaration = FindDeclaration(Name); Declaration && !Declaration->DefaultFolder.IsEmpty())
		{
			OutFolder = Declaration->DefaultFolder;
			OutSource = SourceDefault;
			return true;
		}

		return false;
	}

	FJointFileRootInfo MakePluginRoot(const FString& PluginName)
	{
		FJointFileRootInfo Info;
		Info.Name = FJointFileRoots::PluginPrefix + PluginName;
		Info.FolderSource = SourceBuiltIn;

		const TSharedPtr<IPlugin> Plugin = IPluginManager::Get().FindPlugin(PluginName);
		if (!Plugin.IsValid() || !Plugin->IsEnabled())
		{
			Info.State = EJointFileRootState::Unknown;
			return Info;
		}

		Info.Name = FJointFileRoots::PluginPrefix + Plugin->GetName();
		Info.Folder = Normalize(Plugin->GetBaseDir());
		Info.State = FPaths::DirectoryExists(Info.Folder) ? EJointFileRootState::Ok : EJointFileRootState::FolderMissing;
		return Info;
	}
}

bool FJointFileRoots::HasRoot(const FString& StoredPath)
{
	FString Root;
	FString Rest;
	return SplitStoredPath(StoredPath, Root, Rest);
}

bool FJointFileRoots::SplitStoredPath(const FString& StoredPath, FString& OutRoot, FString& OutRest)
{
	if (!StoredPath.StartsWith(TEXT("{"))) return false;

	int32 Close = INDEX_NONE;
	if (!StoredPath.FindChar(TEXT('}'), Close) || Close <= 1) return false;

	OutRoot = StoredPath.Mid(1, Close - 1).TrimStartAndEnd();
	OutRest = StoredPath.Mid(Close + 1);
	while (OutRest.StartsWith(TEXT("/")) || OutRest.StartsWith(TEXT("\\"))) OutRest.RightChopInline(1);
	return !OutRoot.IsEmpty();
}

bool FJointFileRoots::IsValidRootName(const FString& Name)
{
	if (Name.IsEmpty() || Name.Equals(ProjectRoot, ESearchCase::IgnoreCase)) return false;

	for (const TCHAR Char : Name)
	{
		if (!FChar::IsAlnum(Char) && Char != TEXT('_')) return false;
	}
	return true;
}

FJointFileRootInfo FJointFileRoots::GetRoot(const FString& Name)
{
	using namespace JointFileRootsHelpers;

	if (Name.Equals(ProjectRoot, ESearchCase::IgnoreCase))
	{
		FJointFileRootInfo Info;
		Info.Name = ProjectRoot;
		Info.Folder = GetProjectDirectory();
		Info.FolderSource = SourceBuiltIn;
		Info.State = EJointFileRootState::Ok;
		return Info;
	}

	if (Name.StartsWith(PluginPrefix, ESearchCase::IgnoreCase)) return MakePluginRoot(Name.Mid(PluginPrefix.Len()));

	FJointFileRootInfo Info;
	Info.Name = Name;

	TArray<FString> Names{Name};
	const FJointFileRootDeclaration* Declaration = FindDeclaration(Name);
	if (Declaration)
	{
		Info.Name = Declaration->Name.ToString();
		Info.Description = Declaration->Description;
		Info.bReadOnly = Declaration->bReadOnly;
		for (const FName& Alias : Declaration->Aliases)
		{
			if (!Alias.IsNone()) Info.Aliases.Add(Alias.ToString());
		}

		//The folder is looked up by the root's name first, then by its aliases.
		Names = {Info.Name};
		Names.Append(Info.Aliases);
	}

	FString Folder;
	if (!FindFolder(Info.Name, Names, Folder, Info.FolderSource))
	{
		Info.State = Declaration ? EJointFileRootState::Missing : EJointFileRootState::Unknown;
		return Info;
	}

	//A relative folder (a project default, ex ../Dialogue) is relative to the project.
	Info.Folder = Normalize(FPaths::IsRelative(Folder) ? FPaths::ProjectDir() / Folder : Folder);
	Info.State = FPaths::DirectoryExists(Info.Folder) ? EJointFileRootState::Ok : EJointFileRootState::FolderMissing;
	return Info;
}

FJointResolvedPath FJointFileRoots::Resolve(const FString& StoredPath)
{
	using namespace JointFileRootsHelpers;

	FJointResolvedPath Result;
	if (StoredPath.IsEmpty()) return Result;

	FString RootName;
	FString Rest;
	if (SplitStoredPath(StoredPath, RootName, Rest))
	{
		const FJointFileRootInfo Root = GetRoot(RootName);
		Result.Root = Root.Name;
		Result.State = Root.State;
		Result.FolderSource = Root.FolderSource;
		if (!Root.Folder.IsEmpty()) Result.File = Normalize(Root.Folder / Rest);
		return Result;
	}

	if (FPaths::IsRelative(StoredPath))
	{
		Result.Root = ProjectRoot;
		Result.FolderSource = SourceBuiltIn;
		Result.File = Normalize(FPaths::ProjectDir() / StoredPath);
		return Result;
	}

	Result.File = Normalize(StoredPath);
	return Result;
}

FString FJointFileRoots::ToFile(const FString& Path)
{
	return Resolve(Path).File;
}

bool FJointFileRoots::MakeStoredPath(const FString& File, FString& OutStoredPath, FString& OutRoot)
{
	using namespace JointFileRootsHelpers;

	if (File.IsEmpty()) return false;

	//A stored path is already in its stored form.
	const FString FullPath = HasRoot(File) ? ToFile(File) : Normalize(File);
	if (FullPath.IsEmpty()) return false;

	FString BestRoot;
	FString BestFolder;
	auto Consider = [&FullPath, &BestRoot, &BestFolder](const FString& Name, const FString& Folder)
	{
		if (Folder.Len() > BestFolder.Len() && IsInside(FullPath, Folder))
		{
			BestRoot = Name;
			BestFolder = Folder;
		}
	};

	Consider(ProjectRoot, GetProjectDirectory());

	for (const TSharedRef<IPlugin>& Plugin : IPluginManager::Get().GetEnabledPlugins())
	{
		Consider(PluginPrefix + Plugin->GetName(), Normalize(Plugin->GetBaseDir()));
	}

	//The declared roots, and the roots that are only given a folder (on the command line or in the preferences), which resolve the same way.
	TArray<FString> RootNames;
	if (const UJointFileRootSettings* Settings = GetDefault<UJointFileRootSettings>())
	{
		for (const FJointFileRootDeclaration& Declaration : Settings->Roots)
		{
			if (!Declaration.Name.IsNone()) RootNames.Add(Declaration.Name.ToString());
		}
	}
	for (const TPair<FString, FString>& Pair : GetCommandLineFolders()) RootNames.Add(Pair.Key);
	if (const UJointFileRootUserSettings* UserSettings = GetDefault<UJointFileRootUserSettings>())
	{
		for (const TPair<FName, FDirectoryPath>& Pair : UserSettings->Folders) RootNames.Add(Pair.Key.ToString());
	}

	TSet<FString> Considered;
	for (const FString& Name : RootNames)
	{
		if (!IsValidRootName(Name)) continue;

		const FJointFileRootInfo Root = GetRoot(Name);
		if (Root.Folder.IsEmpty() || Considered.Contains(Root.Name.ToLower())) continue;
		Considered.Add(Root.Name.ToLower());
		Consider(Root.Name, Root.Folder);
	}

	if (BestRoot.IsEmpty()) return false;

	FString Relative = FullPath.Mid(BestFolder.Len());
	while (Relative.StartsWith(TEXT("/"))) Relative.RightChopInline(1);

	OutRoot = BestRoot;
	OutStoredPath = BestRoot == ProjectRoot ? Relative : FString::Printf(TEXT("{%s}/%s"), *BestRoot, *Relative);
	return true;
}

FString FJointFileRoots::MakeStoredPathOrAbsolute(const FString& File)
{
	FString StoredPath;
	FString Root;
	if (MakeStoredPath(File, StoredPath, Root)) return StoredPath;
	return HasRoot(File) ? File : JointFileRootsHelpers::Normalize(File);
}

TArray<FJointFileRootInfo> FJointFileRoots::GetRoots(const TArray<FString>& UsedStoredPaths)
{
	TArray<FJointFileRootInfo> Roots;
	Roots.Add(GetRoot(ProjectRoot));

	if (const UJointFileRootSettings* Settings = GetDefault<UJointFileRootSettings>())
	{
		for (const FJointFileRootDeclaration& Declaration : Settings->Roots)
		{
			if (!Declaration.Name.IsNone()) Roots.Add(GetRoot(Declaration.Name.ToString()));
		}
	}

	for (const FString& StoredPath : UsedStoredPaths)
	{
		FString RootName;
		FString Rest;
		if (!SplitStoredPath(StoredPath, RootName, Rest)) continue;

		const FJointFileRootInfo Root = GetRoot(RootName);
		if (!Roots.ContainsByPredicate([&Root](const FJointFileRootInfo& Existing) { return Existing.Name.Equals(Root.Name, ESearchCase::IgnoreCase); }))
		{
			Roots.Add(Root);
		}
	}

	return Roots;
}

bool FJointFileRoots::IsReadOnlyRoot(const FString& StoredPath)
{
	FString RootName;
	FString Rest;
	return SplitStoredPath(StoredPath, RootName, Rest) && GetRoot(RootName).bReadOnly;
}

FString FJointFileRoots::DescribeUnresolved(const FString& StoredPath)
{
	FString RootName;
	FString Rest;
	if (!SplitStoredPath(StoredPath, RootName, Rest)) return FString();

	const FJointFileRootInfo Root = GetRoot(RootName);

	if (Root.Name.StartsWith(PluginPrefix, ESearchCase::IgnoreCase) && Root.State == EJointFileRootState::Unknown)
	{
		return FString::Printf(TEXT("[%s] is in the plugin %s, which is not enabled."), *StoredPath, *Root.Name.Mid(PluginPrefix.Len()));
	}

	const FString HowToSet = FString::Printf(TEXT("Set it in Editor Preferences > Joint > Joint File Roots, with -JointRoot=%s=<folder>, or with the environment variable JOINT_ROOT_%s."),
		*Root.Name, *Root.Name.ToUpper());

	switch (Root.State)
	{
	case EJointFileRootState::Missing:
		{
			const FString Description = Root.Description.IsEmpty() ? FString() : FString::Printf(TEXT(" (%s)"), *Root.Description.ToString());
			return FString::Printf(TEXT("The file root {%s}%s of [%s] has no folder on this machine. %s"), *Root.Name, *Description, *StoredPath, *HowToSet);
		}
	case EJointFileRootState::Unknown:
		return FString::Printf(TEXT("No file root named {%s} is declared, so [%s] can't be found. Declare it in Project Settings > Joint > Joint File Roots, or give its folder with -JointRoot=%s=<folder>."),
			*RootName, *StoredPath, *RootName);
	case EJointFileRootState::FolderMissing:
		return FString::Printf(TEXT("The folder of the file root {%s} (%s, from the %s) doesn't exist."), *Root.Name, *Root.Folder, *Root.FolderSource);
	default:
		return FString();
	}
}

bool FJointFileRoots::SetFolder(const FString& Name, const FString& Folder, FString& OutError)
{
	if (!IsValidRootName(Name))
	{
		OutError = FString::Printf(TEXT("[%s] is not a root whose folder can be set: use letters, digits and _, and not a built-in root (Project, Plugin:<Name>)."), *Name);
		return false;
	}

	UJointFileRootUserSettings* Settings = GetMutableDefault<UJointFileRootUserSettings>();

	//The folder is kept under the root's own name, not one of its aliases.
	const FJointFileRootDeclaration* Declaration = JointFileRootsHelpers::FindDeclaration(Name);
	const FName Key = Declaration ? Declaration->Name : FName(*Name);

	for (auto It = Settings->Folders.CreateIterator(); It; ++It)
	{
		if (It.Key().ToString().Equals(Key.ToString(), ESearchCase::IgnoreCase)) It.RemoveCurrent();
	}

	if (!Folder.IsEmpty())
	{
		FDirectoryPath Path;
		Path.Path = JointFileRootsHelpers::Normalize(Folder);
		Settings->Folders.Add(Key, Path);
	}

	Settings->SaveConfig();
	OnRootsChanged().Broadcast();
	return true;
}

bool FJointFileRoots::DeclareRoot(const FJointFileRootDeclaration& Declaration, FString& OutError)
{
	if (!IsValidRootName(Declaration.Name.ToString()))
	{
		OutError = FString::Printf(TEXT("[%s] can't be the name of a root: use letters, digits and _, and not Project."), *Declaration.Name.ToString());
		return false;
	}

	UJointFileRootSettings* Settings = GetMutableDefault<UJointFileRootSettings>();
	FJointFileRootDeclaration* Existing = Settings->Roots.FindByPredicate([&Declaration](const FJointFileRootDeclaration& Root)
	{
		return Root.Name.ToString().Equals(Declaration.Name.ToString(), ESearchCase::IgnoreCase);
	});

	if (Existing) *Existing = Declaration;
	else Settings->Roots.Add(Declaration);

	Settings->TryUpdateDefaultConfigFile();
	OnRootsChanged().Broadcast();
	return true;
}

bool FJointFileRoots::RemoveRoot(const FString& Name, FString& OutError)
{
	if (!IsValidRootName(Name))
	{
		OutError = FString::Printf(TEXT("[%s] is not a root that can be removed: the built-in roots (Project, Plugin:<Name>) always exist."), *Name);
		return false;
	}

	UJointFileRootSettings* Settings = GetMutableDefault<UJointFileRootSettings>();
	UJointFileRootUserSettings* UserSettings = GetMutableDefault<UJointFileRootUserSettings>();

	//Only the root's own name removes it: an alias names the root it redirects to.
	TArray<FString> Names{Name};
	const int32 Index = Settings->Roots.IndexOfByPredicate([&Name](const FJointFileRootDeclaration& Root) { return Root.Name.ToString().Equals(Name, ESearchCase::IgnoreCase); });
	if (Index != INDEX_NONE)
	{
		for (const FName& Alias : Settings->Roots[Index].Aliases)
		{
			if (!Alias.IsNone()) Names.Add(Alias.ToString());
		}
	}

	bool bUserChanged = false;
	for (auto It = UserSettings->Folders.CreateIterator(); It; ++It)
	{
		if (Names.ContainsByPredicate([&It](const FString& Each) { return Each.Equals(It.Key().ToString(), ESearchCase::IgnoreCase); }))
		{
			It.RemoveCurrent();
			bUserChanged = true;
		}
	}

	if (Index == INDEX_NONE && !bUserChanged)
	{
		OutError = FString::Printf(TEXT("No file root named {%s} is declared in the project settings or given a folder in the editor preferences."), *Name);
		return false;
	}

	if (Index != INDEX_NONE)
	{
		Settings->Roots.RemoveAt(Index);
		Settings->TryUpdateDefaultConfigFile();
	}

	if (bUserChanged) UserSettings->SaveConfig();

	OnRootsChanged().Broadcast();
	return true;
}

bool FJointFileRoots::AddAlias(const FString& Root, const FString& Alias, FString& OutError)
{
	if (!IsValidRootName(Alias))
	{
		OutError = FString::Printf(TEXT("[%s] can't be the name of a root: use letters, digits and _, and not Project."), *Alias);
		return false;
	}

	UJointFileRootSettings* Settings = GetMutableDefault<UJointFileRootSettings>();
	FJointFileRootDeclaration* Target = Settings->Roots.FindByPredicate([&Root](const FJointFileRootDeclaration& Each) { return Each.Name.ToString().Equals(Root, ESearchCase::IgnoreCase); });
	if (!Target)
	{
		OutError = FString::Printf(TEXT("No file root named {%s} is declared in the project settings."), *Root);
		return false;
	}

	if (const FJointFileRootDeclaration* Existing = JointFileRootsHelpers::FindDeclaration(Alias))
	{
		if (Existing == Target) return true;

		OutError = FString::Printf(TEXT("{%s} already names the declared root {%s}."), *Alias, *Existing->Name.ToString());
		return false;
	}

	Target->Aliases.Add(FName(*Alias));
	Settings->TryUpdateDefaultConfigFile();
	OnRootsChanged().Broadcast();
	return true;
}

FString FJointFileRoots::SuggestRootName(const FString& Folder)
{
	FString Name = FPaths::GetCleanFilename(JointFileRootsHelpers::Normalize(Folder));
	for (TCHAR& Char : Name)
	{
		if (!FChar::IsAlnum(Char) && Char != TEXT('_')) Char = TEXT('_');
	}

	while (Name.Contains(TEXT("__"))) Name.ReplaceInline(TEXT("__"), TEXT("_"));
	Name.TrimCharInline(TEXT('_'), nullptr);
	if (Name.IsEmpty() || Name.Equals(ProjectRoot, ESearchCase::IgnoreCase)) Name = TEXT("Files");
	return Name;
}

FString FJointFileRoots::MakeProjectRelativeFolder(const FString& Folder)
{
	const FString FullFolder = JointFileRootsHelpers::Normalize(Folder);
	const FString ProjectDirectory = JointFileRootsHelpers::GetProjectDirectory();

	//Another drive can't be relative.
	if (FullFolder.Len() < 2 || ProjectDirectory.Len() < 2 || FullFolder.Left(2).Equals(ProjectDirectory.Left(2), ESearchCase::IgnoreCase) == false) return FString();

	FString Relative = FullFolder;
	if (!FPaths::MakePathRelativeTo(Relative, *(ProjectDirectory + TEXT("/")))) return FString();
	return Relative;
}

FSimpleMulticastDelegate& FJointFileRoots::OnRootsChanged()
{
	static FSimpleMulticastDelegate Delegate;
	return Delegate;
}

void UJointFileRootSettings::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	FJointFileRoots::OnRootsChanged().Broadcast();
}

void UJointFileRootUserSettings::PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent)
{
	Super::PostEditChangeProperty(PropertyChangedEvent);
	FJointFileRoots::OnRootsChanged().Broadcast();
}
