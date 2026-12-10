//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Text/JointTextDocument.h"
#include "Editor/JointEngineCompat.h"

#include "Dom/JsonValue.h"
#include "Editor/Text/JointPropertyCodec.h"
#include "Policies/PrettyJsonPrintPolicy.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"

namespace JointTextDocumentHelpers
{
	bool HasValues(const TSharedPtr<FJsonObject>& Object)
	{
		return Object.IsValid() && Object->Values.Num() > 0;
	}

	TSharedRef<FJsonObject> LayoutToJson(const FJointTextLayout& Layout)
	{
		TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetField(TEXT("x"), FJointPropertyCodec::MakeNumberValue(Layout.X));
		Object->SetField(TEXT("y"), FJointPropertyCodec::MakeNumberValue(Layout.Y));

		if (Layout.Size.IsSet())
		{
			Object->SetField(TEXT("w"), FJointPropertyCodec::MakeNumberValue(Layout.Size->X));
			Object->SetField(TEXT("h"), FJointPropertyCodec::MakeNumberValue(Layout.Size->Y));
		}

		return Object;
	}

	TSharedRef<FJsonObject> NodeToJson(const FJointTextNode& Node)
	{
		//Field order is a part of the canonical format. Keep the identity first, then the data, then the children.
		TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();

		Object->SetStringField(TEXT("id"), Node.Id);

		if (Node.Kind != JointTextNodeKind::Node) Object->SetStringField(TEXT("kind"), Node.Kind);
		if (!Node.Class.IsEmpty()) Object->SetStringField(TEXT("class"), Node.Class);
		if (Node.Guid.IsValid()) Object->SetStringField(TEXT("guid"), Node.Guid.ToString(EGuidFormats::DigitsWithHyphens));
		if (!Node.EdClass.IsEmpty()) Object->SetStringField(TEXT("edClass"), Node.EdClass);
		if (!Node.Graph.IsEmpty()) Object->SetStringField(TEXT("graph"), Node.Graph);
		if (!Node.Tunnel.IsEmpty()) Object->SetStringField(TEXT("tunnel"), Node.Tunnel);

		if (Node.Pins.IsSet())
		{
			auto ToValues = [](const TArray<FString>& Names)
			{
				TArray<TSharedPtr<FJsonValue>> Values;
				for (const FString& Name : Names) Values.Add(MakeShared<FJsonValueString>(Name));
				return Values;
			};

			TSharedRef<FJsonObject> Pins = MakeShared<FJsonObject>();
			Pins->SetArrayField(TEXT("in"), ToValues(Node.Pins->In));
			Pins->SetArrayField(TEXT("out"), ToValues(Node.Pins->Out));
			Object->SetObjectField(TEXT("pins"), Pins);
		}
		if (!Node.Comment.IsEmpty()) Object->SetStringField(TEXT("comment"), Node.Comment);
		if (Node.Wraps.IsSet())
		{
			TArray<TSharedPtr<FJsonValue>> Ids;
			for (const FString& Id : Node.Wraps.GetValue()) Ids.Add(MakeShared<FJsonValueString>(Id));
			Object->SetArrayField(TEXT("wraps"), Ids);
		}
		if (Node.Meta.IsSet() && Node.Meta->Num() > 0)
		{
			TArray<FString> Keys;
			Node.Meta->GetKeys(Keys);
			Keys.Sort();

			TSharedRef<FJsonObject> Meta = MakeShared<FJsonObject>();
			for (const FString& Key : Keys) Meta->SetStringField(Key, Node.Meta->FindChecked(Key));
			Object->SetObjectField(TEXT("meta"), Meta);
		}
		if (HasValues(Node.Props)) Object->SetObjectField(TEXT("props"), Node.Props);
		if (HasValues(Node.Ed)) Object->SetObjectField(TEXT("ed"), Node.Ed);
		if (Node.Layout.IsSet()) Object->SetObjectField(TEXT("layout"), LayoutToJson(Node.Layout.GetValue()));

		if (Node.Fragments.Num() > 0)
		{
			TArray<TSharedPtr<FJsonValue>> Fragments;

			for (const FJointTextNode& Fragment : Node.Fragments)
			{
				Fragments.Add(MakeShared<FJsonValueObject>(NodeToJson(Fragment)));
			}

			Object->SetArrayField(TEXT("fragments"), Fragments);
		}

		return Object;
	}

	TSharedRef<FJsonObject> LinkToJson(const FJointTextLink& Link)
	{
		TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetStringField(TEXT("from"), Link.From);
		Object->SetStringField(TEXT("fromPin"), Link.FromPin);
		Object->SetStringField(TEXT("to"), Link.To);
		Object->SetStringField(TEXT("toPin"), Link.ToPin);

		if (Link.Via.IsSet())
		{
			TArray<TSharedPtr<FJsonValue>> Points;
			for (const FVector2D& Point : Link.Via.GetValue())
			{
				TArray<TSharedPtr<FJsonValue>> Pair = {FJointPropertyCodec::MakeNumberValue(Point.X), FJointPropertyCodec::MakeNumberValue(Point.Y)};
				Points.Add(MakeShared<FJsonValueArray>(Pair));
			}
			Object->SetArrayField(TEXT("via"), Points);
		}

		return Object;
	}

	TSharedRef<FJsonObject> GraphToJson(const FJointTextGraph& Graph)
	{
		TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();
		Object->SetStringField(TEXT("id"), Graph.Id);

		TArray<TSharedPtr<FJsonValue>> Nodes;
		for (const FJointTextNode& Node : Graph.Nodes) Nodes.Add(MakeShared<FJsonValueObject>(NodeToJson(Node)));
		Object->SetArrayField(TEXT("nodes"), Nodes);

		TArray<TSharedPtr<FJsonValue>> Links;
		for (const FJointTextLink& Link : Graph.Links) Links.Add(MakeShared<FJsonValueObject>(LinkToJson(Link)));
		Object->SetArrayField(TEXT("links"), Links);

		return Object;
	}
}

TSharedRef<FJsonObject> FJointTextDocument::ToJson() const
{
	TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();

	Object->SetStringField(TEXT("format"), JointTextFormat::FormatName);
	Object->SetNumberField(TEXT("version"), JointTextFormat::Version);
	Object->SetStringField(TEXT("asset"), Asset);

	if (JointTextDocumentHelpers::HasValues(Props)) Object->SetObjectField(TEXT("props"), Props);

	TArray<TSharedPtr<FJsonValue>> GraphValues;
	for (const FJointTextGraph& Graph : Graphs) GraphValues.Add(MakeShared<FJsonValueObject>(JointTextDocumentHelpers::GraphToJson(Graph)));
	Object->SetArrayField(TEXT("graphs"), GraphValues);

	return Object;
}

FString FJointTextDocument::ToJsonString() const
{
	return JointTextFormat::SerializeCanonical(ToJson());
}

FString JointTextFormat::SerializeCanonical(const TSharedRef<FJsonObject>& Object)
{
	FString Output;

	const TSharedRef<TJsonWriter<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>> Writer = TJsonWriterFactory<TCHAR, TPrettyJsonPrintPolicy<TCHAR>>::Create(&Output);
	JointEngineCompat::SerializeJson(Object, Writer);

	//The pretty printer uses the platform line terminator. The canonical text always uses LF.
	Output.ReplaceInline(TEXT("\r\n"), TEXT("\n"), ESearchCase::CaseSensitive);
	Output.AppendChar(TEXT('\n'));

	return Output;
}
