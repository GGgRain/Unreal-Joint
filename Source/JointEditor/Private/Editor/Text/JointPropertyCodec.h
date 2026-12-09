//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Editor/Script/JointScriptingTypes.h"

class FJsonValue;

/**
 * Context of a property export.
 */
struct FJointTextExportContext
{
	/** Text ids of the node instances of the exported manager. Node references to these nodes are written as {"$node": id}. */
	TMap<const UObject*, FString> NodeIds;

	/** Warnings found while exporting. (ex, property types that fall back to the export text) */
	TArray<FJointScriptMessage> Messages;
};

/**
 * Context of a property import.
 */
struct FJointTextImportContext
{
	/** Node instances of the manager by text id, for {"$node": id}. */
	TMap<FString, UObject*> NodesById;

	/** Package path of the manager. Seeds the deterministic text keys. */
	FString AssetPath;

	/** Id of the node whose properties are imported. Seeds the deterministic text keys. */
	FString CurrentNodeId;

	/**
	 * Skip the text id rules of the package (namespace and key conflicts). For validating the values on temporary objects outside the manager package.
	 */
	bool bSkipTextIdRules = false;

	TArray<FJointScriptMessage> Messages;

public:

	void Error(const FString& Message) { Messages.Emplace(EJointScriptMessageSeverity::Error, Message); }

	void Warning(const FString& Message) { Messages.Emplace(EJointScriptMessageSeverity::Warning, Message); }

	bool HasErrors() const { return Messages.ContainsByPredicate([](const FJointScriptMessage& Msg) { return Msg.Severity == EJointScriptMessageSeverity::Error; }); }
};

/**
 * Converts property values to the JSON values of the Joint text format.
 *
 * Encoding rules:
 * - Properties are written only when they differ from the baseline (class defaults, or a default constructed struct). A missing property means "default".
 * - Floating point numbers are written with the shortest text that reads back to the same value.
 * - Enums are written by name, gameplay tags as tag strings.
 * - FText: {"$text", "ns", "key"} (package namespace stripped), {"$table", "key"} for string tables, {"$text", "invariant": true} for culture invariant texts.
 * - Node references inside the manager: {"$node": id}. Other object references: object path string.
 * - Instanced sub objects: {"$class": path, ...properties}.
 * - Anything else: {"$export": export text}.
 */
class FJointPropertyCodec
{
public:

	/**
	 * Whether the property is an authored, editable value of a node instance or an instanced sub object.
	 * VisibleAnywhere properties are excluded because Joint derives them from the graph (ex, NextNode, SubNodes, NodeGuid).
	 * Properties that are edited on the class only (EditDefaultsOnly, or Blueprint variables that are not Instance Editable) are excluded,
	 * as the details panel of a node hides them.
	 */
	static bool IsEditableInstanceProperty(const FProperty* Property);

	/**
	 * Whether the property is edited on the class only (EditDefaultsOnly, or a Blueprint variable that is not Instance Editable).
	 * Documents written before Joint 2.14 may still have them: the import ignores them with a warning.
	 */
	static bool IsClassDefaultOnlyProperty(const FProperty* Property);

	/**
	 * Write the properties of Object that pass the filter and differ from Baseline. Baseline must be of the same class or a parent class.
	 * @return null if nothing differs.
	 */
	static TSharedPtr<FJsonObject> ExportObjectDelta(
		const UObject* Object,
		const UObject* Baseline,
		TFunctionRef<bool(const FProperty*)> Filter,
		FJointTextExportContext& Context);

	/**
	 * Import Delta into the properties of Object that pass the filter - the reverse of ExportObjectDelta.
	 * Properties missing from Delta are reset to the class defaults. Keys that match no property are reported as errors.
	 * FText keys follow the Joint text id rules: the key in the text, else the key the property already has, else a key derived from the asset, the node id and the property path.
	 * Errors are added to the context. Properties without an error are imported even when another property fails.
	 */
	static void ImportObjectDelta(
		UObject* Object,
		const TSharedPtr<FJsonObject>& Delta,
		TFunctionRef<bool(const FProperty*)> Filter,
		FJointTextImportContext& Context);

	/**
	 * Guid derived from a seed string. The same seed always gives the same Guid. (ex, the node Guid of a node written without a guid: "<asset path>|<node id>")
	 */
	static FGuid MakeDeterministicGuid(const FString& Seed);

	/**
	 * Make a JSON number value. Floating point values use the shortest round trip text.
	 */
	static TSharedRef<FJsonValue> MakeNumberValue(double Value);

	static TSharedRef<FJsonValue> MakeFloatValue(float Value);
};
