//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Text/JointPropertyCodec.h"

#include "GameplayTagContainer.h"
#include "JointEditorFunctionLibrary.h"
#include "JointEdUtils.h"
#include "Dom/JsonValue.h"
#include "Misc/SecureHash.h"
#include "Internationalization/TextNamespaceUtil.h"
#include "Internationalization/TextPackageNamespaceUtil.h"
#include "Misc/EngineVersionComparison.h"
#include "SharedType/JointSharedTypes.h"
#include "UObject/StructOnScope.h"
#include "UObject/TextProperty.h"

#include <limits>

namespace JointPropertyCodecHelpers
{
	//Guard against self referencing instanced objects.
	constexpr int32 MaxDepth = 32;
	constexpr int64 MaxSafeJsonInteger = 9007199254740991;

	struct FExporter
	{
		FJointTextExportContext& Context;
		int32 Depth = 0;

		explicit FExporter(FJointTextExportContext& InContext) : Context(InContext) {}

		void Warn(const FString& Message) const
		{
			Context.Messages.Emplace(EJointScriptMessageSeverity::Warning, Message);
		}

		static bool IsStructField(const FProperty* Property)
		{
			return !Property->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated);
		}

		static bool IsIdentical(const FProperty* Property, const void* Value, const void* Baseline)
		{
			return Baseline && Property->Identical(Value, Baseline, PPF_DeepComparison);
		}

		TSharedPtr<FJsonValue> ExportText(const FText& Text) const
		{
			TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();

			FName TableId;
			FString TableKey;

			if (FTextInspector::GetTableIdAndKey(Text, TableId, TableKey))
			{
				Object->SetStringField(TEXT("$table"), TableId.ToString());
				Object->SetStringField(TEXT("key"), TableKey);
				return MakeShared<FJsonValueObject>(Object);
			}

			const FString* SourceString = FTextInspector::GetSourceString(Text);
			Object->SetStringField(TEXT("$text"), SourceString ? *SourceString : Text.ToString());

			if (Text.IsCultureInvariant())
			{
				Object->SetBoolField(TEXT("invariant"), true);
				return MakeShared<FJsonValueObject>(Object);
			}

			//The package namespace differs per package, so it is not a part of the text. It is applied back on the import.
			const FString Namespace = TextNamespaceUtil::StripPackageNamespace(FTextInspector::GetNamespace(Text).Get(FString()));
			const FString Key = FTextInspector::GetKey(Text).Get(FString());

			if (!Namespace.IsEmpty()) Object->SetStringField(TEXT("ns"), Namespace);
			if (!Key.IsEmpty()) Object->SetStringField(TEXT("key"), Key);

			return MakeShared<FJsonValueObject>(Object);
		}

		static TSharedPtr<FJsonValue> PathOrNull(const FString& Path)
		{
			if (Path.IsEmpty()) return MakeShared<FJsonValueNull>();
			return MakeShared<FJsonValueString>(Path);
		}

		TSharedPtr<FJsonValue> NodeReference(const UObject* Object) const
		{
			if (const FString* NodeId = Object ? Context.NodeIds.Find(Object) : nullptr)
			{
				TSharedRef<FJsonObject> Reference = MakeShared<FJsonObject>();
				Reference->SetStringField(TEXT("$node"), *NodeId);
				return MakeShared<FJsonValueObject>(Reference);
			}

			return nullptr;
		}

		TSharedPtr<FJsonValue> ExportSoftPath(const FSoftObjectPath& Path) const
		{
			//Node references inside the manager are resolved without loading anything - the manager is loaded already.
			if (const UObject* Resolved = Path.ResolveObject())
			{
				if (TSharedPtr<FJsonValue> Reference = NodeReference(Resolved)) return Reference;
			}

			return PathOrNull(Path.ToString());
		}

		TSharedPtr<FJsonValue> ExportObject(const FObjectPropertyBase* Property, const UObject* Object, const UObject* Owner)
		{
			if (!Object) return MakeShared<FJsonValueNull>();

			if (TSharedPtr<FJsonValue> Reference = NodeReference(Object)) return Reference;

			const bool bIsInstanced = Property->HasAnyPropertyFlags(CPF_InstancedReference | CPF_PersistentInstance)
				|| (Owner && Object->GetOuter() == Owner);

			if (!bIsInstanced) return PathOrNull(Object->GetPathName());

			if (Depth >= MaxDepth)
			{
				Warn(FString::Printf(TEXT("Instanced object nesting is too deep. Writing [%s] as a path."), *Object->GetPathName()));
				return PathOrNull(Object->GetPathName());
			}

			TSharedRef<FJsonObject> Instance = MakeShared<FJsonObject>();
			Instance->SetStringField(TEXT("$class"), Object->GetClass()->GetPathName());

			++Depth;
			const TSharedPtr<FJsonObject> Delta = ExportObjectDelta(Object, Object->GetClass()->GetDefaultObject(), &FJointPropertyCodec::IsEditableInstanceProperty);
			--Depth;

			if (Delta.IsValid())
			{
				for (const auto& Pair : Delta->Values) Instance->SetField(*Pair.Key, Pair.Value);
			}

			return MakeShared<FJsonValueObject>(Instance);
		}

		TSharedPtr<FJsonValue> ExportStruct(const UScriptStruct* Struct, const void* Value, const void* Baseline, const UObject* Owner)
		{
			if (Struct == FGameplayTag::StaticStruct())
			{
				return MakeShared<FJsonValueString>(static_cast<const FGameplayTag*>(Value)->ToString());
			}

			if (Struct == FGameplayTagContainer::StaticStruct())
			{
				TArray<TSharedPtr<FJsonValue>> Tags;

				TArray<FGameplayTag> TagArray;
				static_cast<const FGameplayTagContainer*>(Value)->GetGameplayTagArray(TagArray);
				for (const FGameplayTag& Tag : TagArray)
				{
					Tags.Add(MakeShared<FJsonValueString>(Tag.ToString()));
				}

				return MakeShared<FJsonValueArray>(Tags);
			}

			if (Struct == TBaseStructure<FGuid>::Get())
			{
				return MakeShared<FJsonValueString>(static_cast<const FGuid*>(Value)->ToString(EGuidFormats::DigitsWithHyphens));
			}

			if (Struct == TBaseStructure<FSoftObjectPath>::Get() || Struct == TBaseStructure<FSoftClassPath>::Get())
			{
				return ExportSoftPath(*static_cast<const FSoftObjectPath*>(Value));
			}

			//Structs inside containers have no baseline value - compare them against a default constructed one.
			TUniquePtr<FStructOnScope> DefaultStruct;

			if (!Baseline)
			{
				DefaultStruct = MakeUnique<FStructOnScope>(Struct);
				Baseline = DefaultStruct->GetStructMemory();
			}

			TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();

			for (TFieldIterator<FProperty> It(Struct); It; ++It)
			{
				const FProperty* Field = *It;

				if (!IsStructField(Field)) continue;

				//The editor node pointer of FJointNodePointer is a backup of the node instance reference. The node reference is enough for the text.
				if (Struct == FJointNodePointer::StaticStruct() && Field->GetFName() == TEXT("EditorNode")) continue;

				ExportPropertyIfChanged(Field, Value, Baseline, Owner, *Object);
			}

			return MakeShared<FJsonValueObject>(Object);
		}

