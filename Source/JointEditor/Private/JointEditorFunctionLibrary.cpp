//Copyright 2022~2024 DevGrain. All Rights Reserved.


#include "JointEditorFunctionLibrary.h"

#include "JointEdGraphNode_Foundation.h"
#include "JointEdGraphNode_Fragment.h"
#include "JointEdGraphSchema.h"
#include "JointEditorLogChannels.h"
#include "JointEdUtils.h"

#include "GraphNode/SJointGraphNodeBase.h"
#include "JointEdGraph.h"
#include "Markdown/SJointMDSlate_Admonitions.h"

#include "Framework/Application/SlateApplication.h"
#include "Node/JointFragment.h"
#include "Node/JointNodeBase.h"

#include "Misc/EngineVersionComparison.h"

#define LOCTEXT_NAMESPACE "JointEditorFunctionLibrary"

UJointEditorFunctionLibrary::UJointEditorFunctionLibrary()
{
}

UJointEdGraphNode* UJointEditorFunctionLibrary::GetBaseNodeGraphNodeForNodeGuid(const UJointManager* TargetJointManager, const FGuid& NodeGuid)
{
	if (!TargetJointManager) return nullptr;

	UJointNodeBase* Node = TargetJointManager->FindBaseNodeWithGuid(NodeGuid);

	if (!Node) return nullptr;

	UEdGraphNode* GraphNode = FindGraphNodeForNodeInstance(Node);

	return GraphNode ? Cast<UJointEdGraphNode>(GraphNode) : nullptr;
}

UJointEdGraphNode* UJointEditorFunctionLibrary::GetFragmentGraphNodeForNodeGuid(const UJointManager* TargetJointManager, const FGuid& NodeGuid)
{
	if (!TargetJointManager) return nullptr;

	UJointFragment* Fragment = TargetJointManager->FindFragmentWithGuid(NodeGuid);

	if (!Fragment) return nullptr;

	UEdGraphNode* GraphNode = FindGraphNodeForNodeInstance(Fragment);

	return GraphNode ? Cast<UJointEdGraphNode>(GraphNode) : nullptr;
}

UJointEdGraphNode* UJointEditorFunctionLibrary::GetManagerFragmentGraphNodeForNodeGuid(const UJointManager* TargetJointManager, const FGuid& NodeGuid)
{
	if (!TargetJointManager) return nullptr;

	UJointFragment* Fragment = TargetJointManager->FindManagerFragmentWithGuid(NodeGuid);

	if (!Fragment) return nullptr;

	UEdGraphNode* GraphNode = FindGraphNodeForNodeInstance(Fragment);

	return GraphNode ? Cast<UJointEdGraphNode>(GraphNode) : nullptr;
}

UEdGraphNode* UJointEditorFunctionLibrary::FindGraphNodeForNodeInstance(const UJointNodeBase* NodeInstance)
{
	UEdGraphNode* OutNode = nullptr;

	if (NodeInstance == nullptr) return nullptr;

	if (UJointManager* Manager = NodeInstance->GetJointManager())
	{
		if (Manager->JointGraph == nullptr) return nullptr;

		if (UJointEdGraph* CastedGraph = Cast<UJointEdGraph>(Manager->JointGraph))
		{
			OutNode = CastedGraph->FindGraphNodeForNodeInstance(NodeInstance);

			if (OutNode)
			{
				return OutNode;
			}

			TArray<UJointEdGraph*> Graphs = CastedGraph->GetAllSubGraphsRecursively();

			for (UJointEdGraph* Graph : Graphs)
			{
				if (Graph == nullptr) continue;

				if (UEdGraphNode* FoundNode = Graph->FindGraphNodeForNodeInstance(NodeInstance))
				{
					return FoundNode;
				}
			}
		}
	}

	return nullptr;
}

UJointEdGraphNode* UJointEditorFunctionLibrary::FindGraphNodeWithProvidedNodeInstanceGuid(UJointManager* JointManager, const FGuid& NodeGuid)
{
	if (JointManager == nullptr) return nullptr;

	TArray<UJointEdGraph*> AllGraphs = UJointEdGraph::GetAllGraphsFrom(JointManager);

	for (UJointEdGraph* Graph : AllGraphs)
	{
		if (Graph == nullptr) continue;

		TSet<TWeakObjectPtr<UJointEdGraphNode>> GraphNodes = Graph->GetCachedJointGraphNodes();

		for (TWeakObjectPtr<UJointEdGraphNode> GraphNode : GraphNodes)
		{
			if (GraphNode == nullptr) continue;

			UJointNodeBase* NodeInstance = GraphNode->GetCastedNodeInstance();

			if (NodeInstance && NodeInstance->GetNodeGuid() == NodeGuid) return GraphNode.Get();
		}
	}

	return nullptr;
}

