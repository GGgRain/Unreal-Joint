//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Editor/Script/JointFileFormat.h"
#include "Editor/Script/JointScriptingTypes.h"
#include "JointScriptingLibrary.generated.h"

class UJointManager;

/**
 * The Joint scripting operations: Joint managers, joint-text documents, files and their links.
 * Python (joint_scripting) and the JointScript commandlet call the same operations and return the same FJointScriptResult.
 *
 * Every operation checks its whole input before it changes anything, and a failed operation changes nothing.
 * A changed Joint manager is compiled; a compile error fails the operation and reverts it.
 * A linked file is always read and written by the format recorded on its link.
 *
 * Which file: Export, Apply and Status use the given file; without one, the linked file; without a link, the default document
 * <Project>/JointScripts/<package path>.joint.json (joint-text).
 *
 * Use FScopedTransaction to group several calls into a single undo step.
 */
UCLASS()
class JOINTEDITOR_API UJointScriptingLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:

	/**
	 * Create a Joint manager asset with an empty root graph, as the content browser does. It is not saved - call Save.
	 * @param PackagePath ex) /Game/Narrative/JM_Greeting
	 * @param OutResult Fails when the path is invalid or an asset exists there.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Asset")
	static UJointManager* CreateManager(const FString& PackagePath, FJointScriptResult& OutResult);

	/**
	 * Compile every graph of the Joint manager and collect the compile messages of every node, with or without an open Joint editor.
	 * @return Fails (CompileFailed) when a node reports an error.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Asset")
	static FJointScriptResult Compile(UJointManager* Manager);

	/**
	 * Compile and save the Joint manager. A Joint manager with compile errors is not saved.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Asset")
	static FJointScriptResult Save(UJointManager* Manager);

public:

	/**
	 * The Joint manager as a joint-text document, in memory.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Document", meta = (AutoCreateRefTerm = "Options"))
	static FJointScriptResult ExportText(UJointManager* Manager, const FJointExportOptions& Options, FString& OutText);

	/**
	 * Apply a joint-text document, in memory. Nodes that match it (by guid, then by id) are updated in place; only the differences are applied.
	 * @param Manager The Joint manager to change. Null: the one the document's "asset" names (created with bCreateMissing).
	 * @return The plan is in Plan; the Joint manager in Manager.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Document", meta = (AutoCreateRefTerm = "Options"))
	static FJointScriptResult ApplyText(UJointManager* Manager, const FString& Text, const FJointApplyOptions& Options);

public:

	/**
	 * Write the Joint manager to a file. The linked file is written by its format, and only when the link can be written;
	 * another file by the format of the options, else as a joint-text document (.json), else by the only format whose extensions match it.
	 * Never overwrites silently: a linked file with changes the Joint manager doesn't have, or an existing file that is not a document of this Joint manager,
	 * fails with Conflict unless bOverwrite is set. A file linked to another Joint manager is never written.
	 * The file is not touched when it already holds the same text.
	 * @param File Empty: the linked file, else the default document.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|File", meta = (AutoCreateRefTerm = "Options"))
	static FJointScriptResult Export(UJointManager* Manager, const FString& File, const FJointExportOptions& Options);

	/**
	 * Apply a file. The linked file is read by its format; another file by the only format of its extension (a .json file: joint-text).
	 * @param Manager The Joint manager to change. Null: the Joint manager linked to the file, else the one the document names (created with bCreateMissing).
	 * @param File Empty: the linked file of Manager, else its default document.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|File", meta = (AutoCreateRefTerm = "Options"))
	static FJointScriptResult Apply(UJointManager* Manager, const FString& File, const FJointApplyOptions& Options);

	/**
	 * Check a file against the Joint manager and compile the result, without changing anything: no apply, no save, no write, no sync record.
	 * The file is read, checked and planned, applied and compiled in a transaction that is then reverted; the undo history stays as it was.
	 * A document for a Joint manager that doesn't exist yet is checked on a transient Joint manager.
	 * @param Manager Null: the Joint manager linked to the file, else the one the document names.
	 * @param File Empty: the linked file of Manager, else its default document.
	 * @return The plan is in Plan. Fails like Apply would.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|File")
	static FJointScriptResult Validate(UJointManager* Manager, const FString& File);

	/**
	 * Compare the Joint manager with a file without changing anything: State is InSync, Drift, MissingFile, MissingAsset, FormatChanged or Error.
	 * The comparison succeeds when it could be made, whatever the state.
	 * @param Manager Null: the Joint manager linked to the file, else the one the document names.
	 * @param File Empty: the linked file of Manager, else its default document.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|File")
	static FJointScriptResult Status(UJointManager* Manager, const FString& File);

public:

	/**
	 * Link the Joint manager to a file inside the project. The link stores the exact format and its version: the format given in the options,
	 * else the only format whose extensions match the file (several matches fail and list them). The extension is never used to choose it again.
	 * A missing file is written from the Joint manager when the format can create it. An existing file is neither overwritten nor applied;
	 * a warning tells when it differs from the Joint manager. While the editor is open, a change of the file is applied to the Joint manager,
	 * and saving the Joint manager writes the file when the link can be written. Save the Joint manager to keep the link.
	 * The read only mode and the format options are set from the options every time; options that equal the format's defaults are not stored.
	 * @param File Empty: the default document.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Link", meta = (AutoCreateRefTerm = "Options"))
	static FJointScriptResult Link(UJointManager* Manager, const FString& File, const FJointLinkOptions& Options);

	/**
	 * Remove the link. The file is kept. Save the Joint manager to keep the change.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Link")
	static FJointScriptResult Unlink(UJointManager* Manager);

	/**
	 * Arrange the nodes of every graph of the Joint manager in columns by their links and sizes (FJointGraphArranger::ArrangeNodes).
	 * Without an open graph editor the sizes are estimated, and corrected when a graph editor shows the graph. Not saved.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Layout")
	static FJointScriptResult ArrangeNodes(UJointManager* Manager);

	/**
	 * The link of the Joint manager: the file (relative to the project), its format and the format's version. Empty when it is not linked.
	 */
	UFUNCTION(BlueprintPure, Category = "Joint Scripting|Link")
	static FJointFileLink GetLink(const UJointManager* Manager);

	/**
	 * Where a node came from: the file, format and format version of the apply that created or last changed it, and its position in the file when the format reported it.
	 * Empty (File is empty) for a node made in the editor.
	 * @param NodeGuid The guid of the node instance (as in FJointScriptMessage::NodeGuid), or of its editor node.
	 */
	UFUNCTION(BlueprintPure, Category = "Joint Scripting|Link")
	static FJointNodeSource GetNodeSource(const UJointManager* Manager, const FGuid& NodeGuid);

	/**
	 * The saved Joint managers linked to the file, or every linked one when File is empty, from the asset registry (without loading them).
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Link")
	static TArray<FJointLinkedManager> FindLinkedManagers(const FString& File);

public:

	/**
	 * Write joint-catalog.json (the node classes) and joint-text.schema.json, which scripts use to write and check documents without the engine.
	 * @param Directory Empty: <Project>/JointScripts/_schema
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Catalog")
	static FJointScriptResult WriteCatalog(const FString& Directory);

	/**
	 * <Project>/JointScripts: the default documents and the catalog.
	 */
	UFUNCTION(BlueprintPure, Category = "Joint Scripting|Catalog")
	static FString GetScriptsDirectory();
};