		TSharedPtr<FJsonValue> ExportValue(const FProperty* Property, const void* Value, const void* Baseline, const UObject* Owner)
		{
			if (const FBoolProperty* BoolProperty = CastField<FBoolProperty>(Property))
			{
				return MakeShared<FJsonValueBoolean>(BoolProperty->GetPropertyValue(Value));
			}

			if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
			{
				const int64 EnumValue = EnumProperty->GetUnderlyingProperty()->GetSignedIntPropertyValue(Value);
				return MakeShared<FJsonValueString>(EnumProperty->GetEnum()->GetNameStringByValue(EnumValue));
			}

			if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property); ByteProperty && ByteProperty->Enum)
			{
				return MakeShared<FJsonValueString>(ByteProperty->Enum->GetNameStringByValue(ByteProperty->GetPropertyValue(Value)));
			}

			if (const FNumericProperty* NumericProperty = CastField<FNumericProperty>(Property))
			{
				if (CastField<FFloatProperty>(Property))
				{
					return FJointPropertyCodec::MakeFloatValue(CastField<FFloatProperty>(Property)->GetPropertyValue(Value));
				}

				if (NumericProperty->IsFloatingPoint())
				{
					return FJointPropertyCodec::MakeNumberValue(NumericProperty->GetFloatingPointPropertyValue(Value));
				}

				//Integers beyond the JSON safe integer range are written as strings to avoid losing precision.
				if (CastField<FUInt64Property>(Property))
				{
					const uint64 UnsignedValue = NumericProperty->GetUnsignedIntPropertyValue(Value);
					if (UnsignedValue > static_cast<uint64>(MaxSafeJsonInteger)) return MakeShared<FJsonValueString>(LexToString(UnsignedValue));
					return MakeShared<FJsonValueNumberString>(LexToString(UnsignedValue));
				}

				//Integers are written as their exact digits. (A double JSON number may be printed with a fraction.)
				const int64 SignedValue = NumericProperty->GetSignedIntPropertyValue(Value);
				if (SignedValue > MaxSafeJsonInteger || SignedValue < -MaxSafeJsonInteger) return MakeShared<FJsonValueString>(LexToString(SignedValue));
				return MakeShared<FJsonValueNumberString>(LexToString(SignedValue));
			}

			if (const FStrProperty* StrProperty = CastField<FStrProperty>(Property))
			{
				return MakeShared<FJsonValueString>(StrProperty->GetPropertyValue(Value));
			}

			if (const FNameProperty* NameProperty = CastField<FNameProperty>(Property))
			{
				return MakeShared<FJsonValueString>(NameProperty->GetPropertyValue(Value).ToString());
			}

			if (const FTextProperty* TextProperty = CastField<FTextProperty>(Property))
			{
				return ExportText(TextProperty->GetPropertyValue(Value));
			}

			if (const FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
			{
				//Covers the soft class properties too. Never load the target - write the path.
				return ExportSoftPath(SoftObjectProperty->GetPropertyValue(Value).ToSoftObjectPath());
			}

			if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
			{
				return ExportObject(ObjectProperty, ObjectProperty->GetObjectPropertyValue(Value), Owner);
			}

			if (const FInterfaceProperty* InterfaceProperty = CastField<FInterfaceProperty>(Property))
			{
				const UObject* Object = InterfaceProperty->GetPropertyValue(Value).GetObject();
				return PathOrNull(Object ? Object->GetPathName() : FString());
			}

			if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
			{
				return ExportStruct(StructProperty->Struct, Value, Baseline, Owner);
			}

			if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
			{
				FScriptArrayHelper Helper(ArrayProperty, Value);
				TArray<TSharedPtr<FJsonValue>> Elements;

				for (int32 Index = 0; Index < Helper.Num(); ++Index)
				{
					Elements.Add(ExportElement(ArrayProperty->Inner, Helper.GetRawPtr(Index), Owner));
				}

				return MakeShared<FJsonValueArray>(Elements);
			}

			if (const FSetProperty* SetProperty = CastField<FSetProperty>(Property))
			{
				FScriptSetHelper Helper(SetProperty, Value);
				TArray<TSharedPtr<FJsonValue>> Elements;

				for (int32 Index = 0; Index < Helper.GetMaxIndex(); ++Index)
				{
					if (!Helper.IsValidIndex(Index)) continue;
					Elements.Add(ExportElement(SetProperty->ElementProp, Helper.GetElementPtr(Index), Owner));
				}

				return MakeShared<FJsonValueArray>(Elements);
			}

			if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
			{
				return ExportMap(MapProperty, Value, Owner);
			}

			if (Property->IsA<FDelegateProperty>() || Property->IsA<FMulticastDelegateProperty>())
			{
				return nullptr;
			}

			FString ExportedText;
#if UE_VERSION_OLDER_THAN(5, 1, 0)
			Property->ExportTextItem(ExportedText, Value, nullptr, nullptr, PPF_None);
#else
			Property->ExportTextItem_Direct(ExportedText, Value, nullptr, nullptr, PPF_None);
#endif

			Warn(FString::Printf(TEXT("Property [%s] (%s) has no dedicated text encoding. Written as export text."), *Property->GetName(), *Property->GetClass()->GetName()));

			TSharedRef<FJsonObject> Fallback = MakeShared<FJsonObject>();
			Fallback->SetStringField(TEXT("$export"), ExportedText);
			return MakeShared<FJsonValueObject>(Fallback);
		}

		TSharedPtr<FJsonValue> ExportElement(const FProperty* ElementProperty, const void* Value, const UObject* Owner)
		{
			TSharedPtr<FJsonValue> Element = ExportValue(ElementProperty, Value, nullptr, Owner);
			return Element.IsValid() ? Element : MakeShared<FJsonValueNull>();
		}

		static bool IsStringKey(const FProperty* KeyProperty)
		{
			if (KeyProperty->IsA<FStrProperty>() || KeyProperty->IsA<FNameProperty>() || KeyProperty->IsA<FEnumProperty>()) return true;
			if (const FByteProperty* ByteProperty = CastField<FByteProperty>(KeyProperty)) return ByteProperty->Enum != nullptr;
			if (const FStructProperty* StructProperty = CastField<FStructProperty>(KeyProperty)) return StructProperty->Struct == FGameplayTag::StaticStruct();
			return false;
		}

		TSharedPtr<FJsonValue> ExportMap(const FMapProperty* MapProperty, const void* Value, const UObject* Owner)
		{
			FScriptMapHelper Helper(MapProperty, Value);

			//Maps with string-like keys read best as JSON objects. Other maps become arrays of key/value pairs.
			if (IsStringKey(MapProperty->KeyProp))
			{
				TSharedRef<FJsonObject> Object = MakeShared<FJsonObject>();

				for (int32 Index = 0; Index < Helper.GetMaxIndex(); ++Index)
				{
					if (!Helper.IsValidIndex(Index)) continue;

					FString Key;
					ExportElement(MapProperty->KeyProp, Helper.GetKeyPtr(Index), Owner)->TryGetString(Key);
					Object->SetField(Key, ExportElement(MapProperty->ValueProp, Helper.GetValuePtr(Index), Owner));
				}

				return MakeShared<FJsonValueObject>(Object);
			}

			TArray<TSharedPtr<FJsonValue>> Pairs;

			for (int32 Index = 0; Index < Helper.GetMaxIndex(); ++Index)
			{
				if (!Helper.IsValidIndex(Index)) continue;

				TSharedRef<FJsonObject> Pair = MakeShared<FJsonObject>();
				Pair->SetField(TEXT("key"), ExportElement(MapProperty->KeyProp, Helper.GetKeyPtr(Index), Owner));
				Pair->SetField(TEXT("value"), ExportElement(MapProperty->ValueProp, Helper.GetValuePtr(Index), Owner));
				Pairs.Add(MakeShared<FJsonValueObject>(Pair));
			}

			return MakeShared<FJsonValueArray>(Pairs);
		}

		/**
		 * Write the property of the container into OutObject when it differs from the baseline container.
		 * Static arrays (ArrayDim > 1) are written as a JSON array.
		 */
		void ExportPropertyIfChanged(const FProperty* Property, const void* Container, const void* BaselineContainer, const UObject* Owner, FJsonObject& OutObject)
		{
			bool bAnyChanged = false;

			for (int32 Index = 0; Index < Property->ArrayDim; ++Index)
			{
				const void* Baseline = BaselineContainer ? Property->ContainerPtrToValuePtr<void>(BaselineContainer, Index) : nullptr;

				if (!IsIdentical(Property, Property->ContainerPtrToValuePtr<void>(Container, Index), Baseline))
				{
					bAnyChanged = true;
					break;
				}
			}

			if (!bAnyChanged) return;

			if (Property->ArrayDim == 1)
			{
				const void* Baseline = BaselineContainer ? Property->ContainerPtrToValuePtr<void>(BaselineContainer) : nullptr;

				if (TSharedPtr<FJsonValue> Value = ExportValue(Property, Property->ContainerPtrToValuePtr<void>(Container), Baseline, Owner))
				{
					OutObject.SetField(Property->GetName(), Value);
				}

				return;
			}

			TArray<TSharedPtr<FJsonValue>> Elements;

			for (int32 Index = 0; Index < Property->ArrayDim; ++Index)
			{
				const void* Baseline = BaselineContainer ? Property->ContainerPtrToValuePtr<void>(BaselineContainer, Index) : nullptr;
				TSharedPtr<FJsonValue> Value = ExportValue(Property, Property->ContainerPtrToValuePtr<void>(Container, Index), Baseline, Owner);
				Elements.Add(Value.IsValid() ? Value : MakeShared<FJsonValueNull>());
			}

			OutObject.SetArrayField(Property->GetName(), Elements);
		}

		TSharedPtr<FJsonObject> ExportObjectDelta(const UObject* Object, const UObject* Baseline, TFunctionRef<bool(const FProperty*)> Filter)
		{
			if (!Object) return nullptr;

			//A baseline of an unrelated class would read the wrong memory.
			if (Baseline && !Object->IsA(Baseline->GetClass())) Baseline = nullptr;

			TSharedRef<FJsonObject> Delta = MakeShared<FJsonObject>();

			for (TFieldIterator<FProperty> It(Object->GetClass()); It; ++It)
			{
				const FProperty* Property = *It;

				if (!Filter(Property)) continue;

				ExportPropertyIfChanged(Property, Object, Baseline, Object, *Delta);
			}

			if (Delta->Values.Num() == 0) return nullptr;
			return Delta;
		}
	};

	FString FormatNumber(const bool bFixedNotation, const double Value, const int32 Precision)
	{
		ANSICHAR Buffer[512];

		//Snprintf only accepts literal format strings.
		if (bFixedNotation) FCStringAnsi::Snprintf(Buffer, UE_ARRAY_COUNT(Buffer), "%.*f", Precision, Value);
		else FCStringAnsi::Snprintf(Buffer, UE_ARRAY_COUNT(Buffer), "%.*g", Precision, Value);

		return FString(ANSI_TO_TCHAR(Buffer));
	}

	/**
	 * Shortest text that reads back to the same value.
	 * Values of the usual magnitude are written in the plain decimal notation (ex, -140, 0.2) - the exponent notation (ex, -1.4e+02) is only for very large or small values.
	 */
	template <typename FloatType>
	FString ToShortestRoundTripString(const FloatType Value, const int32 MaxPrecision)
	{
		const double AbsValue = FMath::Abs(static_cast<double>(Value));

		if (AbsValue == 0.0 || (AbsValue >= 1e-6 && AbsValue < 1e15))
		{
			for (int32 Decimals = 0; Decimals <= MaxPrecision + 6; ++Decimals)
			{
				const FString Candidate = FormatNumber(true, static_cast<double>(Value), Decimals);

				if (static_cast<FloatType>(FCString::Atod(*Candidate)) == Value) return Candidate;
			}
		}

		for (int32 Precision = 1; Precision < MaxPrecision; ++Precision)
		{
			const FString Candidate = FormatNumber(false, static_cast<double>(Value), Precision);

			if (static_cast<FloatType>(FCString::Atod(*Candidate)) == Value) return Candidate;
		}

		return FormatNumber(false, static_cast<double>(Value), MaxPrecision);
	}

	template <typename FloatType>
	TSharedRef<FJsonValue> MakeFloatingPointValue(const FloatType Value, const int32 Precision)
	{
		if (FMath::IsFinite(Value))
		{
			return MakeShared<FJsonValueNumberString>(ToShortestRoundTripString(Value, Precision));
		}

		//JSON has no representation for NaN or infinity.
		return MakeShared<FJsonValueString>(FMath::IsNaN(Value) ? TEXT("nan") : Value < 0 ? TEXT("-inf") : TEXT("inf"));
	}
}