TArray<UJointEdGraphNode*> UJointEditorFunctionLibrary::AddNodePreset(UJointManager* TargetJointManager, UEdGraph* OptionalTargetGraph, UJointNodePreset* NodePreset, const FVector2D Position)
{
	TArray<UJointEdGraphNode*> ResultNodes;
	if (!TargetJointManager || !NodePreset) return ResultNodes;

	UJointEdGraph* RootGraph = TargetJointManager->GetJointGraphAs<UJointEdGraph>();
	UJointEdGraph* TargetGraph = OptionalTargetGraph ? Cast<UJointEdGraph>(OptionalTargetGraph) : RootGraph;

	UJointEdGraph* FromGraph = NodePreset->InternalJointManager->GetJointGraphAs<UJointEdGraph>();
	if (!FromGraph) return ResultNodes;

	TSet<TWeakObjectPtr<UJointEdGraphNode>> FromNodes = FromGraph->GetCachedJointGraphNodes(true);

	FVector2D SelectionCenter = FVector2D::ZeroVector;
	int32 BaseNodeCount = 0;

	TArray<UJointEdGraphNode*> ValidFromNodes;
	for (auto& WeakNode : FromNodes)
	{
		UJointEdGraphNode* Node = WeakNode.Get();
		if (!Node) continue;

		UJointNodeBase* NodeInstance = Node->GetCastedNodeInstance();
		if (!NodeInstance) continue;

		bool bIsRootManagerFragment = NodeInstance->IsA(UJointFragment::StaticClass()) && UJointFragment::IsManagerFragment(NodeInstance) && NodeInstance->GetParentmostNode() == NodeInstance;
		bool bIsBaseNode = !NodeInstance->IsA(UJointFragment::StaticClass()) && NodeInstance->IsA(UJointNodeBase::StaticClass());

		if (bIsRootManagerFragment || bIsBaseNode)
		{
			ValidFromNodes.Add(Node);
			if (bIsBaseNode)
			{
				SelectionCenter += FVector2D(Node->NodePosX, Node->NodePosY);
				BaseNodeCount++;
			}
		}
	}

	if (BaseNodeCount > 0)
	{
		SelectionCenter /= (float)BaseNodeCount; 
	}

	for (UJointEdGraphNode* SourceNode : ValidFromNodes)
	{
		SourceNode->PrepareForCopying();
		UJointEdGraphNode* DuplicatedNode = DuplicateObject(SourceNode, TargetGraph);
		SourceNode->PostCopyNode();

		if (DuplicatedNode)
		{
			for (UEdGraphPin* Pin : DuplicatedNode->Pins)
			{
				Pin->LinkedTo.Empty();
			}

			DuplicatedNode->BreakAllNodeLinks();
			DuplicatedNode->PostPasteNode();

			const UJointNodeBase* NodeInstance = DuplicatedNode->GetCastedNodeInstance();

			if (NodeInstance && NodeInstance->IsA(UJointFragment::StaticClass()))
			{
				RootGraph->FindEntryNode()->AddSubNode(DuplicatedNode);
			}
			else
			{
				TargetGraph->AddNode(DuplicatedNode, false);

				FVector2D OriginalPos(SourceNode->NodePosX, SourceNode->NodePosY);
				FVector2D NewPos = (OriginalPos - SelectionCenter) + Position;

				DuplicatedNode->NodePosX = NewPos.X;
				DuplicatedNode->NodePosY = NewPos.Y;
			}

			DuplicatedNode->Update();
			ResultNodes.Add(DuplicatedNode);
		}
	}

	return ResultNodes;
}

