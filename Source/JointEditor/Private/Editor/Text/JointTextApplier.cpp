//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Text/JointTextApplier.h"

#include "EdGraphNode_Comment.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointEdGraphNode_Composite.h"
#include "JointEdGraphNode_Connector.h"
#include "JointEdGraphNode_Reroute.h"
#include "JointEdGraphSchemaActions.h"
#include "JointEditorFunctionLibrary.h"
#include "JointEdGraphNode_Foundation.h"
#include "JointEdGraphNode_Fragment.h"
#include "JointEdUtils.h"
#include "JointManager.h"
#include "ScopedTransaction.h"
#include "Dom/JsonValue.h"
#include "Editor/Layout/JointGraphArranger.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Editor/Text/JointPinNames.h"
#include "Editor/Text/JointPropertyCodec.h"
#include "Editor/Text/JointTextWriter.h"
#include "Internationalization/TextNamespaceUtil.h"
#include "Internationalization/TextPackageNamespaceUtil.h"
#include "Node/JointFragment.h"
#include "Node/JointNodeBase.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"

#define LOCTEXT_NAMESPACE "JointTextApplier"

namespace JointTextApplierHelpers
{
	/** Distance of a comment box written without a layout from the nodes (the nodes are placed by FJointGraphArranger). */
	constexpr int32 AutoLayoutSpacingX = 500;

	bool JsonValueEquals(const TSharedPtr<FJsonValue>& A, const TSharedPtr<FJsonValue>& B);

	/**
	 * Semantic JSON equality: numbers compare by value (the text may write 0.2 where the export writes the number string "0.2"), object key order is ignored.
	 * A missing object and an empty object are equal - both mean "everything is default".
	 */
	bool JsonObjectEquals(const TSharedPtr<FJsonObject>& A, const TSharedPtr<FJsonObject>& B)
	{
		const int32 CountA = A.IsValid() ? A->Values.Num() : 0;
		const int32 CountB = B.IsValid() ? B->Values.Num() : 0;

		if (CountA != CountB) return false;
		if (CountA == 0) return true;

		for (const auto& Pair : A->Values)
		{
			if (!JsonValueEquals(Pair.Value, B->TryGetField(FString(*Pair.Key)))) return false;
		}

		return true;
	}

	/**
	 * Whether a text written without a key is the current localizable text. The apply keeps the key of the current text then, so nothing would change.
	 */
	bool IsSameTextWithoutKey(const TSharedPtr<FJsonValue>& Written, const TSharedPtr<FJsonValue>& Current)
	{
		const TSharedPtr<FJsonObject>* CurrentText;
		FString CurrentSource;
		if (!Current->TryGetObject(CurrentText) || !(*CurrentText)->TryGetStringField(TEXT("$text"), CurrentSource) || !(*CurrentText)->HasField(TEXT("key"))) return false;

		FString Source;
		const TSharedPtr<FJsonObject>* WrittenText;

		if (Written->Type == EJson::String)
		{
			Source = Written->AsString();
		}
		else if (!Written->TryGetObject(WrittenText) || !(*WrittenText)->TryGetStringField(TEXT("$text"), Source)
			|| (*WrittenText)->Values.Num() != 1)
		{
			return false;
		}

		return Source.Equals(CurrentSource, ESearchCase::CaseSensitive);
	}

	/** A is the written value, B the current one. */
	bool JsonValueEquals(const TSharedPtr<FJsonValue>& A, const TSharedPtr<FJsonValue>& B)
	{
		if (!A.IsValid() || !B.IsValid()) return A.IsValid() == B.IsValid();
		if (IsSameTextWithoutKey(A, B)) return true;

		double NumberA = 0;
		double NumberB = 0;

		if (A->Type == EJson::Number && B->Type == EJson::Number) return A->TryGetNumber(NumberA) && B->TryGetNumber(NumberB) && NumberA == NumberB;
		if (A->Type != B->Type) return false;

		switch (A->Type)
		{
		case EJson::Null: return true;
		case EJson::Boolean: return A->AsBool() == B->AsBool();
		case EJson::String: return A->AsString().Equals(B->AsString(), ESearchCase::CaseSensitive);
		case EJson::Object: return JsonObjectEquals(A->AsObject(), B->AsObject());
		case EJson::Array:
			{
				const TArray<TSharedPtr<FJsonValue>>& ArrayA = A->AsArray();
				const TArray<TSharedPtr<FJsonValue>>& ArrayB = B->AsArray();

				if (ArrayA.Num() != ArrayB.Num()) return false;

				for (int32 Index = 0; Index < ArrayA.Num(); ++Index)
				{
					if (!JsonValueEquals(ArrayA[Index], ArrayB[Index])) return false;
				}

				return true;
			}
		default: return false;
		}
	}

	FString LinkKey(const FJointTextLink& Link)
	{
		auto EscapePart = [](const FString& Part)
		{
			return Part.Replace(TEXT("%"), TEXT("%25")).Replace(TEXT("|"), TEXT("%7C"));
		};
		return EscapePart(Link.From) + TEXT("|") + EscapePart(Link.FromPin) + TEXT("|") + EscapePart(Link.To) + TEXT("|") + EscapePart(Link.ToPin);
	}

	struct FNodeInfo
	{
		const FJointTextNode* Node = nullptr;
		FString GraphId;
		FString ParentId;
	};

	struct FApplier
	{
		UJointManager* Manager;
		const FJointTextDocument& Document;
		const FJointTextApplyOptions& Options;

		FJointScriptResult Result = FJointScriptResult::Success();
		TArray<TSharedPtr<FJsonValue>> Operations;

		TMap<FString, UJointEdGraph*> GraphsById;

		/** State of the manager before the apply, as a document. */
		FJointTextDocument CurrentDocument;
		TMap<FString, UEdGraphNode*> CurrentNodesById;
		TMap<const UEdGraphNode*, FString> CurrentIdByNode;
		TMap<FString, FNodeInfo> CurrentInfoById;

		/** Nodes of the applied document. */
		TMap<FString, FNodeInfo> TextInfoById;
		TArray<FString> TextOrder;

		TMap<FString, UEdGraphNode*> MatchedNodes;
		TMap<FString, UClass*> NodeClasses;
		TArray<FString> NodesToCreate;
		TArray<UEdGraphNode*> NodesToRemove;

		/** Editor node of every text id after the creation. */
		TMap<FString, UEdGraphNode*> NodesById;
		TArray<FString> NodesToPlace;

		/** Nodes created without a size: fitted to their content before the nodes are placed. */
		TArray<FString> NodesToFit;

		/** Comment boxes written without a layout whose wrapped nodes changed: fitted around them after the nodes are placed. */
		TSet<FString> CommentsToFit;

		/** The composite node of each sub graph of the document. */
		TMap<FString, FString> CompositeOfGraph;

		/** The sub graphs the document gives another id, by their new id. Their composite nodes are kept. */
		TMap<FString, UJointEdGraph*> GraphRenames;

		/** The current id of a renamed graph -> its id in the document. */
		TMap<FString, FString> CurrentGraphToDocument;

		/** The sub graphs the document adds. Each is made with its composite node, with its entry and exit tunnel nodes. */
		TSet<FString> NewGraphs;

		/** The tunnel nodes of the new graphs: "<graph>|entry" or "<graph>|exit" -> text id. */
		TMap<FString, FString> NewTunnels;

		/** The sub graphs removed with their composite nodes (and the graphs in them). Their nodes go with them. */
		TSet<const UEdGraph*> RemovedGraphs;

		FApplier(UJointManager* InManager, const FJointTextDocument& InDocument, const FJointTextApplyOptions& InOptions)
			: Manager(InManager)
			, Document(InDocument)
			, Options(InOptions)
		{
		}

		void Error(const FString& Message)
		{
			Result.Messages.Emplace(EJointScriptMessageSeverity::Error, Message);
		}

		void Warn(const FString& Message)
		{
			Result.Messages.Emplace(EJointScriptMessageSeverity::Warning, Message);
		}

		bool HasErrors() const
		{
			return Result.CountMessages(EJointScriptMessageSeverity::Error) > 0;
		}

		TSharedRef<FJsonObject> AddOperation(const TCHAR* Operation, const FString& Id)
		{
			TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
			Object->SetStringField(TEXT("op"), Operation);
			Object->SetStringField(TEXT("id"), Id);
			Operations.Add(MakeShared<FJsonValueObject>(Object));
			return Object;
		}

		FString GetPackagePath() const
		{
			return Manager->GetPackage()->GetName();
		}

		FGuid GetDeterministicGuid(const FString& Id) const
		{
			return FJointPropertyCodec::MakeDeterministicGuid(GetPackagePath() + TEXT("|") + Id);
		}

		static void IndexNodes(const TArray<FJointTextNode>& Nodes, const FString& GraphId, const FString& ParentId, TMap<FString, FNodeInfo>& OutInfo, TArray<FString>* OutOrder)
		{
			for (const FJointTextNode& Node : Nodes)
			{
				OutInfo.Add(Node.Id, FNodeInfo{&Node, GraphId, ParentId});
				if (OutOrder) OutOrder->Add(Node.Id);
				IndexNodes(Node.Fragments, GraphId, Node.Id, OutInfo, OutOrder);
			}
		}

		/** Current id of a matched text node (the same as the text id unless it was matched by guid). */
		FString GetCurrentId(const FString& TextId) const
		{
			const UEdGraphNode* const* Matched = MatchedNodes.Find(TextId);
			return Matched ? CurrentIdByNode.FindRef(*Matched) : FString();
		}

		//------------------------------------------------------------------------------------------------------------
		// Preparation

		bool Prepare()
		{
			UJointEdGraph* RootGraph = Manager->GetJointGraphAs<UJointEdGraph>();

			if (!RootGraph)
			{
				Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
				Error(FString::Printf(TEXT("Joint manager [%s] has no Joint graph."), *Manager->GetPathName()));
				return false;
			}

			GraphsById.Add(JointTextFormat::RootGraphId, RootGraph);
			for (UJointEdGraph* SubGraph : RootGraph->GetAllSubGraphsRecursively()) GraphsById.Add(SubGraph->GetName(), SubGraph);

			if (Document.Asset != GetPackagePath() && !Options.bAllowAssetMismatch)
			{
				Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
				Error(FString::Printf(TEXT("The document is for [%s], not [%s]. Set bAllowAssetMismatch to apply it to another manager."), *Document.Asset, *GetPackagePath()));
				return false;
			}

			FJointTextExportOptions ExportOptions;
			FJointTextExportContext ExportContext;
			FJointTextWriter::BuildDocument(Manager, ExportOptions, ExportContext, CurrentDocument, &CurrentNodesById);

			for (const TPair<FString, UEdGraphNode*>& Pair : CurrentNodesById) CurrentIdByNode.Add(Pair.Value, Pair.Key);
			for (const FJointTextGraph& Graph : CurrentDocument.Graphs) IndexNodes(Graph.Nodes, Graph.Id, FString(), CurrentInfoById, nullptr);

			PrepareGraphs();

			for (const FJointTextGraph& Graph : Document.Graphs) IndexNodes(Graph.Nodes, Graph.Id, FString(), TextInfoById, &TextOrder);

			return !HasErrors();
		}