bool FJointPropertyCodec::IsEditableInstanceProperty(const FProperty* Property)
{
	return Property
		&& Property->HasAnyPropertyFlags(CPF_Edit)
		&& !Property->HasAnyPropertyFlags(CPF_DisableEditOnInstance | CPF_EditConst | CPF_Transient | CPF_Deprecated);
}

bool FJointPropertyCodec::IsClassDefaultOnlyProperty(const FProperty* Property)
{
	return Property
		&& Property->HasAllPropertyFlags(CPF_Edit | CPF_DisableEditOnInstance)
		&& !Property->HasAnyPropertyFlags(CPF_EditConst | CPF_Transient | CPF_Deprecated);
}

TSharedPtr<FJsonObject> FJointPropertyCodec::ExportObjectDelta(
	const UObject* Object,
	const UObject* Baseline,
	TFunctionRef<bool(const FProperty*)> Filter,
	FJointTextExportContext& Context)
{
	JointPropertyCodecHelpers::FExporter Exporter(Context);
	return Exporter.ExportObjectDelta(Object, Baseline, Filter);
}

TSharedRef<FJsonValue> FJointPropertyCodec::MakeNumberValue(const double Value)
{
	return JointPropertyCodecHelpers::MakeFloatingPointValue(Value, 17);
}

