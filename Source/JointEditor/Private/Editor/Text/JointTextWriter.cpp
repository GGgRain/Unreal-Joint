//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Text/JointTextWriter.h"

#include "EdGraphNode_Comment.h"
#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointEdGraphNode_Composite.h"
#include "JointEdGraphNode_Connector.h"
#include "JointEdGraphNode_Foundation.h"
#include "JointEdGraphNode_Fragment.h"
#include "JointEdGraphNode_Manager.h"
#include "JointEdGraphNode_Reroute.h"
#include "JointEdGraphNode_Tunnel.h"
#include "JointEdUtils.h"
#include "JointManager.h"
#include "Editor/Text/JointPropertyCodec.h"
#include "Node/JointFragment.h"
#include "Node/JointNodeBase.h"

namespace JointTextWriterHelpers
{
	/**
	 * Editor node properties that the text format does not write:
	 * the structure (written as fragments and links), the node instance (written as props), the derived pins, the view state and the script linkage.
	 */
	const TSet<FName>& GetExcludedEdProperties()
	{
		static const TSet<FName> Excluded = {
			TEXT("NodeInstance"),
			TEXT("ClassData"),
			TEXT("NodeClassData"),
			TEXT("ParentNode"),
			TEXT("SubNodes"),
			TEXT("PinData"),
			TEXT("ExternalSourceEntry"),
			TEXT("BoundGraph"),
			TEXT("SavedViewOffset"),
			TEXT("SavedZoomAmount"),
			TEXT("OutputSourceNode"),
			TEXT("InputSinkNode"),
			TEXT("ConnectedNodes"),
		};

		return Excluded;
	}

	/**
	 * Properties declared by the editor node classes (below UEdGraphNode). Position, size and comment are written by the dedicated fields.
	 */
	bool IsEdProperty(const FProperty* Property)
	{
		const UClass* OwnerClass = Property ? Property->GetOwnerClass() : nullptr;

		if (!OwnerClass || OwnerClass == UEdGraphNode::StaticClass() || !OwnerClass->IsChildOf(UEdGraphNode::StaticClass())) return false;

		if (Property->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated)) return false;

