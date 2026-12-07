//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Editor/Script/JointScriptingTypes.h"
#include "UObject/Object.h"
#include "UObject/SoftObjectPtr.h"
#include "JointFileFormat.generated.h"

class UJointFileFormat;

/**
 * What a file format can write.
 */
UENUM(BlueprintType)
enum class EJointFormatWrite : uint8
{
	/** Read only: a link to a file of this format is read only. */
	None,
	/** Can write a new file from a Joint manager (ex, decompile), but never updates a linked file. */
	CreateOnly,
	/** Can update a linked file: the link goes both ways. */
	Full
};

/**
 * A position in a source file.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointSourceLocation
{
	GENERATED_BODY()

public:

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString File;

	/** 1-based. 0 when unknown. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	int32 Line = 0;

	/** 1-based. 0 when unknown. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	int32 Column = 0;
};

/**
 * Result of reading or writing a file through a format.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointFormatResult
{
	GENERATED_BODY()

public:

	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	bool bSucceeded = false;

	/** Why it failed, when it failed. None: InvalidInput for Read (the file can't be read into a document), Environment for Write. Environment: a tool or file outside the input is missing. */
	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	EJointScriptErrorCode ErrorCode = EJointScriptErrorCode::None;

	/** The joint-text document. Read fills it. */
	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	FString Document;

	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	TArray<FJointScriptMessage> Messages;

	/** Other files the document was made from (ex, imports and vocabularies). */
	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	TArray<FString> Dependencies;

	/** Optional: where each node is written in the source, keyed by the node id of the document. */
	UPROPERTY(VisibleAnywhere, BlueprintReadWrite, Category = "Joint Scripting")
	TMap<FString, FJointSourceLocation> SourceMap;
};

/**
 * The link of a Joint manager to a file. Stored on the root graph of the Joint manager (UJointEdGraph::FileLink).
 * The link names the exact format class and the version it was read with: the extension of the file is never used to choose the format again.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointFileLink
{
	GENERATED_BODY()

public:

	/** The file, relative to the project directory. Empty: not linked. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString File;

	/** The format class that reads and writes the file. Always set on a link. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	TSoftClassPtr<UJointFileFormat> Format;

	/** The FormatVersion of the format the file was last read with. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	int32 FormatVersion = 0;

	/** Options of the format that differ from its class defaults: property name -> exported text. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	TMap<FName, FString> FormatOptions;

	/** Never write the file, even when the format can. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	bool bReadOnly = false;

public:

	bool IsLinked() const { return !File.IsEmpty(); }
};

/**
 * Where a node came from: the file, format and format version of the apply that created or last changed it.
 * Stored on the root graph (UJointEdGraph::NodeSources). Nodes made in the editor have none.
 */
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointNodeSource
{
	GENERATED_BODY()

public:

	/** The file, relative to the project directory (absolute when it is outside the project). Empty: the node has no source. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString File;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	TSoftClassPtr<UJointFileFormat> Format;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	int32 FormatVersion = 0;

	/** Where the node is written in the file, when the format reported it (FJointFormatResult::SourceMap). */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FJointSourceLocation Location;

	/** The id of the node in the document. */
	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Joint Scripting")
	FString NodeId;

public:

	bool IsSet() const { return !File.IsEmpty(); }
};

/**
 * A file format: converts a file to a joint-text document, and back when it can write.
 * A format never touches a Joint manager. The Joint scripting operations apply its documents.
 *
 * Options: the EditAnywhere properties of a format class. A link stores the ones that differ from the class defaults (FJointFileLink::FormatOptions),
 * and they are set on a new instance of the format before every Read and Write.
 *
 * A format is its class plus its FormatVersion. Several formats can read the same extension:
 * the extensions only propose candidates when a file is linked, and the link stores the exact class from then on.
 */
UCLASS(Abstract, Blueprintable)
class JOINTEDITOR_API UJointFileFormat : public UObject
{
	GENERATED_BODY()

public:

	/** File extensions this format reads, with the dot (ex, ".jdsl"). Compared with the end of the file name, so multi-part extensions (".joint.json") work. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Format")
	TArray<FString> Extensions;

	/** Raise it whenever the same file can be read into a different document. Changes of Write don't count. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Format", meta = (ClampMin = "1"))
	int32 FormatVersion = 1;

	/** The oldest link version this version reads without review. Raise it with FormatVersion when a change must be reviewed. */
	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Format", meta = (ClampMin = "1"))
	int32 CompatibleSinceVersion = 1;

	UPROPERTY(EditDefaultsOnly, BlueprintReadOnly, Category = "Format")
	EJointFormatWrite WriteSupport = EJointFormatWrite::None;

public:

	/** Convert a file to a joint-text document. */
	UFUNCTION(BlueprintNativeEvent, Category = "Format")
	FJointFormatResult Read(const FString& FilePath);

	/** Write a joint-text document to a file. bNewFile: the file is being created rather than updated. */
	UFUNCTION(BlueprintNativeEvent, Category = "Format")
	FJointFormatResult Write(const FString& Document, const FString& FilePath, bool bNewFile);

	/**
	 * Whether a file whose extension matches is a document of a Joint manager. Searches of folders skip the others (ex, a vocabulary that documents import).
	 * Default: true.
	 */
	UFUNCTION(BlueprintNativeEvent, Category = "Format")
	bool IsDocument(const FString& FilePath) const;

public:

	/** Whether the file name ends with one of the extensions. */
	bool MatchesFile(const FString& FilePath) const;

	/** Whether some format reads the file as a document (MatchesFile and IsDocument). Used to search folders for documents. */
	static bool IsDocumentOfAnyFormat(const FString& FilePath);

	/** Whether a link recorded with this version is read without review. */
	bool IsCompatibleWith(int32 RecordedVersion) const;

	/** Every format class that can be instanced: native and loaded Blueprint ones. */
	static TArray<UClass*> GetFormatClasses();

	/** The format classes whose extensions match the file. */
	static TArray<UClass*> FindFormatsForFile(const FString& FilePath);

	/** Whether the property is an option of the format: editable on instances. */
	static bool IsOption(const FProperty* Property);

	/**
	 * Check options against a format class and keep the ones that differ from its defaults, as exported text.
	 * @return false with OutError when an option is not a property of the format or its value can't be imported.
	 */
	static bool NormalizeOptions(UClass* FormatClass, const TMap<FName, FString>& Options, TMap<FName, FString>& OutOptions, FString& OutError);

	/**
	 * A new instance of the format class with the options set on it. Null with OutError when an option is invalid.
	 */
	static UJointFileFormat* CreateFormat(UClass* FormatClass, const TMap<FName, FString>& Options, FString& OutError);
};

/**
 * The built-in joint-text format (.joint.json). Read returns the file; Write writes the document.
 */
UCLASS()
class JOINTEDITOR_API UJointFileFormat_JointText : public UJointFileFormat
{
	GENERATED_BODY()

public:

	UJointFileFormat_JointText();

	virtual FJointFormatResult Read_Implementation(const FString& FilePath) override;
	virtual FJointFormatResult Write_Implementation(const FString& Document, const FString& FilePath, bool bNewFile) override;
};