TSharedRef<FJsonValue> FJointPropertyCodec::MakeFloatValue(const float Value)
{
	return JointPropertyCodecHelpers::MakeFloatingPointValue(Value, 9);
}

namespace JointPropertyCodecImportHelpers
{
	using JointPropertyCodecHelpers::FExporter;

	using JointPropertyCodecHelpers::MaxSafeJsonInteger;

	bool ParseUnsignedInteger(const FStringView Digits, const uint64 Limit, uint64& OutValue)
	{
		if (Digits.IsEmpty()) return false;

		uint64 Value = 0;
		for (const TCHAR Char : Digits)
		{
			if (Char < TEXT('0') || Char > TEXT('9')) return false;
			const uint64 Digit = Char - TEXT('0');
			if (Value > (Limit - Digit) / 10) return false;
			Value = Value * 10 + Digit;
		}

		OutValue = Value;
		return true;
	}

	bool ParseInteger(const FStringView Text, const int64 Limit, int64& OutValue)
	{
		if (Text.IsEmpty()) return false;

		const bool bNegative = Text[0] == TEXT('-');
		const uint64 NegativeLimit = static_cast<uint64>(Limit) + (Limit == MAX_int64 ? 1 : 0);
		uint64 Magnitude = 0;
		if (!ParseUnsignedInteger(bNegative ? Text.RightChop(1) : Text, bNegative ? NegativeLimit : Limit, Magnitude)) return false;

		if (bNegative && Magnitude == static_cast<uint64>(MAX_int64) + 1) OutValue = MIN_int64;
		else OutValue = bNegative ? -static_cast<int64>(Magnitude) : static_cast<int64>(Magnitude);
		return true;
	}

	struct FImporter
	{
		FJointTextImportContext& Context;
		FJointTextExportContext BaselineExportContext;
		int32 Depth = 0;

		explicit FImporter(FJointTextImportContext& InContext) : Context(InContext) {}

		void Error(const FString& Path, const FString& Message) const
		{
			Context.Error(FString::Printf(TEXT("[%s] %s: %s"), *Context.CurrentNodeId, *Path, *Message));
		}

		static FString DescribeJson(const TSharedPtr<FJsonValue>& Json)
		{
			if (!Json.IsValid()) return TEXT("nothing");

			switch (Json->Type)
			{
			case EJson::Null: return TEXT("null");
			case EJson::String: return TEXT("a string");
			case EJson::Number: return TEXT("a number");
			case EJson::Boolean: return TEXT("a boolean");
			case EJson::Array: return TEXT("an array");
			case EJson::Object: return TEXT("an object");
			default: return TEXT("an unknown value");
			}
		}

		void TypeError(const FString& Path, const TCHAR* Expected, const TSharedPtr<FJsonValue>& Json) const
		{
			Error(Path, FString::Printf(TEXT("expected %s, got %s."), Expected, *DescribeJson(Json)));
		}

		UObject* ResolveNodeReference(const TSharedPtr<FJsonObject>& Object, const FString& Path) const
		{
			const FString NodeId = Object->GetStringField(TEXT("$node"));

			if (UObject* const* Found = Context.NodesById.Find(NodeId)) return *Found;

			Error(Path, FString::Printf(TEXT("node reference [%s] does not match any node of the document."), *NodeId));
			return nullptr;
		}

		static bool IsNodeReference(const TSharedPtr<FJsonValue>& Json)
		{
			const TSharedPtr<FJsonObject>* Object;
			return Json.IsValid() && Json->TryGetObject(Object) && (*Object)->HasField(TEXT("$node"));
		}