		static bool IsValidGraphId(const FString& Id)
		{
			return !Id.IsEmpty() && Id != JointTextFormat::RootGraphId && FName::IsValidXName(Id, INVALID_OBJECTNAME_CHARACTERS);
		}

		/**
		 * Which sub graphs of the document are kept, renamed or added. A sub graph is identified by its composite node:
		 * a kept composite node keeps its graph (under the id the document gives it), a new composite node makes a new graph.
		 */
		void PrepareGraphs()
		{
			TMap<FString, FString> CurrentCompositeOfGraph;

			for (const FJointTextGraph& Graph : CurrentDocument.Graphs)
			{
				for (const FJointTextNode& Node : Graph.Nodes)
				{
					if (Node.Kind == JointTextNodeKind::Composite && !Node.Graph.IsEmpty()) CurrentCompositeOfGraph.Add(Node.Graph, Node.Id);
				}
			}

			for (const FJointTextGraph& Graph : Document.Graphs)
			{
				for (const FJointTextNode& Node : Graph.Nodes)
				{
					if (Node.Kind == JointTextNodeKind::Composite && !Node.Graph.IsEmpty()) CompositeOfGraph.Add(Node.Graph, Node.Id);
				}
			}

			auto Fail = [this](const FString& Message)
			{
				Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
				Error(Message);
			};

			//A kept composite node whose graph has another id in the document: the graph is renamed.
			for (const TPair<FString, FString>& Pair : CompositeOfGraph)
			{
				const UJointEdGraphNode_Composite* Existing = Cast<UJointEdGraphNode_Composite>(CurrentNodesById.FindRef(Pair.Value));
				if (!Existing || !Existing->BoundGraph || Existing->BoundGraph->GetName() == Pair.Key) continue;

				if (!IsValidGraphId(Pair.Key))
				{
					Fail(FString::Printf(TEXT("[%s] graph id [%s] is not a valid object name."), *Pair.Value, *Pair.Key));
				}
				else if (GraphsById.Contains(Pair.Key))
				{
					Fail(FString::Printf(TEXT("[%s] renames its graph [%s] to [%s], but [%s] is the graph of another composite node. Rename one at a time."),
						*Pair.Value, *Existing->BoundGraph->GetName(), *Pair.Key, *Pair.Key));
				}
				else
				{
					GraphRenames.Add(Pair.Key, Cast<UJointEdGraph>(Existing->BoundGraph));
					CurrentGraphToDocument.Add(Existing->BoundGraph->GetName(), Pair.Key);
				}
			}

			for (const TPair<FString, UJointEdGraph*>& Pair : GraphRenames) GraphsById.Add(Pair.Key, Pair.Value);

			for (const FJointTextGraph& Graph : Document.Graphs)
			{
				if (Graph.Id == JointTextFormat::RootGraphId) continue;

				const FString CompositeId = CompositeOfGraph.FindRef(Graph.Id);

				if (GraphsById.Contains(Graph.Id))
				{
					//An existing graph belongs to its composite node. Another composite node can't take it.
					const FString* CurrentComposite = CurrentCompositeOfGraph.Find(Graph.Id);
					if (!GraphRenames.Contains(Graph.Id) && CurrentComposite && *CurrentComposite != CompositeId)
					{
						Fail(FString::Printf(TEXT("Graph [%s] is the graph of [%s], not of [%s]. Give the graph of [%s] another id."), *Graph.Id, **CurrentComposite, *CompositeId, *CompositeId));
					}
					continue;
				}

				if (Cast<UJointEdGraphNode_Composite>(CurrentNodesById.FindRef(CompositeId)))
				{
					Fail(FString::Printf(TEXT("Graph [%s] does not exist."), *Graph.Id));
				}
				else if (!IsValidGraphId(Graph.Id))
				{
					Fail(FString::Printf(TEXT("Graph id [%s] is not a valid object name."), *Graph.Id));
				}
				else
				{
					NewGraphs.Add(Graph.Id);
				}
			}
		}

		/** The id a graph of the current state has in the document. */
		FString ToDocumentGraphId(const FString& CurrentGraphId) const
		{
			const FString* Renamed = CurrentGraphToDocument.Find(CurrentGraphId);
			return Renamed ? *Renamed : CurrentGraphId;
		}

		//------------------------------------------------------------------------------------------------------------
		// Matching and validation

		UClass* ResolveNodeClass(const FNodeInfo& Info)
		{
			const FJointTextNode& Node = *Info.Node;
			UClass* Class = Node.Class.IsEmpty() ? nullptr : LoadObject<UClass>(nullptr, *Node.Class, nullptr, LOAD_NoWarn | LOAD_Quiet);

			if (!Class || !Class->IsChildOf(UJointNodeBase::StaticClass()) || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated))
			{
				Error(FString::Printf(TEXT("[%s] class [%s] is not a concrete Joint node class. See the catalog for the node classes."), *Node.Id, *Node.Class));
				return nullptr;
			}

			const bool bIsFragmentClass = Class->IsChildOf(UJointFragment::StaticClass());

			if (Info.ParentId.IsEmpty() && bIsFragmentClass)
			{
				Error(FString::Printf(TEXT("[%s] fragment class [%s] can't be a top level node. Put it in the fragments of a node."), *Node.Id, *Node.Class));
				return nullptr;
			}

			if (!Info.ParentId.IsEmpty() && !bIsFragmentClass)
			{
				Error(FString::Printf(TEXT("[%s] class [%s] is not a fragment class, so it can't be in fragments."), *Node.Id, *Node.Class));
				return nullptr;
			}

			return Class;
		}

		UEdGraphNode* FindManagerNode() const
		{
			for (const TPair<FString, UEdGraphNode*>& Pair : CurrentNodesById)
			{
				if (FJointTextWriter::GetNodeKind(Pair.Value) == JointTextNodeKind::Manager && Pair.Value->GetGraph() == GraphsById.FindRef(JointTextFormat::RootGraphId))
				{
					return Pair.Value;
				}
			}

			return nullptr;
		}

