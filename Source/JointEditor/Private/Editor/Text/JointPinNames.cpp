//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Text/JointPinNames.h"

#include "JointEdGraphNode.h"
#include "EdGraph/EdGraphNode.h"

UEdGraphNode* FJointPinNames::GetDataOwner(const UEdGraphPin* Pin)
{
	if (!Pin) return nullptr;

	UEdGraphNode* PinOwner = Pin->GetOwningNode();

	if (UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(PinOwner))
	{
		TArray<UJointEdGraphNode*> Candidates = {JointEdNode};
		Candidates.Append(JointEdNode->GetAllSubNodesInHierarchy());

		for (UJointEdGraphNode* Candidate : Candidates)
		{
			if (Candidate && Candidate->CheckPinIsOriginatedFromThis(Pin)) return Candidate;
		}
	}

	return PinOwner;
}

FString FJointPinNames::GetPinName(const UEdGraphPin* Pin)
{
	if (!Pin) return FString();

	FString PinName = Pin->PinName.ToString();

	int32 SameNameCount = 0;
	int32 PinIndex = 0;

	UJointEdGraphNode* DataOwner = Cast<UJointEdGraphNode>(GetDataOwner(Pin));

	if (DataOwner && DataOwner->CheckPinIsOriginatedFromThis(Pin))
	{
		for (const FJointEdPinData& Data : DataOwner->GetPinDataFromThis())
		{
			if (Data.PinName != Pin->PinName || Data.Direction != Pin->Direction) continue;
			if (Data.ImplementedPinId == Pin->PinId) PinIndex = SameNameCount;
			++SameNameCount;
		}
	}
	else
	{
		for (const UEdGraphPin* OtherPin : Pin->GetOwningNode()->Pins)
		{
			if (!OtherPin || OtherPin->PinName != Pin->PinName || OtherPin->Direction != Pin->Direction) continue;
			if (OtherPin == Pin) PinIndex = SameNameCount;
			++SameNameCount;
		}
	}

	if (SameNameCount > 1) PinName += FString::Printf(TEXT("#%d"), PinIndex);

	return PinName;
}

TArray<UEdGraphPin*> FJointPinNames::GetPins(UEdGraphNode* Node)
{
	TArray<UEdGraphPin*> Pins;
	if (!Node) return Pins;

	//A fragment's pins are implemented on its top level node.
	UEdGraphNode* PinOwner = Node;
	if (UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(Node)) PinOwner = JointEdNode->GetParentmostNode();
	if (!PinOwner) return Pins;

	for (UEdGraphPin* Pin : PinOwner->Pins)
	{
		if (Pin && GetDataOwner(Pin) == Node) Pins.Add(Pin);
	}

	return Pins;
}

TArray<UEdGraphPin*, TInlineAllocator<4>> FJointPinNames::FindPins(UEdGraphNode* Node, const FName& PinName, const EEdGraphPinDirection Direction)
{
	TArray<UEdGraphPin*, TInlineAllocator<4>> Pins;
	if (!Node) return Pins;

	if (UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(Node))
	{
		//A fragment's pins are implemented on its top-level parent.
		UJointEdGraphNode* Top = JointEdNode->GetParentmostNode();
		for (const FJointEdPinData& Data : JointEdNode->GetPinDataFromThis())
		{
			if (Data.PinName != PinName || Data.Direction != Direction) continue;

			for (UEdGraphPin* Pin : Top->Pins)
			{
				if (Pin && Pin->PinId == Data.ImplementedPinId)
				{
					Pins.Add(Pin);
					break;
				}
			}
		}
		if (!Pins.IsEmpty()) return Pins;
	}

	for (UEdGraphPin* Pin : Node->Pins)
	{
		if (Pin && Pin->PinName == PinName && Pin->Direction == Direction) Pins.Add(Pin);
	}
	return Pins;
}

UEdGraphPin* FJointPinNames::ResolvePin(UEdGraphNode* Node, const FString& PinText, const EEdGraphPinDirection Direction, FString* OutError)
{
	if (!Node) return nullptr;

	const auto LiteralPins = FindPins(Node, FName(*PinText), Direction);
	int32 IndexMarker = INDEX_NONE;
	if (PinText.FindLastChar(TEXT('#'), IndexMarker))
	{
		const FString IndexText = PinText.Mid(IndexMarker + 1);
		int32 Index = INDEX_NONE;
		if (LexTryParseString(Index, *IndexText) && Index >= 0)
		{
			const auto IndexedPins = FindPins(Node, FName(*PinText.Left(IndexMarker)), Direction);
			if (IndexedPins.IsValidIndex(Index))
			{
				if (LiteralPins.IsEmpty()) return IndexedPins[Index];

				//A literal "Pin#0" only collides with the encoded index of repeated "Pin" names.
				if (IndexedPins.Num() > 1)
				{
					if (OutError) *OutError = FString::Printf(TEXT("the pin name [%s] is ambiguous."), *PinText);
					return nullptr;
				}
			}
		}
	}

	if (LiteralPins.Num() > 1 && OutError) *OutError = FString::Printf(TEXT("[%s] names %d pins. Append #index: [%s#0]."), *PinText, LiteralPins.Num(), *PinText);
	return LiteralPins.Num() == 1 ? LiteralPins[0] : nullptr;
}