		bool ImportText(const TSharedPtr<FJsonValue>& Json, const FText& CurrentText, UObject* Owner, const FString& Path, FText& OutText) const
		{
			FString Source;
			FString Namespace;
			FString Key;
			bool bNamespaceFromDocument = false;

			const TSharedPtr<FJsonObject>* Object = nullptr;

			if (Json->Type == EJson::String)
			{
				//A plain string is a short form of {"$text": string} for authoring.
				Json->TryGetString(Source);
			}
			else if (Json->TryGetObject(Object))
			{
				FString TableId;

				if ((*Object)->TryGetStringField(TEXT("$table"), TableId))
				{
					OutText = FText::FromStringTable(FName(*TableId), (*Object)->GetStringField(TEXT("key")));
					return true;
				}

				if (!(*Object)->TryGetStringField(TEXT("$text"), Source))
				{
					Error(Path, TEXT("a text object needs \"$text\" or \"$table\"."));
					return false;
				}

				bool bInvariant = false;

				if ((*Object)->TryGetBoolField(TEXT("invariant"), bInvariant) && bInvariant)
				{
					OutText = FText::AsCultureInvariant(Source);
					return true;
				}

				bNamespaceFromDocument = (*Object)->TryGetStringField(TEXT("ns"), Namespace);
				(*Object)->TryGetStringField(TEXT("key"), Key);
			}
			else
			{
				TypeError(Path, TEXT("a text object or a string"), Json);
				return false;
			}

			//Key rules: the key in the text, else the key the property already has (only the source changed), else a deterministic key.
			FString CurrentNamespace;
			FString CurrentKey;

			if (!CurrentText.IsFromStringTable() && !CurrentText.IsCultureInvariant())
			{
				CurrentNamespace = TextNamespaceUtil::StripPackageNamespace(FTextInspector::GetNamespace(CurrentText).Get(FString()));
				CurrentKey = FTextInspector::GetKey(CurrentText).Get(FString());
			}

			const bool bKeyFromDocument = !Key.IsEmpty();
			const FString DerivedKey = FJointPropertyCodec::MakeDeterministicGuid(Context.AssetPath + TEXT("|") + Context.CurrentNodeId + TEXT("|") + Path).ToString(EGuidFormats::Digits);

			//The key the text has, written without a namespace, keeps the text's namespace: writing a text's key into the source
			//(ex, `"Hello"#KEY` of Joint DSL) changes nothing.
			if (bKeyFromDocument && !bNamespaceFromDocument && Key == CurrentKey) Namespace = CurrentNamespace;

			if (Key.IsEmpty() && !CurrentKey.IsEmpty())
			{
				Key = CurrentKey;
				if (Namespace.IsEmpty()) Namespace = CurrentNamespace;
			}

			if (Key.IsEmpty()) Key = DerivedKey;

			UPackage* Package = Owner ? Owner->GetPackage() : nullptr;
			const FString PackageNamespace = Package && !Context.bSkipTextIdRules ? TextNamespaceUtil::EnsurePackageNamespace(Package) : FString();

			if (PackageNamespace.IsEmpty())
			{
				OutText = FText::ChangeKey(FTextKey(Namespace), FTextKey(Key), FText::FromString(Source));
				return true;
			}

			//Run the same stable id rule the Joint text editors use. It keeps the proposed key only when the proposed namespace already has the package namespace,
			//and only when no other text of the package uses the same id with a different source.
			const FString ProposedNamespace = TextNamespaceUtil::BuildFullNamespace(Namespace, PackageNamespace, true);

			const IEditableTextProperty::ETextPropertyEditAction EditAction = (Key == CurrentKey && Namespace == CurrentNamespace)
				? IEditableTextProperty::ETextPropertyEditAction::EditedSource
				: IEditableTextProperty::ETextPropertyEditAction::EditedKey;

			FString StableNamespace;
			FString StableKey;
			FJointEdUtils::JointText_StaticStableTextIdWithObj(Owner, EditAction, Source, ProposedNamespace, Key, StableNamespace, StableKey);

			//A key the property had but the document didn't name can be shared with other texts, ex) the key of a class default text
			//that every new node starts with. A new source can't keep it: the text gets the key derived from its place instead.
			if ((StableKey != Key || StableNamespace != ProposedNamespace) && !bKeyFromDocument && Key != DerivedKey)
			{
				Key = DerivedKey;
				const FString DerivedNamespace = TextNamespaceUtil::BuildFullNamespace(Namespace, PackageNamespace, true);
				FJointEdUtils::JointText_StaticStableTextIdWithObj(Owner, IEditableTextProperty::ETextPropertyEditAction::EditedKey, Source, DerivedNamespace, Key, StableNamespace, StableKey);

				if (StableKey == Key && StableNamespace == DerivedNamespace)
				{
					OutText = FText::ChangeKey(FTextKey(StableNamespace), FTextKey(StableKey), FText::FromString(Source));
					return true;
				}
			}

			if (StableKey != Key || StableNamespace != ProposedNamespace)
			{
				Error(Path, FString::Printf(TEXT("text key [%s] is already used by another text with a different source in this package. Use another key."), *Key));
				return false;
			}

			OutText = FText::ChangeKey(FTextKey(StableNamespace), FTextKey(StableKey), FText::FromString(Source));
			return true;
		}

		UObject* LoadObjectForProperty(const FObjectPropertyBase* Property, const FString& Path, const FString& ObjectPath) const
		{
			if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
			{
				UClass* Class = LoadObject<UClass>(nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);

				if (!Class)
				{
					Error(Path, FString::Printf(TEXT("class [%s] not found."), *ObjectPath));
					return nullptr;
				}

				if (ClassProperty->MetaClass && !Class->IsChildOf(ClassProperty->MetaClass))
				{
					Error(Path, FString::Printf(TEXT("class [%s] is not a %s."), *ObjectPath, *ClassProperty->MetaClass->GetName()));
					return nullptr;
				}

				return Class;
			}

			UClass* PropertyClass = Property->PropertyClass;
			if (!PropertyClass) PropertyClass = UObject::StaticClass();
			UObject* Object = StaticLoadObject(PropertyClass, nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);

			if (!Object) Error(Path, FString::Printf(TEXT("object [%s] not found or not a %s."), *ObjectPath, *PropertyClass->GetName()));

			return Object;
		}

		void ImportInstancedObject(const FObjectPropertyBase* Property, void* Value, const TSharedPtr<FJsonObject>& Json, UObject* Owner, const FString& Path)
		{
			const FString ClassPath = Json->GetStringField(TEXT("$class"));
			UClass* Class = LoadObject<UClass>(nullptr, *ClassPath, nullptr, LOAD_NoWarn | LOAD_Quiet);

			if (!Class || (Property->PropertyClass && !Class->IsChildOf(Property->PropertyClass)) || Class->HasAnyClassFlags(CLASS_Abstract))
			{
				Error(Path, FString::Printf(TEXT("[%s] is not a concrete %s class."), *ClassPath, Property->PropertyClass ? *Property->PropertyClass->GetName() : TEXT("UObject")));
				return;
			}

			if (Depth >= JointPropertyCodecHelpers::MaxDepth)
			{
				Error(Path, TEXT("instanced object nesting is too deep."));
				return;
			}

			//Keep the existing sub object when the class matches, so its object path (and references to it) stays the same.
			UObject* Existing = Property->GetObjectPropertyValue(Value);
			UObject* Target = Existing && Existing->GetClass() == Class && Existing->GetOuter() == Owner ? Existing : nullptr;

			if (Target)
			{
				Target->Modify();
			}
			else
			{
				Target = NewObject<UObject>(Owner, Class, NAME_None, RF_Transactional);
			}

			++Depth;
			ImportObjectDelta(Target, Json, &FJointPropertyCodec::IsEditableInstanceProperty, Path);
			--Depth;

			Property->SetObjectPropertyValue(Value, Target);
		}

		bool ImportSoftPath(const TSharedPtr<FJsonValue>& Json, const FString& Path, FSoftObjectPath& OutPath) const
		{
			if (Json->Type == EJson::Null)
			{
				OutPath.Reset();
				return true;
			}

			if (IsNodeReference(Json))
			{
				UObject* Node = ResolveNodeReference(Json->AsObject(), Path);
				OutPath = FSoftObjectPath(Node);
				return Node != nullptr;
			}

			FString ObjectPath;

			if (!Json->TryGetString(ObjectPath))
			{
				TypeError(Path, TEXT("an object path string, a node reference or null"), Json);
				return false;
			}

			OutPath = FSoftObjectPath(ObjectPath);
			return true;
		}