		return !GetExcludedEdProperties().Contains(Property->GetFName());
	}

	FString GetKind(const UEdGraphNode* EdNode)
	{
		if (!EdNode) return JointTextNodeKind::Unknown;

		//Composite derives from tunnel - check it first.
		if (EdNode->IsA<UJointEdGraphNode_Composite>()) return JointTextNodeKind::Composite;
		if (EdNode->IsA<UJointEdGraphNode_Tunnel>()) return JointTextNodeKind::Tunnel;
		if (EdNode->IsA<UJointEdGraphNode_Connector>()) return JointTextNodeKind::Connector;
		if (EdNode->IsA<UJointEdGraphNode_Reroute>()) return JointTextNodeKind::Reroute;
		if (EdNode->IsA<UJointEdGraphNode_Manager>()) return JointTextNodeKind::Manager;
		if (EdNode->IsA<UJointEdGraphNode>()) return JointTextNodeKind::Node;
		if (EdNode->IsA<UEdGraphNode_Comment>()) return JointTextNodeKind::Comment;
		return JointTextNodeKind::Unknown;
	}

	FString GetReadableClassName(const UClass* Class)
	{
		FString Name = Class ? Class->GetName() : TEXT("Node");
		Name.RemoveFromEnd(TEXT("_C"));
		return Name;
	}

	struct FWriter
	{
		const FJointTextExportOptions& Options;
		FJointTextExportContext& Context;

		/** Text ids of every editor node of the manager, including the fragments. */
		TMap<const UEdGraphNode*, FString> EdNodeIds;
		TSet<FString> UsedIds;

		FWriter(const FJointTextExportOptions& InOptions, FJointTextExportContext& InContext)
			: Options(InOptions)
			, Context(InContext)
		{
		}

		void Warn(const FString& Message) const
		{
			Context.Messages.Emplace(EJointScriptMessageSeverity::Warning, Message);
		}

		/**
		 * Ids are made from the class name and the guid, so they are stable across exports and don't shift when other nodes are added or removed.
		 */
		FString MakeUniqueId(const FString& BaseName, const FGuid& Guid)
		{
			const FString GuidDigits = Guid.ToString(EGuidFormats::Digits).ToLower();

			for (const int32 Length : {8, 12, 32})
			{
				const FString Candidate = BaseName + TEXT("_") + GuidDigits.Left(Length);
				if (!UsedIds.Contains(Candidate)) return Candidate;
			}

			for (int32 Suffix = 2;; ++Suffix)
			{
				const FString Candidate = FString::Printf(TEXT("%s_%s_%d"), *BaseName, *GuidDigits, Suffix);
				if (!UsedIds.Contains(Candidate)) return Candidate;
			}
		}

		void AssignIds(UEdGraphNode* EdNode)
		{
			if (!EdNode) return;

			const FString Kind = GetKind(EdNode);
			FString Id;

			//Ids chosen by the author of the applied text are stored on the graph. They take precedence over the generated ids.
			const UJointEdGraph* Graph = Cast<UJointEdGraph>(EdNode->GetGraph());
			const FString* StoredId = Graph ? Graph->NodeTextIds.Find(EdNode->NodeGuid) : nullptr;

			if (StoredId && !StoredId->IsEmpty() && !UsedIds.Contains(*StoredId))
			{
				Id = *StoredId;
			}
			else if (Kind == JointTextNodeKind::Manager && !UsedIds.Contains(TEXT("manager")))
			{
				Id = TEXT("manager");
			}
			else if (Kind == JointTextNodeKind::Node)
			{
				const UJointNodeBase* NodeInstance = CastChecked<UJointEdGraphNode>(EdNode)->GetCastedNodeInstance();
				const FGuid Guid = NodeInstance && NodeInstance->GetNodeGuid().IsValid() ? NodeInstance->GetNodeGuid() : EdNode->NodeGuid;
				Id = MakeUniqueId(GetReadableClassName(NodeInstance ? NodeInstance->GetClass() : nullptr), Guid);
			}
			else
			{
				Id = MakeUniqueId(Kind, EdNode->NodeGuid);
			}

			UsedIds.Add(Id);
			EdNodeIds.Add(EdNode, Id);

			if (UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(EdNode))
			{
				if (const UJointNodeBase* NodeInstance = JointEdNode->GetCastedNodeInstance())
				{
					Context.NodeIds.Add(NodeInstance, Id);
				}

				for (UJointEdGraphNode* SubNode : JointEdNode->SubNodes) AssignIds(SubNode);
			}
		}

		static TSubclassOf<UJointEdGraphNode> GetDefaultEdClass(const UJointNodeBase* NodeInstance)
		{
			if (TSubclassOf<UJointEdGraphNode> EdClass = FJointEdUtils::FindEdClassForNode(FJointEdUtils::FindClassDataForNodeClass(NodeInstance->GetClass())))
			{
				return EdClass;
			}

			//Same fallback as the node creation.
			return NodeInstance->IsA<UJointFragment>() ? UJointEdGraphNode_Fragment::StaticClass() : UJointEdGraphNode_Foundation::StaticClass();
		}

		FJointTextNode BuildNode(UEdGraphNode* EdNode, const bool bIsTopLevel)
		{
			FJointTextNode Node;
			Node.Id = EdNodeIds.FindRef(EdNode);
			Node.Kind = GetKind(EdNode);
			Node.Comment = EdNode->NodeComment;
			Node.Ed = FJointPropertyCodec::ExportObjectDelta(EdNode, EdNode->GetClass()->GetDefaultObject(), &IsEdProperty, Context);

			if (UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(EdNode))
			{
				if (Node.Kind == JointTextNodeKind::Node)
				{
					if (const UJointNodeBase* NodeInstance = JointEdNode->GetCastedNodeInstance())
					{
						Node.Class = NodeInstance->GetClass()->GetPathName();
						Node.Guid = NodeInstance->GetNodeGuid();
						Node.Props = FJointPropertyCodec::ExportObjectDelta(NodeInstance, NodeInstance->GetClass()->GetDefaultObject(), &FJointPropertyCodec::IsEditableInstanceProperty, Context);

						if (JointEdNode->GetClass() != GetDefaultEdClass(NodeInstance))
						{
							Node.EdClass = JointEdNode->GetClass()->GetPathName();
						}
					}
					else
					{
						Node.Class = JointEdNode->NodeClassData.GetClassName();
						Context.Messages.Emplace(EJointScriptMessageSeverity::Error,
							FString::Printf(TEXT("Node [%s] has no node instance (class: %s). Only its class name is written."), *Node.Id, *Node.Class));
					}
				}

				if (const UJointEdGraphNode_Composite* Composite = Cast<UJointEdGraphNode_Composite>(JointEdNode))
				{
					Node.Graph = Composite->BoundGraph ? Composite->BoundGraph->GetName() : FString();
				}

				for (UJointEdGraphNode* SubNode : JointEdNode->SubNodes)
				{
					if (SubNode) Node.Fragments.Add(BuildNode(SubNode, false));
				}
			}
			else if (Node.Kind == JointTextNodeKind::Unknown)
			{
				Node.Class = EdNode->GetClass()->GetPathName();
				Warn(FString::Printf(TEXT("Editor node [%s] of class [%s] is not a Joint node type. Only its class is written."), *Node.Id, *Node.Class));
			}

			if (bIsTopLevel && Options.bIncludeLayout)
			{
				FJointTextLayout Layout;
				Layout.X = EdNode->NodePosX;
				Layout.Y = EdNode->NodePosY;

				if (EdNode->NodeWidth > 0 && EdNode->NodeHeight > 0)
				{
					Layout.Size = FVector2D(EdNode->NodeWidth, EdNode->NodeHeight);
				}

				Node.Layout = Layout;
			}

			return Node;
		}

		/**
		 * Pins of the fragments are replicated on their parent-most node. Resolve the node the pin data belongs to, and its pin name.
		 * Pin names that appear more than once on the same node and direction get a '#index' suffix.
		 */
		bool ResolvePin(const UEdGraphPin* Pin, FString& OutNodeId, FString& OutPinName) const
		{
			UEdGraphNode* PinOwner = Pin->GetOwningNode();
			UEdGraphNode* DataOwner = PinOwner;

			if (UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(PinOwner))
			{
				TArray<UJointEdGraphNode*> Candidates = {JointEdNode};
				Candidates.Append(JointEdNode->GetAllSubNodesInHierarchy());

				for (UJointEdGraphNode* Candidate : Candidates)
				{
					if (Candidate && Candidate->CheckPinIsOriginatedFromThis(Pin))
					{
						DataOwner = Candidate;
						break;
					}
				}
			}

			const FString* NodeId = EdNodeIds.Find(DataOwner);
			if (!NodeId) return false;

			OutNodeId = *NodeId;
			OutPinName = Pin->PinName.ToString();

			int32 SameNameCount = 0;
			int32 PinIndex = 0;

			if (UJointEdGraphNode* JointDataOwner = Cast<UJointEdGraphNode>(DataOwner); JointDataOwner && JointDataOwner->CheckPinIsOriginatedFromThis(Pin))
			{
				for (const FJointEdPinData& Data : JointDataOwner->GetPinDataFromThis())
				{
					if (Data.PinName != Pin->PinName || Data.Direction != Pin->Direction) continue;
					if (Data.ImplementedPinId == Pin->PinId) PinIndex = SameNameCount;
					++SameNameCount;
				}
			}
			else
			{
				for (const UEdGraphPin* OtherPin : PinOwner->Pins)
				{
					if (!OtherPin || OtherPin->PinName != Pin->PinName || OtherPin->Direction != Pin->Direction) continue;
					if (OtherPin == Pin) PinIndex = SameNameCount;
					++SameNameCount;
				}
			}

			if (SameNameCount > 1) OutPinName += FString::Printf(TEXT("#%d"), PinIndex);

			return true;
		}

		void BuildLinks(const UJointEdGraph* Graph, TArray<FJointTextLink>& OutLinks) const
		{
			for (const UEdGraphNode* EdNode : Graph->Nodes)
			{
				if (!EdNode) continue;

				for (const UEdGraphPin* Pin : EdNode->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Output) continue;

					for (const UEdGraphPin* LinkedPin : Pin->LinkedTo)
					{
						if (!LinkedPin) continue;

						FJointTextLink Link;

						if (!ResolvePin(Pin, Link.From, Link.FromPin) || !ResolvePin(LinkedPin, Link.To, Link.ToPin))
						{
							Warn(FString::Printf(TEXT("Skipped a link of pin [%s] on [%s]: the linked node is not a part of the exported graphs."),
								*Pin->PinName.ToString(), *EdNode->GetName()));
							continue;
						}

						OutLinks.Add(Link);
					}
				}
			}
		}

		static FString GetGraphId(const UJointEdGraph* Graph)
		{
			return Graph->IsRootGraph() ? FString(JointTextFormat::RootGraphId) : Graph->GetName();
		}
	};
}