		void Match()
		{
			TMap<FGuid, UEdGraphNode*> NodesByInstanceGuid;

			for (const TPair<FString, UEdGraphNode*>& Pair : CurrentNodesById)
			{
				const UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(Pair.Value);
				const UJointNodeBase* NodeInstance = JointEdNode ? JointEdNode->GetCastedNodeInstance() : nullptr;
				if (NodeInstance) NodesByInstanceGuid.Add(NodeInstance->GetNodeGuid(), Pair.Value);
			}

			TSet<const UEdGraphNode*> ClaimedNodes;

			for (const FString& Id : TextOrder)
			{
				const FNodeInfo& Info = TextInfoById[Id];
				const FJointTextNode& Node = *Info.Node;

				UEdGraphNode* Existing = nullptr;

				if (Node.Kind == JointTextNodeKind::Manager)
				{
					if (Info.GraphId != JointTextFormat::RootGraphId)
					{
						Error(FString::Printf(TEXT("[%s] the manager node can only be in the root graph."), *Id));
						continue;
					}

					Existing = FindManagerNode();
				}
				else
				{
					if (Node.Guid.IsValid()) Existing = NodesByInstanceGuid.FindRef(Node.Guid);
					if (!Existing) Existing = CurrentNodesById.FindRef(Id);
					if (!Existing && Node.Kind == JointTextNodeKind::Node) Existing = NodesByInstanceGuid.FindRef(GetDeterministicGuid(Id));
				}

				const bool bIsInstanceNode = Node.Kind == JointTextNodeKind::Node;
				UClass* Class = nullptr;

				if (bIsInstanceNode && !(Existing && Node.Class.IsEmpty()))
				{
					Class = ResolveNodeClass(Info);
					if (!Class) continue;
					NodeClasses.Add(Id, Class);
				}

				if (Existing)
				{
					const FString ExistingKind = FJointTextWriter::GetNodeKind(Existing);

					if (ClaimedNodes.Contains(Existing))
					{
						Error(FString::Printf(TEXT("[%s] matches a node that another node of the document already matched. Check the duplicated guids."), *Id));
						continue;
					}

					if (ExistingKind != Node.Kind)
					{
						Error(FString::Printf(TEXT("[%s] is a [%s] node in the manager, but the document says [%s]."), *Id, *ExistingKind, *Node.Kind));
						continue;
					}

					const FString CurrentId = CurrentIdByNode.FindRef(Existing);
					const FNodeInfo* CurrentInfo = CurrentInfoById.Find(CurrentId);

					if (CurrentInfo && ToDocumentGraphId(CurrentInfo->GraphId) != Info.GraphId)
					{
						Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
						Error(FString::Printf(TEXT("[%s] is in graph [%s], but the document puts it in [%s]. Moving nodes between graphs is not supported yet."), *Id, *CurrentInfo->GraphId, *Info.GraphId));
						continue;
					}

					if (CurrentInfo && CurrentInfo->ParentId.IsEmpty() != Info.ParentId.IsEmpty())
					{
						Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
						Error(FString::Printf(TEXT("[%s] can't change between a top level node and a fragment. Remove it and add a new node instead."), *Id));
						continue;
					}

					if (CurrentInfo && Node.Kind == JointTextNodeKind::Tunnel && !Node.Tunnel.IsEmpty() && Node.Tunnel != CurrentInfo->Node->Tunnel)
					{
						Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
						Error(FString::Printf(TEXT("[%s] is the %s tunnel of its graph. A tunnel node can't change sides."), *Id, *CurrentInfo->Node->Tunnel));
						continue;
					}

					const UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(Existing);
					const UJointNodeBase* NodeInstance = JointEdNode ? JointEdNode->GetCastedNodeInstance() : nullptr;

					if (bIsInstanceNode && Class && (!NodeInstance || NodeInstance->GetClass() != Class))
					{
						//A different class is a different node: remove the old one and create a new one.
						NodesToCreate.Add(Id);
						AddOperation(TEXT("replace"), Id)->SetStringField(TEXT("class"), Node.Class);
						continue;
					}

					if (!Node.EdClass.IsEmpty() && Existing->GetClass()->GetPathName() != Node.EdClass)
					{
						Warn(FString::Printf(TEXT("[%s] edClass [%s] is not applied. Replacing the editor node class is not supported yet."), *Id, *Node.EdClass));
					}

					ClaimedNodes.Add(Existing);
					MatchedNodes.Add(Id, Existing);
					continue;
				}

				if (Node.Kind == JointTextNodeKind::Tunnel)
				{
					//The tunnel nodes of a new graph are made with its composite node: the document names them.
					if (!NewGraphs.Contains(Info.GraphId))
					{
						Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
						Error(FString::Printf(TEXT("[%s] a tunnel node is made with the composite node of its graph. It can't be added to graph [%s]."), *Id, *Info.GraphId));
					}
					else if (Node.Tunnel.IsEmpty())
					{
						Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
						Error(FString::Printf(TEXT("[%s] a new tunnel node needs [tunnel]: [%s] or [%s]."), *Id, JointTextTunnel::Entry, JointTextTunnel::Exit));
					}
					else if (const FString* Other = NewTunnels.Find(Info.GraphId + TEXT("|") + Node.Tunnel))
					{
						Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
						Error(FString::Printf(TEXT("[%s] graph [%s] has one %s tunnel, and it is [%s]."), *Id, *Info.GraphId, *Node.Tunnel, **Other));
					}
					else
					{
						NewTunnels.Add(Info.GraphId + TEXT("|") + Node.Tunnel, Id);
					}
					continue;
				}

				if (Node.Kind != JointTextNodeKind::Node && Node.Kind != JointTextNodeKind::Comment && Node.Kind != JointTextNodeKind::Composite
					&& Node.Kind != JointTextNodeKind::Reroute && Node.Kind != JointTextNodeKind::Connector)
				{
					Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
					Error(FString::Printf(TEXT("[%s] creating a [%s] node is not supported yet."), *Id, *Node.Kind));
					continue;
				}

				if (!Info.ParentId.IsEmpty() && Node.Kind != JointTextNodeKind::Node)
				{
					Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
					Error(FString::Printf(TEXT("[%s] a [%s] node can't be a fragment."), *Id, *Node.Kind));
					continue;
				}

				if (!Info.ParentId.IsEmpty())
				{
					const FNodeInfo& ParentInfo = TextInfoById[Info.ParentId];
					if (ParentInfo.Node->Kind != JointTextNodeKind::Node && ParentInfo.Node->Kind != JointTextNodeKind::Manager)
					{
						Error(FString::Printf(TEXT("[%s] only nodes and the manager can have fragments."), *Id));
						continue;
					}
				}

				NodesToCreate.Add(Id);

				if (!Node.EdClass.IsEmpty())
				{
					Warn(FString::Printf(TEXT("[%s] edClass [%s] is not applied. New nodes use the default editor node class of their node class."), *Id, *Node.EdClass));
				}

				const TSharedRef<FJsonObject> Operation = AddOperation(TEXT("create"), Id);
				Operation->SetStringField(TEXT("kind"), Node.Kind);
				if (!Node.Class.IsEmpty()) Operation->SetStringField(TEXT("class"), Node.Class);
				Operation->SetStringField(Info.ParentId.IsEmpty() ? TEXT("graph") : TEXT("parent"), Info.ParentId.IsEmpty() ? Info.GraphId : Info.ParentId);
				if (Node.Kind == JointTextNodeKind::Composite) Operation->SetStringField(TEXT("subGraph"), Node.Graph);
			}

			//A composite node the document doesn't have is removed with its graph, and everything in it.
			for (const TPair<FString, UEdGraphNode*>& Pair : CurrentNodesById)
			{
				UJointEdGraphNode_Composite* Composite = Cast<UJointEdGraphNode_Composite>(Pair.Value);
				if (ClaimedNodes.Contains(Pair.Value) || !Composite || !Composite->BoundGraph) continue;

				RemovedGraphs.Add(Composite->BoundGraph);
				if (UJointEdGraph* BoundGraph = Cast<UJointEdGraph>(Composite->BoundGraph))
				{
					for (const UJointEdGraph* SubGraph : BoundGraph->GetAllSubGraphsRecursively()) RemovedGraphs.Add(SubGraph);
				}
			}

			for (const TPair<FString, UEdGraphNode*>& Pair : CurrentNodesById)
			{
				if (ClaimedNodes.Contains(Pair.Value) || RemovedGraphs.Contains(Pair.Value->GetGraph())) continue;

				const FString Kind = FJointTextWriter::GetNodeKind(Pair.Value);

				if (Kind == JointTextNodeKind::Manager || Kind == JointTextNodeKind::Tunnel)
				{
					Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
					Error(Kind == JointTextNodeKind::Tunnel
						? FString::Printf(TEXT("[%s] the document must keep the tunnel node. It is removed with the composite node of its graph."), *Pair.Key)
						: FString::Printf(TEXT("[%s] the document must keep the manager node."), *Pair.Key));
					continue;
				}

				NodesToRemove.Add(Pair.Value);
				const TSharedRef<FJsonObject> Operation = AddOperation(TEXT("remove"), Pair.Key);
				Operation->SetStringField(TEXT("kind"), Kind);

				if (const UJointEdGraphNode_Composite* Composite = Cast<UJointEdGraphNode_Composite>(Pair.Value); Composite && Composite->BoundGraph)
				{
					Operation->SetStringField(TEXT("subGraph"), Composite->BoundGraph->GetName());
				}
			}
		}

		//------------------------------------------------------------------------------------------------------------
		// Planning of the updates of the matched nodes

		static bool LayoutEquals(const TOptional<FJointTextLayout>& Text, const TOptional<FJointTextLayout>& Current)
		{
			//No layout in the text means "keep the current position".
			if (!Text.IsSet()) return true;
			if (!Current.IsSet()) return false;

			if (Text->X != Current->X || Text->Y != Current->Y) return false;
			if (Text->Size.IsSet() && (!Current->Size.IsSet() || !Text->Size->Equals(Current->Size.GetValue(), 0.5))) return false;

			return true;
		}

		TArray<FString> GetCurrentFragmentIds(const FString& CurrentId) const
		{
			TArray<FString> Ids;
			const FNodeInfo* Info = CurrentInfoById.Find(CurrentId);
			if (!Info) return Ids;

			for (const FJointTextNode& Fragment : Info->Node->Fragments) Ids.Add(Fragment.Id);
			return Ids;
		}

		/** Class default values of the editable properties, written as the export writes them. */
		TMap<const UClass*, TSharedPtr<FJsonObject>> ClassDefaults;

		const TSharedPtr<FJsonObject>& GetClassDefaults(const UClass* Class)
		{
			if (const TSharedPtr<FJsonObject>* Found = ClassDefaults.Find(Class)) return *Found;

			FJointTextExportContext ExportContext;
			return ClassDefaults.Add(Class, FJointPropertyCodec::ExportObjectDelta(Class->GetDefaultObject(), nullptr, &FJointPropertyCodec::IsEditableInstanceProperty, ExportContext));
		}

		/**
		 * Whether the written props are the current props. A written value that equals the class default is the same as leaving it out,
		 * because the export lists only the values that differ from the class defaults.
		 */
		bool PropsEqual(const TSharedPtr<FJsonObject>& Written, const TSharedPtr<FJsonObject>& Current, const UClass* Class)
		{
			if (JsonObjectEquals(Written, Current)) return true;
			if (!Written.IsValid() || !Class) return false;

			const TSharedPtr<FJsonObject>& Defaults = GetClassDefaults(Class);
			if (!Defaults.IsValid()) return false;

			const TSharedRef<FJsonObject> Effective = MakeShared<FJsonObject>();

			for (const auto& Pair : Written->Values)
			{
				const FString Key(*Pair.Key);
				const bool bIsDefault = !(Current.IsValid() && Current->HasField(Key)) && JsonValueEquals(Pair.Value, Defaults->TryGetField(Key));

				if (!bIsDefault) Effective->SetField(Key, Pair.Value);
			}

			return JsonObjectEquals(Effective, Current);
		}

		void PlanUpdates()
		{
			for (const FString& Id : TextOrder)
			{
				if (!MatchedNodes.Contains(Id)) continue;

				const FJointTextNode& Node = *TextInfoById[Id].Node;
				const FString CurrentId = GetCurrentId(Id);
				const FNodeInfo* CurrentInfo = CurrentInfoById.Find(CurrentId);
				if (!CurrentInfo) continue;

				const FJointTextNode& Current = *CurrentInfo->Node;

				if (CurrentId != Id) AddOperation(TEXT("rename"), Id)->SetStringField(TEXT("from"), CurrentId);

				TArray<TSharedPtr<FJsonValue>> ChangedFields;
				if (!(Node.Class.IsEmpty() && Node.Kind == JointTextNodeKind::Node) && !PropsEqual(Node.Props, Current.Props, NodeClasses.FindRef(Id))) ChangedFields.Add(MakeShared<FJsonValueString>(TEXT("props")));
				//Like the layout, no "ed" in the text means "keep the current editor node values". An empty object resets them.
				if (Node.Ed.IsValid() && !JsonObjectEquals(Node.Ed, Current.Ed)) ChangedFields.Add(MakeShared<FJsonValueString>(TEXT("ed")));
				if (Node.Comment != Current.Comment) ChangedFields.Add(MakeShared<FJsonValueString>(TEXT("comment")));
				//A document gives the whole meta of each node: none is the same as empty.
				if (!MetaEquals(Node.Meta, Current.Meta)) ChangedFields.Add(MakeShared<FJsonValueString>(TEXT("meta")));
				if (Node.Wraps.IsSet() && Node.Wraps.GetValue() != GetCurrentWrapsAsTextIds(Current))
				{
					ChangedFields.Add(MakeShared<FJsonValueString>(TEXT("wraps")));
					//A box written without a layout is fitted around its nodes again.
					if (!Node.Layout.IsSet()) CommentsToFit.Add(Id);
				}
				if (!LayoutEquals(Node.Layout, Current.Layout)) ChangedFields.Add(MakeShared<FJsonValueString>(TEXT("layout")));
				if (Node.Pins.IsSet() && (!Current.Pins.IsSet() || Node.Pins.GetValue() != Current.Pins.GetValue())) ChangedFields.Add(MakeShared<FJsonValueString>(TEXT("pins")));
				if (Node.Kind == JointTextNodeKind::Composite && Node.Graph != Current.Graph) ChangedFields.Add(MakeShared<FJsonValueString>(TEXT("graph")));

				if (ChangedFields.Num() > 0) AddOperation(TEXT("update"), Id)->SetArrayField(TEXT("fields"), ChangedFields);

				//Fragment moves and orders.
				const FString TextParentId = TextInfoById[Id].ParentId;
				const FString CurrentParentTextId = CurrentInfo->ParentId.IsEmpty() ? FString() : FindTextIdOfCurrent(CurrentInfo->ParentId);

				if (!TextParentId.IsEmpty() && TextParentId != CurrentParentTextId)
				{
					AddOperation(TEXT("move"), Id)->SetStringField(TEXT("parent"), TextParentId);
				}

				TArray<FString> TextFragmentIds;
				for (const FJointTextNode& Fragment : Node.Fragments) TextFragmentIds.Add(Fragment.Id);

				TArray<FString> CurrentFragmentIds;
				for (const FString& FragmentCurrentId : GetCurrentFragmentIds(CurrentId))
				{
					const FString FragmentTextId = FindTextIdOfCurrent(FragmentCurrentId);
					if (!FragmentTextId.IsEmpty() && TextFragmentIds.Contains(FragmentTextId)) CurrentFragmentIds.Add(FragmentTextId);
				}

				TArray<FString> KeptTextFragmentIds = TextFragmentIds.FilterByPredicate([&CurrentFragmentIds](const FString& FragmentId) { return CurrentFragmentIds.Contains(FragmentId); });

				if (KeptTextFragmentIds != CurrentFragmentIds) AddOperation(TEXT("reorder"), Id);
			}

			if (!PropsEqual(Document.Props, CurrentDocument.Props, Manager->GetClass()))
			{
				TArray<TSharedPtr<FJsonValue>> ChangedFields = {MakeShared<FJsonValueString>(TEXT("props"))};
				AddOperation(TEXT("update"), TEXT("$manager"))->SetArrayField(TEXT("fields"), ChangedFields);
			}
		}

