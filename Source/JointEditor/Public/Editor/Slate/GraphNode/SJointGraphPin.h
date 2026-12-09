//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "SGraphPin.h"
#include "VoltAnimationTrack.h"

struct FJointEdPinData;
class FRichTextLayoutMarshaller;
class UDataTable;
class UJointEdGraphNode;
class UJointNodeBase;

class JOINTEDITOR_API SJointGraphPinBase : public SGraphPin
{
public:
	SLATE_BEGIN_ARGS(SJointGraphPinBase) {}
	SLATE_END_ARGS()

public:
	
	void Construct(const FArguments& InArgs, UEdGraphPin* InPin);

public:
	
	void PopulateSlate();

	/** The pin of the Tree node visual style: a tab on the edge of the node, in the color of the node it comes from, and its label over the wire. */
	void PopulateTreeSlate();

	/** The color of the tab (Tree): the accent of the node the pin comes from, the root color for the root node. */
	FLinearColor GetTreePinColor() const;
	
public:

	void OnHovered();

	void OnUnHovered();

public:
	
	bool bShouldUseParentNodeColorAsOwnColor = true;

public:

	TWeakPtr<STextBlock> TextBlock;
	
public:
	
	//~ Begin SGraphPin Interface
	
	virtual const FSlateBrush* GetPinIcon() const override;
	
	virtual FSlateColor GetPinColor() const override;

	virtual TSharedRef<SWidget> GetLabelWidget(const FName& InLabelStyle) override;
	
	//~ End SGraphPin Interface

public:
	
	void CachePinData();
	
	FORCEINLINE FJointEdPinData* GetCachedPinData() const;
	
public:


	FJointEdPinData* GetPinDataForCurrentPin() const;
	
	UJointEdGraphNode* GetPinRealParentEdNode() const;

	UJointEdGraphNode* GetPinParentEdNode() const;
	
	UJointNodeBase* GetPinParentNode() const;

public:

	bool ShouldAlwaysDisplayNameText();

public:

	FVoltAnimationTrack TextBlockAnimationTrack;

private:

	FJointEdPinData* CachedPinData = nullptr;
	
};
