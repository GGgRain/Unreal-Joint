//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Editor/Script/JointScriptingTypes.h"

class SWidget;
class UJointManager;

/**
 * What the file link UI (the File Links tab, the asset menu, the graph editor) shares. Every action calls the Joint scripting operations.
 */
class FJointFileLinkUI
{
public:

	/** The Message Log page of the file operations ("Joint Files"): every failed or warned operation of the sync and the UI, a click on a position opens the file there. */
	static const FName MessageLogName;

	static void RegisterMessageLog();
	static void UnregisterMessageLog();

	/** Register Joint's own file link actions (FJointFileLinkActions) and the "Joint Files" section of the Content Browser folder menu that shows the actions. */
	static void RegisterActions();
	static void UnregisterActions();

	/** Write the result to the Joint Files Message Log page: a line for the result, and one per message with a link to its position. */
	static void LogResult(const FText& Title, const FJointScriptResult& Result);

	/** One message as "file:line:col: severity: text" (the file name only), or "severity: text" without a position. */
	static FString FormatMessage(const FJointScriptMessage& Message);

	/** Open a file in the source code editor of the project, at the line when it is given, else with the application of its type. */
	static void OpenFile(const FString& File, int32 Line = 0, int32 Column = 0);

	/** Open the linked file of the Joint manager. */
	static void OpenLinkedFile(const UJointManager* Manager);

	/**
	 * Apply the linked file of the Joint manager after a dry run: an empty plan only reports that it is up to date,
	 * a plan with operations is shown and applied when the user agrees. The Joint manager is not saved (one undo step).
	 */
	static void ApplyWithPreview(UJointManager* Manager);

	/** Export the Joint manager to its linked file; a conflict asks whether to overwrite. */
	static void ExportLinkedFile(UJointManager* Manager);

	/** Unlink the Joint manager after asking, and save it. */
	static void Unlink(UJointManager* Manager);

	/** A notification of the result: its message, and the first messages of the details. A failure or a warning is also logged (LogResult). */
	static void Notify(const FText& Title, const FJointScriptResult& Result);

	/** The message and the detailed messages (with their positions), one per line. */
	static FString Describe(const FJointScriptResult& Result, int32 MaxMessages = 20);

	/** The operations of a plan, one per line ("create node_a"), at most MaxLines. */
	static FString DescribePlan(const FString& Plan, int32 MaxLines = 20);

	/** The display name of a format class. */
	static FText GetFormatName(const UClass* FormatClass);

	/** A file dialog filter of the extensions of every format: "Joint files|*.jdsl;*.joint.json|All files|*.*". */
	static FString GetFileFilter(bool bWritableOnly);

public:

	//File roots (Docs/JointFileRootsPlan.md, section 5). Implemented in JointFileRootUI.cpp.

	/** "Root missing", "Unknown root", "Root folder missing", or empty for a root that can be used. */
	static FText GetRootStateText(EJointFileRootState State);

	/**
	 * Fix a root that can't be used: Set Folder... for a declared root, Declare Root... for an unknown one. A plugin root can't be fixed here: it tells why.
	 * @return Whether anything changed.
	 */
	static bool FixRoot(const FString& Root);

	/**
	 * Pick the folder of a root on this machine. The folder is checked against the files that links use under the root: when it holds none of them,
	 * the editor says so and proposes a folder next to it that holds them, if there is one.
	 * @return Whether the folder was set.
	 */
	static bool SetRootFolder(const FString& Root, const TSharedPtr<SWidget>& ParentWidget = nullptr);

	/** Declare a root of the project for a folder: the name, a default folder relative to the project when it can be, and this machine's folder. */
	static bool DeclareRoot(const FString& Name, const FString& Folder, bool bAskDefaultFolder = true);

	/**
	 * Remove a declared root after asking: its declaration (project settings) and its folder on this machine. The links under it stay, and show as missing roots.
	 * @return Whether it was removed.
	 */
	static bool RemoveRoot(const FString& Root);

	/**
	 * Redirect a root name that links use to a declared root, after asking: the name becomes an alias of the root (project settings), and the links resolve under its folder.
	 * Tells how many of the linked files are there. No Joint manager changes.
	 * @return Whether it was redirected.
	 */
	static bool RedirectRoot(const FString& From, const FString& To);

	/** One notification for the roots that links use and that can't be used on this machine, with their Joint manager counts. Nothing when every root can be used. */
	static void NotifyMissingRoots();

	/** Open the File Roots tab of the Joint Management window: every root, its folder on this machine, where the folder comes from, its links and its state. */
	static void OpenRootsPanel();

	/** Open the File Links tab of the Joint Management window. */
	static void OpenFileLinksTab();

	/** The stored paths of the links under a root (by its name or an alias), from the asset registry. */
	static TArray<FString> GetLinkedPathsUnder(const FString& Root);
};
