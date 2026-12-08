//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Engine/DeveloperSettings.h"
#include "Engine/EngineTypes.h"
#include "JointFileRootSettings.generated.h"

/**
 * A named folder that file links can point into: {Name}/path/to/file.
 * The project declares the root; each machine says where its folder is (UJointFileRootUserSettings), or uses the default folder.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointFileRootDeclaration
{
	GENERATED_BODY()

public:

	/** The name links use: {Name}/... Letters, digits and _. "Project" and "Plugin:" are reserved. */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Root")
	FName Name;

	/** What the folder is and how to get it. Shown to the people whose machine has no folder for the root. */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Root", meta = (MultiLine = true))
	FText Description;

	/**
	 * The folder used when this machine doesn't set one: relative to the project directory (ex, ../Dialogue) or absolute.
	 * Empty: every machine sets its own folder.
	 */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Root")
	FString DefaultFolder;

	/** Earlier names of the root. Links that use them still resolve to this root. */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Root")
	TArray<FName> Aliases;

	/** Links under this root are read only: their files are never written from the Joint managers. */
	UPROPERTY(Config, EditAnywhere, BlueprintReadOnly, Category = "Root")
	bool bReadOnly = false;
};

/**
 * The file roots of the project, shared with everyone who works on it (Config/DefaultJointEditorSettings.ini).
 */
UCLASS(config = JointEditorSettings, defaultconfig, meta = (DisplayName = "Joint File Roots"))
class JOINTEDITOR_API UJointFileRootSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:

	/**
	 * Folders outside the project that Joint managers can be linked to. A link stores the root's name and the path under it, never the folder,
	 * so it works on every machine. Files inside the project and inside plugins need no root.
	 */
	UPROPERTY(Config, EditAnywhere, Category = "File Roots")
	TArray<FJointFileRootDeclaration> Roots;

public:

	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;

	virtual FName GetCategoryName() const override final { return TEXT("Joint"); }
	virtual FText GetSectionText() const override final { return NSLOCTEXT("JointFileRootSettings", "Section", "Joint File Roots"); }
	virtual FText GetSectionDescription() const override final
	{
		return NSLOCTEXT("JointFileRootSettings", "Description", "Folders outside the project that Joint managers can be linked to. Each machine sets where they are in Editor Preferences > Joint File Roots.");
	}
};

/**
 * Where the file roots are on this machine. Not shared (Saved/Config/<Platform>/EditorPerProjectUserSettings.ini).
 */
UCLASS(config = EditorPerProjectUserSettings, meta = (DisplayName = "Joint File Roots"))
class JOINTEDITOR_API UJointFileRootUserSettings : public UDeveloperSettings
{
	GENERATED_BODY()

public:

	/** Root name -> its folder on this machine. Overrides the root's default folder. */
	UPROPERTY(Config, EditAnywhere, Category = "File Roots")
	TMap<FName, FDirectoryPath> Folders;

	/** Tell when the editor starts and a root that links use has no folder on this machine. */
	UPROPERTY(Config, EditAnywhere, Category = "File Roots")
	bool bNotifyMissingRoots = true;

public:

	virtual void PostEditChangeProperty(FPropertyChangedEvent& PropertyChangedEvent) override;

	virtual FName GetContainerName() const override final { return TEXT("Editor"); }
	virtual FName GetCategoryName() const override final { return TEXT("Joint"); }
	virtual FText GetSectionText() const override final { return NSLOCTEXT("JointFileRootSettings", "UserSection", "Joint File Roots"); }
	virtual FText GetSectionDescription() const override final
	{
		return NSLOCTEXT("JointFileRootSettings", "UserDescription", "Where the Joint file roots of the project are on this machine.");
	}
};
