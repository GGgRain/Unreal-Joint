//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Text/JointTextReader.h"

#include "Dom/JsonValue.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace JointTextReaderHelpers
{
	struct FReader
	{
		TArray<FJointScriptMessage>& Messages;
		TSet<FString> NodeIds;

		explicit FReader(TArray<FJointScriptMessage>& InMessages) : Messages(InMessages) {}

		void Error(const FString& Path, const FString& Message) const
		{
			Messages.Emplace(EJointScriptMessageSeverity::Error, FString::Printf(TEXT("%s: %s"), *Path, *Message));
		}

		void CheckKnownFields(const FJsonObject& Object, const TSet<FString>& KnownFields, const FString& Path) const
		{
			for (const auto& Pair : Object.Values)
			{
				const FString Key(*Pair.Key);
				if (!KnownFields.Contains(Key)) Error(Path, FString::Printf(TEXT("unknown field [%s]."), *Key));
			}
		}

		bool ReadString(const FJsonObject& Object, const TCHAR* Field, FString& OutValue, const FString& Path, const bool bRequired) const
		{
			const TSharedPtr<FJsonValue> Value = Object.TryGetField(Field);

			if (!Value.IsValid())
			{
				if (bRequired) Error(Path, FString::Printf(TEXT("missing field [%s]."), Field));
				return false;
			}

			if (Value->Type != EJson::String)
			{
				Error(Path, FString::Printf(TEXT("field [%s] must be a string."), Field));
				return false;
			}

			OutValue = Value->AsString();
			return true;
		}

		TSharedPtr<FJsonObject> ReadObject(const FJsonObject& Object, const TCHAR* Field, const FString& Path) const
		{
			const TSharedPtr<FJsonValue> Value = Object.TryGetField(Field);
			if (!Value.IsValid()) return nullptr;

			if (Value->Type != EJson::Object)
			{
				Error(Path, FString::Printf(TEXT("field [%s] must be an object."), Field));
				return nullptr;
			}

			return Value->AsObject();
		}

		const TArray<TSharedPtr<FJsonValue>>* ReadArray(const FJsonObject& Object, const TCHAR* Field, const FString& Path) const
		{
			const TArray<TSharedPtr<FJsonValue>>* Array = nullptr;
			const TSharedPtr<FJsonValue> Value = Object.TryGetField(Field);

			if (Value.IsValid() && !Value->TryGetArray(Array)) Error(Path, FString::Printf(TEXT("field [%s] must be an array."), Field));

			return Array;
		}

		bool ReadLayout(const FJsonObject& Object, FJointTextLayout& OutLayout, const FString& Path) const
		{
			CheckKnownFields(Object, {TEXT("x"), TEXT("y"), TEXT("w"), TEXT("h")}, Path);

			auto ReadGraphCoordinate = [&Object](const TCHAR* Field, double& Value)
			{
				return Object.HasTypedField<EJson::Number>(Field) && Object.TryGetNumberField(Field, Value)
					&& Value >= MIN_int32 && Value <= MAX_int32;
			};

			if (!ReadGraphCoordinate(TEXT("x"), OutLayout.X) || !ReadGraphCoordinate(TEXT("y"), OutLayout.Y))
			{
				Error(Path, TEXT("layout needs [x] and [y] within the graph coordinate range."));
				return false;
			}

			if (Object.HasField(TEXT("w")) || Object.HasField(TEXT("h")))
			{
				double Width = 0;
				double Height = 0;
				if (!ReadGraphCoordinate(TEXT("w"), Width) || !ReadGraphCoordinate(TEXT("h"), Height))
				{
					Error(Path, TEXT("layout size needs both [w] and [h] within the graph coordinate range."));
					return false;
				}

				OutLayout.Size = FVector2D(Width, Height);
			}

			return true;
		}

		void ReadNode(const FJsonObject& Object, FJointTextNode& OutNode, const FString& ParentPath)
		{
			static const TSet<FString> KnownFields = {
				TEXT("id"), TEXT("kind"), TEXT("class"), TEXT("guid"), TEXT("edClass"), TEXT("graph"), TEXT("tunnel"), TEXT("pins"),
				TEXT("comment"), TEXT("wraps"), TEXT("meta"), TEXT("props"), TEXT("ed"), TEXT("layout"), TEXT("fragments")
			};

			static const TSet<FString> KnownKinds = {
				JointTextNodeKind::Node, JointTextNodeKind::Manager, JointTextNodeKind::Connector, JointTextNodeKind::Reroute,
				JointTextNodeKind::Composite, JointTextNodeKind::Tunnel, JointTextNodeKind::Comment, JointTextNodeKind::Unknown
			};

			ReadString(Object, TEXT("id"), OutNode.Id, ParentPath, true);

			const FString Path = ParentPath + TEXT("/") + (OutNode.Id.IsEmpty() ? TEXT("?") : OutNode.Id);

			CheckKnownFields(Object, KnownFields, Path);

			if (!OutNode.Id.IsEmpty())
			{
				if (NodeIds.Contains(OutNode.Id)) Error(Path, TEXT("duplicated node id. Node ids must be unique in the document."));
				NodeIds.Add(OutNode.Id);
			}

			if (ReadString(Object, TEXT("kind"), OutNode.Kind, Path, false) && !KnownKinds.Contains(OutNode.Kind))
			{
				Error(Path, FString::Printf(TEXT("unknown kind [%s]."), *OutNode.Kind));
			}

			ReadString(Object, TEXT("class"), OutNode.Class, Path, false);
			ReadString(Object, TEXT("edClass"), OutNode.EdClass, Path, false);
			ReadString(Object, TEXT("graph"), OutNode.Graph, Path, false);

			if (!OutNode.Graph.IsEmpty() && OutNode.Kind != JointTextNodeKind::Composite) Error(Path, TEXT("only a composite node has a [graph]."));
			if (OutNode.Kind == JointTextNodeKind::Composite && OutNode.Graph.IsEmpty()) Error(Path, TEXT("a composite node needs [graph], the id of its sub graph."));

			if (ReadString(Object, TEXT("tunnel"), OutNode.Tunnel, Path, false))
			{
				if (OutNode.Kind != JointTextNodeKind::Tunnel) Error(Path, TEXT("only a tunnel node has [tunnel]."));
				else if (OutNode.Tunnel != JointTextTunnel::Entry && OutNode.Tunnel != JointTextTunnel::Exit) Error(Path, FString::Printf(TEXT("[tunnel] is [%s] or [%s], not [%s]."), JointTextTunnel::Entry, JointTextTunnel::Exit, *OutNode.Tunnel));
			}

			if (const TSharedPtr<FJsonObject> PinsObject = ReadObject(Object, TEXT("pins"), Path))
			{
				const FString PinsPath = Path + TEXT("/pins");
				CheckKnownFields(*PinsObject, {TEXT("in"), TEXT("out")}, PinsPath);

				if (OutNode.Kind != JointTextNodeKind::Composite) Error(Path, TEXT("only a composite node has [pins]. The pins of the other nodes come from their classes and properties."));

				FJointTextPins Pins;
				auto ReadNames = [&](const TCHAR* Field, TArray<FString>& OutNames)
				{
					const TArray<TSharedPtr<FJsonValue>>* Values = ReadArray(*PinsObject, Field, PinsPath);
					if (!Values) return;

					for (const TSharedPtr<FJsonValue>& Value : *Values)
					{
						FString Name;
						if (!Value->TryGetString(Name) || Name.IsEmpty() || Name.Contains(TEXT("#")))
						{
							Error(PinsPath, FString::Printf(TEXT("[%s] must be pin names: non-empty strings without '#'."), Field));
							continue;
						}

						if (OutNames.Contains(Name)) Error(PinsPath, FString::Printf(TEXT("pin [%s] is in [%s] twice."), *Name, Field));
						OutNames.Add(Name);
					}
				};

				ReadNames(TEXT("in"), Pins.In);
				ReadNames(TEXT("out"), Pins.Out);
				OutNode.Pins = Pins;
			}
			ReadString(Object, TEXT("comment"), OutNode.Comment, Path, false);

			if (const TArray<TSharedPtr<FJsonValue>>* WrapValues = ReadArray(Object, TEXT("wraps"), Path))
			{
				if (OutNode.Kind != JointTextNodeKind::Comment) Error(Path, TEXT("only a comment node has [wraps]."));

				TArray<FString> Ids;
				for (const TSharedPtr<FJsonValue>& Value : *WrapValues)
				{
					FString WrapId;
					if (!Value->TryGetString(WrapId) || WrapId.IsEmpty())
					{
						Error(Path, TEXT("[wraps] must be node ids."));
						continue;
					}
					if (Ids.Contains(WrapId)) Error(Path, FString::Printf(TEXT("[wraps] has [%s] twice."), *WrapId));
					Ids.Add(WrapId);
				}
				OutNode.Wraps = Ids;
			}

			if (const TSharedPtr<FJsonObject> MetaObject = ReadObject(Object, TEXT("meta"), Path))
			{
				TMap<FString, FString> Meta;
				for (const auto& Pair : MetaObject->Values)
				{
					FString Value;
					if (!Pair.Value.IsValid() || !Pair.Value->TryGetString(Value) || Pair.Value->Type != EJson::String)
					{
						Error(Path + TEXT("/meta"), FString::Printf(TEXT("[%s] must be a string."), *FString(Pair.Key)));
						continue;
					}
					Meta.Add(FString(Pair.Key), Value);
				}
				OutNode.Meta = Meta;
			}

			FString GuidText;
			if (ReadString(Object, TEXT("guid"), GuidText, Path, false) && !FGuid::Parse(GuidText, OutNode.Guid))
			{
				Error(Path, FString::Printf(TEXT("[%s] is not a guid."), *GuidText));
			}

			OutNode.Props = ReadObject(Object, TEXT("props"), Path);
			OutNode.Ed = ReadObject(Object, TEXT("ed"), Path);

			if (const TSharedPtr<FJsonObject> LayoutObject = ReadObject(Object, TEXT("layout"), Path))
			{
				FJointTextLayout Layout;
				if (ReadLayout(*LayoutObject, Layout, Path + TEXT("/layout"))) OutNode.Layout = Layout;
			}

			if (const TArray<TSharedPtr<FJsonValue>>* Fragments = ReadArray(Object, TEXT("fragments"), Path))
			{
				if (OutNode.Kind != JointTextNodeKind::Node && OutNode.Kind != JointTextNodeKind::Manager)
				{
					Error(Path, FString::Printf(TEXT("a [%s] node can't have fragments."), *OutNode.Kind));
				}

				for (const TSharedPtr<FJsonValue>& FragmentValue : *Fragments)
				{
					if (FragmentValue->Type != EJson::Object)
					{
						Error(Path, TEXT("fragments must be node objects."));
						continue;
					}

					ReadNode(*FragmentValue->AsObject(), OutNode.Fragments.AddDefaulted_GetRef(), Path);
				}
			}
		}

		void ReadLink(const FJsonObject& Object, FJointTextLink& OutLink, const FString& Path) const
		{
			CheckKnownFields(Object, {TEXT("from"), TEXT("fromPin"), TEXT("to"), TEXT("toPin"), TEXT("via")}, Path);

			ReadString(Object, TEXT("from"), OutLink.From, Path, true);
			ReadString(Object, TEXT("fromPin"), OutLink.FromPin, Path, true);
			ReadString(Object, TEXT("to"), OutLink.To, Path, true);
			ReadString(Object, TEXT("toPin"), OutLink.ToPin, Path, true);

			if (const TArray<TSharedPtr<FJsonValue>>* Points = ReadArray(Object, TEXT("via"), Path))
			{
				TArray<FVector2D> Via;
				for (const TSharedPtr<FJsonValue>& Point : *Points)
				{
					const TArray<TSharedPtr<FJsonValue>>* Pair = nullptr;
					double X = 0;
					double Y = 0;
					if (!Point->TryGetArray(Pair) || Pair->Num() != 2 || !(*Pair)[0]->TryGetNumber(X) || !(*Pair)[1]->TryGetNumber(Y)
						|| X < MIN_int32 || X > MAX_int32 || Y < MIN_int32 || Y > MAX_int32)
					{
						Error(Path, TEXT("[via] must be points: [x, y] within the graph coordinate range."));
						continue;
					}
					Via.Add(FVector2D(X, Y));
				}
				OutLink.Via = Via;
			}
		}
	};
}

