//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "UObject/SoftObjectPtr.h"
#include "Editor/FileLink/JointFileRoots.h"
#include "JointScriptingTypes.generated.h"

class UEdGraphNode;
class UJointFileFormat;
class UJointManager;

/**
 * Severity of a message reported by the Joint scripting operations.
 */
UENUM(BlueprintType)
enum class EJointScriptMessageSeverity : uint8
{
	Info,
	Warning,
	Error
};

/**
 * Why an operation failed. Scripts compare against these instead of parsing the message text.
 * The commandlet's exit code comes from it: 1 for InvalidInput, Drift, FormatChanged and Conflict; 2 for ApplyFailed, CompileFailed and SaveFailed; 3 for Environment and RootMissing.
 */
UENUM(BlueprintType)
enum class EJointScriptErrorCode : uint8
{
	None,
	/** The input can't be used: a bad argument or path, a document with errors, a document of another asset, an unsupported change. */
	InvalidInput,
	/** The Joint manager and its file differ where they must match. */
	Drift,
	/** The linked file's format version is not compatible with the version recorded on the link. */
	FormatChanged,
	/** Applying the checked document failed; nothing was changed. */
	ApplyFailed,
	/** The changed Joint manager didn't compile; nothing was changed. */
	CompileFailed,
	SaveFailed,
	/** A file has changes the Joint manager doesn't have, so it was not overwritten. */
	Conflict,
	/** Something outside the input is missing or failed: a file that can't be read or written, the format class of a link, a tool. */
	Environment,
	/** The file is under a file root that has no folder on this machine, or that is not declared (FJointFileRoots). Nothing was read or written. */
	RootMissing
};

/**
 * The state of a Joint manager against a file, reported by Status.
 */
UENUM(BlueprintType)
enum class EJointLinkState : uint8
{
	/** Not checked: the operation is not Status. */
	None,
	InSync,
	Drift,
	MissingFile,
	/** The document names a Joint manager that doesn't exist. */
	MissingAsset,
	FormatChanged,
	Error
};

/**
 * A single message reported by the Joint scripting operations. (ex, a compile message of a node)
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointScriptMessage
{
	GENERATED_BODY()

public:

	FJointScriptMessage() = default;

	FJointScriptMessage(const EJointScriptMessageSeverity InSeverity, const FString& InMessage, const FGuid& InNodeGuid = FGuid())
		: Severity(InSeverity)
		, Message(InMessage)
		, NodeGuid(InNodeGuid)
	{
	}

public:

	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	EJointScriptMessageSeverity Severity = EJointScriptMessageSeverity::Info;

	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	FString Message;

	/** Guid of the node instance this message is about. Invalid if the message is not about a specific node. */
	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	FGuid NodeGuid;

	/** The source file of the message, when a format reports a position. */
	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	FString File;

	/** 1-based. 0 when unknown. */
	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	int32 Line = 0;

	/** 1-based. 0 when unknown. */
	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	int32 Column = 0;
};

/**
 * The result of every Joint scripting operation. Scripts (Python, commandlets) can't see the editor notifications, so every operation reports through this.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointScriptResult
{
	GENERATED_BODY()

public:

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	bool bSucceeded = false;

	/** One line summary. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString Message;

	/** Why it failed. None when it succeeded. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	EJointScriptErrorCode ErrorCode = EJointScriptErrorCode::None;

	/** Detailed messages (ex, document errors with their positions, compile messages with their nodes). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	TArray<FJointScriptMessage> Messages;

	/** JSON of the planned operations ({"asset", "operations"}): Apply, ApplyText and Status. Empty otherwise. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString Plan;

	/** Status: the state of the Joint manager against the file. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	EJointLinkState State = EJointLinkState::None;

	/** The Joint manager the operation worked on (ex, the one Apply created). Null for a dry run on a Joint manager that doesn't exist. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	TObjectPtr<UJointManager> Manager = nullptr;

	/** Apply created the Joint manager (bCreateMissing). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	bool bCreated = false;

	/** The file the operation read or wrote, absolute. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString File;

	/** Other files the format read to make the document (ex, imports), absolute: Apply, Validate and Status of a file. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	TArray<FString> Dependencies;

public:

	static FJointScriptResult Success(const FString& InMessage = FString());

	static FJointScriptResult Failure(EJointScriptErrorCode InErrorCode, const FString& InMessage);

	int32 CountMessages(EJointScriptMessageSeverity Severity) const;

	/** The number of planned operations in Plan. */
	int32 CountOperations() const;
};

