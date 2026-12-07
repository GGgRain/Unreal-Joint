//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Text/JointTextApplier.h"

#include "EdGraphNode_Comment.h"
#include "Editor.h"
#include "Editor/TransBuffer.h"
#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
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
#include "Editor/Text/JointPropertyCodec.h"
#include "Editor/Text/JointTextWriter.h"
#include "Internationalization/TextNamespaceUtil.h"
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

			for (const FJointTextGraph& Graph : Document.Graphs)
			{
				if (!GraphsById.Contains(Graph.Id))
				{
					Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
					Error(FString::Printf(TEXT("Graph [%s] does not exist. Creating sub graphs is not supported yet."), *Graph.Id));
				}

				IndexNodes(Graph.Nodes, Graph.Id, FString(), TextInfoById, &TextOrder);
			}

			return !HasErrors();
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

					if (CurrentInfo && CurrentInfo->GraphId != Info.GraphId)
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

				if (Node.Kind != JointTextNodeKind::Node && Node.Kind != JointTextNodeKind::Comment
					&& Node.Kind != JointTextNodeKind::Reroute && Node.Kind != JointTextNodeKind::Connector)
				{
					Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
					Error(FString::Printf(TEXT("[%s] creating a [%s] node is not supported yet."), *Id, *Node.Kind));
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
			}

			for (const TPair<FString, UEdGraphNode*>& Pair : CurrentNodesById)
			{
				if (ClaimedNodes.Contains(Pair.Value)) continue;

				const FString Kind = FJointTextWriter::GetNodeKind(Pair.Value);

				if (Kind == JointTextNodeKind::Manager || Kind == JointTextNodeKind::Tunnel || Kind == JointTextNodeKind::Composite)
				{
					Result.ErrorCode = EJointScriptErrorCode::InvalidInput;
					Error(FString::Printf(TEXT("[%s] the document must keep the [%s] node. Removing it is not supported."), *Pair.Key, *Kind));
					continue;
				}

				NodesToRemove.Add(Pair.Value);
				AddOperation(TEXT("remove"), Pair.Key)->SetStringField(TEXT("kind"), Kind);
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
				if (!LayoutEquals(Node.Layout, Current.Layout)) ChangedFields.Add(MakeShared<FJsonValueString>(TEXT("layout")));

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

					FJointTextLink Remapped{*From, Link.FromPin, *To, Link.ToPin};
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

		bool CreateTopLevelNodes()
		{
			for (const FString& Id : NodesToCreate)
			{
				const FNodeInfo& Info = TextInfoById[Id];
				if (!Info.ParentId.IsEmpty()) continue;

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

			//Store the ids of the document, so the next export writes the same ids.
			for (const TPair<FString, UJointEdGraph*>& Pair : GraphsById)
			{
				Pair.Value->Modify();
				Pair.Value->NodeTextIds.Reset();
			}

			for (const TPair<FString, UEdGraphNode*>& Pair : NodesById)
			{
				if (UJointEdGraph* Graph = Cast<UJointEdGraph>(Pair.Value->GetGraph()))
				{
					Graph->NodeTextIds.Add(Pair.Value->NodeGuid, Pair.Key);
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

			Result.Messages.Append(ImportContext.Messages);
			return !ImportContext.HasErrors();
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

		static TArray<UEdGraphPin*, TInlineAllocator<4>> FindPins(UEdGraphNode* Node, const FName& PinName, const EEdGraphPinDirection Direction)
		{
			TArray<UEdGraphPin*, TInlineAllocator<4>> Pins;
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

		UEdGraphPin* ResolvePin(const FString& NodeId, const FString& PinText, const EEdGraphPinDirection Direction)
		{
			UEdGraphNode* Node = NodesById.FindRef(NodeId);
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
							Error(FString::Printf(TEXT("Node [%s] has an ambiguous link endpoint [%s]."), *NodeId, *PinText));
							return nullptr;
						}
					}
				}
			}
			return LiteralPins.Num() == 1 ? LiteralPins[0] : nullptr;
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

				FromPin->GetOwningNode()->Modify();
				ToPin->GetOwningNode()->Modify();
				FromPin->BreakLinkTo(ToPin);
				FromPin->GetOwningNode()->NodeConnectionListChanged();
				ToPin->GetOwningNode()->NodeConnectionListChanged();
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

				if (!UJointEditorFunctionLibrary::TryMakeConnectionBetweenPins(FromPin, ToPin))
				{
					Error(FString::Printf(TEXT("link %s.%s -> %s.%s is not allowed by the graph schema."), *Link.From, *Link.FromPin, *Link.To, *Link.ToPin));
					return false;
				}
			}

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
					if (FromPin && ToPin && FromPin->LinkedTo.Contains(ToPin)) continue;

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

			for (const TPair<UEdGraph*, TArray<UEdGraphNode*>>& Pair : NodesByGraph) FJointGraphArranger::PlaceNewNodes(Pair.Key, Pair.Value);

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
		void ValidateValues()
		{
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

			if (!(CreateTopLevelNodes() && BuildFragmentTrees() && RemoveNodes() && AssignGuidsAndIds() && ApplyProperties())) return false;

			RefreshGraphs();

			if (!ApplyLinks()) return false;

			PlaceNodesWithoutLayout();
			RefreshGraphs();
			return VerifyLinks();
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
