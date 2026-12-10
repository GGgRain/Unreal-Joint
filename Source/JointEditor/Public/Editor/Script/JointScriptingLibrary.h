//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Editor/Script/JointFileFormat.h"
#include "Editor/Script/JointScriptingTypes.h"
#include "JointScriptingLibrary.generated.h"

class UEdGraphNode;
class UJointManager;
class UJointNodeBase;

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
 * A file can be given as a path or as a stored path under a file root ({Root}/..., see FJointFileRoots). A file under a root that has no folder
 * on this machine fails with RootMissing.
 *
 * Use FScopedTransaction to group several calls into a single undo step.
 */
UCLASS(meta = (JointScriptable))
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
	 * Link the Joint manager to a file inside the project, a plugin or a file root. The link stores the file relative to the project, or {Root}/... under the
	 * deepest root that contains it, never a path of this machine. It also stores the exact format and its version: the format given in the options,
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
	 * The link of the Joint manager: the file (relative to the project, or {Root}/...), its format and the format's version. Empty when it is not linked.
	 */
	UFUNCTION(BlueprintPure, Category = "Joint Scripting|Link")
	static FJointFileLink GetLink(const UJointManager* Manager);

	/**
	 * The record of a node: its id in the document it was applied from, the file, format and version that wrote it, its meta,
	 * and where it is written in that file now (read from the file when it changed since it was last read; positions are never stored).
	 * bHasRecord is false for a node made in the editor.
	 * @param NodeGuid The guid of the node instance (as in FJointScriptMessage::NodeGuid), or of its editor node.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Link")
	static FJointNodeRecordInfo GetNodeRecord(const UJointManager* Manager, const FGuid& NodeGuid);

	/**
	 * The saved Joint managers linked to the file, or every linked one when File is empty, from the asset registry (without loading them).
	 */
		UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Link")
		static TArray<FJointLinkedManager> FindLinkedManagers(const FString& File);

	public:

		//Pins and links of the nodes of a graph. The pins are named as the text format names them.

		/**
		 * The pins of a node, with the pins they are linked to. A fragment's pins are its own (the graph shows them on its top level node), and a
		 * top level node's pins don't include its fragments' pins.
		 */
		UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Graph")
		static TArray<FJointScriptPin> GetNodePins(UEdGraphNode* Node);

		/**
		 * Link an output pin of a node to an input pin of another node of the same graph. The graph's rules decide, as in the graph editor
		 * (ex, an input pin that takes one link loses its other link). Already linked is a success.
		 * @param FromPin, ToPin Pin names as GetNodePins gives them ("Out", "Option#1"). A pin of a fragment is linked with the fragment as the node.
		 */
		UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Graph")
		static FJointScriptResult LinkNodes(UEdGraphNode* From, const FString& FromPin, UEdGraphNode* To, const FString& ToPin);

		/** Break the link from an output pin to an input pin. Not linked is a success. */
		UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Graph")
		static FJointScriptResult UnlinkNodes(UEdGraphNode* From, const FString& FromPin, UEdGraphNode* To, const FString& ToPin);

	public:

		//Node classes that can't be loaded, and replacing node classes.

		/**
		 * The node classes that nodes were saved with and that can't be loaded: a class removed, renamed or moved without a redirect.
		 * Loads every Joint manager of the project, or only Manager when it is given.
		 */
		UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Node Classes")
		static TArray<FJointMissingNodeClass> GetMissingNodeClasses(UJointManager* Manager = nullptr);

		/**
		 * Redirect a node class to another class for the whole project (Joint editor settings > Joint Class Name Redirects), so nodes saved with it load
		 * with the new class and keep the values of the properties of the same names. For a class that was renamed or moved.
		 * The redirect works for the Joint managers loaded after it: restart the editor, or run the commandlet again, to load the others with it.
		 * @param OldClass The class the nodes were saved with: PackageName.ClassName (/Script/MyModule.JN_OldLine, /Game/Nodes/BP_Line.BP_Line_C), or a class name for every package.
		 */
		UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Node Classes")
		static FJointScriptResult RedirectNodeClass(const FString& OldClass, TSubclassOf<UJointNodeBase> NewClass);

		/**
		 * Give the nodes of a class in a Joint manager another class, now. Each node gets a new node instance of NewClass with the values of the properties
		 * the two classes share, and keeps its guid, its links and its fragments. Nodes whose class can't be loaded are matched by the class name; their values
		 * can't be read, so they get the defaults of NewClass and a new guid (a redirect keeps both: RedirectNodeClass).
		 * The Joint manager is compiled and not saved.
		 * @param OldClass A class path or name (/Script/Joint.JN_Foundation, JN_Foundation), or the name of a class that can't be loaded (GetMissingNodeClasses).
		 */
		UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Node Classes")
		static FJointScriptResult ReplaceNodeClass(UJointManager* Manager, const FString& OldClass, TSubclassOf<UJointNodeBase> NewClass);