UJointEdGraphNode* UJointEditorFunctionLibrary::AddBaseNode(
	UJointManager* TargetJointManager,
	UEdGraph* OptionalTargetGraph,
	const TSubclassOf<UJointNodeBase> NodeClass,
	const FVector2D NodePosition,
	const FVector2D NodeSize)
{
	if (!TargetJointManager || !NodeClass) return nullptr;

	//check if NodeClass is not abstract & derived from UJointFragment

	if (NodeClass->HasAnyClassFlags(CLASS_Abstract) || NodeClass->IsChildOf(UJointFragment::StaticClass()))
	{
		FJointEdUtils::FireNotification(
			LOCTEXT("JointEditorFunctionLibrary_AddBaseNode_InvalidNodeClass_Title", "Invalid Joint Node Class"),
			LOCTEXT("JointEditorFunctionLibrary_AddBaseNode_InvalidNodeClass_Message", "The provided Joint Node class is either abstract or derived from UJointFragment, which cannot be added as a base node."),
			EJointMDAdmonitionType::Error,
			10
		);

		return nullptr;
	}

	UJointEdGraph* FinalTargetGraph;
	UJointEdGraph* RootGraph = TargetJointManager->GetJointGraphAs<UJointEdGraph>();

	if (!RootGraph) return nullptr;

	if (OptionalTargetGraph)
	{
		// check if TargetJointManager has this graph
		if (RootGraph->GetAllSubGraphsRecursively().Contains(Cast<UJointEdGraph>(OptionalTargetGraph)) || RootGraph == OptionalTargetGraph)
		{
			FinalTargetGraph = Cast<UJointEdGraph>(OptionalTargetGraph);
		}
		else
		{
			FJointEdUtils::FireNotification(
				LOCTEXT("JointEditorFunctionLibrary_AddBaseNode_InvalidTargetGraph_Title", "Invalid Target Graph"),
				LOCTEXT("JointEditorFunctionLibrary_AddBaseNode_InvalidTargetGraph_Message", "The provided Target Graph does not belong to the Target Joint Manager."),
				EJointMDAdmonitionType::Error,
				10
			);
			return nullptr;
		}
	}
	else
	{
		//if TargetGraph is null, use the root graph
		FinalTargetGraph = RootGraph;
	}

	//create the node
	UJointNodeBase* NewNodeInstance = NewObject<UJointNodeBase>(TargetJointManager, NodeClass, NAME_None, RF_Transactional);

	//create the ed graph node
	TSubclassOf<UJointEdGraphNode> TargetEdClass = FJointEdUtils::FindEdClassForNode(NodeClass.Get());

	if (!TargetEdClass) TargetEdClass = UJointEdGraphNode_Foundation::StaticClass();

	if (TargetEdClass)
	{
		FinalTargetGraph->Modify();

		UJointEdGraphNode* NewEdNode = NewObject<UJointEdGraphNode>(FinalTargetGraph, TargetEdClass, NAME_None, RF_Transactional);
		NewEdNode->NodeInstance = NewNodeInstance;
		NewEdNode->CreateNewGuid();
		NewEdNode->NodePosX = NodePosition.X;
		NewEdNode->NodePosY = NodePosition.Y;
		NewEdNode->NodeClassData = FJointEdUtils::FindClassDataForNodeClass(NodeClass);
		NewEdNode->OptionalToolkit = FinalTargetGraph->GetToolkit();

		//Let the node instance apply its placement defaults (ex, EdNodeSetting) before sizing - same as the fragments.
		NewEdNode->PostPlacedNewNode();
		NewEdNode->ResizeNode(NodeSize);

		//Set up pins after placing node
		NewEdNode->AllocateDefaultPins();
		NewEdNode->UpdatePins();

		//Set up the connection from the from pin if needed.
		//MakeConnectionFromTheDraggedPin(FromPin, ResultNode);

		//Add the newly created node to the Joint graph.
		FinalTargetGraph->AddNode(NewEdNode, true);

		return NewEdNode;
	}

	return nullptr;
}

