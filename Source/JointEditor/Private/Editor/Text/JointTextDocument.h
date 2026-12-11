//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"

/**
 * In-memory model of a Joint text document.
 * The reader, writer and applier share this model.
 * Property values are kept as JSON values because they are produced by FJointPropertyCodec, which is the only place that knows how a property is encoded.
 */
namespace JointTextFormat
{
	constexpr const TCHAR* FormatName = TEXT("joint-text");
	constexpr int32 Version = 1;

	constexpr const TCHAR* RootGraphId = TEXT("root");

	/**
	 * Serialize a JSON object into the canonical text: stable key order (insertion order), LF line endings and a trailing new line.
	 * The same object always produces the same text, so the exported files diff and merge cleanly.
	 */
	FString SerializeCanonical(const TSharedRef<FJsonObject>& Object);
}

/** What a node entry on the graph represents. */
namespace JointTextNodeKind
{
	constexpr const TCHAR* Node = TEXT("node");			// Node with a runtime node instance (base node or fragment).
	constexpr const TCHAR* Manager = TEXT("manager");		// Entry node of the root graph. Its fragments are the manager fragments.
	constexpr const TCHAR* Connector = TEXT("connector");
	constexpr const TCHAR* Reroute = TEXT("reroute");
	constexpr const TCHAR* Composite = TEXT("composite");	// Node that owns a sub graph.
	constexpr const TCHAR* Tunnel = TEXT("tunnel");		// Input / output node of a sub graph.
	constexpr const TCHAR* Comment = TEXT("comment");
	constexpr const TCHAR* Unknown = TEXT("unknown");		// Editor node type the text format doesn't know. Kept for reporting.
}

/** Which side of its sub graph a tunnel node is. */
namespace JointTextTunnel
{
	constexpr const TCHAR* Entry = TEXT("entry");	// Its outputs are the inputs of the composite node.
	constexpr const TCHAR* Exit = TEXT("exit");	// Its inputs are the outputs of the composite node.
}

/** The pins of a composite node, by direction, in order. Its tunnel nodes have the same pins, the other way around. */
struct FJointTextPins
{
	TArray<FString> In;
	TArray<FString> Out;

	bool operator==(const FJointTextPins& Other) const { return In == Other.In && Out == Other.Out; }
	bool operator!=(const FJointTextPins& Other) const { return !(*this == Other); }
};

struct FJointTextLayout
{
	double X = 0;
	double Y = 0;

	/** Size of resizable nodes and comments. Unset when the node is sized by its content. */
	TOptional<FVector2D> Size;
};

struct FJointTextNode
{
	FString Id;

	FString Kind = JointTextNodeKind::Node;

	/** Guid of the node instance. Only for the 'node' kind. */
	FGuid Guid;

	/** Path of the node instance class ('node' kind) or the editor node class ('unknown' kind). */
	FString Class;

	/** Path of the editor node class. Only set when it differs from the editor class Joint picks for the node class by default. */
	FString EdClass;

	/** Node instance properties that differ from the class defaults. */
	TSharedPtr<FJsonObject> Props;

	/** Editor node properties that differ from the editor node class defaults. */
	TSharedPtr<FJsonObject> Ed;

	/** Comment text of the editor node (the text shown on the comment node or the comment bubble). */
	FString Comment;

	/**
	 * The top level nodes a 'comment' box goes around, by id, in the order of the graph. Unset: the box keeps the nodes it has.
	 * A box written without a layout is fitted around them after the nodes are placed; the export lists the nodes inside the box.
	 */
	TOptional<TArray<FString>> Wraps;

	/**
	 * Data of the format that wrote the node, as strings ("meta"). Joint keeps it in the node's record and writes it back, and never reads it.
	 * Unset is the same as empty: a document gives the whole meta of each node.
	 */
	TOptional<TMap<FString, FString>> Meta;

	/** Id of the sub graph. Only for the 'composite' kind. */
	FString Graph;

	/** The pins of a 'composite' node. Unset for the other kinds. */
	TOptional<FJointTextPins> Pins;

	/** JointTextTunnel::Entry or Exit. Only for the 'tunnel' kind. */
	FString Tunnel;

	TArray<FJointTextNode> Fragments;

	/** Graph position of the top level nodes. Unset for fragments, or when the layout is excluded from the export. */
	TOptional<FJointTextLayout> Layout;
};

struct FJointTextLink
{
	FString From;
	FString FromPin;
	FString To;
	FString ToPin;

	/**
	 * The points the link goes through: the reroute nodes the layout placed on it (UJointEdGraphNode_Reroute::bPlacedByLayout),
	 * which are a part of the link, not nodes of the document. Unset: the link keeps its route (or gets one from the layout when it is new).
	 * Empty: a straight link.
	 */
	TOptional<TArray<FVector2D>> Via;
};

struct FJointTextGraph
{
	FString Id;

	TArray<FJointTextNode> Nodes;

	TArray<FJointTextLink> Links;
};

struct FJointTextDocument
{
	FString Asset;

	/** Joint manager properties that differ from the class defaults. */
	TSharedPtr<FJsonObject> Props;

	/** Root graph first, then the sub graphs. */
	TArray<FJointTextGraph> Graphs;

public:

	TSharedRef<FJsonObject> ToJson() const;

	/** Serialize the document into the canonical text. See JointTextFormat::SerializeCanonical. */
	FString ToJsonString() const;
};
