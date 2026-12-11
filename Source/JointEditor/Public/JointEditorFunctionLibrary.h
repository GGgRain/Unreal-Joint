//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Editor/SharedType/JointEditorSharedTypes.h"
#include "SharedType/JointSharedTypes.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Editor/Slate/Markdown/SJointMDSlate_Admonitions.h"
#include "Node/JointFragment.h"
#include "JointEditorFunctionLibrary.generated.h"

enum class EJointMDAdmonitionType : uint8;
class UJointNodePreset;
class UJointEdGraph;
class UJointEdGraphNode;
class UJointManager;
class UEdGraphNode;
class UEdGraphPin;

/**
 * A Blueprint function library for Joint Editor related utilities.
 */
UCLASS(meta = (JointScriptable))
class JOINTEDITOR_API UJointEditorFunctionLibrary : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()
	
public:
	
	UJointEditorFunctionLibrary();
	
public:

	/** 
	 * Get the Joint Ed Graph Node for the provided Node Guid.
	 */
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static UJointEdGraphNode* GetBaseNodeGraphNodeForNodeGuid(
		const UJointManager* TargetJointManager,
		const FGuid& NodeGuid
	);
	
	/** 
	 * Get the Joint Ed Graph Node for the provided Fragment Node Guid.
	 */
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static UJointEdGraphNode* GetFragmentGraphNodeForNodeGuid(
		const UJointManager* TargetJointManager,
		const FGuid& NodeGuid
	);
	
	/** 
	 * Get the Joint Ed Graph Node for the provided Manager Fragment Node Guid.
	 */
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static UJointEdGraphNode* GetManagerFragmentGraphNodeForNodeGuid(
		const UJointManager* TargetJointManager,
		const FGuid& NodeGuid
	);

	static UEdGraphNode* FindGraphNodeForNodeInstance(const UJointNodeBase* NodeInstance);

	static UJointEdGraphNode* FindGraphNodeWithProvidedNodeInstanceGuid(
		UJointManager* JointManager,
		const FGuid& NodeGuid
	);
	
public:
	
	/**
	 * Add a Joint Ed Graph Node based on the provided node preset to the provided graph.
	 * @param TargetJointManager The target Joint manager that will own the created node.
	 * @param OptionalTargetGraph The target graph to add the node to. If null, it will add to the root graph of the Target Joint Manager.
	 * @param NodePreset The node preset to create the node with.
	 * @param Position The position to place the created node at.
	 * @return Created Joint Ed Graph Node.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static TArray<UJointEdGraphNode*> AddNodePreset(
		UJointManager* TargetJointManager, 
		UEdGraph* OptionalTargetGraph,
		UJointNodePreset* NodePreset,
		const FVector2D Position
	);
	
	/**
	 * Add a base Joint Ed Graph Node to the provided graph.
	 * @param TargetJointManager The target Joint manager that will own the created node.
	 * @param OptionalTargetGraph The target graph to add the node to. If null, it will add to the root graph of the Target Joint Manager.
	 * @param NodeClass The class of the Joint Ed Graph Node to create.
	 * @param NodePosition The position to place the created node at.
	 * @return Created Joint Ed Graph Node.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static UJointEdGraphNode* AddBaseNode(
		UJointManager* TargetJointManager, 
		UEdGraph* OptionalTargetGraph, 
		TSubclassOf<UJointNodeBase> NodeClass,
		const FVector2D NodePosition,
		const FVector2D NodeSize = FVector2D(300.f, 250.f)
	);
	
	/**
	 * Add a sub Joint Ed Graph Node to the provided parent node.
	 * @param TargetJointManager The target Joint manager that will own the created node.
	 * @param ParentEdNode The parent Joint Ed Graph Node to add the sub node to.
	 * @param NodeClass The class of the Joint Ed Graph Node to create.
	 * @return Created Joint Ed Graph Node.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static UJointEdGraphNode* AddFragment(
		UJointManager* TargetJointManager,
		UJointEdGraphNode* ParentEdNode,
		TSubclassOf<UJointNodeBase> NodeClass
	);
	
	/**
	 * Add a manager fragment Joint Ed Graph Node to the provided Joint manager's root graph.
	 * @param TargetJointManager The target Joint manager that will own the created node.
	 * @param NodeClass The class of the Joint Ed Graph Node to create.
	 * @return Created Joint Ed Graph Node.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static UJointEdGraphNode* AddManagerFragment(
		UJointManager* TargetJointManager,
		TSubclassOf<UJointNodeBase> NodeClass
	);
	
public:
	
	/**
	 * Remove the provided Joint Ed Graph Node from its Joint manager.
	 * @param TargetEdNode The target Joint Ed Graph Node to remove.
	 * @return true if the node was successfully removed, false otherwise.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static bool RemoveNode(
		UEdGraphNode* TargetEdNode
	);
	
	/**
	 * Remove Graph Nodes by the provided Node Guids from the Joint manager.
	 * @param TargetJointManager The target Joint manager to remove the nodes from.
	 * @param NodeGuidsToRemove The array of Node Guids to remove.
	 * @return true if the action was successfully executed.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static bool RemoveNodesByGuids(
		UJointManager* TargetJointManager,
		const TArray<FGuid>& NodeGuidsToRemove
	);

public:
	
	/**
	 * Remove the provided Joint Ed Graph from its Joint manager.
	 * This cannot remove the root graph of a Joint manager.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static void RemoveGraph(UJointEdGraph* GraphToRemove);

public:
	
	/**
	 * Get the Joint Node instance from the provided Joint Ed Graph Node, casted to the provided Node Class.
	 */
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities", meta=(DeterminesOutputType="NodeClass"))
	static UJointNodeBase* GetNodeInstanceAs(
		const UJointEdGraphNode* TargetEdNode, 
		const TSubclassOf<UJointNodeBase> NodeClass
	);
	