		static bool MetaEquals(const TOptional<TMap<FString, FString>>& A, const TOptional<TMap<FString, FString>>& B)
		{
			static const TMap<FString, FString> Empty;
			return (A.IsSet() ? A.GetValue() : Empty).OrderIndependentCompareEqual(B.IsSet() ? B.GetValue() : Empty);
		}

		/** The nodes a current comment box wraps, by the ids the document gives them. */
		TArray<FString> GetCurrentWrapsAsTextIds(const FJointTextNode& Current) const
		{
			TArray<FString> Ids;
			if (!Current.Wraps.IsSet()) return Ids;
			for (const FString& CurrentId : Current.Wraps.GetValue())
			{
				const FString TextId = FindTextIdOfCurrent(CurrentId);
				Ids.Add(TextId.IsEmpty() ? CurrentId : TextId);
			}
			return Ids;
		}

		/** Text id of the node that currently has the current id. Empty if no text node matched it. */
		FString FindTextIdOfCurrent(const FString& CurrentId) const
		{
			const UEdGraphNode* CurrentNode = CurrentNodesById.FindRef(CurrentId);

			for (const TPair<FString, UEdGraphNode*>& Pair : MatchedNodes)
			{
				if (Pair.Value == CurrentNode) return Pair.Key;
			}

			return FString();
		}

		/** Links whose endpoints no longer match a text node are removed along with that node. */
		TMap<FString, FJointTextLink> GetCurrentLinks(const FJointTextDocument& State, const TMap<FString, FString>& StateIdToTextId) const
		{
			TMap<FString, FJointTextLink> Links;

			for (const FJointTextGraph& Graph : State.Graphs)
			{
				for (const FJointTextLink& Link : Graph.Links)
				{
					const FString* From = StateIdToTextId.Find(Link.From);
					const FString* To = StateIdToTextId.Find(Link.To);
					if (!From || !To) continue;

					FJointTextLink Remapped{*From, Link.FromPin, *To, Link.ToPin, Link.Via};
					const FString Key = LinkKey(Remapped);
					Links.Add(Key, MoveTemp(Remapped));
				}
			}

			return Links;
		}

		static TArray<FString> MissingLinkKeys(const TMap<FString, FJointTextLink>& Links, const TMap<FString, FJointTextLink>& Other)
		{
			TArray<FString> Keys;
			for (const TPair<FString, FJointTextLink>& Pair : Links)
			{
				if (!Other.Contains(Pair.Key)) Keys.Add(Pair.Key);
			}
			Keys.Sort();
			return Keys;
		}

		TMap<FString, FJointTextLink> GetDesiredLinks() const
		{
			TMap<FString, FJointTextLink> Links;
			for (const FJointTextGraph& Graph : Document.Graphs)
			{
				for (const FJointTextLink& Link : Graph.Links) Links.Add(LinkKey(Link), Link);
			}
			return Links;
		}

		void PlanLinks()
		{
			TMap<FString, FString> CurrentIdToTextId;
			for (const TPair<FString, UEdGraphNode*>& Pair : MatchedNodes) CurrentIdToTextId.Add(CurrentIdByNode.FindRef(Pair.Value), Pair.Key);

			const TMap<FString, FJointTextLink> CurrentLinks = GetCurrentLinks(CurrentDocument, CurrentIdToTextId);
			const TMap<FString, FJointTextLink> DesiredLinks = GetDesiredLinks();

			for (const FString& Key : MissingLinkKeys(CurrentLinks, DesiredLinks)) AddOperation(TEXT("unlink"), Key);
			for (const FString& Key : MissingLinkKeys(DesiredLinks, CurrentLinks)) AddOperation(TEXT("link"), Key);

			//A kept link whose points the document changes: its layout reroutes are placed again.
			TArray<FString> Keys;
			DesiredLinks.GetKeys(Keys);
			Keys.Sort();
			for (const FString& Key : Keys)
			{
				const FJointTextLink& Desired = DesiredLinks[Key];
				const FJointTextLink* Current = CurrentLinks.Find(Key);
				if (Current && Desired.Via.IsSet() && !ViaEquals(Desired.Via.GetValue(), Current->Via.Get(TArray<FVector2D>())))
				{
					AddOperation(TEXT("route"), Key);
				}
			}
		}

		static bool ViaEquals(const TArray<FVector2D>& A, const TArray<FVector2D>& B)
		{
			if (A.Num() != B.Num()) return false;
			for (int32 Index = 0; Index < A.Num(); ++Index)
			{
				if (FMath::RoundToInt(A[Index].X) != FMath::RoundToInt(B[Index].X) || FMath::RoundToInt(A[Index].Y) != FMath::RoundToInt(B[Index].Y)) return false;
			}
			return true;
		}

		//------------------------------------------------------------------------------------------------------------
		// Execution

		FVector2D GetInitialPosition(const FJointTextNode& Node)
		{
			if (!Node.Layout.IsSet() || !Node.Layout->Size.IsSet()) NodesToFit.Add(Node.Id);
			if (Node.Layout.IsSet()) return FVector2D(Node.Layout->X, Node.Layout->Y);

			NodesToPlace.Add(Node.Id);
			return FVector2D::ZeroVector;
		}

		/** Give the sub graphs the ids the document gives them. */
		bool RenameGraphs()
		{
			for (const TPair<FString, UJointEdGraph*>& Pair : GraphRenames)
			{
				UJointEdGraph* Graph = Pair.Value;

				if (!Graph->Rename(*Pair.Key, Graph->GetOuter(), REN_Test))
				{
					Error(FString::Printf(TEXT("Graph [%s] can't be renamed to [%s]: the name is taken."), *Graph->GetName(), *Pair.Key));
					return false;
				}

				Graph->Modify();
				Graph->Rename(*Pair.Key, Graph->GetOuter(), REN_DontCreateRedirectors);
			}

			return true;
		}

		/**
		 * The graph a new composite node made: named as the document says, and registered with its tunnel nodes.
		 */
		bool BindNewGraph(const FString& Id, UJointEdGraphNode_Composite* Composite)
		{
			const FString& GraphId = TextInfoById[Id].Node->Graph;
			UJointEdGraph* SubGraph = Cast<UJointEdGraph>(Composite->BoundGraph);

			if (!SubGraph)
			{
				Error(FString::Printf(TEXT("[%s] the composite node made no graph."), *Id));
				return false;
			}

			if (SubGraph->GetName() != GraphId)
			{
				if (!SubGraph->Rename(*GraphId, SubGraph->GetOuter(), REN_Test))
				{
					Error(FString::Printf(TEXT("[%s] graph id [%s] is taken by another object of the Joint manager."), *Id, *GraphId));
					return false;
				}

				SubGraph->Rename(*GraphId, SubGraph->GetOuter(), REN_DontCreateRedirectors);
			}

			GraphsById.Add(GraphId, SubGraph);

			auto BindTunnel = [this, &GraphId](const TCHAR* Side, UEdGraphNode* Tunnel)
			{
				const FString* TunnelId = NewTunnels.Find(GraphId + TEXT("|") + Side);
				if (!TunnelId || !Tunnel) return;

				NodesById.Add(*TunnelId, Tunnel);
				GetInitialPosition(*TextInfoById[*TunnelId].Node);
			};

			BindTunnel(JointTextTunnel::Entry, Composite->GetInputSink());
			BindTunnel(JointTextTunnel::Exit, Composite->GetOutputSource());
			return true;
		}

		/** Create the top level nodes. A node of a new graph waits for the composite node that makes its graph. */
		bool CreateTopLevelNodes()
		{
			TArray<FString> Pending;
			for (const FString& Id : NodesToCreate)
			{
				if (TextInfoById[Id].ParentId.IsEmpty()) Pending.Add(Id);
			}

			while (!Pending.IsEmpty())
			{
				const int32 PendingCount = Pending.Num();

				for (int32 Index = 0; Index < Pending.Num();)
				{
					if (!GraphsById.Contains(TextInfoById[Pending[Index]].GraphId))
					{
						++Index;
						continue;
					}

					if (!CreateTopLevelNode(Pending[Index])) return false;
					Pending.RemoveAt(Index);
				}

				if (Pending.Num() == PendingCount)
				{
					Error(FString::Printf(TEXT("[%s] is in graph [%s], which no composite node makes."), *Pending[0], *TextInfoById[Pending[0]].GraphId));
					return false;
				}
			}

			return true;
		}

		bool CreateTopLevelNode(const FString& Id)
		{
			{
				const FNodeInfo& Info = TextInfoById[Id];

				const FJointTextNode& Node = *Info.Node;
				UJointEdGraph* Graph = GraphsById.FindRef(Info.GraphId);
				const FVector2D Position = GetInitialPosition(Node);

				UEdGraphNode* Created = nullptr;

				if (Node.Kind == JointTextNodeKind::Node)
				{
					Created = UJointEditorFunctionLibrary::AddBaseNode(Manager, Graph, NodeClasses.FindRef(Id), Position);
				}
				else if (Node.Kind == JointTextNodeKind::Comment)
				{
					UEdGraphNode_Comment* Template = NewObject<UEdGraphNode_Comment>();
					Created = FEdGraphSchemaAction_NewNode::SpawnNodeFromTemplate<UEdGraphNode_Comment>(Graph, Template, Position, false);
				}
				else if (Node.Kind == JointTextNodeKind::Reroute)
				{
					Created = FJointSchemaAction_NewNode::SpawnNode<UJointEdGraphNode_Reroute>(Graph, nullptr, Position, false);
				}
				else if (Node.Kind == JointTextNodeKind::Connector)
				{
					Created = FJointSchemaAction_NewNode::SpawnNode<UJointEdGraphNode_Connector>(Graph, nullptr, Position, false);
				}
				else if (Node.Kind == JointTextNodeKind::Composite)
				{
					UJointEdGraphNode_Composite* Composite = FJointSchemaAction_NewNode::SpawnNode<UJointEdGraphNode_Composite>(Graph, nullptr, Position, false);
					if (Composite && !BindNewGraph(Id, Composite)) return false;
					Created = Composite;
				}

				if (!Created)
				{
					Error(FString::Printf(TEXT("[%s] failed to create the node."), *Id));
					return false;
				}

				NodesById.Add(Id, Created);
			}

			return true;
		}