UJointEdGraphNode* UJointEditorFunctionLibrary::AddFragment(
	UJointManager* TargetJointManager,
	UJointEdGraphNode* ParentEdNode,
	TSubclassOf<UJointNodeBase> NodeClass
)
{
	if (!TargetJointManager || !ParentEdNode || !NodeClass) return nullptr;

	//check if NodeClass is not abstract
	if (NodeClass->HasAnyClassFlags(CLASS_Abstract))
	{
		FJointEdUtils::FireNotification(
			LOCTEXT("JointEditorFunctionLibrary_AddSubNode_InvalidNodeClass_Title", "Invalid Joint Node Class"),
			LOCTEXT("JointEditorFunctionLibrary_AddSubNode_InvalidNodeClass_Message", " The provided Joint Node class is abstract"),
			EJointMDAdmonitionType::Error,
			10
		);

		return nullptr;
	}

	UJointEdGraph* ParentGraph = Cast<UJointEdGraph>(ParentEdNode->GetGraph());

	if (!ParentGraph)
	{
		FJointEdUtils::FireNotification(
			LOCTEXT("JointEditorFunctionLibrary_AddSubNode_InvalidParentGraph_Title", "Invalid Parent Graph"),
			LOCTEXT("JointEditorFunctionLibrary_AddSubNode_InvalidParentGraph_Message", "The parent node does not belong to a valid Joint Ed Graph."),
			EJointMDAdmonitionType::Error,
			10
		);
		return nullptr;
	}

	//UJointNodeBase* ParentNodeInstance = ParentEdNode->GetCastedNodeInstance();

	//create the node
	UJointNodeBase* NewNodeInstance = NewObject<UJointNodeBase>(TargetJointManager, NodeClass, NAME_None, RF_Transactional);

	//create the ed graph node
	TSubclassOf<UJointEdGraphNode> TargetEdClass = FJointEdUtils::FindEdClassForNode(NodeClass.Get());

	if (!TargetEdClass) TargetEdClass = UJointEdGraphNode_Fragment::StaticClass();

	if (TargetEdClass)
	{
		UJointEdGraphNode* NewEdNode = NewObject<UJointEdGraphNode>(ParentGraph, TargetEdClass, NAME_None, RF_Transactional);
		NewEdNode->NodeInstance = NewNodeInstance;
		NewEdNode->CreateNewGuid();
		NewEdNode->PostPlacedNewNode();
		NewEdNode->AllocateDefaultPins();
		NewEdNode->NodeClassData = FJointEdUtils::FindClassDataForNodeClass(NodeClass);

		//Attachment rules can look up the parent hierarchy of the fragment (ex, "a Break node must be somewhere above this node"), so judge it as attached.
		NewNodeInstance->ParentNode = ParentEdNode->GetCastedNodeInstance();

		//AddSubNode() silently ignores the attachment denied by the node attachment rules, so check it here to avoid returning a node that is not attached anywhere.
		FPinConnectionResponse AttachResponse;
		if (!ParentEdNode->CheckCanAddSubNode(NewEdNode, AttachResponse, FSlateApplication::IsInitialized()))
		{
			NewNodeInstance->ParentNode = nullptr;

			UE_LOG(LogJointEditor, Warning, TEXT("AddFragment: [%s] can not be attached to [%s]: %s"),
				*NodeClass->GetName(),
				*ParentEdNode->GetName(),
				*AttachResponse.Message.ToString());

			NewEdNode->MarkAsGarbage();
			NewNodeInstance->MarkAsGarbage();

			return nullptr;
		}

		ParentEdNode->Modify();

		// Add to parent node
		ParentEdNode->AddSubNode(NewEdNode);

		if (UJointEdGraph* CastedGraph = ParentEdNode->GetCastedGraph())
		{
			NewEdNode->OptionalToolkit = CastedGraph->GetToolkit();
			ParentEdNode->GetCastedGraph()->CacheJointGraphNodes();
		}

		ParentEdNode->Update();

		return NewEdNode;
	}

	return nullptr;
}

UJointEdGraphNode* UJointEditorFunctionLibrary::AddManagerFragment(
	UJointManager* TargetJointManager,
	TSubclassOf<UJointNodeBase> NodeClass)
{
	if (!TargetJointManager || !NodeClass) return nullptr;

	UJointEdGraph* RootGraph = TargetJointManager->GetJointGraphAs<UJointEdGraph>();

	if (!RootGraph) return nullptr;

	return AddFragment(
		TargetJointManager,
		RootGraph->FindEntryNode(),
		NodeClass
	);
}

bool UJointEditorFunctionLibrary::RemoveNode(
	UEdGraphNode* TargetEdNode
)
{
	if (!TargetEdNode) return false;
	
	if (!TargetEdNode->CanUserDeleteNode()) return false;

	TargetEdNode->Modify();

	if (UJointEdGraphNode* CastedNode = Cast<UJointEdGraphNode>(TargetEdNode))
	{
		if (CastedNode->GetCastedNodeInstance()) CastedNode->GetCastedNodeInstance()->Modify();

		UJointEdGraphNode* SavedParentNode = CastedNode->GetParentmostNode();

		if (SavedParentNode)
		{
			SavedParentNode->Modify();

			if (SavedParentNode->GetCastedNodeInstance())
			{
				SavedParentNode->GetCastedNodeInstance()->Modify();
			}

			for (UJointEdGraphNode* SubNode : SavedParentNode->GetAllSubNodesInHierarchy())
			{
				if (SubNode)
				{
					SubNode->Modify();

					if (SubNode->GetCastedNodeInstance())
					{
						SubNode->GetCastedNodeInstance()->Modify();
					}
				}
			}
		}
		
		const bool bShouldRefreshParent = SavedParentNode && SavedParentNode != CastedNode;
		
		CastedNode->DestroyNode();

		if (bShouldRefreshParent)
		{
			SavedParentNode->RequestRefreshingGraphNodeSlate();
		}
	}
	else
	{
		TargetEdNode->DestroyNode();
	}
	
	return true;
}

