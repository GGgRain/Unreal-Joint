//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "JointFileRoots.generated.h"

struct FJointFileRootDeclaration;

/**
 * Whether a file root can be used on this machine.
 */
UENUM(BlueprintType)
enum class EJointFileRootState : uint8
{
	/** The root has a folder, and the folder exists. */
	Ok,
	/** The root is declared, but this machine has no folder for it. */
	Missing,
	/** The root has a folder, but the folder doesn't exist. */
	FolderMissing,
	/** No root of this name is declared, and no folder is given for it. */
	Unknown
};

/**
 * A file root and where it is on this machine.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointFileRootInfo
{
	GENERATED_BODY()

public:

	/** Project, Plugin:<Name>, or a root declared in the project settings. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint File Roots")
	FString Name;

	/** The folder on this machine, absolute. Empty when it is not set. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint File Roots")
	FString Folder;

	/** Where the folder comes from: built-in, command line, environment, editor preferences or project default. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint File Roots")
	FString FolderSource;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint File Roots")
	FText Description;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint File Roots")
	TArray<FString> Aliases;

	/** Links under the root are read only. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint File Roots")
	bool bReadOnly = false;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint File Roots")
	EJointFileRootState State = EJointFileRootState::Unknown;
};

/**
 * A stored path resolved on this machine.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointResolvedPath
{
	GENERATED_BODY()

public:

	/** The file, absolute and normalized. Empty when the root can't be used (State is Missing or Unknown). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint File Roots")
	FString File;

	/** The root of the path: Project for a path relative to the project, empty for an absolute path. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint File Roots")
	FString Root;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint File Roots")
	EJointFileRootState State = EJointFileRootState::Ok;

	/** Where the root's folder comes from (FJointFileRootInfo::FolderSource). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint File Roots")
	FString FolderSource;

	bool IsResolved() const { return !File.IsEmpty(); }
};

/**
 * Named roots for the files of links (Docs/JointFileRootsPlan.md).
 *
 * A stored path (FJointFileLink::File, FJointNodeSource::File) is one of:
 * - a path relative to the project directory: Scripts/JM_Intro.joint.json (the form of Joint 2.14.0, kept for every file inside the project);
 * - {Plugin:<Name>}/path: under the base directory of an enabled plugin;
 * - {<Root>}/path: under a root declared in the project settings (UJointFileRootSettings);
 * - an absolute path, read as it is (never written by Joint).
 *
 * The folder of a declared root comes from, in this order: the command line (-JointRoot=<Name>=<Folder>, repeatable),
 * the environment (JOINT_ROOT_<NAME>), this machine's editor preferences (UJointFileRootUserSettings), the root's default folder.
 */
struct JOINTEDITOR_API FJointFileRoots
{
	/** The name of the built-in root of the project directory. */
	static const FString ProjectRoot;

	/** The prefix of the built-in roots of plugins: Plugin:<Name>. */
	static const FString PluginPrefix;

	/** Whether the path starts with a root: {Name}/... */
	static bool HasRoot(const FString& StoredPath);

	/**
	 * Split {Name}/rest into Name and rest.
	 * @return false when the path doesn't start with a root.
	 */
	static bool SplitStoredPath(const FString& StoredPath, FString& OutRoot, FString& OutRest);

	/** Resolve a stored path, or a path given by a user or a script (a stored path, a path relative to the project, or an absolute path). */
	static FJointResolvedPath Resolve(const FString& StoredPath);

	/** The file of a stored path or of a path given by a user or a script, absolute. Empty when its root can't be used. */
	static FString ToFile(const FString& Path);

	/**
	 * The stored form of a file: relative to the project when it is inside the project and inside no deeper root, else {Root}/... under the deepest root that contains it.
	 * @param OutRoot The root chosen: Project, Plugin:<Name> or a declared root.
	 * @return false when no root contains the file.
	 */
	static bool MakeStoredPath(const FString& File, FString& OutStoredPath, FString& OutRoot);

	/** The stored form of a file (MakeStoredPath), or the file itself, absolute, when no root contains it. */
	static FString MakeStoredPathOrAbsolute(const FString& File);

	/** The project, the declared roots and the plugins that are used in the stored paths given (Plugin roots are many: only those are listed). */
	static TArray<FJointFileRootInfo> GetRoots(const TArray<FString>& UsedStoredPaths = TArray<FString>());

	/** A root by its name or one of its aliases. State is Unknown when there is no such root. */
	static FJointFileRootInfo GetRoot(const FString& Name);

	/** Whether the stored path is under a root declared read only. */
	static bool IsReadOnlyRoot(const FString& StoredPath);

	/** Why the path can't be resolved, and how to fix it. Empty when it can. */
	static FString DescribeUnresolved(const FString& StoredPath);

	/**
	 * Set the folder of a root on this machine (editor preferences), or clear it with an empty folder.
	 * @return false with OutError when the name is not a valid root name or is a built-in root.
	 */
	static bool SetFolder(const FString& Name, const FString& Folder, FString& OutError);

	/** Whether the name can be used for a declared root. */
	static bool IsValidRootName(const FString& Name);

	/**
	 * Declare a root in the project settings (Config/DefaultJointEditorSettings.ini, a file to commit), or update the declaration of the same name.
	 * @return false with OutError when the name is not valid.
	 */
	static bool DeclareRoot(const FJointFileRootDeclaration& Declaration, FString& OutError);

	/**
	 * Remove a root declared in the project settings, and its folder on this machine (editor preferences, by its name and its aliases).
	 * The links under it stay as they are, and can't be resolved until a root of that name is declared again or another root takes it as an alias.
	 * @return false with OutError for a built-in root, or a name that is neither declared nor given a folder in the editor preferences.
	 */
	static bool RemoveRoot(const FString& Name, FString& OutError);

	/**
	 * Redirect a root name to a declared root: the name becomes an alias of the root, so links {Alias}/rest resolve under the root's folder. No asset changes.
	 * @return false with OutError when the root is not declared, the alias is not a valid name, or the alias already names a declared root.
	 */
	static bool AddAlias(const FString& Root, const FString& Alias, FString& OutError);

	/** A root name made from a folder's name: letters, digits and _ (ex, "D:/Shared/Dialogue Lines" -> "Dialogue_Lines"). */
	static FString SuggestRootName(const FString& Folder);

	/** The folder relative to the project when it is on the same drive (ex, ../Dialogue), for a default folder that works in every checkout of the same layout. Empty otherwise. */
	static FString MakeProjectRelativeFolder(const FString& Folder);

	/** The roots or their folders changed (a declaration, a folder of this machine): links resolve differently now. */
	static FSimpleMulticastDelegate& OnRootsChanged();
};