		/**
		 * Create the fragments, move the fragments to their new parents and order them as the document says. Parents are processed before their fragments.
		 */
		bool BuildFragmentTrees()
		{
			for (const FString& Id : TextOrder)
			{
				UJointEdGraphNode* Parent = Cast<UJointEdGraphNode>(NodesById.FindRef(Id));
				if (!Parent) continue;

				const FJointTextNode& Node = *TextInfoById[Id].Node;
				TArray<TObjectPtr<UJointEdGraphNode>> OrderedFragments;

				for (const FJointTextNode& Fragment : Node.Fragments)
				{
					UJointEdGraphNode* FragmentEdNode = nullptr;

					if (NodesToCreate.Contains(Fragment.Id))
					{
						FragmentEdNode = UJointEditorFunctionLibrary::AddFragment(Manager, Parent, NodeClasses.FindRef(Fragment.Id));

						if (!FragmentEdNode)
						{
							Error(FString::Printf(TEXT("[%s] can't be attached to [%s]. Check the node attachment rules of the classes."), *Fragment.Id, *Id));
							return false;
						}

						NodesById.Add(Fragment.Id, FragmentEdNode);
					}
					else
					{
						FragmentEdNode = Cast<UJointEdGraphNode>(NodesById.FindRef(Fragment.Id));
						if (!FragmentEdNode) continue;

						if (FragmentEdNode->ParentNode != Parent)
						{
							FPinConnectionResponse Response;

							if (!Parent->CheckCanAddSubNode(FragmentEdNode, Response, false))
							{
								Error(FString::Printf(TEXT("[%s] can't be moved to [%s]: %s"), *Fragment.Id, *Id, *Response.Message.ToString()));
								return false;
							}

							if (UJointEdGraphNode* OldParent = FragmentEdNode->ParentNode)
							{
								OldParent->Modify();
								OldParent->RemoveSubNode(FragmentEdNode, true);
							}

							FragmentEdNode->Modify();
							Parent->Modify();
							Parent->AddSubNode(FragmentEdNode, true);
						}
					}

					OrderedFragments.Add(FragmentEdNode);
				}

				//Fragments the document doesn't have stay at the end until they are removed.
				for (UJointEdGraphNode* SubNode : Parent->SubNodes)
				{
					if (!OrderedFragments.Contains(SubNode)) OrderedFragments.Add(SubNode);
				}

				if (Parent->SubNodes != OrderedFragments)
				{
					Parent->Modify();
					Parent->SubNodes = OrderedFragments;
				}

				Parent->Update();
			}

			return true;
		}

		bool RemoveNodes()
		{
			//Deepest first, so a fragment is never removed together with a parent before its own turn.
			NodesToRemove.Sort([](const UEdGraphNode& A, const UEdGraphNode& B)
			{
				const UJointEdGraphNode* JointA = Cast<UJointEdGraphNode>(&A);
				const UJointEdGraphNode* JointB = Cast<UJointEdGraphNode>(&B);
				const int32 DepthA = JointA ? JointA->GetAllParentNodesInHierarchy().Num() : 0;
				const int32 DepthB = JointB ? JointB->GetAllParentNodesInHierarchy().Num() : 0;
				return DepthA > DepthB;
			});

			for (UEdGraphNode* Node : NodesToRemove)
			{
				if (!UJointEditorFunctionLibrary::RemoveNode(Node))
				{
					Error(FString::Printf(TEXT("[%s] can't be removed."), *CurrentIdByNode.FindRef(Node)));
					return false;
				}
			}

			//The graphs of the removed composite nodes went with them.
			for (auto It = GraphsById.CreateIterator(); It; ++It)
			{
				if (RemovedGraphs.Contains(It.Value())) It.RemoveCurrent();
			}

			//The layout's reroutes on the links of the removed nodes.
			for (const TPair<FString, UJointEdGraph*>& Pair : GraphsById) FJointGraphArranger::RemoveLooseReroutes(Pair.Value);

			return true;
		}

		bool AssignGuidsAndIds()
		{
			TSet<FGuid> UsedGuids;

			for (const TPair<FString, UEdGraphNode*>& Pair : NodesById)
			{
				const UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(Pair.Value);
				const UJointNodeBase* NodeInstance = JointEdNode ? JointEdNode->GetCastedNodeInstance() : nullptr;
				if (NodeInstance && !NodesToCreate.Contains(Pair.Key)) UsedGuids.Add(NodeInstance->GetNodeGuid());
			}

			for (const FString& Id : TextOrder)
			{
				UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(NodesById.FindRef(Id));
				const UJointNodeBase* NodeInstance = JointEdNode ? JointEdNode->GetCastedNodeInstance() : nullptr;
				if (!NodeInstance) continue;

				const FJointTextNode& Node = *TextInfoById[Id].Node;
				const bool bIsCreated = NodesToCreate.Contains(Id);

				//Created nodes take the guid of the text, or the guid derived from the asset and the id.
				const FGuid DesiredGuid = Node.Guid.IsValid() ? Node.Guid : (bIsCreated ? GetDeterministicGuid(Id) : NodeInstance->GetNodeGuid());

				if (DesiredGuid == NodeInstance->GetNodeGuid()) continue;

				if (UsedGuids.Contains(DesiredGuid))
				{
					Error(FString::Printf(TEXT("[%s] guid [%s] is already used by another node."), *Id, *DesiredGuid.ToString(EGuidFormats::DigitsWithHyphens)));
					return false;
				}

				UsedGuids.Add(DesiredGuid);
				JointEdNode->SetNodeInstanceGuid(DesiredGuid);
			}

			//The records of the nodes, written again for every node of the document: its id (so the next export writes the same ids
			//and the next apply finds the node), the file that wrote it and its meta.
			if (UJointEdGraph* RootGraph = Manager->GetJointGraphAs<UJointEdGraph>())
			{
				RootGraph->Modify();
				RootGraph->NodeRecords.Reset();
				RootGraph->NodeOrigins.Reset();

				const int32 OriginIndex = Options.Origin.IsSet() ? RootGraph->NodeOrigins.Add(Options.Origin) : INDEX_NONE;

				for (const TPair<FString, UEdGraphNode*>& Pair : NodesById)
				{
					const FNodeInfo* Info = TextInfoById.Find(Pair.Key);

					FJointNodeRecord Record;
					Record.Id = Pair.Key;
					Record.Origin = OriginIndex;
					if (Info && Info->Node->Meta.IsSet()) Record.Meta = Info->Node->Meta.GetValue();

					RootGraph->NodeRecords.Add(Pair.Value->NodeGuid, MoveTemp(Record));
				}
			}

			return true;
		}

		bool ReferencesCreatedNode(const TSharedPtr<FJsonObject>& Object) const
		{
			if (NodesToCreate.IsEmpty() || !Object.IsValid()) return false;

			FString Id;
			if (Object->TryGetStringField(TEXT("$node"), Id) && NodesToCreate.Contains(Id)) return true;

			for (const auto& Pair : Object->Values)
			{
				if (ReferencesCreatedNode(Pair.Value)) return true;
			}
			return false;
		}

		bool ReferencesCreatedNode(const TSharedPtr<FJsonValue>& Value) const
		{
			const TSharedPtr<FJsonObject>* Object;
			if (Value->TryGetObject(Object)) return ReferencesCreatedNode(*Object);

			const TArray<TSharedPtr<FJsonValue>>* Array;
			if (Value->TryGetArray(Array))
			{
				for (const TSharedPtr<FJsonValue>& Item : *Array)
				{
					if (ReferencesCreatedNode(Item)) return true;
				}
			}
			return false;
		}

		bool ApplyProperties()
		{
			FJointTextImportContext ImportContext;
			ImportContext.AssetPath = GetPackagePath();

			for (const TPair<FString, UEdGraphNode*>& Pair : NodesById)
			{
				const UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(Pair.Value);
				if (UJointNodeBase* NodeInstance = JointEdNode ? JointEdNode->GetCastedNodeInstance() : nullptr) ImportContext.NodesById.Add(Pair.Key, NodeInstance);
			}

			//An unchanged text id can refer to a replacement instance after a node class changes.
			if (!PropsEqual(Document.Props, CurrentDocument.Props, Manager->GetClass()) || ReferencesCreatedNode(Document.Props))
			{
				ImportContext.CurrentNodeId = TEXT("$manager");
				Manager->Modify();
				FJointPropertyCodec::ImportObjectDelta(Manager, Document.Props, &FJointPropertyCodec::IsEditableInstanceProperty, ImportContext);
			}

			for (const FString& Id : TextOrder)
			{
				UEdGraphNode* EdNode = NodesById.FindRef(Id);
				if (!EdNode) continue;

				const FJointTextNode& Node = *TextInfoById[Id].Node;
				const bool bIsCreated = NodesToCreate.Contains(Id);
				const FNodeInfo* CurrentInfo = bIsCreated ? nullptr : CurrentInfoById.Find(GetCurrentId(Id));
				const FJointTextNode* Current = CurrentInfo ? CurrentInfo->Node : nullptr;

				ImportContext.CurrentNodeId = Id;

				UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(EdNode);
				UJointNodeBase* NodeInstance = JointEdNode ? JointEdNode->GetCastedNodeInstance() : nullptr;

				if (NodeInstance && !(Node.Class.IsEmpty() && !bIsCreated)
					&& (!Current || !JsonObjectEquals(Node.Props, Current->Props) || ReferencesCreatedNode(Node.Props)))
				{
					NodeInstance->Modify();
					FJointPropertyCodec::ImportObjectDelta(NodeInstance, Node.Props, &FJointPropertyCodec::IsEditableInstanceProperty, ImportContext);

					//Let the node and its editor node react to the change (ex, pins that depend on the properties).
					NodeInstance->PostEditChange();
				}

				if (Node.Ed.IsValid() && (!Current || !JsonObjectEquals(Node.Ed, Current->Ed) || ReferencesCreatedNode(Node.Ed)))
				{
					EdNode->Modify();
					FJointPropertyCodec::ImportObjectDelta(EdNode, Node.Ed, &FJointTextWriter::IsEdProperty, ImportContext);
				}

				if (UJointEdGraphNode_Composite* Composite = Cast<UJointEdGraphNode_Composite>(EdNode);
					Composite && Node.Pins.IsSet() && (!Current || !Current->Pins.IsSet() || Current->Pins.GetValue() != Node.Pins.GetValue()))
				{
					SetCompositePins(Composite, Node.Pins.GetValue());
				}

				if (EdNode->NodeComment != Node.Comment)
				{
					EdNode->Modify();
					EdNode->NodeComment = Node.Comment;
				}

				if (Node.Layout.IsSet() && (!Current || !LayoutEquals(Node.Layout, Current->Layout)))
				{
					EdNode->Modify();
					EdNode->NodePosX = FMath::RoundToInt(Node.Layout->X);
					EdNode->NodePosY = FMath::RoundToInt(Node.Layout->Y);

					if (Node.Layout->Size.IsSet())
					{
						if (JointEdNode)
						{
							JointEdNode->ResizeNode(Node.Layout->Size.GetValue());
						}
						else
						{
							EdNode->NodeWidth = FMath::RoundToInt(Node.Layout->Size->X);
							EdNode->NodeHeight = FMath::RoundToInt(Node.Layout->Size->Y);
						}
					}
				}
			}

			//The check before the apply imported the same values on temporary objects: report its warnings once.
			for (const FJointScriptMessage& Message : ImportContext.Messages)
			{
				const bool bReported = Result.Messages.ContainsByPredicate([&Message](const FJointScriptMessage& Other)
				{
					return Other.Severity == Message.Severity && Other.Message == Message.Message;
				});

				if (!bReported) Result.Messages.Add(Message);
			}

			return !ImportContext.HasErrors();
		}

