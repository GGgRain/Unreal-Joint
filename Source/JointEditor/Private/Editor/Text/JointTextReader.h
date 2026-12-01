//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Editor/Script/JointScriptingTypes.h"
#include "Editor/Text/JointTextDocument.h"

/**
 * Reads a Joint text document (JSON) into FJointTextDocument and validates its structure:
 * the format and version, the known fields (unknown fields are errors, so typos don't get silently ignored), unique node and graph ids,
 * and the link end points. Classes and properties are validated by the applier, which has the engine types at hand.
 */
class FJointTextReader
{
public:

	/**
	 * @return false if the text has an error. Errors are added to OutMessages.
	 */
	static bool Read(const FString& Text, FJointTextDocument& OutDocument, TArray<FJointScriptMessage>& OutMessages);
};
