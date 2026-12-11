//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Editor/Script/JointScriptingTypes.h"
#include "Editor/Text/JointTextDocument.h"

struct FJointTextExportContext;
class UJointManager;

/**
 * Options of the writer. The public operations take FJointExportOptions.
 */
struct FJointTextExportOptions
{
	/** Write the graph positions and sizes of the nodes. */
	bool bIncludeLayout = true;
};

/**
 * Builds the text document of a Joint manager from its editor graphs.
 *
 * The editor graph is the source of the document, not the runtime arrays of the manager:
 * runtime arrays such as NextNode, SubNodes and StartNodes are derived from the graph, so only the links and the fragment tree are written.
 */
class FJointTextWriter
{
public:

	/**
	 * @param OutNodesById Optional. Receives the editor node of every id in the document.
	 * @return false if the manager has no Joint graph. Warnings are added to the context messages.
	 */
	static bool BuildDocument(
		UJointManager* Manager,
		const FJointTextExportOptions& Options,
		FJointTextExportContext& Context,
		FJointTextDocument& OutDocument,
		TMap<FString, UEdGraphNode*>* OutNodesById = nullptr);

	/**
	 * The text node kind (JointTextNodeKind) of an editor node.
	 */
	static FString GetNodeKind(const UEdGraphNode* EdNode);

	/**
	 * Whether the property is an editor node property the text format writes in "ed".
	 */
	static bool IsEdProperty(const FProperty* Property);
};
