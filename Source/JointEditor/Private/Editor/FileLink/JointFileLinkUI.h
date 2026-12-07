//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Editor/Script/JointScriptingTypes.h"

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
};