bool FJointTextReader::Read(const FString& Text, FJointTextDocument& OutDocument, TArray<FJointScriptMessage>& OutMessages)
{
	using namespace JointTextReaderHelpers;

	const int32 InitialErrorCount = OutMessages.Num();

	TSharedPtr<FJsonObject> Root;

	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root, FJsonSerializer::EFlags::StoreNumbersAsStrings) || !Root.IsValid())
	{
		OutMessages.Emplace(EJointScriptMessageSeverity::Error, TEXT("The text is not a valid JSON object."));
		return false;
	}

	FReader Reader(OutMessages);
	OutDocument = FJointTextDocument();

	Reader.CheckKnownFields(*Root, {TEXT("format"), TEXT("version"), TEXT("asset"), TEXT("props"), TEXT("graphs")}, TEXT("document"));

	FString Format;
	if (Reader.ReadString(*Root, TEXT("format"), Format, TEXT("document"), true) && Format != JointTextFormat::FormatName)
	{
		Reader.Error(TEXT("document"), FString::Printf(TEXT("format must be [%s]."), JointTextFormat::FormatName));
	}

	int32 Version = 0;
	if (!Root->TryGetNumberField(TEXT("version"), Version) || Version != JointTextFormat::Version)
	{
		Reader.Error(TEXT("document"), FString::Printf(TEXT("version must be %d."), JointTextFormat::Version));
	}

	Reader.ReadString(*Root, TEXT("asset"), OutDocument.Asset, TEXT("document"), true);
	OutDocument.Props = Reader.ReadObject(*Root, TEXT("props"), TEXT("document"));

	const TArray<TSharedPtr<FJsonValue>>* Graphs = Reader.ReadArray(*Root, TEXT("graphs"), TEXT("document"));

	if (!Graphs || Graphs->Num() == 0)
	{
		Reader.Error(TEXT("document"), TEXT("needs at least the root graph in [graphs]."));
	}
	else
	{
		TSet<FString> GraphIds;

		for (int32 Index = 0; Index < Graphs->Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& GraphValue = (*Graphs)[Index];

			if (GraphValue->Type != EJson::Object)
			{
				Reader.Error(TEXT("graphs"), TEXT("graphs must be objects."));
				continue;
			}

			const FJsonObject& GraphObject = *GraphValue->AsObject();
			FJointTextGraph& Graph = OutDocument.Graphs.AddDefaulted_GetRef();

			Reader.ReadString(GraphObject, TEXT("id"), Graph.Id, TEXT("graphs"), true);

			const FString GraphPath = TEXT("graphs/") + Graph.Id;
			Reader.CheckKnownFields(GraphObject, {TEXT("id"), TEXT("nodes"), TEXT("links")}, GraphPath);

			if (GraphIds.Contains(Graph.Id)) Reader.Error(GraphPath, TEXT("duplicated graph id."));
			GraphIds.Add(Graph.Id);

			if (Index == 0 && Graph.Id != JointTextFormat::RootGraphId)
			{
				Reader.Error(GraphPath, FString::Printf(TEXT("the first graph must be the root graph [%s]."), JointTextFormat::RootGraphId));
			}

			if (const TArray<TSharedPtr<FJsonValue>>* Nodes = Reader.ReadArray(GraphObject, TEXT("nodes"), GraphPath))
			{
				for (const TSharedPtr<FJsonValue>& NodeValue : *Nodes)
				{
					if (NodeValue->Type != EJson::Object)
					{
						Reader.Error(GraphPath, TEXT("nodes must be objects."));
						continue;
					}

					Reader.ReadNode(*NodeValue->AsObject(), Graph.Nodes.AddDefaulted_GetRef(), GraphPath);
				}
			}

			if (const TArray<TSharedPtr<FJsonValue>>* Links = Reader.ReadArray(GraphObject, TEXT("links"), GraphPath))
			{
				for (const TSharedPtr<FJsonValue>& LinkValue : *Links)
				{
					if (LinkValue->Type != EJson::Object)
					{
						Reader.Error(GraphPath, TEXT("links must be objects."));
						continue;
					}

					Reader.ReadLink(*LinkValue->AsObject(), Graph.Links.AddDefaulted_GetRef(), GraphPath + TEXT("/links"));
				}
			}
		}

		//Link end points and the composite graphs can only be checked once every node and graph is read.
		TMap<FString, FString> CompositeOfGraph;

		for (const FJointTextGraph& Graph : OutDocument.Graphs)
		{
			for (const FJointTextLink& Link : Graph.Links)
			{
				for (const FString& EndPoint : {Link.From, Link.To})
				{
					if (!EndPoint.IsEmpty() && !Reader.NodeIds.Contains(EndPoint))
					{
						Reader.Error(TEXT("graphs/") + Graph.Id + TEXT("/links"), FString::Printf(TEXT("link refers to an unknown node [%s]."), *EndPoint));
					}
				}
			}

			TFunction<void(const TArray<FJointTextNode>&)> CheckCompositeGraphs = [&](const TArray<FJointTextNode>& Nodes)
			{
				for (const FJointTextNode& Node : Nodes)
				{
					if (Node.Kind == JointTextNodeKind::Composite && !Node.Graph.IsEmpty())
					{
						const FString NodePath = TEXT("graphs/") + Graph.Id + TEXT("/") + Node.Id;

						if (!GraphIds.Contains(Node.Graph))
						{
							Reader.Error(NodePath, FString::Printf(TEXT("composite node refers to an unknown graph [%s]."), *Node.Graph));
						}
						else if (Node.Graph == JointTextFormat::RootGraphId || Node.Graph == Graph.Id)
						{
							Reader.Error(NodePath, FString::Printf(TEXT("a composite node can't refer to the graph [%s]."), *Node.Graph));
						}
						else if (const FString* Other = CompositeOfGraph.Find(Node.Graph))
						{
							Reader.Error(NodePath, FString::Printf(TEXT("the graph [%s] is already the graph of [%s]. A graph has one composite node."), *Node.Graph, **Other));
						}
						else
						{
							CompositeOfGraph.Add(Node.Graph, Node.Id);
						}
					}

					CheckCompositeGraphs(Node.Fragments);
				}
			};

			CheckCompositeGraphs(Graph.Nodes);
		}

		for (const FJointTextGraph& Graph : OutDocument.Graphs)
		{
			if (Graph.Id != JointTextFormat::RootGraphId && !Graph.Id.IsEmpty() && !CompositeOfGraph.Contains(Graph.Id))
			{
				Reader.Error(TEXT("graphs/") + Graph.Id, TEXT("no composite node refers to this graph. A sub graph is the graph of one composite node."));
			}
		}
	}

	for (int32 Index = InitialErrorCount; Index < OutMessages.Num(); ++Index)
	{
		if (OutMessages[Index].Severity == EJointScriptMessageSeverity::Error) return false;
	}

	return true;
}