bool FJointTextWriter::BuildDocument(
	UJointManager* Manager,
	const FJointTextExportOptions& Options,
	FJointTextExportContext& Context,
	FJointTextDocument& OutDocument,
	TMap<FString, UEdGraphNode*>* OutNodesById)
{
	UJointEdGraph* RootGraph = Manager ? Manager->GetJointGraphAs<UJointEdGraph>() : nullptr;

	if (!RootGraph) return false;

	TArray<UJointEdGraph*> Graphs = {RootGraph};
	Graphs.Append(RootGraph->GetAllSubGraphsRecursively());

	JointTextWriterHelpers::FWriter Writer(Options, Context);

	//Assign every id first - properties and links can refer to any node of any graph.
	for (const UJointEdGraph* Graph : Graphs)
	{
		if (!Graph) continue;
		for (UEdGraphNode* EdNode : Graph->Nodes) Writer.AssignIds(EdNode);
	}

	OutDocument = FJointTextDocument();
	OutDocument.Asset = Manager->GetPackage()->GetName();
	OutDocument.Props = FJointPropertyCodec::ExportObjectDelta(Manager, Manager->GetClass()->GetDefaultObject(), &FJointPropertyCodec::IsEditableInstanceProperty, Context);

	for (const UJointEdGraph* Graph : Graphs)
	{
		if (!Graph) continue;

		FJointTextGraph& TextGraph = OutDocument.Graphs.AddDefaulted_GetRef();
		TextGraph.Id = JointTextWriterHelpers::FWriter::GetGraphId(Graph);

		for (UEdGraphNode* EdNode : Graph->Nodes)
		{
			if (EdNode) TextGraph.Nodes.Add(Writer.BuildNode(EdNode, true));
		}

		Writer.BuildLinks(Graph, TextGraph.Links);
	}

	if (OutNodesById)
	{
		OutNodesById->Reset();
		for (const TPair<const UEdGraphNode*, FString>& Pair : Writer.EdNodeIds) OutNodesById->Add(Pair.Value, const_cast<UEdGraphNode*>(Pair.Key));
	}

	return true;
}

FString FJointTextWriter::GetNodeKind(const UEdGraphNode* EdNode)
{
	return JointTextWriterHelpers::GetKind(EdNode);
}

bool FJointTextWriter::IsEdProperty(const FProperty* Property)
{
	return JointTextWriterHelpers::IsEdProperty(Property);
}
