//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "JointScriptingTypes.generated.h"

/**
 * Severity of a message reported by the Joint scripting API.
 */
UENUM(BlueprintType)
enum class EJointScriptMessageSeverity : uint8
{
	Info,
	Warning,
	Error
};

/**
 * A single message reported by the Joint scripting API. (ex, a compile message of a node)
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

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	EJointScriptMessageSeverity Severity = EJointScriptMessageSeverity::Info;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString Message;

	/**
	 * Guid of the node instance this message is about. Invalid if the message is not about a specific node.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FGuid NodeGuid;
};

/**
 * Error codes of FJointScriptResult. Scripts can compare against these names instead of parsing the message text.
 */
namespace JointScriptErrorCodes
{
	JOINTEDITOR_API extern const FName InvalidArgument;
	JOINTEDITOR_API extern const FName MissingGraph;
	JOINTEDITOR_API extern const FName CompileFailed;
	JOINTEDITOR_API extern const FName TransientPackage;
	JOINTEDITOR_API extern const FName SaveFailed;
	JOINTEDITOR_API extern const FName FileWriteFailed;
	JOINTEDITOR_API extern const FName FileReadFailed;
	JOINTEDITOR_API extern const FName InvalidText;
	JOINTEDITOR_API extern const FName AssetMismatch;
	JOINTEDITOR_API extern const FName Unsupported;
	JOINTEDITOR_API extern const FName ApplyFailed;
	JOINTEDITOR_API extern const FName AssetExists;
}

/**
 * Structured result of a Joint scripting API call.
 * Scripts (Python, commandlets) can't see the editor notifications, so every scripting call reports its outcome through this.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointScriptResult
{
	GENERATED_BODY()

public:

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	bool bSucceeded = false;

	/**
	 * Machine readable reason of the failure. None if the call succeeded. See JointScriptErrorCodes.
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FName ErrorCode;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString Message;

	/**
	 * Detailed messages collected during the call. (ex, compile messages)
	 */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	TArray<FJointScriptMessage> Messages;

public:

	static FJointScriptResult Success(const FString& InMessage = FString());

	static FJointScriptResult Failure(const FName& InErrorCode, const FString& InMessage);

	int32 CountMessages(const EJointScriptMessageSeverity Severity) const;
};

/**
 * Options of the Joint text export.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointTextExportOptions
{
	GENERATED_BODY()

public:

	/**
	 * Write the graph positions and sizes of the nodes. Without them, the import aligns the nodes automatically.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bIncludeLayout = true;
};

/**
 * Options of applying a Joint text document to a Joint manager.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointTextApplyOptions
{
	GENERATED_BODY()

public:

	/**
	 * Only plan: report the operations the apply would do, without changing the manager.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bDryRun = false;

	/**
	 * Allow applying a document whose "asset" names another Joint manager (ex, to make a copy of a graph).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bAllowAssetMismatch = false;

	/**
	 * Compile the manager after applying. Compile errors make the result fail and the changes are reverted, unless an enclosing transaction is open: its owner reverts them then.
	 * Turn it off to apply a document that doesn't compile yet.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bCompile = true;
};