bool UJointEditorFunctionLibrary::RemoveNodesByGuids(
	UJointManager* TargetJointManager,
	const TArray<FGuid>& NodeGuidsToRemove
	)
{
	if (TargetJointManager == nullptr) return false;

	TArray<UJointEdGraph*> AllGraphs = UJointEdGraph::GetAllGraphsFrom(TargetJointManager);

	for (UJointEdGraph* Graph : AllGraphs)
	{
		if (Graph == nullptr) continue;

		TSet<TWeakObjectPtr<UJointEdGraphNode>> GraphNodes = Graph->GetCachedJointGraphNodes();

		for (TWeakObjectPtr<UJointEdGraphNode> GraphNode : GraphNodes)
		{
			if (GraphNode == nullptr) continue;

			UJointNodeBase* NodeInstance = GraphNode->GetCastedNodeInstance();

			if (NodeInstance && NodeGuidsToRemove.Contains(NodeInstance->GetNodeGuid()))
			{
				RemoveNode(GraphNode.Get());
			}
		}
	}
	
	return true;
}

void UJointEditorFunctionLibrary::RemoveGraph(UJointEdGraph* GraphToRemove)
{
	if (GraphToRemove == nullptr) return;

	if (UJointManager* Manager = GraphToRemove->GetJointManager())
	{
		if (Manager->GetJointGraphAs() == GraphToRemove)
		{
			return;
		}

		Manager->Modify();

		GraphToRemove->Modify();

		for (int EditedDocIdx = 0; EditedDocIdx < Manager->LastEditedDocuments.Num(); ++EditedDocIdx)
		{
			if (Manager->LastEditedDocuments[EditedDocIdx].EditedObjectPath.ResolveObject() == GraphToRemove)
			{
				Manager->LastEditedDocuments.RemoveAt(EditedDocIdx);
				break;
			}
		}

		if (UEdGraph* ParentGraph = UEdGraph::GetOuterGraph(GraphToRemove))
		{
			if (UJointEdGraph* ParentJointGraph = Cast<UJointEdGraph>(ParentGraph))
			{
				ParentJointGraph->Modify();
				ParentJointGraph->SubGraphs.Remove(GraphToRemove);
			}
		}

		GraphToRemove->GetSchema()->HandleGraphBeingDeleted(*GraphToRemove);

		GraphToRemove->Rename(nullptr, GetTransientPackage(), REN_DoNotDirty | REN_DontCreateRedirectors);
		GraphToRemove->ClearFlags(RF_Standalone | RF_Public);
		GraphToRemove->RemoveFromRoot();
	}
}

UJointNodeBase* UJointEditorFunctionLibrary::GetNodeInstanceAs(const UJointEdGraphNode* TargetEdNode, const TSubclassOf<UJointNodeBase> NodeClass)
{
	if (!TargetEdNode) return nullptr;

	UJointNodeBase* NodeInstance = TargetEdNode->GetCastedNodeInstance();

	if (!NodeInstance) return nullptr;

	TSubclassOf<UJointNodeBase> FinalNodeClass = NodeClass.Get() ? NodeClass.Get() : UJointNodeBase::StaticClass();

	if (NodeInstance->IsA(FinalNodeClass))
	{
		return NodeInstance;
	}

	return nullptr;
}

void UJointEditorFunctionLibrary::SetBaseNodeFitSizeToContent(UJointEdGraphNode* TargetEdNode, bool bFit)
{
	if (!TargetEdNode) return;

	TargetEdNode->bIsNodeResizable = !bFit;

	TargetEdNode->MarkPackageDirty();
}

void UJointEditorFunctionLibrary::ResizeNode(UJointEdGraphNode* TargetEdNode, const FVector2D& NewSize)
{
	if (!TargetEdNode) return;

	TargetEdNode->ResizeNode(NewSize);
	TargetEdNode->MarkPackageDirty();
}

FVector2D UJointEditorFunctionLibrary::GetNodePosition(const UJointEdGraphNode* TargetEdNode)
{
	if (!TargetEdNode) return FVector2D::ZeroVector;

	return FVector2D(TargetEdNode->NodePosX, TargetEdNode->NodePosY);
}

void UJointEditorFunctionLibrary::SetNodePosition(UJointEdGraphNode* TargetEdNode, const FVector2D& NewPosition)
{
	if (!TargetEdNode) return;

	TargetEdNode->NodePosX = NewPosition.X;
	TargetEdNode->NodePosY = NewPosition.Y;
}

