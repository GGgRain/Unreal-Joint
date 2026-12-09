//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"

/**
 * Builds the files that let scripts author Joint text documents without the engine:
 * - The catalog: every Joint node class with its editable properties, and the structs, instanced object classes and enums those properties use.
 * - The JSON schema of the text document structure.
 */
class FJointCatalogExporter
{
public:

	/**
	 * Build the catalog. Loads the Blueprint node classes found by the asset registry, so their properties can be described.
	 */
	static TSharedRef<FJsonObject> BuildCatalog();

	/**
	 * JSON schema (draft 2020-12) of the text document structure. Classes and properties are validated against the catalog.
	 */
	static FString GetTextSchema();

	/**
	 * Pins a node of the class has right after it is placed, named the way the text links name them. Used by the catalog's "pins".
	 */
	static TArray<TSharedPtr<FJsonValue>> DescribeDefaultPins(UClass* NodeClass);

	/**
	 * The catalog entry of one node class (an item of "classes"): description and details, pins, properties, class defaults.
	 */
	static TSharedRef<FJsonObject> DescribeNodeClass(UClass* NodeClass);

	/**
	 * Pins of the node kinds without a node class (manager, reroute, connector, composite). The catalog's "nodeKinds".
	 */
	static TSharedRef<FJsonObject> DescribeNodeKinds();
};