		/**
		 * Set the pins of a composite node. Pins it keeps (same name and direction) keep their links; its tunnel nodes follow.
		 */
		static void SetCompositePins(UJointEdGraphNode_Composite* Composite, const FJointTextPins& Pins)
		{
			TArray<FJointEdPinData> NewPinData;

			auto AddPin = [&Composite, &NewPinData](const FString& Name, const EEdGraphPinDirection Direction)
			{
				const FName PinName(*Name);

				if (const FJointEdPinData* Existing = Composite->PinData.FindByPredicate([&PinName, Direction](const FJointEdPinData& Data) { return Data.PinName == PinName && Data.Direction == Direction; }))
				{
					NewPinData.Add(*Existing);
					return;
				}

				FJointEdPinDataSetting Setting;
				Setting.bAlwaysDisplayNameText = true;
				NewPinData.Add(FJointEdPinData(PinName, Direction, Setting));
			};

			for (const FString& Name : Pins.In) AddPin(Name, EGPD_Input);
			for (const FString& Name : Pins.Out) AddPin(Name, EGPD_Output);

			Composite->Modify();
			if (UJointEdGraphNode_Tunnel* Entry = Composite->GetInputSink()) Entry->Modify();
			if (UJointEdGraphNode_Tunnel* Exit = Composite->GetOutputSource()) Exit->Modify();

			Composite->PinData = NewPinData;
			Composite->UpdatePins();
		}

		void RefreshGraphs()
		{
			for (const TPair<FString, UJointEdGraph*>& Pair : GraphsById)
			{
				for (UEdGraphNode* EdNode : Pair.Value->Nodes)
				{
					if (UJointEdGraphNode* JointEdNode = Cast<UJointEdGraphNode>(EdNode)) JointEdNode->Update();
				}

				Pair.Value->NotifyGraphChanged();
			}
		}

		UEdGraphPin* ResolvePin(const FString& NodeId, const FString& PinText, const EEdGraphPinDirection Direction)
		{
			FString PinError;
			UEdGraphPin* Pin = FJointPinNames::ResolvePin(NodesById.FindRef(NodeId), PinText, Direction, &PinError);
			if (!Pin && !PinError.IsEmpty()) Error(FString::Printf(TEXT("Node [%s]: %s"), *NodeId, *PinError));
			return Pin;
		}

		bool ApplyLinks()
		{
			FJointTextDocument State;
			FJointTextExportContext ExportContext;
			TMap<FString, UEdGraphNode*> StateNodesById;
			FJointTextWriter::BuildDocument(Manager, FJointTextExportOptions(), ExportContext, State, &StateNodesById);

			//The ids are stored already, so the state uses the text ids.
			TMap<FString, FString> Identity;
			for (const TPair<FString, UEdGraphNode*>& Pair : StateNodesById) Identity.Add(Pair.Key, Pair.Key);

			const TMap<FString, FJointTextLink> CurrentLinks = GetCurrentLinks(State, Identity);
			const TMap<FString, FJointTextLink> DesiredLinks = GetDesiredLinks();

			for (const FString& Key : MissingLinkKeys(CurrentLinks, DesiredLinks))
			{
				const FJointTextLink& Link = CurrentLinks[Key];

				UEdGraphPin* FromPin = ResolvePin(Link.From, Link.FromPin, EGPD_Output);
				UEdGraphPin* ToPin = ResolvePin(Link.To, Link.ToPin, EGPD_Input);
				if (!FromPin || !ToPin)
				{
					Error(FString::Printf(TEXT("Could not resolve link %s.%s -> %s.%s for removal."), *Link.From, *Link.FromPin, *Link.To, *Link.ToPin));
					return false;
				}

				//With the layout's reroutes on it.
				FJointGraphArranger::BreakLink(FromPin, ToPin);
			}

			for (const FString& Key : MissingLinkKeys(DesiredLinks, CurrentLinks))
			{
				const FJointTextLink& Link = DesiredLinks[Key];

				UEdGraphPin* FromPin = ResolvePin(Link.From, Link.FromPin, EGPD_Output);
				UEdGraphPin* ToPin = ResolvePin(Link.To, Link.ToPin, EGPD_Input);

				if (!FromPin || !ToPin)
				{
					Error(FString::Printf(TEXT("link %s -> %s: pin [%s] not found."), *Link.From, *Link.To, !FromPin ? *(Link.From + TEXT(".") + Link.FromPin) : *(Link.To + TEXT(".") + Link.ToPin)));
					return false;
				}

				const bool bLinked = Link.Via.IsSet()
					? FJointGraphArranger::SetRoute(FromPin, ToPin, Link.Via.GetValue())
					: UJointEditorFunctionLibrary::TryMakeConnectionBetweenPins(FromPin, ToPin);

				if (!bLinked)
				{
					Error(FString::Printf(TEXT("link %s.%s -> %s.%s is not allowed by the graph schema."), *Link.From, *Link.FromPin, *Link.To, *Link.ToPin));
					return false;
				}
			}

			//The kept links whose points the document gives.
			for (const TPair<FString, FJointTextLink>& Pair : DesiredLinks)
			{
				if (!Pair.Value.Via.IsSet() || !CurrentLinks.Contains(Pair.Key)) continue;

				UEdGraphPin* FromPin = ResolvePin(Pair.Value.From, Pair.Value.FromPin, EGPD_Output);
				UEdGraphPin* ToPin = ResolvePin(Pair.Value.To, Pair.Value.ToPin, EGPD_Input);
				if (FromPin && ToPin && !FJointGraphArranger::SetRoute(FromPin, ToPin, Pair.Value.Via.GetValue()))
				{
					Error(FString::Printf(TEXT("link %s.%s -> %s.%s can't take the points of [via]."), *Pair.Value.From, *Pair.Value.FromPin, *Pair.Value.To, *Pair.Value.ToPin));
					return false;
				}
			}

			for (const TPair<FString, UJointEdGraph*>& Pair : GraphsById) FJointGraphArranger::RemoveLooseReroutes(Pair.Value);
			return true;
		}

		bool VerifyLinks()
		{
			for (const FJointTextGraph& Graph : Document.Graphs)
			{
				for (const FJointTextLink& Link : Graph.Links)
				{
					const UEdGraphPin* FromPin = ResolvePin(Link.From, Link.FromPin, EGPD_Output);
					const UEdGraphPin* ToPin = ResolvePin(Link.To, Link.ToPin, EGPD_Input);
					if (FJointGraphArranger::AreLinked(const_cast<UEdGraphPin*>(FromPin), const_cast<UEdGraphPin*>(ToPin))) continue;

					Error(FString::Printf(TEXT("The graph schema did not retain link %s.%s -> %s.%s."),
						*Link.From, *Link.FromPin, *Link.To, *Link.ToPin));
					return false;
				}
			}
			return true;
		}

		/**
		 * Fit the nodes written without a size to their content (FJointGraphArranger::FitNodeSizes), then
		 * place the nodes written without a layout by their links and sizes (FJointGraphArranger::PlaceNewNodes): right of a node that
		 * links to them, where they overlap nothing; the other nodes keep their positions. A graph that is new (only its entry is
		 * left) is arranged as a whole. Without a graph editor the sizes are estimated, and the editor corrects them when it shows the graph.
		 * Comment boxes written without a layout go right of everything.
		 */
		void PlaceNodesWithoutLayout()
		{
			//Sizes first: the placement follows them. A fixed size node made without a size would stay at the minimum size.
			TMap<UEdGraph*, TArray<UEdGraphNode*>> NodesToFitByGraph;
			for (const FString& Id : NodesToFit)
			{
				UEdGraphNode* EdNode = NodesById.FindRef(Id);
				if (EdNode && EdNode->GetGraph()) NodesToFitByGraph.FindOrAdd(EdNode->GetGraph()).Add(EdNode);
			}
			for (const TPair<UEdGraph*, TArray<UEdGraphNode*>>& Pair : NodesToFitByGraph) FJointGraphArranger::FitNodeSizes(Pair.Key, Pair.Value, false);

			TMap<UEdGraph*, TArray<UEdGraphNode*>> NodesByGraph;
			TArray<UEdGraphNode_Comment*> Comments;

			for (const FString& Id : NodesToPlace)
			{
				UEdGraphNode* EdNode = NodesById.FindRef(Id);
				if (!EdNode || !EdNode->GetGraph()) continue;

				if (UEdGraphNode_Comment* Comment = Cast<UEdGraphNode_Comment>(EdNode)) Comments.Add(Comment);
				else NodesByGraph.FindOrAdd(EdNode->GetGraph()).Add(EdNode);
			}

			//The comment boxes the document wraps nodes in: the nodes of different boxes go further apart, so the boxes don't overlap.
			TMap<const UEdGraphNode*, int32> Groups;
			int32 Group = 0;
			for (const FString& Id : TextOrder)
			{
				const FJointTextNode& Node = *TextInfoById[Id].Node;
				if (!Node.Wraps.IsSet()) continue;

				for (const FString& WrappedId : Node.Wraps.GetValue())
				{
					const UEdGraphNode* WrappedNode = NodesById.FindRef(WrappedId);
					if (WrappedNode && !Groups.Contains(WrappedNode)) Groups.Add(WrappedNode, Group);
				}
				++Group;
			}

			for (const TPair<UEdGraph*, TArray<UEdGraphNode*>>& Pair : NodesByGraph) FJointGraphArranger::PlaceNewNodes(Pair.Key, Pair.Value, FJointGraphArranger::GetDefaultSettings(), &Groups);

			//The links of the placed nodes go around the other nodes, but for the links whose points the document gives.
			TSet<const UEdGraphPin*> KeepRoutes;
			for (const FJointTextGraph& Graph : Document.Graphs)
			{
				for (const FJointTextLink& Link : Graph.Links)
				{
					if (!Link.Via.IsSet()) continue;
					if (const UEdGraphPin* Pin = FJointPinNames::ResolvePin(NodesById.FindRef(Link.From), Link.FromPin, EGPD_Output, nullptr)) KeepRoutes.Add(Pin);
				}
			}
			for (const TPair<UEdGraph*, TArray<UEdGraphNode*>>& Pair : NodesByGraph) FJointGraphArranger::RouteLinks(Pair.Key, Pair.Value, KeepRoutes);

			//A comment box written without a layout but with the nodes it wraps goes around them: when it is new, when it wraps other
			//nodes now, and when one of its nodes was placed.
			TSet<UEdGraphNode*> Placed;
			for (const TPair<UEdGraph*, TArray<UEdGraphNode*>>& Pair : NodesByGraph) Placed.Append(Pair.Value);

			for (const FString& Id : TextOrder)
			{
				const FJointTextNode& Node = *TextInfoById[Id].Node;
				UEdGraphNode_Comment* Comment = Cast<UEdGraphNode_Comment>(NodesById.FindRef(Id));
				if (!Comment || !Node.Wraps.IsSet() || Node.Layout.IsSet()) continue;

				TArray<UEdGraphNode*> Wrapped;
				bool bMoved = CommentsToFit.Contains(Id) || Comments.Contains(Comment);
				for (const FString& WrappedId : Node.Wraps.GetValue())
				{
					UEdGraphNode* WrappedNode = NodesById.FindRef(WrappedId);
					if (!WrappedNode) continue;
					Wrapped.Add(WrappedNode);
					bMoved |= Placed.Contains(WrappedNode);
				}

				Comments.Remove(Comment);
				if (bMoved && Wrapped.Num() > 0) FJointGraphArranger::FitCommentAround(Comment, Wrapped);
			}

			for (UEdGraphNode_Comment* Comment : Comments)
			{
				int32 MaxX = 0;
				for (const UEdGraphNode* Other : Comment->GetGraph()->Nodes)
				{
					if (Other && Other != Comment) MaxX = FMath::Max(MaxX, Other->NodePosX + FMath::Max(Other->NodeWidth, 0));
				}

				Comment->Modify();
				Comment->NodePosX = MaxX + AutoLayoutSpacingX;
				Comment->NodePosY = 0;
			}
		}

