//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "EdGraph/EdGraphPin.h"

class UEdGraphNode;

/**
 * How the text format and the scripting functions name the pins of a node.
 *
 * A pin belongs to the node whose pin data made it: a fragment's pins are shown on its top level node, but they belong to the fragment.
 * A pin is named by its name, with "#index" appended when the name repeats on the same node and direction (in the order of the pin data).
 */
struct FJointPinNames
{
	/** The node the pin belongs to: the fragment whose pin data made it, else the node that owns the pin. */
	static UEdGraphNode* GetDataOwner(const UEdGraphPin* Pin);

	/** The name of the pin on the node it belongs to (GetDataOwner), with "#index" when the name repeats. */
	static FString GetPinName(const UEdGraphPin* Pin);

	/** The pins that belong to the node, in the order of its pin data. */
	static TArray<UEdGraphPin*> GetPins(UEdGraphNode* Node);

	/** The pins of the node with the name and direction, in the order of its pin data. */
	static TArray<UEdGraphPin*, TInlineAllocator<4>> FindPins(UEdGraphNode* Node, const FName& PinName, EEdGraphPinDirection Direction);

	/**
	 * The pin of the node named as the text format names it ("Out", "Option#1").
	 * @return nullptr when there is none, or when the name is ambiguous (OutError says so).
	 */
	static UEdGraphPin* ResolvePin(UEdGraphNode* Node, const FString& PinText, EEdGraphPinDirection Direction, FString* OutError = nullptr);
};