void UJointEditorFunctionLibrary::AutomaticallyAlignNodesFromEntry(
	UJointManager* TargetJointManager,
	float LevelSpacingX,
	float NodeSpacingY)
{
	if (!TargetJointManager) return;

	UJointEdGraphNode* StartNode = FindEntryNode(TargetJointManager);
	if (!StartNode) return;

	FScopedTransaction Transaction(FText::FromString("Align Nodes Centered"));
	TargetJointManager->Modify();

	TMap<int32, TArray<UJointEdGraphNode*>> LevelMap;
	TMap<UJointEdGraphNode*, int32> NodeToLevel;
	TArray<UJointEdGraphNode*> Queue;

	Queue.Add(StartNode);
	NodeToLevel.Add(StartNode, 0);

	int32 MaxLevel = 0;
	int32 Head = 0;
	while (Head < Queue.Num())
	{
		UJointEdGraphNode* Current = Queue[Head++];
		int32 Level = NodeToLevel[Current];
		MaxLevel = FMath::Max(MaxLevel, Level);
		LevelMap.FindOrAdd(Level).AddUnique(Current);

		for (UJointEdGraphNode* Child : GetConnectedNodesOnOutputPins(Current, true))
		{
			if (!NodeToLevel.Contains(Child))
			{
				NodeToLevel.Add(Child, Level + 1);
				Queue.Add(Child);
			}
		}
	}

	for (int32 Level = 0; Level <= MaxLevel; ++Level)
	{
		TArray<UJointEdGraphNode*>& NodesInLevel = LevelMap[Level];

		float TargetCenterY = 0.f;
		
		if (Level == 0)
		{
			TargetCenterY = StartNode->NodePosY;
		}
		else
		{
			float ParentSumY = 0.f;
			int32 ParentCount = 0;
			for (auto N : NodesInLevel)
			{
				TArray<UJointEdGraphNode*> Parents = GetConnectedNodesOnInputPins(N, true);
				for (auto P : Parents)
				{
					ParentSumY += P->NodePosY;
					ParentCount++;
				}
			}
			TargetCenterY = (ParentCount > 0) ? (ParentSumY / ParentCount) : 0.f;
		}
		
		float LevelTotalHeight = (NodesInLevel.Num() - 1) * NodeSpacingY;
		float StartY = TargetCenterY - (LevelTotalHeight / 2.f);

		for (int32 i = 0; i < NodesInLevel.Num(); ++i)
		{
			UJointEdGraphNode* Node = NodesInLevel[i];
			if (!Node) continue;

			Node->Modify();
			Node->NodePosX = Level * LevelSpacingX;
			Node->NodePosY = StartY + (i * NodeSpacingY);
		}
	}
}

FJointEdNodeSetting UJointEditorFunctionLibrary::GetEdNodeSettings(UJointEdGraphNode* TargetEdNode)
{
	if (!TargetEdNode) return FJointEdNodeSetting();

	// if there is a node instance, return the setting from the node instance, otherwise return the default setting from the ed node 
	if (UJointNodeBase* NodeInstance = TargetEdNode->GetCastedNodeInstance())
	{
		return NodeInstance->EdNodeSetting;
	}
	else
	{
		return TargetEdNode->DefaultEdNodeSetting;
	}
}

void UJointEditorFunctionLibrary::SetEdNodeSettings(UJointEdGraphNode* TargetEdNode, const FJointEdNodeSetting& NewSettings)
{
	if (!TargetEdNode) return;

	TargetEdNode->DefaultEdNodeSetting = NewSettings;

	if (UJointNodeBase* NodeInstance = TargetEdNode->GetCastedNodeInstance())
	{
		NodeInstance->EdNodeSetting = NewSettings;
	}
}

void UJointEditorFunctionLibrary::SetSubNodeBoxOrientation(UJointEdGraphNode* TargetEdNode, EOrientation NewOrientation)
{
	if (!TargetEdNode) return;

	TargetEdNode->SubNodeBoxOrientation = NewOrientation;
}

void UJointEditorFunctionLibrary::ConnectPins(UJointEdGraphNode* ANode, FJointEdPinData APin, UJointEdGraphNode* BNode, FJointEdPinData BPin)
{
	if (!ANode || !BNode) return;

	UEdGraphPin* APinPtr = ANode->GetPinForPinDataFromHierarchy(APin);
	UEdGraphPin* BPinPtr = BNode->GetPinForPinDataFromHierarchy(BPin);

	if (APinPtr && BPinPtr)
	{
		TryMakeConnectionBetweenPins(APinPtr, BPinPtr);
	}
}

void UJointEditorFunctionLibrary::DisconnectPins(UJointEdGraphNode* Node, FJointEdPinData Pin)
{
	if (!Node) return;

	UEdGraphPin* TargetPin = Node->GetPinForPinDataFromHierarchy(Pin);

	if (TargetPin)
	{
		TargetPin->BreakAllPinLinks();
	}
}