		//------------------------------------------------------------------------------------------------------------
		// Validation of the values before the execution

		UClass* GetEdClassForValidation(const FString& Id) const
		{
			if (const UEdGraphNode* const* Matched = MatchedNodes.Find(Id)) return (*Matched)->GetClass();

			const FJointTextNode& Node = *TextInfoById[Id].Node;

			if (Node.Kind == JointTextNodeKind::Comment) return UEdGraphNode_Comment::StaticClass();
			if (Node.Kind == JointTextNodeKind::Reroute) return UJointEdGraphNode_Reroute::StaticClass();
			if (Node.Kind == JointTextNodeKind::Connector) return UJointEdGraphNode_Connector::StaticClass();
			if (Node.Kind == JointTextNodeKind::Composite) return UJointEdGraphNode_Composite::StaticClass();
			if (Node.Kind == JointTextNodeKind::Tunnel) return UJointEdGraphNode_Tunnel::StaticClass();

			if (UClass* NodeClass = NodeClasses.FindRef(Id))
			{
				if (TSubclassOf<UJointEdGraphNode> EdClass = FJointEdUtils::FindEdClassForNode(FJointEdUtils::FindClassDataForNodeClass(NodeClass))) return EdClass;
				return NodeClass->IsChildOf(UJointFragment::StaticClass()) ? UJointEdGraphNode_Fragment::StaticClass() : UJointEdGraphNode_Foundation::StaticClass();
			}

			return nullptr;
		}

		static FString DescribeResponse(const FJointEdPinConnectionResponse& Response)
		{
			return Response.Message.IsEmpty() ? FString(TEXT("denied by the node attachment rules.")) : Response.Message.ToString();
		}

		/**
		 * Import every value into temporary objects of the same classes and check the attachment rules of the fragments,
		 * so the property errors (names, types, enums, tags, references) and the attachment errors are reported before the manager is touched - on a dry run too.
		 */
		/** The nodes a comment box wraps: top level nodes of its own graph, not comments. */
		void ValidateWraps()
		{
			for (const FString& Id : TextOrder)
			{
				const FNodeInfo& Info = TextInfoById[Id];
				if (!Info.Node->Wraps.IsSet()) continue;

				for (const FString& Wrapped : Info.Node->Wraps.GetValue())
				{
					const FNodeInfo* WrappedInfo = TextInfoById.Find(Wrapped);
					if (!WrappedInfo)
					{
						Error(FString::Printf(TEXT("[%s] wraps [%s], which the document doesn't have."), *Id, *Wrapped));
					}
					else if (WrappedInfo->GraphId != Info.GraphId || !WrappedInfo->ParentId.IsEmpty() || WrappedInfo->Node->Kind == JointTextNodeKind::Comment)
					{
						Error(FString::Printf(TEXT("[%s] wraps [%s]: a comment box wraps top level nodes of its own graph, not fragments or comments."), *Id, *Wrapped));
					}
				}
			}
		}

		void ValidateValues()
		{
			ValidateWraps();

			TMap<FString, UObject*> Instances;
			TArray<UObject*> Temporaries;

			auto MakeTemporary = [&Temporaries](UClass* Class) -> UObject*
			{
				UObject* Object = NewObject<UObject>(GetTransientPackage(), Class, NAME_None, RF_Transient);
				Temporaries.Add(Object);
				return Object;
			};

			for (const FString& Id : TextOrder)
			{
				if (TextInfoById[Id].Node->Kind != JointTextNodeKind::Node) continue;

				const UJointEdGraphNode* Matched = Cast<UJointEdGraphNode>(MatchedNodes.FindRef(Id));
				UClass* Class = NodeClasses.FindRef(Id);
				if (!Class && Matched && Matched->GetCastedNodeInstance()) Class = Matched->GetCastedNodeInstance()->GetClass();

				if (Class) Instances.Add(Id, MakeTemporary(Class));
			}

			//Attachment rules can look up the parent hierarchy (ex, "a Break node must be somewhere above this node"). Give the temporaries the hierarchy of the document.
			for (const FString& Id : TextOrder)
			{
				UJointNodeBase* Child = Cast<UJointNodeBase>(Instances.FindRef(Id));
				UJointNodeBase* Parent = Cast<UJointNodeBase>(Instances.FindRef(TextInfoById[Id].ParentId));

				if (Child && Parent)
				{
					Child->ParentNode = Parent;
					Parent->SubNodes.Add(Child);
				}
			}

			FJointTextImportContext Context;
			Context.AssetPath = GetPackagePath();
			Context.NodesById = Instances;
			Context.bSkipTextIdRules = true;

			if (Document.Props.IsValid())
			{
				Context.CurrentNodeId = TEXT("$manager");
				FJointPropertyCodec::ImportObjectDelta(MakeTemporary(Manager->GetClass()), Document.Props, &FJointPropertyCodec::IsEditableInstanceProperty, Context);
			}

			for (const FString& Id : TextOrder)
			{
				const FNodeInfo& Info = TextInfoById[Id];
				const FJointTextNode& Node = *Info.Node;
				Context.CurrentNodeId = Id;

				UObject* Instance = Instances.FindRef(Id);

				if (Instance && !(Node.Class.IsEmpty() && MatchedNodes.Contains(Id)))
				{
					FJointPropertyCodec::ImportObjectDelta(Instance, Node.Props, &FJointPropertyCodec::IsEditableInstanceProperty, Context);
				}

				if (Node.Ed.IsValid() && Node.Ed->Values.Num() > 0)
				{
					if (UClass* EdClass = GetEdClassForValidation(Id))
					{
						FJointPropertyCodec::ImportObjectDelta(MakeTemporary(EdClass), Node.Ed, &FJointTextWriter::IsEdProperty, Context);
					}
				}

				//Attachment rules between the fragment and its parent, checked on the node instances like the editor does.
				//Like the editor, they are checked when a node is attached or moved - not again for an attachment the asset already has.
				const UJointNodeBase* Child = Cast<UJointNodeBase>(Instance);
				const UJointNodeBase* Parent = Cast<UJointNodeBase>(Instances.FindRef(Info.ParentId));

				bool bAttachmentUnchanged = false;

				if (MatchedNodes.Contains(Id) && MatchedNodes.Contains(Info.ParentId))
				{
					const FNodeInfo* CurrentInfo = CurrentInfoById.Find(GetCurrentId(Id));
					bAttachmentUnchanged = CurrentInfo && !CurrentInfo->ParentId.IsEmpty() && FindTextIdOfCurrent(CurrentInfo->ParentId) == Info.ParentId;
				}

				if (Child && Parent && !bAttachmentUnchanged)
				{
					const FJointEdPinConnectionResponse ChildResponse = Child->CanAttachThisAtParentNode(Parent);
					const FJointEdPinConnectionResponse ParentResponse = Parent->CanAttachSubNodeOnThis(Child);

					if (ChildResponse.Response == EJointEdCanCreateConnectionResponse::CONNECT_RESPONSE_DISALLOW)
					{
						Context.Error(FString::Printf(TEXT("[%s] can not be attached to [%s]: %s"), *Id, *Info.ParentId, *DescribeResponse(ChildResponse)));
					}
					else if (ParentResponse.Response == EJointEdCanCreateConnectionResponse::CONNECT_RESPONSE_DISALLOW)
					{
						Context.Error(FString::Printf(TEXT("[%s] does not accept [%s]: %s"), *Info.ParentId, *Id, *DescribeResponse(ParentResponse)));
					}
				}
			}

			for (UObject* Temporary : Temporaries) Temporary->MarkAsGarbage();

			Result.Messages.Append(Context.Messages);
		}

		//------------------------------------------------------------------------------------------------------------

		bool ExecuteSteps()
		{
			Manager->Modify();
			for (const TPair<FString, UJointEdGraph*>& Pair : GraphsById) Pair.Value->Modify();

			NodesById = MatchedNodes;

			if (!(RenameGraphs() && CreateTopLevelNodes() && BuildFragmentTrees() && RemoveNodes() && AssignGuidsAndIds() && ApplyProperties())) return false;

			RefreshGraphs();

			if (!ApplyLinks()) return false;

			PlaceNodesWithoutLayout();
			RefreshGraphs();
			if (!VerifyLinks()) return false;

			WarnLinkDerivedProperties();
			return true;
		}

