//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Editor/Script/JointScriptingTypes.h"
#include "Editor/Text/JointTextDocument.h"
#include "Editor/Script/JointFileFormat.h"

class UJointManager;

/**
 * Options of the applier. The public operations take FJointApplyOptions and always compile.
 */
struct FJointTextApplyOptions
{
	/** Only plan. */
	bool bDryRun = false;

	/** Apply a document whose "asset" names another Joint manager. */
	bool bAllowAssetMismatch = false;

	/** Compile after applying. Off only for internal plans and test setups. */
	bool bCompile = true;

	/** The file, format and version the document was read from, for the records of its nodes. Not set: applied from text. */
	FJointNodeOrigin Origin;
};

/**
 * Applies a Joint text document to a Joint manager.
 *
 * The apply reconciles instead of rebuilding: nodes that match the text (by guid, then by id) are updated in place,
 * so their objects, object paths and the references from other assets stay valid. Only the differences are applied:
 * created, removed, moved and reordered nodes, changed properties and layouts, and added or removed links.
 *
 * Steps: validate -> plan (returned on a dry run) -> execute and compile in one transaction.
 * A failed standalone apply restores the manager through undo. An enclosing transaction is restored by its owner.
 *
 * Not supported yet: creating or removing composite nodes, sub graphs and tunnels (existing ones can be updated),
 * moving a node between graphs, turning a fragment into a base node or the other way around, and replacing the editor node class.
 */
class FJointTextApplier
{
public:

	/**
	 * @param OutPlan JSON of the planned operations. Filled on a dry run too.
	 * @param bValidateCompile Compile in a transaction and restore the manager, even when compilation succeeds.
	 */
	static FJointScriptResult Apply(
		UJointManager* Manager,
		const FJointTextDocument& Document,
		const FJointTextApplyOptions& Options,
		FString& OutPlan,
		bool bValidateCompile = false);
};
