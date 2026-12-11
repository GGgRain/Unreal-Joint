//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "JointGraphNodeSlateFactory.h"

#include "JointEdGraphNode_Reroute.h"
#include "SGraphNodeKnot.h"
#include "Styling/SlateTypes.h"

#include "GraphNode/SJointGraphNodeBase.h"
#include "GraphNode/SJointGraphNodeSubNodeBase.h"
#include "GraphNode/SJointTreeGraphNode.h"
#include "JointEditorSettings.h"

#include "Node/SubNode/JointEdGraphNode_Fragment.h"

class SJointGraphNodeKnot : public SGraphNodeKnot
{
public:
	SLATE_BEGIN_ARGS(SJointGraphNodeKnot) {}
	SLATE_END_ARGS();

	void Construct(const FArguments& InArgs, UJointEdGraphNode_Reroute* InKnot)
	{
		SGraphNodeKnot::Construct(SGraphNodeKnot::FArguments(), InKnot);
		//InKnot->OnVisualsChanged().AddSP(this, &SJointGraphNodeKnot::HandleJointNodeChanged);
	}

private:
	void HandleJointNodeChanged(UJointEdGraphNode* InNode)
	{
		UpdateGraphNode();
	}
};

namespace JointGraphNodeSlateFactory
{
	bool IsTreeStyle() { return UJointEditorSettings::Get()->NodeVisualStyle == EJointNodeVisualStyle::Tree; }

	TSharedRef<SGraphNode> MakeSubNode(UJointEdGraphNode_Fragment* Node)
	{
		if (IsTreeStyle()) return SNew(SJointTreeFragmentNode, Node);

		return SNew(SJointGraphNodeSubNodeBase, Node);
	}

	TSharedRef<SGraphNode> MakeBaseNode(UJointEdGraphNode* Node)
	{
		if (IsTreeStyle()) return SNew(SJointTreeGraphNode, Node);

		return SNew(SJointGraphNodeBase, Node);
	}

	/** The widget the node has for the panel, if it is of the current visual style. */
	TSharedPtr<SGraphNode> FindNode(const UJointEdGraphNode* Node, const FName& TreeType, const TSharedPtr<SGraphPanel>& Panel)
	{
		const TSharedPtr<SJointGraphNodeBase> Slate = Node->GetGraphNodeSlateForPanel(Panel).Pin();

		if (!Slate.IsValid() || Slate->IsA(TreeType) != IsTreeStyle()) return nullptr;

		return Slate;
	}
}

TSharedPtr<class SGraphNode> FJointGraphNodeSlateFactory::CreateNode(class UEdGraphNode* InNode) const
{

	if (UJointEdGraphNode_Reroute* RerouteNode = Cast<UJointEdGraphNode_Reroute>(InNode))
	{
		return SNew(SJointGraphNodeKnot, RerouteNode);
	}
	
	if (UJointEdGraphNode_Fragment* SubNode = Cast<UJointEdGraphNode_Fragment>(InNode))
	{
		return JointGraphNodeSlateFactory::MakeSubNode(SubNode);
	}
	
	if (UJointEdGraphNode* BaseNode = Cast<UJointEdGraphNode>(InNode))
	{
		return JointGraphNodeSlateFactory::MakeBaseNode(BaseNode);
	}


	return nullptr;
}


TSharedPtr<class SGraphNode> FJointGraphNodeSlateFactory::CreateNodeForGraphPanel(class UEdGraphNode* InNode, const TSharedPtr<SGraphPanel>& InGraphPanel)
{
	if (UJointEdGraphNode_Reroute* RerouteNode = Cast<UJointEdGraphNode_Reroute>(InNode))
	{
		return SNew(SJointGraphNodeKnot, RerouteNode);
	}
	
	if (UJointEdGraphNode_Fragment* SubNode = Cast<UJointEdGraphNode_Fragment>(InNode))
	{
		const TSharedPtr<SGraphNode> Slate = JointGraphNodeSlateFactory::FindNode(SubNode, SJointTreeFragmentNode::StaticType(), InGraphPanel);
		
		if (Slate.IsValid()) return Slate;// If the subnode already has a slate for this graph panel, return it instead of creating a new one
		
		return JointGraphNodeSlateFactory::MakeSubNode(SubNode);
	}
	
	if (UJointEdGraphNode* BaseNode = Cast<UJointEdGraphNode>(InNode))
	{
		const TSharedPtr<SGraphNode> Slate = JointGraphNodeSlateFactory::FindNode(BaseNode, SJointTreeGraphNode::StaticType(), InGraphPanel);
		
		if (Slate.IsValid()) return Slate;// If the subnode already has a slate for this graph panel, return it instead of creating a new one
		
		return JointGraphNodeSlateFactory::MakeBaseNode(BaseNode);
	}

	return nullptr;
}