		/** The node ids a JSON value refers to with {"$node": id}. */
		static void CollectNodeReferences(const TSharedPtr<FJsonValue>& Value, TSet<FString>& OutIds)
		{
			if (!Value.IsValid()) return;

			if (Value->Type == EJson::Array)
			{
				for (const TSharedPtr<FJsonValue>& Element : Value->AsArray()) CollectNodeReferences(Element, OutIds);
			}
			else if (Value->Type == EJson::Object)
			{
				const TSharedPtr<FJsonObject> Object = Value->AsObject();
				FString Id;
				if (Object->TryGetStringField(TEXT("$node"), Id)) OutIds.Add(Id);

				for (const auto& Pair : Object->Values) CollectNodeReferences(Pair.Value, OutIds);
			}
		}

		/**
		 * Warn about node references that the links changed after the properties were applied: the node derives them from its links,
		 * so the value in the document is not what the asset keeps (and later exports differ from the document).
		 */
		void WarnLinkDerivedProperties()
		{
			FJointTextDocument State;
			FJointTextExportContext ExportContext;
			if (!FJointTextWriter::BuildDocument(Manager, FJointTextExportOptions(), ExportContext, State)) return;

			TMap<FString, TSharedPtr<FJsonObject>> AppliedProps;
			TFunction<void(const FJointTextNode&)> CollectApplied = [&](const FJointTextNode& Node)
			{
				if (Node.Props.IsValid()) AppliedProps.Add(Node.Id, Node.Props);
				for (const FJointTextNode& Fragment : Node.Fragments) CollectApplied(Fragment);
			};
			for (const FJointTextGraph& Graph : State.Graphs) for (const FJointTextNode& Node : Graph.Nodes) CollectApplied(Node);

			TFunction<void(const FJointTextNode&)> Check = [&](const FJointTextNode& Node)
			{
				const TSharedPtr<FJsonObject> Applied = AppliedProps.FindRef(Node.Id);
				TSet<FString> Keys;
				if (Applied.IsValid()) for (const auto& Pair : Applied->Values) Keys.Add(FString(Pair.Key));
				if (Node.Props.IsValid()) for (const auto& Pair : Node.Props->Values) Keys.Add(FString(Pair.Key));

				for (const FString& Key : Keys)
				{
					TSet<FString> Written;
					TSet<FString> Kept;
					if (Node.Props.IsValid()) CollectNodeReferences(Node.Props->TryGetField(Key), Written);
					if (Applied.IsValid()) CollectNodeReferences(Applied->TryGetField(Key), Kept);

					if (Written.Num() == 0 && Kept.Num() == 0) continue;
					if (Written.Num() == Kept.Num() && Written.Includes(Kept)) continue;

					if (Written.Num() == 0)
					{
						//Only the links were written, as they should be: the class makes the derived value editable, so exports write it too.
						Warn(FString::Printf(TEXT("[%s] %s: the node fills it from its links, but its class lets it be edited, so exports also write it as a property and the document differs from them. The class should make it VisibleAnywhere."), *Node.Id, *Key));
					}
					else
					{
						Warn(FString::Printf(TEXT("[%s] %s: the links changed this value after the properties were applied (the node fills it from its links). Leave it out of the document and write the link."), *Node.Id, *Key));
					}
				}

				for (const FJointTextNode& Fragment : Node.Fragments) Check(Fragment);
			};
			for (const FJointTextGraph& Graph : Document.Graphs) for (const FJointTextNode& Node : Graph.Nodes) Check(Node);
		}

		bool Execute(const bool bValidateCompile)
		{
			if (!GEditor)
			{
				Result.Message = TEXT("Joint text apply needs an editor transaction.");
				return false;
			}

			const bool bOuterTransaction = GEditor->IsTransactionActive();
			if (bValidateCompile && bOuterTransaction)
			{
				Result.Message = TEXT("Compile validation needs its own editor transaction.");
				return false;
			}

			//Validation must preserve the editor's undo and redo history. Commandlets may have no buffer at all.
			const TStrongObjectPtr<UTransactor> EditorTransactor(GEditor->Trans);
			TGuardValue<decltype(GEditor->Trans)> RestoreTransactor(GEditor->Trans, GEditor->Trans);
			if (bValidateCompile || (IsRunningCommandlet() && !GEditor->Trans))
			{
				UTransBuffer* Transactor = NewObject<UTransBuffer>();
				Transactor->Initialize(256 * 1024 * 1024);
				GEditor->Trans = Transactor;
			}

			UTransactor* const Transactor = GEditor->Trans;
			UPackage* Package = Manager->GetPackage();
			const bool bWasDirty = Package->IsDirty();
			const FString OldPackageNamespace = TextNamespaceUtil::GetPackageNamespace(Package);
			FGuid TransactionId;
			bool bSucceeded;

			{
				const FScopedTransaction Transaction(LOCTEXT("ApplyJointText", "Apply Joint Text"), !bOuterTransaction);
				if (Transaction.IsOutstanding()) TransactionId = Transactor->GetUndoContext(false).TransactionId;
				if (!bOuterTransaction && !TransactionId.IsValid())
				{
					Result.Message = TEXT("Joint text apply requires transaction support to restore failed edits.");
					return false;
				}

				if (bValidateCompile)
				{
					//Compilation updates editor node diagnostics and runs node instance hooks even without planned edits.
					Manager->Modify(false);
					for (const TPair<FString, UEdGraphNode*>& Pair : CurrentNodesById)
					{
						if (UJointEdGraphNode* Node = Cast<UJointEdGraphNode>(Pair.Value))
						{
							Node->Modify(false);
							if (UJointNodeBase* Instance = Node->GetCastedNodeInstance()) Instance->Modify(false);
						}
					}
				}
				bSucceeded = Operations.IsEmpty() || ExecuteSteps();
				if (bSucceeded && (Options.bCompile || bValidateCompile))
				{
					const FJointScriptResult CompileResult = UJointScriptingLibrary::Compile(Manager);
					Result.Messages.Append(CompileResult.Messages);
					if (!CompileResult.bSucceeded)
					{
						Result.ErrorCode = EJointScriptErrorCode::CompileFailed;
						Result.Message = CompileResult.Message;
						bSucceeded = false;
					}
				}
			}

			if (bSucceeded && !bValidateCompile) return true;

			if (bOuterTransaction)
			{
				Error(TEXT("Undo the enclosing transaction to restore the manager."));
				if (Result.Message.IsEmpty()) Result.Message = TEXT("The apply failed inside an enclosing transaction.");
				return false;
			}

			//The engine can discard a transaction that produced no delta. Undo only our transaction if it remains.
			const int32 TransactionIndex = Transactor->FindTransactionIndex(TransactionId);
			const FTransaction* Transaction = Transactor->GetTransaction(TransactionIndex);
			if (GEditor->Trans != Transactor || (Transaction && (Transactor->GetUndoContext(false).TransactionId != TransactionId
				|| Transaction->HasExpired() || !GEditor->UndoTransaction(false))))
			{
				Error(TEXT("The transaction could not restore the Joint manager."));
				if (Result.Message.IsEmpty()) Result.Message = TEXT("Failed to restore the Joint manager.");
				Package->SetDirtyFlag(true);
				return false;
			}

			if (OldPackageNamespace.IsEmpty()) TextNamespaceUtil::ClearPackageNamespace(Package);
			Package->SetDirtyFlag(bWasDirty);

			if (!bSucceeded && Result.Message.IsEmpty()) Result.Message = TEXT("The apply failed and the manager was restored.");
			return bSucceeded;
		}
	};
}

FJointScriptResult FJointTextApplier::Apply(
	UJointManager* Manager,
	const FJointTextDocument& Document,
	const FJointTextApplyOptions& Options,
	FString& OutPlan,
	const bool bValidateCompile)
{
	using namespace JointTextApplierHelpers;

	OutPlan.Reset();

	if (!Manager)
	{
		return FJointScriptResult::Failure(EJointScriptErrorCode::InvalidInput, TEXT("Target Joint manager is null."));
	}

	FApplier Applier(Manager, Document, Options);

	auto MakePlan = [&Applier, &OutPlan, Manager]()
	{
		TSharedRef<FJsonObject> Plan = MakeShared<FJsonObject>();
		Plan->SetStringField(TEXT("asset"), Manager->GetPackage()->GetName());
		Plan->SetArrayField(TEXT("operations"), Applier.Operations);
		OutPlan = JointTextFormat::SerializeCanonical(Plan);
	};

	auto Fail = [&Applier](const EJointScriptErrorCode DefaultCode, const FString& Message)
	{
		Applier.Result.bSucceeded = false;
		if (Applier.Result.ErrorCode == EJointScriptErrorCode::None) Applier.Result.ErrorCode = DefaultCode;
		Applier.Result.Message = Message;
		return Applier.Result;
	};

	if (!Applier.Prepare())
	{
		return Fail(EJointScriptErrorCode::InvalidInput, TEXT("The document can't be applied to this manager."));
	}

	Applier.Match();

	if (Applier.HasErrors())
	{
		MakePlan();
		return Fail(EJointScriptErrorCode::InvalidInput, TEXT("The document has errors. Nothing was changed."));
	}

	Applier.ValidateValues();

	if (Applier.HasErrors())
	{
		MakePlan();
		return Fail(EJointScriptErrorCode::InvalidInput, TEXT("The document has errors. Nothing was changed."));
	}

	Applier.PlanUpdates();
	Applier.PlanLinks();
	MakePlan();

	if (Applier.Operations.IsEmpty() && !bValidateCompile)
	{
		if (Options.bCompile && !Options.bDryRun)
		{
			const FJointScriptResult CompileResult = UJointScriptingLibrary::Compile(Manager);
			Applier.Result.Messages.Append(CompileResult.Messages);
			if (!CompileResult.bSucceeded) return Fail(EJointScriptErrorCode::CompileFailed, CompileResult.Message);
		}

		Applier.Result.Message = FString::Printf(TEXT("[%s] is up to date."), *Manager->GetPathName());
		return Applier.Result;
	}

	if (Options.bDryRun)
	{
		Applier.Result.Message = FString::Printf(TEXT("Dry run: %d operation(s) planned for [%s]. Nothing was changed."), Applier.Operations.Num(), *Manager->GetPathName());
		return Applier.Result;
	}

	if (!Applier.Execute(bValidateCompile))
	{
		return Fail(EJointScriptErrorCode::ApplyFailed, Applier.Result.Message);
	}

	Applier.Result.Message = bValidateCompile
		? FString::Printf(TEXT("Validated [%s]."), *Manager->GetPathName())
		: FString::Printf(TEXT("Applied %d operation(s) to [%s]."), Applier.Operations.Num(), *Manager->GetPathName());
	return Applier.Result;
}

#undef LOCTEXT_NAMESPACE
