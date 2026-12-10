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
#include "EdGraphNode_Comment.h"
#include "Editor/Layout/JointGraphArranger.h"
#include "JointEdGraphNode_Tunnel.h"
#include "JointEdUtils.h"
#include "JointManager.h"
#include "Editor/Text/JointPinNames.h"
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
			TEXT("BoundGraph"),
			TEXT("SavedViewOffset"),
			TEXT("SavedZoomAmount"),
			TEXT("OutputSourceNode"),
			TEXT("InputSinkNode"),
			TEXT("ConnectedNodes"),
			//The side of a tunnel is written as "tunnel".
			TEXT("bCanHaveInputs"),
			TEXT("bCanHaveOutputs"),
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
			//The layout's reroutes are a part of their links ("via"), not nodes of the document.
			if (!EdNode || FJointGraphArranger::IsLayoutReroute(EdNode)) return;

			const FString Kind = GetKind(EdNode);
			FString Id;

			//Ids chosen by the author of the applied text are stored on the graph. They take precedence over the generated ids.
			const UJointEdGraph* Graph = Cast<UJointEdGraph>(EdNode->GetGraph());
			const FString StoredId = Graph ? Graph->FindNodeTextId(EdNode->NodeGuid) : FString();

			if (!StoredId.IsEmpty() && !UsedIds.Contains(StoredId))
			{
				Id = StoredId;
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

			//The data the format that wrote the node keeps on it.
			if (const UJointEdGraph* RecordGraph = Cast<UJointEdGraph>(EdNode->GetGraph()))
			{
				if (const FJointNodeRecord* Record = RecordGraph->FindNodeRecord(EdNode->NodeGuid); Record && Record->Meta.Num() > 0) Node.Meta = Record->Meta;
			}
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

					FJointTextPins Pins;
					for (const FJointEdPinData& Data : Composite->PinData)
					{
						(Data.Direction == EGPD_Input ? Pins.In : Pins.Out).Add(Data.PinName.ToString());
					}
					Node.Pins = Pins;
				}
				else if (const UJointEdGraphNode_Tunnel* Tunnel = Cast<UJointEdGraphNode_Tunnel>(JointEdNode))
				{
					Node.Tunnel = Tunnel->bCanHaveOutputs ? JointTextTunnel::Entry : JointTextTunnel::Exit;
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

			//The nodes a comment box goes around: the nodes inside it.
			if (const UEdGraphNode_Comment* CommentNode = Cast<UEdGraphNode_Comment>(EdNode))
			{
				TArray<FString> Ids;
				for (const UEdGraphNode* Inside : FJointGraphArranger::GetNodesInComment(CommentNode))
				{
					if (const FString* InsideId = EdNodeIds.Find(Inside)) Ids.Add(*InsideId);
				}
				if (Ids.Num() > 0) Node.Wraps = Ids;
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

		/** The node the pin belongs to (a fragment when the pin comes from one), and the pin's name (FJointPinNames). */
		bool ResolvePin(const UEdGraphPin* Pin, FString& OutNodeId, FString& OutPinName) const
		{
			const FString* NodeId = EdNodeIds.Find(FJointPinNames::GetDataOwner(Pin));
			if (!NodeId) return false;

			OutNodeId = *NodeId;
			OutPinName = FJointPinNames::GetPinName(Pin);
			return true;
		}

		void BuildLinks(const UJointEdGraph* Graph, TArray<FJointTextLink>& OutLinks) const
		{
			for (const UEdGraphNode* EdNode : Graph->Nodes)
			{
				//The links out of the layout's reroutes are written as the links they are a part of.
				if (!EdNode || FJointGraphArranger::IsLayoutReroute(EdNode)) continue;

				for (const UEdGraphPin* Pin : EdNode->Pins)
				{
					if (!Pin || Pin->Direction != EGPD_Output) continue;

					for (UEdGraphPin* Linked : Pin->LinkedTo)
					{
						if (!Linked) continue;

						//A link through the layout's reroutes ends where they lead; their positions are its points.
						TArray<UEdGraphNode*> Reroutes;
						const UEdGraphPin* LinkedPin = FJointGraphArranger::FollowRoute(Linked, &Reroutes);
						if (!LinkedPin) LinkedPin = Linked;

						FJointTextLink Link;

						if (Options.bIncludeLayout && Reroutes.Num() > 0 && LinkedPin != Linked)
						{
							TArray<FVector2D> Points;
							for (const UEdGraphNode* Reroute : Reroutes) Points.Add(FVector2D(Reroute->NodePosX, Reroute->NodePosY));
							Link.Via = Points;
						}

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
			if (EdNode && !FJointGraphArranger::IsLayoutReroute(EdNode)) TextGraph.Nodes.Add(Writer.BuildNode(EdNode, true));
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