public:

	/**
	 * The file roots: the project, the roots declared in the project settings, and the plugin roots that linked Joint managers use.
	 * With the folder of each on this machine and where it comes from.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|File Roots")
	static TArray<FJointFileRootInfo> GetFileRoots();

	/**
	 * Resolve a stored path ({Root}/..., relative to the project, or absolute) on this machine.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|File Roots")
	static FJointResolvedPath ResolveStoredPath(const FString& StoredPath);

	/**
	 * The form a link would store the file in: relative to the project, or {Root}/... under the deepest root that contains it.
	 * @return false when no root contains the file.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|File Roots")
	static bool MakeStoredPath(const FString& File, FString& OutStoredPath, FString& OutRoot);

	/**
	 * Set the folder of a file root on this machine (editor preferences, not shared), or clear it with an empty folder.
	 * Every link under the root follows; no asset changes.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|File Roots")
	static FJointScriptResult SetFileRootFolder(const FString& Root, const FString& Folder);

	/**
	 * Remove a file root declared in the project settings (Config/DefaultJointEditorSettings.ini), and its folder on this machine.
	 * The links under it stay, and can't be resolved until the root is declared again or another root takes its name as an alias.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|File Roots")
	static FJointScriptResult RemoveFileRoot(const FString& Root);

	/**
	 * Redirect a root name to a declared root: links {Alias}/rest resolve under the folder of Root. The name is added to the root's aliases
	 * in the project settings; no Joint manager changes.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|File Roots")
	static FJointScriptResult AddFileRootAlias(const FString& Root, const FString& Alias);

	/**
	 * Declare a file root in the project settings (Config/DefaultJointEditorSettings.ini, a file to commit), or update the declaration of the same name (its aliases stay).
	 * The folder of this machine is set apart, with SetFileRootFolder.
	 * @param DefaultFolder The folder every machine uses unless it sets its own: relative to the project (ex, ../Dialogue) or absolute. Empty: each machine sets it.
	 * @param Description What the folder is and how to get it, for the people who have to set it.
	 * @param bReadOnly Links under the root never write their files.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|File Roots")
	static FJointScriptResult DeclareFileRoot(const FString& Root, const FString& DefaultFolder, const FText& Description, bool bReadOnly = false);

public:

	/**
	 * Write joint-catalog.json (the node classes) and joint-text.schema.json, which scripts use to write and check documents without the engine.
	 * @param Directory Empty: <Project>/JointScripts/_schema
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Catalog")
	static FJointScriptResult WriteCatalog(const FString& Directory);

	/**
	 * The functions that scripts and the JointScript commandlet (-call, -batch) can call by name, as JSON: their library, parameters (name, type, direction, default)
	 * and description. The functions of the classes marked meta=(JointScriptable), except those marked meta=(JointScriptHidden).
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Catalog")
	static FString GetCallableFunctions();

	/**
	 * Call a function of GetCallableFunctions by its name with JSON arguments, as the JointScript commandlet's -call does (FJointScriptCall).
	 * Objects are given by path or as {"manager": path, "node": guid}, and returned as {"$object": path, ...}. Nothing is saved.
	 * @param ArgumentsJson A JSON object of the arguments by parameter name. Empty: no arguments.
	 * @param OutOutputsJson "returnValue" and the output parameters, as a JSON object.
	 * @return The FJointScriptResult the function returned, or a success; a failure when the function or an argument is wrong.
	 */
	UFUNCTION(BlueprintCallable, Category = "Joint Scripting|Catalog", meta = (JointScriptHidden))
	static FJointScriptResult CallFunction(const FString& Function, const FString& ArgumentsJson, FString& OutOutputsJson);

	/**
	 * <Project>/JointScripts: the default documents and the catalog.
	 */
	UFUNCTION(BlueprintPure, Category = "Joint Scripting|Catalog")
	static FString GetScriptsDirectory();
};