/**
 * Options of Apply and ApplyText.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointApplyOptions
{
	GENERATED_BODY()

public:

	/** Check, plan and compile, then restore: the asset, the files and the editor's undo history stay as they were. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bDryRun = false;

	/** Save the Joint manager after the apply. Without it the Joint manager stays unsaved (one undo step). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bSave = false;

	/** Create the Joint manager the document names when it doesn't exist. A dry run uses a transient Joint manager instead. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bCreateMissing = false;

	/** Apply a document whose "asset" names another Joint manager (ex, to make a copy of a graph). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bAllowAssetMismatch = false;

	/** Read the linked file with the current version of its format even when it isn't compatible with the version recorded on the link, and record the new version. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bAcceptFormatChange = false;

	/** After a saved apply of a file, write the canonical document back with the guids and text keys the apply decided, when the file can be written. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bWriteBack = true;

	/**
	 * Apply: the format of a file that is not linked to the Joint manager. Empty: joint-text for a .json file, else the only format whose extensions match the file.
	 * A linked file is always read by the format of its link.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	TSoftClassPtr<UJointFileFormat> Format;
};

/**
 * Options of Export and ExportText.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointExportOptions
{
	GENERATED_BODY()

public:

	/** Build the document and check that the file can be written, without writing it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bDryRun = false;

	/** Write the graph positions and sizes of the nodes. Without them, an apply aligns the nodes automatically. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bIncludeLayout = true;

	/**
	 * The format of a file that is not linked to the Joint manager. Empty: joint-text for a .json file, else the only format whose extensions match the file.
	 * A linked file is always written by the format of its link.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	TSoftClassPtr<UJointFileFormat> Format;

	/**
	 * Write over a file that has changes the Joint manager doesn't have, or that is not a document of this Joint manager.
	 * A file linked to another Joint manager is never written.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bOverwrite = false;
};

/**
 * Options of Link.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointLinkOptions
{
	GENERATED_BODY()

public:

	/** The format of the file. Empty: the only format whose extensions match the file. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	TSoftClassPtr<UJointFileFormat> Format;

	/** Options of the format: property name -> text as the property imports it. Only the ones that differ from the format's defaults are stored. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	TMap<FName, FString> FormatOptions;

	/** Never write the file from the Joint manager, even when the format can. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bReadOnly = false;
};

/**
 * A saved Joint manager that is linked to a file, from the asset registry.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointLinkedManager
{
	GENERATED_BODY()

public:

	/** Package name, ex) /Game/Narrative/JM_Greeting */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString Asset;

	/** The linked file, absolute. Empty when its root has no folder on this machine (RootState). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString File;

	/** The file as the link stores it: relative to the project, or {Root}/... */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString StoredFile;

	/** The root of the file: Project, Plugin:<Name> or a declared root. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString Root;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	EJointFileRootState RootState = EJointFileRootState::Ok;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	TSoftClassPtr<UJointFileFormat> Format;
};

/**
 * A pin a pin is linked to: the node it belongs to and its name (FJointScriptPin).
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointScriptPinLink
{
	GENERATED_BODY()

public:

	/** The node the linked pin belongs to (a fragment when the pin comes from one). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	TObjectPtr<UEdGraphNode> Node = nullptr;

	/** The name of the linked pin. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString Pin;
};

/**
 * A pin of a node, named as the text format names it.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointScriptPin
{
	GENERATED_BODY()

public:

	/** The pin's name, with "#index" when the name repeats on the node for the direction ("Out", "Option#1"). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString Name;

	/** An output pin; else an input pin. Links go from an output pin to an input pin. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	bool bIsOutput = false;

	/** The pins it is linked to. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	TArray<FJointScriptPinLink> Links;
};

/**
 * A node class that nodes were saved with and that can't be loaded: removed, renamed or moved without a redirect.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointMissingNodeClass
{
	GENERATED_BODY()

public:

	/** The class's name, ex) JN_OldLine, or BP_Line_C for a Blueprint. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString ClassName;

	/** Its package, ex) /Script/MyModule, or /Game/Nodes/BP_Line for a Blueprint. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString PackageName;

	/** The Joint managers with nodes of the class (package names). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	TArray<FString> Managers;

	/** How many nodes. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	int32 NodeCount = 0;
};
