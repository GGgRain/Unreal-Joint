//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Editor/Script/JointScriptingTypes.h"
#include "JointScriptingLibrary.generated.h"

class UJointManager;

/**
 * Entry points for tools and commandlets that work on Joint managers without opening the Joint editor.
 * Every function reports its outcome with FJointScriptResult instead of editor notifications.
 *
 * Use FScopedTransaction to group several calls into a single undo step.
 */
UCLASS()
class JOINTEDITOR_API UJointScriptingLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:

	/**
	 * Compile all the graphs of the provided Joint manager and collect the compile messages of every node.
	 * Works even when no Joint editor is open for the manager (the editor's compile skips the graphs without a message log).
	 * @param TargetJointManager The Joint manager to compile.
	 * @return Succeeds when no node reported an error. Messages hold every compile message with the node Guid it is about.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting")
	static FJointScriptResult CompileJointManager(UJointManager* TargetJointManager);

	/**
	 * Save the package of the provided Joint manager.
	 * @param TargetJointManager The Joint manager to save.
	 * @param bRequireCompileSuccess If true, compile the manager first and refuse to save when the compilation reports an error.
	 * @return Succeeds when the package has been saved. Contains the compile messages when the manager has been compiled.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting")
	static FJointScriptResult SaveJointManager(UJointManager* TargetJointManager, bool bRequireCompileSuccess = true);

	/**
	 * Create a new Joint manager asset with an empty root graph, the same as the content browser does.
	 * The asset is not saved - call SaveJointManager.
	 * @param PackagePath Package path of the new asset, ex) /Game/Narrative/JM_Greeting
	 * @param OutResult Fails when the path is invalid or an asset already exists there.
	 * @return The created Joint manager. Null on failure.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting")
	static UJointManager* CreateJointManager(const FString& PackagePath, FJointScriptResult& OutResult);

	/**
	 * Create a Joint manager with an empty root graph in the transient package. It is never saved and doesn't appear in the content browser.
	 * Use it to plan or check a document whose asset doesn't exist yet (apply with bAllowAssetMismatch).
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting")
	static UJointManager* CreateTransientJointManager();

public:

	/**
	 * Export the provided Joint manager as a Joint text document (JSON).
	 * @param TargetJointManager The Joint manager to export.
	 * @param Options Export options.
	 * @param OutText The exported text. Empty when the export failed.
	 * @return Succeeds when the document has been built. Messages hold the warnings found while exporting.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Text", meta = (AutoCreateRefTerm = "Options"))
	static FJointScriptResult ExportJointManagerToText(UJointManager* TargetJointManager, const FJointTextExportOptions& Options, FString& OutText);

	/**
	 * Export the provided Joint manager as a Joint text document file.
	 * The file is not touched when its content is already the same.
	 * @param TargetJointManager The Joint manager to export.
	 * @param FilePath Path of the file to write. When empty, GetTextFilePath() is used: the linked document, else the default path.
	 * @param Options Export options.
	 * @return Succeeds when the file holds the exported document. Message tells the written path.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Text", meta = (AutoCreateRefTerm = "Options"))
	static FJointScriptResult ExportJointManagerToFile(UJointManager* TargetJointManager, const FString& FilePath, const FJointTextExportOptions& Options);

	/**
	 * Get the default text file path of the provided Joint manager: <Project>/JointScripts/<package path>.joint.json
	 * ex) /ShooterCore/Narrative/DM_Hit -> <Project>/JointScripts/ShooterCore/Narrative/DM_Hit.joint.json
	 */
	UFUNCTION(BlueprintPure, Category = "Joint Scripting|Text")
	static FString GetDefaultTextFilePath(const UJointManager* TargetJointManager);

	/**
	 * Get the document of the provided Joint manager: the linked document if it is linked, else GetDefaultTextFilePath().
	 */
	UFUNCTION(BlueprintPure, Category = "Joint Scripting|Text")
	static FString GetTextFilePath(const UJointManager* TargetJointManager);

	/**
	 * Get the default text file path of a Joint manager package, even when the asset doesn't exist yet. See GetDefaultTextFilePath.
	 * @param PackagePath Package path of the Joint manager, ex) /Game/Narrative/JM_Greeting
	 */
	UFUNCTION(BlueprintPure, Category = "Joint Scripting|Text")
	static FString GetDefaultTextFilePathForPackage(const FString& PackagePath);

	/**
	 * Get the directory the Joint text documents are stored in: <Project>/JointScripts
	 */
	UFUNCTION(BlueprintPure, Category = "Joint Scripting|Text")
	static FString GetJointScriptsDirectory();

	/**
	 * Export the catalog of the Joint node classes (joint-catalog.json) and the JSON schema of the text format (joint-text.schema.json).
	 * Scripts use them to author and validate text documents without the engine. Export them again when node classes change.
	 * @param OutputDirectory Directory to write the files into. When empty, <Project>/JointScripts/_schema is used.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Text")
	static FJointScriptResult ExportCatalog(const FString& OutputDirectory);

public:

	/**
	 * Apply a Joint text document (JSON) to the provided Joint manager.
	 * Nodes that match the text (by guid, then by id) are updated in place; the others are created or removed. Only the differences are applied.
	 * A standalone apply runs in one undo step and restores the manager through undo on failure.
	 * When the caller opens an enclosing transaction, the caller is responsible for rolling it back on failure.
	 * The manager is not saved - call SaveJointManager.
	 * @param TargetJointManager The Joint manager to change.
	 * @param Text The Joint text document.
	 * @param Options Apply options. Use bDryRun to only get the plan.
	 * @param OutPlan JSON of the planned operations: create, remove, replace, move, reorder, rename, update, link, unlink.
	 * @return Succeeds when the document has been applied (and compiled without errors when bCompile is set).
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Text", meta = (AutoCreateRefTerm = "Options"))
	static FJointScriptResult ApplyTextToJointManager(UJointManager* TargetJointManager, const FString& Text, const FJointTextApplyOptions& Options, FString& OutPlan);

	/**
	 * Apply a Joint text document file to the provided Joint manager. See ApplyTextToJointManager.
	 * @param FilePath Path of the document file. When empty, GetTextFilePath() is used: the linked document, else the default path.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Text", meta = (AutoCreateRefTerm = "Options"))
	static FJointScriptResult ApplyTextFileToJointManager(UJointManager* TargetJointManager, const FString& FilePath, const FJointTextApplyOptions& Options, FString& OutPlan);

public:

	/**
	 * Link the provided Joint manager to a Joint text document (text first). While the editor is open, a change of the document is applied to the manager,
	 * and saving the manager exports it to the document. The link is stored in the asset - save the manager to keep it.
	 * @param FilePath The .joint.json document, inside the project directory. When empty, GetDefaultTextFilePath() is used.
	 * @param bExportIfMissing Export the manager when the document does not exist yet.
	 * @return Succeeds when linked. When the document exists and differs from the manager, a warning tells to apply or export it - linking changes neither.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Text")
	static FJointScriptResult LinkJointManagerToTextFile(UJointManager* TargetJointManager, const FString& FilePath, bool bExportIfMissing = true);

	/**
	 * Make the linked document of the provided Joint manager read only: changes of the document are still applied to the manager, but it is never written.
	 * Saving a manager that differs from it warns instead. Use it for documents that are generated from another source (ex, compiled from a scripting language).
	 * A new link is writable. Linking the same document again keeps the mode. Save the manager to keep the change.
	 * @return Fails when the manager is not linked.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Text")
	static FJointScriptResult SetLinkedTextFileReadOnly(UJointManager* TargetJointManager, bool bReadOnly);

	/**
	 * Whether the provided Joint manager is linked to a read only document.
	 */
	UFUNCTION(BlueprintPure, Category = "Joint Scripting|Text")
	static bool IsLinkedTextFileReadOnly(const UJointManager* TargetJointManager);

	/**
	 * Remove the link of the provided Joint manager. The document is kept. Save the manager to keep the change.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Text")
	static FJointScriptResult UnlinkJointManager(UJointManager* TargetJointManager);

	/**
	 * Get the linked document of the provided Joint manager. Empty when it is not linked.
	 */
	UFUNCTION(BlueprintPure, Category = "Joint Scripting|Text")
	static FString GetLinkedTextFilePath(const UJointManager* TargetJointManager);

	/**
	 * Get the saved Joint managers that are linked, from the asset registry (without loading them): package name -> document path.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Text")
	static TMap<FString, FString> GetLinkedJointManagers();

public:

	/**
	 * Read a joint-text document file.
	 */
	static FJointScriptResult ReadDocumentFile(const FString& FilePath, FString& OutText);
};