void UJointEditorFunctionLibrary::ConnectToRootNode(UJointEdGraphNode* Node, FJointEdPinData Pin)
{
	if (!Node) return;

	if (UJointEdGraph* Graph = Node->GetCastedGraph())
	{
		if (UJointEdGraphNode* Entry = Graph->FindEntryNode())
		{
			UEdGraphPin* TargetPin = Node->GetPinForPinDataFromHierarchy(Pin);
			UEdGraphPin* EntryPin = nullptr;

			if (TargetPin && Entry)
			{
				//find the appropriate pin from the entry node
				if (TargetPin->Direction == EGPD_Input)
				{
					EntryPin = Entry->GetPinForPinDataFromHierarchy(GetOutputPin(Entry, 0, true));
				}
				else if (TargetPin->Direction == EGPD_Output)
				{
					EntryPin = Entry->GetPinForPinDataFromHierarchy(GetInputPin(Entry, 0, true));
				}

				if (EntryPin) TryMakeConnectionBetweenPins(TargetPin, EntryPin);
			}
		}
	}
}

void UJointEditorFunctionLibrary::MakeConnectionFromTheDraggedPin(UEdGraphPin* FromPin, UEdGraphNode* ConnectedNode)
{
	if (FromPin == nullptr || ConnectedNode == nullptr) return;

	switch (FromPin->Direction)
	{
	case EGPD_Input:

		for (UEdGraphPin* AllPin : ConnectedNode->GetAllPins())
		{
			if (AllPin->Direction != EEdGraphPinDirection::EGPD_Output) continue;
			AllPin->Modify();
			AllPin->GetSchema()->TryCreateConnection(AllPin, FromPin);
		}

		break;

	case EGPD_Output:

		for (UEdGraphPin* AllPin : ConnectedNode->GetAllPins())
		{
			if (AllPin->Direction != EEdGraphPinDirection::EGPD_Input) continue;
			AllPin->Modify();
			AllPin->GetSchema()->TryCreateConnection(AllPin, FromPin);
		}

		break;

	case EGPD_MAX: break;

	default: break;
	}

	if (UEdGraphNode* GraphNode = FromPin->GetOwningNode())
	{
		GraphNode->NodeConnectionListChanged();
	}

	ConnectedNode->NodeConnectionListChanged();
}

bool UJointEditorFunctionLibrary::TryMakeConnectionBetweenPins(UEdGraphPin* FromPin, UEdGraphPin* ToPin)
{
	if (!FromPin || !ToPin) return false;

	const UJointEdGraphSchema* JointGraphSchema = GetDefault<UJointEdGraphSchema>();

	return JointGraphSchema->TryCreateConnection(FromPin, ToPin);
}

FJointEdPinData UJointEditorFunctionLibrary::GetInputPin(
	UJointEdGraphNode* TargetEdNode,
	int Index,
	bool bSearchSubNodes)
{
	int CurrentIndex = -1;

	if (!TargetEdNode) return FJointEdPinData::PinData_Null;

	for (const FJointEdPinData& PinData : TargetEdNode->GetPinDataFromThis())
	{
		if (PinData.Direction == EGPD_Input)
		{
			CurrentIndex++;

			if (CurrentIndex == Index)
			{
				return PinData;
			}
		}
	}

	if (bSearchSubNodes)
	{
		for (UJointEdGraphNode* SubNode : TargetEdNode->GetAllSubNodesInHierarchy())
		{
			for (const FJointEdPinData& PinData : SubNode->GetPinDataFromThis())
			{
				if (PinData.Direction == EGPD_Input)
				{
					CurrentIndex++;

					if (CurrentIndex == Index)
					{
						return PinData;
					}
				}
			}
		}
	}

	return FJointEdPinData::PinData_Null;
}

TArray<FJointEdPinData> UJointEditorFunctionLibrary::GetInputPins(UJointEdGraphNode* TargetEdNode, bool bSearchSubNodes)
{
	TArray<FJointEdPinData> ResultPins;

	if (!TargetEdNode) return ResultPins;

	for (const FJointEdPinData& PinData : TargetEdNode->GetPinDataFromThis())
	{
		if (PinData.Direction == EGPD_Input)
		{
			ResultPins.Add(PinData);
		}
	}

	if (bSearchSubNodes)
	{
		for (UJointEdGraphNode* SubNode : TargetEdNode->GetAllSubNodesInHierarchy())
		{
			for (const FJointEdPinData& PinData : SubNode->GetPinDataFromThis())
			{
				if (PinData.Direction == EGPD_Input)
				{
					ResultPins.Add(PinData);
				}
			}
		}
	}

	return ResultPins;
}