		void ImportStruct(const UScriptStruct* Struct, void* Value, const void* Baseline, const TSharedPtr<FJsonValue>& Json, UObject* Owner, const FString& Path)
		{
			if (Struct == FGameplayTag::StaticStruct())
			{
				FString TagName;
				if (!Json->TryGetString(TagName)) return TypeError(Path, TEXT("a gameplay tag string"), Json);

				FGameplayTag Tag;

				if (!TagName.IsEmpty())
				{
					Tag = FGameplayTag::RequestGameplayTag(FName(*TagName), false);
					if (!Tag.IsValid()) return Error(Path, FString::Printf(TEXT("gameplay tag [%s] is not registered."), *TagName));
				}

				*static_cast<FGameplayTag*>(Value) = Tag;
				return;
			}

			if (Struct == FGameplayTagContainer::StaticStruct())
			{
				const TArray<TSharedPtr<FJsonValue>>* Tags;
				if (!Json->TryGetArray(Tags)) return TypeError(Path, TEXT("an array of gameplay tag strings"), Json);

				FGameplayTagContainer Container;

				for (const TSharedPtr<FJsonValue>& TagValue : *Tags)
				{
					FString TagName;
					const FGameplayTag Tag = TagValue->TryGetString(TagName) ? FGameplayTag::RequestGameplayTag(FName(*TagName), false) : FGameplayTag();

					if (!Tag.IsValid()) return Error(Path, FString::Printf(TEXT("gameplay tag [%s] is not registered."), *TagName));

					Container.AddTag(Tag);
				}

				*static_cast<FGameplayTagContainer*>(Value) = Container;
				return;
			}

			if (Struct == TBaseStructure<FGuid>::Get())
			{
				FString GuidText;
				FGuid Guid;
				if (!Json->TryGetString(GuidText) || !FGuid::Parse(GuidText, Guid)) return TypeError(Path, TEXT("a guid string"), Json);

				*static_cast<FGuid*>(Value) = Guid;
				return;
			}

			if (Struct == TBaseStructure<FSoftObjectPath>::Get() || Struct == TBaseStructure<FSoftClassPath>::Get())
			{
				FSoftObjectPath ObjectPath;
				if (!ImportSoftPath(Json, Path, ObjectPath)) return;

				*static_cast<FSoftObjectPath*>(Value) = ObjectPath;
				return;
			}

			const TSharedPtr<FJsonObject>* Object;
			if (!Json->TryGetObject(Object)) return TypeError(Path, TEXT("an object"), Json);

			//Structs inside containers have no baseline value - missing fields mean the default constructed values.
			TUniquePtr<FStructOnScope> DefaultStruct;

			if (!Baseline)
			{
				DefaultStruct = MakeUnique<FStructOnScope>(Struct);
				Baseline = DefaultStruct->GetStructMemory();
			}

			TSet<FString> ConsumedKeys;

			for (TFieldIterator<FProperty> It(Struct); It; ++It)
			{
				const FProperty* Field = *It;

				if (!FExporter::IsStructField(Field)) continue;
				if (Struct == FJointNodePointer::StaticStruct() && Field->GetFName() == TEXT("EditorNode")) continue;

				ImportOrResetProperty(Field, Value, Baseline, **Object, Owner, Path + TEXT(".") + Field->GetName(), ConsumedKeys);
			}

			ReportUnknownKeys(*Object, ConsumedKeys, Struct->GetName(), Path);

			if (Struct == FJointNodePointer::StaticStruct())
			{
				//Keep the editor node backup of the pointer in sync with the node instance it refers to.
				FJointNodePointer* Pointer = static_cast<FJointNodePointer*>(Value);
				const UJointNodeBase* Node = Pointer->Node.Get();
				Pointer->EditorNode = Node ? UJointEditorFunctionLibrary::FindGraphNodeForNodeInstance(Node) : nullptr;
			}
		}

