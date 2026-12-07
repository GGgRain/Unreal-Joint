//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Textures/SlateIcon.h"
#include "Editor/Script/JointFileFormat.h"

class UJointManager;

/**
 * Where an action of the file link UI is shown. An action can be shown in several places.
 */
enum class EJointFileLinkActionPlace : uint8
{
	None = 0,

	/** The actions bar of the File Links tab (Joint Management), in the group of the action's owner. The context has PackagePath "/Game". */
	FileLinksTab = 1 << 0,

	/** The "Joint Files" section of the Content Browser folder menu. The context has the PackagePath of the folder. */
	ContentBrowserFolder = 1 << 1,

	/**
	 * Each linked Joint manager: the buttons of its row in the File Links tab, and the "Joint File Link" section of its asset menu.
	 * The context has the Joint manager (loaded) and its link.
	 */
	LinkedManager = 1 << 2,
};

ENUM_CLASS_FLAGS(EJointFileLinkActionPlace)

/**
 * What an action works on, by the place it was started from.
 */
struct JOINTEDITOR_API FJointFileLinkActionContext
{
	/** FileLinksTab, ContentBrowserFolder: the content folder, ex) /Game/Narrative. */
	FString PackagePath;

	/** LinkedManager: the Joint manager and its link. */
	UJointManager* Manager = nullptr;
	FJointFileLink Link;
};

/**
 * An action that a plugin adds to the file link UI of Joint (ex, JointDSL: "New Joint DSL File..."). Joint shows it in its places
 * with its own buttons and menus, grouped by owner, so the plugins don't build UI for each place.
 */
struct JOINTEDITOR_API FJointFileLinkAction
{
	/** Unique within its owner. */
	FName Name;

	/** The plugin that registered the action: its group in the File Links tab, and what UnregisterOwner removes. ex) "JointDSL". */
	FName Owner;

	FText Label;
	FText ToolTip;
	FSlateIcon Icon;

	EJointFileLinkActionPlace Places = EJointFileLinkActionPlace::None;

	/** LinkedManager: only links of this format class or of a child class. Empty: every link. */
	TSoftClassPtr<UJointFileFormat> Format;

	TFunction<void(const FJointFileLinkActionContext&)> Execute;

	/** Optional: when it returns false, the action is shown disabled. */
	TFunction<bool(const FJointFileLinkActionContext&)> CanExecute;
};

/**
 * The extension point of the file link UI: the actions that plugins (and Joint itself) add to the File Links tab, the Content Browser
 * folder menu and the linked Joint managers. Register in StartupModule, UnregisterOwner in ShutdownModule. The UI follows the changes.
 */
class JOINTEDITOR_API FJointFileLinkActions
{
public:

	/** The owner of the actions of Joint itself. */
	static const FName JointOwner;

	/** Add an action, or replace the one with the same owner and name. */
	static void Register(const FJointFileLinkAction& Action);

	/** Remove every action of the owner. */
	static void UnregisterOwner(FName Owner);

	/** The actions shown in a place, Joint's first, then by owner in registration order. LinkedManager filters by the format of the context's link. */
	static TArray<FJointFileLinkAction> GetActions(EJointFileLinkActionPlace Place, const FJointFileLinkActionContext& Context = FJointFileLinkActionContext());

	/** Whether the action can run now (CanExecute, when it has one). */
	static bool CanExecute(const FJointFileLinkAction& Action, const FJointFileLinkActionContext& Context);

	/** Run the action (nothing when it can't run). */
	static void Execute(const FJointFileLinkAction& Action, const FJointFileLinkActionContext& Context);

	/** Broadcast after Register and UnregisterOwner. */
	static FSimpleMulticastDelegate& OnActionsChanged();
};