FJointEdPinData UJointEditorFunctionLibrary::GetOutputPin(
	UJointEdGraphNode* TargetEdNode,
	int Index,
	bool bSearchSubNodes)
{
	int CurrentIndex = -1;

	if (!TargetEdNode) return FJointEdPinData::PinData_Null;

	for (const FJointEdPinData& PinData : TargetEdNode->GetPinDataFromThis())
	{
		if (PinData.Direction == EGPD_Output)
		{
			CurrentIndex++;

			if (CurrentIndex == Index)
			{
				return PinData;
			}
		}
	}

	if (bSearchSubNodes)
	{
		for (UJointEdGraphNode* SubNode : TargetEdNode->GetAllSubNodesInHierarchy())
		{
			for (const FJointEdPinData& PinData : SubNode->GetPinDataFromThis())
			{
				if (PinData.Direction == EGPD_Output)
				{
					CurrentIndex++;

					if (CurrentIndex == Index)
					{
						return PinData;
					}
				}
			}
		}
	}

	return FJointEdPinData::PinData_Null;
}

TArray<FJointEdPinData> UJointEditorFunctionLibrary::GetOutputPins(UJointEdGraphNode* TargetEdNode, bool bSearchSubNodes)
{
	TArray<FJointEdPinData> ResultPins;

	if (!TargetEdNode) return ResultPins;

	for (const FJointEdPinData& PinData : TargetEdNode->GetPinDataFromThis())
	{
		if (PinData.Direction == EGPD_Output)
		{
			ResultPins.Add(PinData);
		}
	}

	if (bSearchSubNodes)
	{
		for (UJointEdGraphNode* SubNode : TargetEdNode->GetAllSubNodesInHierarchy())
		{
			for (const FJointEdPinData& PinData : SubNode->GetPinDataFromThis())
			{
				if (PinData.Direction == EGPD_Output)
				{
					ResultPins.Add(PinData);
				}
			}
		}
	}

	return ResultPins;
}

UJointEdGraphNode* UJointEditorFunctionLibrary::FindEntryNode(UJointManager* TargetJointManager)
{
	if (!TargetJointManager) return nullptr;

	if (UJointEdGraph* RootGraph = TargetJointManager->GetJointGraphAs<UJointEdGraph>())
	{
		return RootGraph->FindEntryNode();
	}

	return nullptr;
}

TArray<UJointEdGraphNode*> UJointEditorFunctionLibrary::GetConnectedNodesOnInputPins(UJointEdGraphNode* TargetEdNode, bool bSearchSubNodes)
{
	TArray<UJointEdGraphNode*> ResultNodes;

	if (!TargetEdNode) return ResultNodes;

	TArray<FJointEdPinData> InputPins = GetInputPins(TargetEdNode, bSearchSubNodes);

	for (const FJointEdPinData& PinData : InputPins)
	{
		if (UEdGraphPin* Pin = TargetEdNode->GetPinForPinDataFromHierarchy(PinData))
		{
			for (const UEdGraphPin* LinkedPin : Pin->LinkedTo)
			{
				if (UJointEdGraphNode* LinkedNode = Cast<UJointEdGraphNode>(LinkedPin->GetOwningNode()))
				{
					ResultNodes.AddUnique(LinkedNode);
				}
			}
		}
	}

	return ResultNodes;
}

TArray<UJointEdGraphNode*> UJointEditorFunctionLibrary::GetConnectedNodesOnOutputPins(UJointEdGraphNode* TargetEdNode, bool bSearchSubNodes)
{
	TArray<UJointEdGraphNode*> ResultNodes;

	if (!TargetEdNode) return ResultNodes;

	TArray<FJointEdPinData> OutputPins = GetOutputPins(TargetEdNode, bSearchSubNodes);

	for (const FJointEdPinData& PinData : OutputPins)
	{
		if (UEdGraphPin* Pin = TargetEdNode->GetPinForPinDataFromHierarchy(PinData))
		{
			for (UEdGraphPin* LinkedPin : Pin->LinkedTo)
			{
				if (UJointEdGraphNode* LinkedNode = Cast<UJointEdGraphNode>(LinkedPin->GetOwningNode()))
				{
					ResultNodes.AddUnique(LinkedNode);
				}
			}
		}
	}

	return ResultNodes;
}

void UJointEditorFunctionLibrary::ModifyObject(UObject* TargetObject)
{
	if (TargetObject)
	{
		TargetObject->Modify();
	}
}

FGameplayTag UJointEditorFunctionLibrary::GetGameplayTagFromString(const FString& TagString)
{
	FGameplayTag ResultTag;

	if (FGameplayTag::IsValidGameplayTagString(TagString))
	{
		ResultTag = FGameplayTag::RequestGameplayTag(FName(*TagString), false);
	}

	return ResultTag;
}

void UJointEditorFunctionLibrary::FireNotification(
	FText NotificationTitleText,
	FText NotificationText,
	EJointMDAdmonitionType AdmonitionType,
	float DurationSeconds,
	bool bReportOnLog
)
{
	FJointEdUtils::FireNotification(NotificationTitleText, NotificationText, AdmonitionType, DurationSeconds, bReportOnLog);
}

#undef LOCTEXT_NAMESPACE