public:
	
	/**
	 * Set the property that makes the provided Joint Ed Graph Node fit its size to its content.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static void SetBaseNodeFitSizeToContent(UJointEdGraphNode* TargetEdNode, bool bFit = true);
	
	/**
	 * Resize the provided Joint Ed Graph Node to the new size.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static void ResizeNode(UJointEdGraphNode* TargetEdNode, const FVector2D& NewSize);
	
	/**
	 * Get the position of the provided Joint Ed Graph Node.
	 */
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static FVector2D GetNodePosition(const UJointEdGraphNode* TargetEdNode);
	
	/**
	 * Set the position of the provided Joint Ed Graph Node to the new position.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static void SetNodePosition(UJointEdGraphNode* TargetEdNode, const FVector2D& NewPosition);

	/**
	 * Arrange every node of every graph of the Joint manager in columns by their links and sizes (FJointGraphArranger::ArrangeNodes):
	 * each node right of the nodes that link to it, the entry node in its place. One undo step per graph.
	 * The sizes come from an open graph editor; without one they are estimated, and corrected when a graph editor shows the graph.
	 * @param TargetJointManager The Joint manager.
	 * @param LevelSpacingX The gap between two columns.
	 * @param NodeSpacingY The gap between two nodes of a column.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static void AutomaticallyAlignNodesFromEntry(
		UJointManager* TargetJointManager,
		float LevelSpacingX = 120.f,
		float NodeSpacingY = 60.f
	);
	
public:
	
	/**
	 * Get the Joint Ed Node settings from the provided Joint Ed Graph Node.
	 */
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static FJointEdNodeSetting GetEdNodeSettings(UJointEdGraphNode* TargetEdNode);
	
	/**
	 * Get the Joint Ed Node settings from the provided Joint Ed Graph Node.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static void SetEdNodeSettings(
		UJointEdGraphNode* TargetEdNode,
		const FJointEdNodeSetting& NewSettings
	);
	
public:
	
	/**
	 * Set the orientation of the sub node box from the provided Joint Ed Graph Node.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static void SetSubNodeBoxOrientation(
		UJointEdGraphNode* TargetEdNode,
		EOrientation NewOrientation
	);
	
public:

	/**
	 * Connect two pins together.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static void ConnectPins(
		UJointEdGraphNode* ANode,
		FJointEdPinData APin,
		UJointEdGraphNode* BNode,
		FJointEdPinData BPin
	);
	
	/**
	 * Disconnect the provided pin from all its connections.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static void DisconnectPins(
		UJointEdGraphNode* Node,
		FJointEdPinData Pin
	);
	
	/**
	 * Connect the provided pin to the start node of the Joint graph (the root node).
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities")
	static void ConnectToRootNode(
		UJointEdGraphNode* Node,
		FJointEdPinData Pin
	);

	static void MakeConnectionFromTheDraggedPin(
		UEdGraphPin* FromPin,
		UEdGraphNode* ConnectedNode
	);

	static bool TryMakeConnectionBetweenPins(
		UEdGraphPin* FromPin,
		UEdGraphPin* ToPin
	);

	
public:
	
	/**
	 * Get an input pin from the provided Joint Ed Graph Node.
	 */
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static FJointEdPinData GetInputPin(
		UJointEdGraphNode* TargetEdNode,
		int Index = 0,
		bool bSearchSubNodes = false
	);
	
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static TArray<FJointEdPinData> GetInputPins(
		UJointEdGraphNode* TargetEdNode,
		bool bSearchSubNodes = false
	);
	
	/**
  	 * Get an output pin from the provided Joint Ed Graph Node.
	 */
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static FJointEdPinData GetOutputPin(
		UJointEdGraphNode* TargetEdNode,
		int Index = 0,
		bool bSearchSubNodes = false
	);
	
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static TArray<FJointEdPinData> GetOutputPins(
		UJointEdGraphNode* TargetEdNode,
		bool bSearchSubNodes = false
	);
	
public:

	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static UJointEdGraphNode* FindEntryNode(
		UJointManager* TargetJointManager
	);
	
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static TArray<UJointEdGraphNode*> GetConnectedNodesOnInputPins(
		UJointEdGraphNode* TargetEdNode,
		bool bSearchSubNodes = true
	);
	
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static TArray<UJointEdGraphNode*> GetConnectedNodesOnOutputPins(
		UJointEdGraphNode* TargetEdNode,
		bool bSearchSubNodes = true
	);
	
public:
	
	/**
	 * Modify the target object (for undo/redo support, Introduced for the Blueprint)
	 * calling this function will 'save' the current state of the object to the transaction buffer for undo/redo support, so it can restore to this state later.
	 * @note see UObject::Modify for more details.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities", meta=(JointScriptHidden))
	static void ModifyObject(UObject* TargetObject);
	
public:
	
	/**
	 * Get a gameplay tag from the provided string.
	 */
	UFUNCTION(BlueprintPure, Category="Joint Editor Utilities")
	static FGameplayTag GetGameplayTagFromString(const FString& TagString);
	
public:
	
	/**
	 * Fire a notification.
	 */
	UFUNCTION(BlueprintCallable, Category="Joint Editor Utilities", meta=(JointScriptHidden))
	static void FireNotification(
		FText NotificationTitleText,
		FText NotificationText,
		EJointMDAdmonitionType AdmonitionType = EJointMDAdmonitionType::Info,
		float DurationSeconds = 5.f,
		bool bReportOnLog = true
	);
	
};