		void ImportValue(const FProperty* Property, void* Value, const void* Baseline, const TSharedPtr<FJsonValue>& Json, UObject* Owner, const FString& Path)
		{
			if (!Json.IsValid()) return Error(Path, TEXT("missing value."));

			//The export text fallback works for any property type.
			const TSharedPtr<FJsonObject>* ExportObject;
			if (Json->TryGetObject(ExportObject) && (*ExportObject)->HasField(TEXT("$export")))
			{
#if UE_VERSION_OLDER_THAN(5, 1, 0)
				if (!Property->ImportText(*(*ExportObject)->GetStringField(TEXT("$export")), Value, PPF_None, Owner))
#else
				if (!Property->ImportText_Direct(*(*ExportObject)->GetStringField(TEXT("$export")), Value, Owner, PPF_None))
#endif
				{
					Error(Path, TEXT("failed to import the export text."));
				}

				return;
			}

			if (const FBoolProperty* BoolProperty = CastField<FBoolProperty>(Property))
			{
				bool bValue;
				if (!Json->TryGetBool(bValue)) return TypeError(Path, TEXT("a boolean"), Json);
				BoolProperty->SetPropertyValue(Value, bValue);
				return;
			}

			const UEnum* Enum = nullptr;
			if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property)) Enum = EnumProperty->GetEnum();
			if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property)) Enum = ByteProperty->Enum;

			if (Enum)
			{
				FString Name;
				if (!Json->TryGetString(Name)) return TypeError(Path, TEXT("an enum name string"), Json);

				const int64 EnumValue = Enum->GetValueByNameString(Name);
				if (EnumValue == INDEX_NONE) return Error(Path, FString::Printf(TEXT("[%s] is not a value of %s."), *Name, *Enum->GetName()));

				if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
				{
					EnumProperty->GetUnderlyingProperty()->SetIntPropertyValue(Value, EnumValue);
				}
				else
				{
					CastField<FByteProperty>(Property)->SetPropertyValue(Value, static_cast<uint8>(EnumValue));
				}

				return;
			}

			if (const FNumericProperty* NumericProperty = CastField<FNumericProperty>(Property))
			{
				FString NumberText;
				if ((Json->Type != EJson::Number && Json->Type != EJson::String) || !Json->TryGetString(NumberText))
				{
					return TypeError(Path, TEXT("a number"), Json);
				}

				const bool bIsString = Json->Type == EJson::String;
				if (NumericProperty->IsFloatingPoint())
				{
					double Number = 0.0;
					if (bIsString)
					{
						if (NumberText == TEXT("nan")) Number = std::numeric_limits<double>::quiet_NaN();
						else if (NumberText == TEXT("inf")) Number = std::numeric_limits<double>::infinity();
						else if (NumberText == TEXT("-inf")) Number = -std::numeric_limits<double>::infinity();
						else return TypeError(Path, TEXT("a number or a non-finite value (nan, inf, -inf)"), Json);
					}
					else
					{
						//Parse at the target precision so the largest finite float can round-trip.
						Number = CastField<FFloatProperty>(Property) ? FCString::Atof(*NumberText) : FCString::Atod(*NumberText);
						if (!FMath::IsFinite(Number)) return Error(Path, TEXT("floating point value is out of range."));
					}

					NumericProperty->SetFloatingPointPropertyValue(Value, Number);
					return;
				}

				if (CastField<FUInt64Property>(Property))
				{
					uint64 Number = 0;
					if (!ParseUnsignedInteger(NumberText, bIsString ? MAX_uint64 : MaxSafeJsonInteger, Number))
					{
						return Error(Path, TEXT("expected an unsigned integer in range. Quote integers beyond the JSON safe range."));
					}

					NumericProperty->SetIntPropertyValue(Value, Number);
					return;
				}

				int64 Number = 0;
				if (!ParseInteger(NumberText, bIsString ? MAX_int64 : MaxSafeJsonInteger, Number) || !NumericProperty->CanHoldValue(Number))
				{
					return Error(Path, TEXT("expected an integer in the property's range. Quote integers beyond the JSON safe range."));
				}

				NumericProperty->SetIntPropertyValue(Value, Number);
				return;
			}

			if (const FStrProperty* StrProperty = CastField<FStrProperty>(Property))
			{
				FString String;
				if (!Json->TryGetString(String)) return TypeError(Path, TEXT("a string"), Json);
				StrProperty->SetPropertyValue(Value, String);
				return;
			}

			if (const FNameProperty* NameProperty = CastField<FNameProperty>(Property))
			{
				FString String;
				if (!Json->TryGetString(String)) return TypeError(Path, TEXT("a name string"), Json);
				NameProperty->SetPropertyValue(Value, FName(*String));
				return;
			}

			if (const FTextProperty* TextProperty = CastField<FTextProperty>(Property))
			{
				FText Text;
				if (ImportText(Json, TextProperty->GetPropertyValue(Value), Owner, Path, Text)) TextProperty->SetPropertyValue(Value, Text);
				return;
			}

			if (const FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
			{
				FSoftObjectPath ObjectPath;
				if (ImportSoftPath(Json, Path, ObjectPath)) SoftObjectProperty->SetPropertyValue(Value, FSoftObjectPtr(ObjectPath));
				return;
			}

			if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
			{
				if (Json->Type == EJson::Null)
				{
					ObjectProperty->SetObjectPropertyValue(Value, nullptr);
					return;
				}

				if (IsNodeReference(Json))
				{
					UObject* Node = ResolveNodeReference(Json->AsObject(), Path);

					if (Node && ObjectProperty->PropertyClass && !Node->IsA(ObjectProperty->PropertyClass))
					{
						return Error(Path, FString::Printf(TEXT("node [%s] is not a %s."), *Node->GetName(), *ObjectProperty->PropertyClass->GetName()));
					}

					if (Node) ObjectProperty->SetObjectPropertyValue(Value, Node);
					return;
				}

				const TSharedPtr<FJsonObject>* InstancedObject;
				if (Json->TryGetObject(InstancedObject) && (*InstancedObject)->HasField(TEXT("$class")))
				{
					ImportInstancedObject(ObjectProperty, Value, *InstancedObject, Owner, Path);
					return;
				}

				FString ObjectPath;
				if (!Json->TryGetString(ObjectPath)) return TypeError(Path, TEXT("an object path string, a node reference, an instanced object or null"), Json);

				if (UObject* Object = LoadObjectForProperty(ObjectProperty, Path, ObjectPath)) ObjectProperty->SetObjectPropertyValue(Value, Object);
				return;
			}

			if (const FInterfaceProperty* InterfaceProperty = CastField<FInterfaceProperty>(Property))
			{
				FScriptInterface* Interface = static_cast<FScriptInterface*>(Value);

				if (Json->Type == EJson::Null)
				{
					*Interface = FScriptInterface();
					return;
				}

				FString ObjectPath;
				if (!Json->TryGetString(ObjectPath)) return TypeError(Path, TEXT("an object path string or null"), Json);

				UObject* Object = StaticLoadObject(UObject::StaticClass(), nullptr, *ObjectPath, nullptr, LOAD_NoWarn | LOAD_Quiet);

				if (!Object || (InterfaceProperty->InterfaceClass && !Object->GetClass()->ImplementsInterface(InterfaceProperty->InterfaceClass)))
				{
					return Error(Path, FString::Printf(TEXT("object [%s] not found or does not implement the interface."), *ObjectPath));
				}

				*Interface = FScriptInterface(Object, InterfaceProperty->InterfaceClass ? Object->GetInterfaceAddress(InterfaceProperty->InterfaceClass) : nullptr);
				return;
			}

			if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
			{
				ImportStruct(StructProperty->Struct, Value, Baseline, Json, Owner, Path);
				return;
			}

			if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
			{
				const TArray<TSharedPtr<FJsonValue>>* Elements;
				if (!Json->TryGetArray(Elements)) return TypeError(Path, TEXT("an array"), Json);

				//Resize keeps the existing elements, so the instanced objects at the same index are reused.
				FScriptArrayHelper Helper(ArrayProperty, Value);
				Helper.Resize(Elements->Num());

				for (int32 Index = 0; Index < Elements->Num(); ++Index)
				{
					ImportValue(ArrayProperty->Inner, Helper.GetRawPtr(Index), nullptr, (*Elements)[Index], Owner, FString::Printf(TEXT("%s[%d]"), *Path, Index));
				}

				return;
			}

			if (const FSetProperty* SetProperty = CastField<FSetProperty>(Property))
			{
				const TArray<TSharedPtr<FJsonValue>>* Elements;
				if (!Json->TryGetArray(Elements)) return TypeError(Path, TEXT("an array"), Json);

				FScriptSetHelper Helper(SetProperty, Value);
				Helper.EmptyElements();

				for (int32 Index = 0; Index < Elements->Num(); ++Index)
				{
					const int32 ElementIndex = Helper.AddDefaultValue_Invalid_NeedsRehash();
					ImportValue(SetProperty->ElementProp, Helper.GetElementPtr(ElementIndex), nullptr, (*Elements)[Index], Owner, FString::Printf(TEXT("%s[%d]"), *Path, Index));
				}

				Helper.Rehash();
				return;
			}

			if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
			{
				FScriptMapHelper Helper(MapProperty, Value);
				Helper.EmptyValues();

				auto AddPair = [&](const TSharedPtr<FJsonValue>& KeyJson, const TSharedPtr<FJsonValue>& ValueJson, const FString& PairPath)
				{
					const int32 PairIndex = Helper.AddDefaultValue_Invalid_NeedsRehash();
					ImportValue(MapProperty->KeyProp, Helper.GetKeyPtr(PairIndex), nullptr, KeyJson, Owner, PairPath + TEXT(".key"));
					ImportValue(MapProperty->ValueProp, Helper.GetValuePtr(PairIndex), nullptr, ValueJson, Owner, PairPath);
				};

				const TSharedPtr<FJsonObject>* Object;
				const TArray<TSharedPtr<FJsonValue>>* Pairs;

				if (Json->TryGetObject(Object))
				{
					for (const auto& Pair : (*Object)->Values)
					{
						const FString Key(*Pair.Key);
						AddPair(MakeShared<FJsonValueString>(Key), Pair.Value, Path + TEXT(".") + Key);
					}
				}
				else if (Json->TryGetArray(Pairs))
				{
					for (int32 Index = 0; Index < Pairs->Num(); ++Index)
					{
						const TSharedPtr<FJsonObject>* PairObject;
						if (!(*Pairs)[Index]->TryGetObject(PairObject)) return TypeError(Path, TEXT("an array of {\"key\", \"value\"} objects"), (*Pairs)[Index]);

						AddPair((*PairObject)->TryGetField(TEXT("key")), (*PairObject)->TryGetField(TEXT("value")), FString::Printf(TEXT("%s[%d]"), *Path, Index));
					}
				}
				else
				{
					return TypeError(Path, TEXT("an object or an array of {\"key\", \"value\"} objects"), Json);
				}

				Helper.Rehash();
				return;
			}

			if (Property->IsA<FDelegateProperty>() || Property->IsA<FMulticastDelegateProperty>()) return;

			Error(Path, FString::Printf(TEXT("%s has no text encoding. Use {\"$export\": text}."), *Property->GetClass()->GetName()));
		}

		/**
		 * Reset the value to the baseline by importing the exported baseline value.
		 * Going through the text encoding (instead of copying the memory) gives the instanced objects their own copies instead of sharing the baseline's objects.
		 */
		void ResetValue(const FProperty* Property, void* Value, const void* Baseline, UObject* Owner, const FString& Path)
		{
			if (!Baseline || Property->Identical(Value, Baseline, PPF_DeepComparison)) return;

			FExporter Exporter(BaselineExportContext);
			const TSharedPtr<FJsonValue> BaselineJson = Exporter.ExportValue(Property, Baseline, nullptr, nullptr);

			if (BaselineJson.IsValid()) ImportValue(Property, Value, Baseline, BaselineJson, Owner, Path);
		}

		void ImportOrResetProperty(const FProperty* Property, void* Container, const void* BaselineContainer, const FJsonObject& Json, UObject* Owner, const FString& Path, TSet<FString>& ConsumedKeys)
		{
			const FString Name = Property->GetName();
			const TSharedPtr<FJsonValue> Field = Json.TryGetField(Name);

			if (Field.IsValid()) ConsumedKeys.Add(Name);

			if (Property->ArrayDim == 1)
			{
				void* Value = Property->ContainerPtrToValuePtr<void>(Container);
				const void* Baseline = BaselineContainer ? Property->ContainerPtrToValuePtr<void>(BaselineContainer) : nullptr;

				if (Field.IsValid()) ImportValue(Property, Value, Baseline, Field, Owner, Path);
				else ResetValue(Property, Value, Baseline, Owner, Path);

				return;
			}

			//Static arrays are written as JSON arrays of ArrayDim elements.
			const TArray<TSharedPtr<FJsonValue>>* Elements = nullptr;

			if (Field.IsValid() && (!Field->TryGetArray(Elements) || Elements->Num() != Property->ArrayDim))
			{
				return Error(Path, FString::Printf(TEXT("expected an array of %d elements."), Property->ArrayDim));
			}

			for (int32 Index = 0; Index < Property->ArrayDim; ++Index)
			{
				void* Value = Property->ContainerPtrToValuePtr<void>(Container, Index);
				const void* Baseline = BaselineContainer ? Property->ContainerPtrToValuePtr<void>(BaselineContainer, Index) : nullptr;
				const FString ElementPath = FString::Printf(TEXT("%s[%d]"), *Path, Index);

				if (Elements) ImportValue(Property, Value, Baseline, (*Elements)[Index], Owner, ElementPath);
				else ResetValue(Property, Value, Baseline, Owner, ElementPath);
			}
		}

		void ReportUnknownKeys(const TSharedPtr<FJsonObject>& Json, const TSet<FString>& ConsumedKeys, const FString& TypeName, const FString& Path) const
		{
			for (const auto& Pair : Json->Values)
			{
				const FString Key(*Pair.Key);

				if (Key.StartsWith(TEXT("$")) || ConsumedKeys.Contains(Key)) continue;

				Error(Path.IsEmpty() ? Key : Path + TEXT(".") + Key, FString::Printf(TEXT("%s has no editable property named [%s]. See the catalog for the property names."), *TypeName, *Key));
			}
		}

		void ImportObjectDelta(UObject* Object, const TSharedPtr<FJsonObject>& Delta, TFunctionRef<bool(const FProperty*)> Filter, const FString& PathPrefix)
		{
			const UObject* Baseline = Object->GetClass()->GetDefaultObject();
			const TSharedRef<FJsonObject> Empty = MakeShared<FJsonObject>();
			const FJsonObject& Json = Delta.IsValid() ? *Delta : *Empty;

			TSet<FString> ConsumedKeys;

			for (TFieldIterator<FProperty> It(Object->GetClass()); It; ++It)
			{
				const FProperty* Property = *It;

				const FString Path = PathPrefix.IsEmpty() ? Property->GetName() : PathPrefix + TEXT(".") + Property->GetName();

				if (!Filter(Property))
				{
					//Older documents may have values of properties that are edited on the class only. The value is not applied, and not an error.
					if (FJointPropertyCodec::IsClassDefaultOnlyProperty(Property) && Json.HasField(Property->GetName()))
					{
						ConsumedKeys.Add(Property->GetName());
						Context.Warning(FString::Printf(TEXT("[%s] %s: ignored. The property is edited on the class only (not Instance Editable), so a node can't have its own value. Remove it from the document."), *Context.CurrentNodeId, *Path));
					}

					continue;
				}

				ImportOrResetProperty(Property, Object, Baseline, Json, Object, Path, ConsumedKeys);
			}

			if (Delta.IsValid()) ReportUnknownKeys(Delta, ConsumedKeys, Object->GetClass()->GetName(), PathPrefix);
		}
	};
}

void FJointPropertyCodec::ImportObjectDelta(
	UObject* Object,
	const TSharedPtr<FJsonObject>& Delta,
	TFunctionRef<bool(const FProperty*)> Filter,
	FJointTextImportContext& Context)
{
	if (!Object) return;

	JointPropertyCodecImportHelpers::FImporter Importer(Context);
	Importer.ImportObjectDelta(Object, Delta, Filter, FString());
}

FGuid FJointPropertyCodec::MakeDeterministicGuid(const FString& Seed)
{
	const FTCHARToUTF8 Utf8Seed(*Seed);

	FMD5 Md5;
	Md5.Update(reinterpret_cast<const uint8*>(Utf8Seed.Get()), Utf8Seed.Length());

	uint8 Digest[16];
	Md5.Final(Digest);

	uint32 Components[4];
	FMemory::Memcpy(Components, Digest, sizeof(Components));

	return FGuid(Components[0], Components[1], Components[2], Components[3]);
}
