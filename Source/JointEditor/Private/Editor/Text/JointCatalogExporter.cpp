//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Text/JointCatalogExporter.h"

#include "GameplayTagContainer.h"
#include "GameplayTagsManager.h"
#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointEdGraphNode_Connector.h"
#include "JointEdGraphNode_Foundation.h"
#include "JointEdGraphNode_Fragment.h"
#include "JointEdGraphNode_Manager.h"
#include "JointEdGraphNode_Reroute.h"
#include "JointEdUtils.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonValue.h"
#include "Editor/Text/JointPropertyCodec.h"
#include "Editor/Text/JointTextDocument.h"
#include "GraphNode/JointTreeNodeStyle.h"
#include "Engine/Blueprint.h"
#include "Engine/BlueprintGeneratedClass.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/PackageName.h"
#include "Node/JointFragment.h"
#include "Node/JointNodeBase.h"
#include "SharedType/JointSharedTypes.h"
#include "UObject/TextProperty.h"
#include "UObject/UObjectIterator.h"

namespace JointCatalogExporterHelpers
{
	constexpr int32 CatalogVersion = 2;

	/**
	 * Load the Blueprint classes derived from the base class, so they can be found with TObjectIterator and described.
	 */
	void LoadDerivedBlueprintClasses(const UClass* BaseClass)
	{
		IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();

#if UE_VERSION_OLDER_THAN(5, 1, 0)
		TSet<FName> DerivedClassNames;
		AssetRegistry.GetDerivedClassNames({BaseClass->GetFName()}, {}, DerivedClassNames);

		TArray<FAssetData> Blueprints;
		FJointEdUtils::GetAssetOfType<UBlueprint>(Blueprints, true);
		for (const FAssetData& Blueprint : Blueprints)
		{
			FString GeneratedClassPath;
			if (!Blueprint.GetTagValue(FName(TEXT("GeneratedClass")), GeneratedClassPath)) continue;

			const FString ObjectPath = FPackageName::ExportTextPathToObjectPath(GeneratedClassPath);
			if (DerivedClassNames.Contains(FName(*FPackageName::ObjectPathToObjectName(ObjectPath))))
			{
				LoadObject<UClass>(nullptr, *ObjectPath);
			}
		}
#else
		TSet<FTopLevelAssetPath> DerivedClassPaths;
		AssetRegistry.GetDerivedClassNames({BaseClass->GetClassPathName()}, {}, DerivedClassPaths);

		for (const FTopLevelAssetPath& ClassPath : DerivedClassPaths)
		{
			if (!FindObject<UClass>(ClassPath)) LoadObject<UClass>(nullptr, *ClassPath.ToString());
		}
#endif
	}

	bool IsUsableClass(const UClass* Class)
	{
		if (!Class || Class->HasAnyClassFlags(CLASS_NewerVersionExists | CLASS_Hidden)) return false;

		//Skeleton and reinstanced Blueprint classes are transient copies.
		const FString Name = Class->GetName();
		return !Name.StartsWith(TEXT("SKEL_")) && !Name.StartsWith(TEXT("REINST_"));
	}

	FString FirstLine(const FString& Text)
	{
		FString Line;
		return Text.Split(TEXT("\n"), &Line, nullptr) ? Line.TrimEnd() : Text.TrimEnd();
	}

	/**
	 * "description": the first line of the tooltip, for lists. "details": the whole tooltip (the class or property comment, as the editor's
	 * node description shows it), when it says more than that line: what a node does while it plays is usually written after the first line.
	 */
	void SetDescription(FJsonObject& Object, const FText& ShortTooltip, const FText& FullTooltip, const FString& DisplayName)
	{
		// UE 5.0 starts a property's tooltip with a "<Display Name>:" line (later versions don't). It names the property and says nothing.
		const auto Clean = [&DisplayName](const FText& Tooltip)
		{
			FString Text = Tooltip.ToString().Replace(TEXT("\r\n"), TEXT("\n")).TrimStartAndEnd();
			FString First, Rest;
			if (Text.Split(TEXT("\n"), &First, &Rest) && First.TrimEnd() == DisplayName + TEXT(":")) Text = Rest.TrimStartAndEnd();
			return Text;
		};

		const FString Description = FirstLine(Clean(ShortTooltip));
		if (!Description.IsEmpty()) Object.SetStringField(TEXT("description"), Description);

		const FString Details = Clean(FullTooltip);
		if (!Details.IsEmpty() && Details != Description) Object.SetStringField(TEXT("details"), Details);
	}

	/**
	 * Describe the pins of the pin data, named the way the text links name them: '#index' is appended when a name repeats in the same direction.
	 */
	TArray<TSharedPtr<FJsonValue>> DescribePinData(const TArray<FJointEdPinData>& PinData)
	{
		TArray<TSharedPtr<FJsonValue>> Pins;

		for (int32 Index = 0; Index < PinData.Num(); ++Index)
		{
			const FJointEdPinData& Data = PinData[Index];

			int32 SameNameCount = 0;
			int32 PinIndex = 0;

			for (int32 OtherIndex = 0; OtherIndex < PinData.Num(); ++OtherIndex)
			{
				if (PinData[OtherIndex].PinName != Data.PinName || PinData[OtherIndex].Direction != Data.Direction) continue;
				if (OtherIndex == Index) PinIndex = SameNameCount;
				++SameNameCount;
			}

			FString Name = Data.PinName.ToString();
			if (SameNameCount > 1) Name += FString::Printf(TEXT("#%d"), PinIndex);

			TSharedRef<FJsonObject> Pin = MakeShared<FJsonObject>();
			Pin->SetStringField(TEXT("name"), Name);
			Pin->SetStringField(TEXT("direction"), Data.Direction == EGPD_Output ? TEXT("output") : TEXT("input"));
			Pins.Add(MakeShared<FJsonValueObject>(Pin));
		}

		return Pins;
	}

	/**
	 * Get the pins an editor node of the class has right after it is placed, without any attached fragment.
	 * The node is built in the transient package and is not added to any graph.
	 * @param Setup Optional setup of the editor node before its pins are allocated.
	 */
	TArray<TSharedPtr<FJsonValue>> DescribeDefaultPins(const TSubclassOf<UJointEdGraphNode> EdClass, UClass* NodeClass, TFunction<void(UJointEdGraphNode*)> Setup = nullptr)
	{
		UJointEdGraph* Graph = NewObject<UJointEdGraph>(GetTransientPackage(), NAME_None, RF_Transient);
		UJointEdGraphNode* EdNode = NewObject<UJointEdGraphNode>(Graph, EdClass, NAME_None, RF_Transient);
		UJointNodeBase* NodeInstance = NodeClass ? NewObject<UJointNodeBase>(GetTransientPackage(), NodeClass, NAME_None, RF_Transient) : nullptr;

		EdNode->NodeInstance = NodeInstance;
		if (Setup) Setup(EdNode);

		//Same order as placing a node: the default pins, then the pins of the node instance (OnUpdatePinData).
		EdNode->AllocateDefaultPins();
		EdNode->ReallocatePins();

		TArray<TSharedPtr<FJsonValue>> Pins = DescribePinData(EdNode->GetPinDataFromThis());

		EdNode->MarkAsGarbage();
		if (NodeInstance) NodeInstance->MarkAsGarbage();
		Graph->MarkAsGarbage();

		return Pins;
	}

	/**
	 * Pins of the node kinds that have no node class. Links use these names.
	 */
	TSharedRef<FJsonObject> BuildNodeKinds()
	{
		auto MakeKind = [](const TArray<TSharedPtr<FJsonValue>>& Pins, const TCHAR* Note)
		{
			TSharedRef<FJsonObject> Kind = MakeShared<FJsonObject>();
			Kind->SetArrayField(TEXT("pins"), Pins);
			if (Note) Kind->SetStringField(TEXT("note"), Note);
			return Kind;
		};

		TSharedRef<FJsonObject> Kinds = MakeShared<FJsonObject>();

		Kinds->SetObjectField(JointTextNodeKind::Manager, MakeKind(DescribeDefaultPins(UJointEdGraphNode_Manager::StaticClass(), nullptr), nullptr));
		Kinds->SetObjectField(JointTextNodeKind::Reroute, MakeKind(DescribeDefaultPins(UJointEdGraphNode_Reroute::StaticClass(), nullptr), nullptr));

		//The connector has a single pin, and its direction is stored in the editor node (ed.Direction).
		TArray<TSharedPtr<FJsonValue>> ConnectorPins = DescribeDefaultPins(UJointEdGraphNode_Connector::StaticClass(), nullptr, [](UJointEdGraphNode* EdNode)
		{
			CastChecked<UJointEdGraphNode_Connector>(EdNode)->Direction = EGPD_Input;
		});
		ConnectorPins.Append(DescribeDefaultPins(UJointEdGraphNode_Connector::StaticClass(), nullptr, [](UJointEdGraphNode* EdNode)
		{
			CastChecked<UJointEdGraphNode_Connector>(EdNode)->Direction = EGPD_Output;
		}));
		Kinds->SetObjectField(JointTextNodeKind::Connector, MakeKind(ConnectorPins,
			TEXT("A connector has one pin: 'In' when ed.Direction is EGPD_Input, 'Out' when it is EGPD_Output.")));

		Kinds->SetObjectField(JointTextNodeKind::Composite, MakeKind({},
			TEXT("Its pins are its 'pins' ({\"in\": [names], \"out\": [names]}), and its sub graph is 'graph'. A new composite node makes its graph with an entry and an exit tunnel node.")));

		Kinds->SetObjectField(JointTextNodeKind::Tunnel, MakeKind({},
			TEXT("The entry ('tunnel': 'entry') or exit ('tunnel': 'exit') of a sub graph. The entry's outputs are the composite node's 'in' pins, the exit's inputs its 'out' pins. Made and removed with the composite node.")));

		return Kinds;
	}

	/**
	 * "view": how the Tree style of the graph draws a node of the class, from its class defaults, for the views outside the engine:
	 * the accent ("#RRGGBB", normalized as the editor does), the class name of its row and whether the row shows it, whether a new node
	 * starts collapsed, and the properties of its simple display ("pinned": always shown as a row, else a chip while it is set).
	 */
	TSharedRef<FJsonObject> DescribeView(const UJointNodeBase& Node)
	{
		const FJointEdNodeSetting& Setting = Node.EdNodeSetting;
		const FJointEdTreeNodeSetting& TreeSetting = Node.EdTreeNodeSetting;

		TSharedRef<FJsonObject> View = MakeShared<FJsonObject>();

		const FColor Accent = JointTreeNodeStyle::GetAccent(Setting, TreeSetting).ToFColor(true);
		View->SetStringField(TEXT("accent"), FString::Printf(TEXT("#%02X%02X%02X"), Accent.R, Accent.G, Accent.B));

		const FText ClassName = Setting.bUseSimplifiedDisplayClassFriendlyNameText
			? Setting.SimplifiedClassFriendlyNameText
			: FJointEdUtils::GetFriendlyNameFromClass(Node.GetClass());
		View->SetStringField(TEXT("className"), ClassName.ToString());
		View->SetBoolField(TEXT("showClassName"), TreeSetting.bShowClassName && Setting.bAllowDisplayClassFriendlyNameText);
		View->SetBoolField(TEXT("collapsed"), TreeSetting.bCollapsedByDefault);

		TArray<TSharedPtr<FJsonValue>> Display;
		for (const FJointGraphNodePropertyData& Data : Setting.PropertyDataForSimpleDisplayOnGraphNode)
		{
			if (Data.PropertyName.IsNone()) continue;

			TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
			Item->SetStringField(TEXT("name"), Data.PropertyName.ToString());
			Item->SetBoolField(TEXT("pinned"), Data.bAlwaysShowOnNode);
			Display.Add(MakeShared<FJsonValueObject>(Item));
		}
		View->SetArrayField(TEXT("display"), Display);

		return View;
	}

	struct FCatalogBuilder
	{
		TSharedRef<FJsonObject> Structs = MakeShared<FJsonObject>();
		TSharedRef<FJsonObject> Objects = MakeShared<FJsonObject>();
		TSharedRef<FJsonObject> Enums = MakeShared<FJsonObject>();

		TArray<const UScriptStruct*> PendingStructs;
		TArray<const UClass*> PendingInstancedBases;
		TSet<const UObject*> Queued;

		void QueueStruct(const UScriptStruct* Struct)
		{
			if (Struct && !Queued.Contains(Struct))
			{
				Queued.Add(Struct);
				PendingStructs.Add(Struct);
			}
		}

		void QueueInstancedBase(const UClass* Class)
		{
			if (Class && !Queued.Contains(Class))
			{
				Queued.Add(Class);
				PendingInstancedBases.Add(Class);
			}
		}

		void AddEnum(const UEnum* Enum)
		{
			if (!Enum || Enums->HasField(Enum->GetPathName())) return;

			TArray<TSharedPtr<FJsonValue>> Values;

			//The last entry is the autogenerated _MAX entry.
			for (int32 Index = 0; Index < Enum->NumEnums() - 1; ++Index)
			{
				if (Enum->HasMetaData(TEXT("Hidden"), Index)) continue;
				Values.Add(MakeShared<FJsonValueString>(Enum->GetNameStringByIndex(Index)));
			}

			Enums->SetArrayField(Enum->GetPathName(), Values);
		}

		TSharedRef<FJsonObject> DescribeType(const FProperty* Property)
		{
			TSharedRef<FJsonObject> Type = MakeShared<FJsonObject>();

			auto SetType = [&Type](const TCHAR* TypeName) { Type->SetStringField(TEXT("type"), TypeName); };

			if (Property->IsA<FBoolProperty>()) { SetType(TEXT("bool")); return Type; }

			if (const FEnumProperty* EnumProperty = CastField<FEnumProperty>(Property))
			{
				SetType(TEXT("enum"));
				Type->SetStringField(TEXT("enum"), EnumProperty->GetEnum()->GetPathName());
				AddEnum(EnumProperty->GetEnum());
				return Type;
			}

			if (const FByteProperty* ByteProperty = CastField<FByteProperty>(Property); ByteProperty && ByteProperty->Enum)
			{
				SetType(TEXT("enum"));
				Type->SetStringField(TEXT("enum"), ByteProperty->Enum->GetPathName());
				AddEnum(ByteProperty->Enum);
				return Type;
			}

			if (const FNumericProperty* NumericProperty = CastField<FNumericProperty>(Property))
			{
				SetType(NumericProperty->IsFloatingPoint() ? TEXT("number") : TEXT("integer"));
				return Type;
			}

			if (Property->IsA<FStrProperty>()) { SetType(TEXT("string")); return Type; }
			if (Property->IsA<FNameProperty>()) { SetType(TEXT("name")); return Type; }
			if (Property->IsA<FTextProperty>()) { SetType(TEXT("text")); return Type; }

			if (const FSoftClassProperty* SoftClassProperty = CastField<FSoftClassProperty>(Property))
			{
				SetType(TEXT("softClass"));
				Type->SetStringField(TEXT("class"), SoftClassProperty->MetaClass ? SoftClassProperty->MetaClass->GetPathName() : FString());
				return Type;
			}

			if (const FSoftObjectProperty* SoftObjectProperty = CastField<FSoftObjectProperty>(Property))
			{
				SetType(SoftObjectProperty->PropertyClass && SoftObjectProperty->PropertyClass->IsChildOf(UJointNodeBase::StaticClass()) ? TEXT("nodeReference") : TEXT("softObject"));
				Type->SetStringField(TEXT("class"), SoftObjectProperty->PropertyClass ? SoftObjectProperty->PropertyClass->GetPathName() : FString());
				return Type;
			}

			if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
			{
				SetType(TEXT("class"));
				Type->SetStringField(TEXT("class"), ClassProperty->MetaClass ? ClassProperty->MetaClass->GetPathName() : FString());
				return Type;
			}

			if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
			{
				const UClass* PropertyClass = ObjectProperty->PropertyClass;

				//Only the Instanced properties own their objects. An EditInlineNew class referenced by a plain property is an asset reference.
				if (Property->HasAnyPropertyFlags(CPF_InstancedReference | CPF_PersistentInstance))
				{
					SetType(TEXT("instanced"));
					QueueInstancedBase(PropertyClass);
				}
				else
				{
					SetType(PropertyClass && PropertyClass->IsChildOf(UJointNodeBase::StaticClass()) ? TEXT("nodeReference") : TEXT("object"));
				}

				Type->SetStringField(TEXT("class"), PropertyClass ? PropertyClass->GetPathName() : FString());
				return Type;
			}

			if (const FInterfaceProperty* InterfaceProperty = CastField<FInterfaceProperty>(Property))
			{
				SetType(TEXT("object"));
				Type->SetStringField(TEXT("interface"), InterfaceProperty->InterfaceClass ? InterfaceProperty->InterfaceClass->GetPathName() : FString());
				return Type;
			}

			if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property))
			{
				const UScriptStruct* Struct = StructProperty->Struct;

				if (Struct == FGameplayTag::StaticStruct())
				{
					SetType(TEXT("gameplayTag"));
				}
				else if (Struct == FGameplayTagContainer::StaticStruct())
				{
					SetType(TEXT("gameplayTagContainer"));
				}
				else if (Struct == TBaseStructure<FGuid>::Get())
				{
					SetType(TEXT("guid"));
				}
				else if (Struct == TBaseStructure<FSoftObjectPath>::Get() || Struct == TBaseStructure<FSoftClassPath>::Get())
				{
					SetType(TEXT("softObject"));
				}
				else
				{
					SetType(TEXT("struct"));
					Type->SetStringField(TEXT("struct"), Struct->GetPathName());
					QueueStruct(Struct);
				}

				//Tag filters of the gameplay tag properties, ex) meta=(Categories="CG.Narrative")
				if (Property->HasMetaData(TEXT("Categories"))) Type->SetStringField(TEXT("categories"), Property->GetMetaData(TEXT("Categories")));

				return Type;
			}

			if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property))
			{
				SetType(TEXT("array"));
				Type->SetObjectField(TEXT("element"), DescribeType(ArrayProperty->Inner));
				return Type;
			}

			if (const FSetProperty* SetProperty = CastField<FSetProperty>(Property))
			{
				SetType(TEXT("set"));
				Type->SetObjectField(TEXT("element"), DescribeType(SetProperty->ElementProp));
				return Type;
			}

			if (const FMapProperty* MapProperty = CastField<FMapProperty>(Property))
			{
				SetType(TEXT("map"));
				Type->SetObjectField(TEXT("key"), DescribeType(MapProperty->KeyProp));
				Type->SetObjectField(TEXT("value"), DescribeType(MapProperty->ValueProp));
				return Type;
			}

			SetType(TEXT("export"));
			return Type;
		}

		/**
		 * The node classes a node pointer accepts, from its default value. Joint compares the exact classes, not their children.
		 */
		static void DescribeNodePointerRestrictions(const FProperty* Property, const void* DefaultContainer, const TSharedRef<FJsonObject>& OutDescription)
		{
			const FStructProperty* StructProperty = CastField<FStructProperty>(Property);
			if (!DefaultContainer || !StructProperty || StructProperty->Struct != FJointNodePointer::StaticStruct() || Property->ArrayDim != 1) return;

			const FJointNodePointer* Pointer = StructProperty->ContainerPtrToValuePtr<FJointNodePointer>(DefaultContainer);

			auto ToPaths = [](const TSet<TSubclassOf<UJointNodeBase>>& Classes)
			{
				TArray<FString> Paths;
				for (const TSubclassOf<UJointNodeBase>& Class : Classes)
				{
					if (Class) Paths.Add(Class->GetPathName());
				}
				Paths.Sort();

				TArray<TSharedPtr<FJsonValue>> Values;
				for (const FString& Path : Paths) Values.Add(MakeShared<FJsonValueString>(Path));
				return Values;
			};

			if (Pointer->AllowedType.Num() > 0) OutDescription->SetArrayField(TEXT("allowedClasses"), ToPaths(Pointer->AllowedType));
			if (Pointer->DisallowedType.Num() > 0) OutDescription->SetArrayField(TEXT("disallowedClasses"), ToPaths(Pointer->DisallowedType));
		}

		TSharedRef<FJsonObject> DescribeProperty(const FProperty* Property, const void* DefaultContainer)
		{
			TSharedRef<FJsonObject> Description = DescribeType(Property);

			//Put the name first for readability - rebuild with the name as the first field.
			TSharedRef<FJsonObject> Ordered = MakeShared<FJsonObject>();
			Ordered->SetStringField(TEXT("name"), Property->GetName());
			for (const auto& Pair : Description->Values) Ordered->SetField(*Pair.Key, Pair.Value);

			if (Property->ArrayDim > 1) Ordered->SetNumberField(TEXT("fixedSize"), Property->ArrayDim);

			const FString Category = Property->GetMetaData(TEXT("Category"));
			if (!Category.IsEmpty()) Ordered->SetStringField(TEXT("category"), Category);

			SetDescription(*Ordered, Property->GetToolTipText(true), Property->GetToolTipText(false), Property->GetDisplayNameText().ToString());

			DescribeNodePointerRestrictions(Property, DefaultContainer, Ordered);

			return Ordered;
		}

		/**
		 * @param DefaultContainer Default object of the class, if any. Used for the restrictions of the node pointers.
		 */
		TArray<TSharedPtr<FJsonValue>> DescribeProperties(const UStruct* Struct, TFunctionRef<bool(const FProperty*)> Filter, const void* DefaultContainer = nullptr)
		{
			TArray<TSharedPtr<FJsonValue>> Properties;

			for (TFieldIterator<FProperty> It(Struct); It; ++It)
			{
				if (!Filter(*It)) continue;
				Properties.Add(MakeShared<FJsonValueObject>(DescribeProperty(*It, DefaultContainer)));
			}

			return Properties;
		}

		static TSubclassOf<UJointEdGraphNode> GetEdClass(UClass* NodeClass)
		{
			if (TSubclassOf<UJointEdGraphNode> EdClass = FJointEdUtils::FindEdClassForNode(FJointEdUtils::FindClassDataForNodeClass(NodeClass)))
			{
				return EdClass;
			}

			return NodeClass->IsChildOf(UJointFragment::StaticClass()) ? UJointEdGraphNode_Fragment::StaticClass() : UJointEdGraphNode_Foundation::StaticClass();
		}

		TSharedRef<FJsonObject> DescribeNodeClass(UClass* NodeClass)
		{
			TSharedRef<FJsonObject> Description = MakeShared<FJsonObject>();
			Description->SetStringField(TEXT("class"), NodeClass->GetPathName());
			Description->SetStringField(TEXT("displayName"), NodeClass->GetDisplayNameText().ToString());
			Description->SetStringField(TEXT("kind"), NodeClass->IsChildOf(UJointFragment::StaticClass()) ? TEXT("fragment") : TEXT("base"));

			if (NodeClass->HasAnyClassFlags(CLASS_Abstract)) Description->SetBoolField(TEXT("abstract"), true);
			if (NodeClass->HasAnyClassFlags(CLASS_Deprecated)) Description->SetBoolField(TEXT("deprecated"), true);
			if (Cast<UBlueprintGeneratedClass>(NodeClass)) Description->SetBoolField(TEXT("blueprint"), true);

			if (const UClass* SuperClass = NodeClass->GetSuperClass()) Description->SetStringField(TEXT("parent"), SuperClass->GetPathName());

			SetDescription(*Description, NodeClass->GetToolTipText(true), NodeClass->GetToolTipText(false), NodeClass->GetDisplayNameText().ToString());

			if (const UJointNodeBase* Default = Cast<UJointNodeBase>(NodeClass->GetDefaultObject())) Description->SetObjectField(TEXT("view"), DescribeView(*Default));

			if (!NodeClass->HasAnyClassFlags(CLASS_Abstract))
			{
				const TSubclassOf<UJointEdGraphNode> EdClass = GetEdClass(NodeClass);
				Description->SetStringField(TEXT("edClass"), EdClass->GetPathName());

				//Pins of a fragment are shown on its parent-most node, but links still name the fragment.
				Description->SetArrayField(TEXT("pins"), DescribeDefaultPins(EdClass, NodeClass));
			}

			TArray<TSharedPtr<FJsonValue>> Properties = DescribeProperties(NodeClass, &FJointPropertyCodec::IsEditableInstanceProperty, NodeClass->GetDefaultObject());

			//The class default of each property, in the text form: a document leaves out a value that is equal to it.
			FJointTextExportContext DefaultsContext;
			if (const TSharedPtr<FJsonObject> Defaults = FJointPropertyCodec::ExportObjectDelta(NodeClass->GetDefaultObject(), nullptr, &FJointPropertyCodec::IsEditableInstanceProperty, DefaultsContext))
			{
				for (const TSharedPtr<FJsonValue>& Value : Properties)
				{
					const TSharedPtr<FJsonObject> Property = Value->AsObject();
					if (const TSharedPtr<FJsonValue> Default = Defaults->TryGetField(Property->GetStringField(TEXT("name"))))
					{
						Property->SetField(TEXT("default"), Default);
					}
				}
			}

			Description->SetArrayField(TEXT("properties"), Properties);

			//Edited on the class only: a document can't set them (older documents that do get a warning).
			TArray<TSharedPtr<FJsonValue>> ClassDefaultOnly;
			for (TFieldIterator<FProperty> It(NodeClass); It; ++It)
			{
				if (FJointPropertyCodec::IsClassDefaultOnlyProperty(*It)) ClassDefaultOnly.Add(MakeShared<FJsonValueString>(It->GetName()));
			}
			if (!ClassDefaultOnly.IsEmpty()) Description->SetArrayField(TEXT("classDefaultOnly"), ClassDefaultOnly);

			return Description;
		}

		/**
		 * Describe the queued structs and instanced object classes. Describing them can queue more, so loop until nothing is left.
		 */
		void DrainQueues()
		{
			while (PendingStructs.Num() > 0 || PendingInstancedBases.Num() > 0)
			{
				while (PendingStructs.Num() > 0)
				{
					const UScriptStruct* Struct = PendingStructs.Pop();

					TSharedRef<FJsonObject> Description = MakeShared<FJsonObject>();
					Description->SetArrayField(TEXT("fields"), DescribeProperties(Struct, [](const FProperty* Field)
					{
						return !Field->HasAnyPropertyFlags(CPF_Transient | CPF_Deprecated);
					}));

					Structs->SetObjectField(Struct->GetPathName(), Description);
				}

				while (PendingInstancedBases.Num() > 0)
				{
					const UClass* BaseClass = PendingInstancedBases.Pop();

					LoadDerivedBlueprintClasses(BaseClass);

					for (TObjectIterator<UClass> It; It; ++It)
					{
						UClass* Class = *It;

						if (!Class->IsChildOf(BaseClass) || !IsUsableClass(Class)) continue;
						if (Class->HasAnyClassFlags(CLASS_Abstract) || !Class->HasAnyClassFlags(CLASS_EditInlineNew)) continue;
						if (Objects->HasField(Class->GetPathName())) continue;

						TSharedRef<FJsonObject> Description = MakeShared<FJsonObject>();
						Description->SetStringField(TEXT("base"), BaseClass->GetPathName());
						Description->SetStringField(TEXT("displayName"), Class->GetDisplayNameText().ToString());
						Description->SetArrayField(TEXT("properties"), DescribeProperties(Class, &FJointPropertyCodec::IsEditableInstanceProperty, Class->GetDefaultObject()));

						Objects->SetObjectField(Class->GetPathName(), Description);
					}
				}
			}
		}

		static TSharedRef<FJsonObject> SortedByKey(const TSharedRef<FJsonObject>& Object)
		{
			//The key type of FJsonObject differs between engine versions (FString / FSharedString). Both dereference to a TCHAR string.
			TArray<FString> Keys;
			for (const auto& Pair : Object->Values) Keys.Add(FString(*Pair.Key));
			Keys.Sort();

			TSharedRef<FJsonObject> Sorted = MakeShared<FJsonObject>();
			for (const FString& Key : Keys) Sorted->SetField(Key, Object->TryGetField(Key));
			return Sorted;
		}
	};

	void PrepareAssetRegistry()
	{
		IAssetRegistry& AssetRegistry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();

		//Commandlets don't scan the assets on startup, so the Blueprint classes would be missing from the catalog.
		if (IsRunningCommandlet()) AssetRegistry.SearchAllAssets(true);

		AssetRegistry.WaitForCompletion();
	}
}

TSharedRef<FJsonObject> FJointCatalogExporter::BuildCatalog()
{
	using namespace JointCatalogExporterHelpers;

	PrepareAssetRegistry();
	LoadDerivedBlueprintClasses(UJointNodeBase::StaticClass());

	TArray<UClass*> NodeClasses;

	for (TObjectIterator<UClass> It; It; ++It)
	{
		if (It->IsChildOf(UJointNodeBase::StaticClass()) && IsUsableClass(*It)) NodeClasses.Add(*It);
	}

	NodeClasses.Sort([](const UClass& A, const UClass& B) { return A.GetPathName() < B.GetPathName(); });

	FCatalogBuilder Builder;
	TArray<TSharedPtr<FJsonValue>> ClassDescriptions;

	for (UClass* NodeClass : NodeClasses)
	{
		ClassDescriptions.Add(MakeShared<FJsonValueObject>(Builder.DescribeNodeClass(NodeClass)));
	}

	Builder.DrainQueues();

	TSharedRef<FJsonObject> Catalog = MakeShared<FJsonObject>();
	Catalog->SetStringField(TEXT("format"), TEXT("joint-catalog"));
	Catalog->SetNumberField(TEXT("version"), CatalogVersion);
	Catalog->SetNumberField(TEXT("textFormatVersion"), JointTextFormat::Version);
	Catalog->SetStringField(TEXT("pinsNote"), TEXT("'pins' are the pins right after a node is placed. Nodes can add or remove pins when their properties or fragments change (ex, a foundation node hides 'Out' when a fragment provides outputs)."));
	Catalog->SetObjectField(TEXT("nodeKinds"), BuildNodeKinds());
	Catalog->SetArrayField(TEXT("classes"), ClassDescriptions);
	Catalog->SetObjectField(TEXT("structs"), FCatalogBuilder::SortedByKey(Builder.Structs));
	Catalog->SetObjectField(TEXT("objects"), FCatalogBuilder::SortedByKey(Builder.Objects));
	Catalog->SetObjectField(TEXT("enums"), FCatalogBuilder::SortedByKey(Builder.Enums));

	//The registered gameplay tags, so the offline tools report a tag that the engine would refuse.
	FGameplayTagContainer AllTags;
	UGameplayTagsManager::Get().RequestAllGameplayTags(AllTags, false);

	TArray<FString> TagNames;
	for (const FGameplayTag& Tag : AllTags) TagNames.Add(Tag.ToString());
	TagNames.Sort();

	TArray<TSharedPtr<FJsonValue>> TagValues;
	for (const FString& TagName : TagNames) TagValues.Add(MakeShared<FJsonValueString>(TagName));
	Catalog->SetArrayField(TEXT("gameplayTags"), TagValues);

	return Catalog;
}

TArray<TSharedPtr<FJsonValue>> FJointCatalogExporter::DescribeDefaultPins(UClass* NodeClass)
{
	using namespace JointCatalogExporterHelpers;

	if (!NodeClass || NodeClass->HasAnyClassFlags(CLASS_Abstract) || !NodeClass->IsChildOf(UJointNodeBase::StaticClass())) return {};

	return JointCatalogExporterHelpers::DescribeDefaultPins(FCatalogBuilder::GetEdClass(NodeClass), NodeClass);
}

TSharedRef<FJsonObject> FJointCatalogExporter::DescribeNodeClass(UClass* NodeClass)
{
	JointCatalogExporterHelpers::FCatalogBuilder Builder;
	return Builder.DescribeNodeClass(NodeClass);
}

TSharedRef<FJsonObject> FJointCatalogExporter::DescribeNodeKinds()
{
	return JointCatalogExporterHelpers::BuildNodeKinds();
}

FString FJointCatalogExporter::GetTextSchema()
{
	//Keep in sync with FJointTextDocument::ToJson.
	return TEXT(R"JSON({
	"$schema": "https://json-schema.org/draft/2020-12/schema",
	"$id": "joint-text.schema.json",
	"title": "Joint text document",
	"description": "Joint manager graph as text. Node classes and their properties are described by joint-catalog.json.",
	"type": "object",
	"required": ["format", "version", "asset", "graphs"],
	"additionalProperties": false,
	"properties": {
		"format": { "const": "joint-text" },
		"version": { "const": 1 },
		"asset": { "type": "string", "pattern": "^/", "description": "Package path of the Joint manager, ex) /Game/Narrative/JM_Foo" },
		"props": { "type": "object", "description": "Joint manager properties that differ from the class defaults." },
		"graphs": { "type": "array", "minItems": 1, "items": { "$ref": "#/$defs/graph" }, "description": "Root graph ('root') first, then the sub graphs." }
	},
	"$defs": {
		"graph": {
			"type": "object",
			"required": ["id", "nodes"],
			"additionalProperties": false,
			"properties": {
				"id": { "type": "string", "minLength": 1 },
				"nodes": { "type": "array", "items": { "$ref": "#/$defs/node" } },
				"links": { "type": "array", "items": { "$ref": "#/$defs/link" } }
			}
		},
		"node": {
			"type": "object",
			"required": ["id"],
			"additionalProperties": false,
			"properties": {
				"id": { "type": "string", "minLength": 1, "description": "Unique in the document." },
				"kind": { "enum": ["node", "manager", "connector", "reroute", "composite", "tunnel", "comment", "unknown"], "default": "node" },
				"class": { "type": "string", "description": "Node instance class path. Required for the 'node' kind." },
				"guid": { "type": "string", "description": "Node instance guid. Optional - derived from the asset and the id when missing." },
				"edClass": { "type": "string", "description": "Editor node class path. Only when it differs from the default editor class of the node class." },
				"graph": { "type": "string", "description": "Sub graph id of a 'composite' node." },
				"tunnel": { "enum": ["entry", "exit"], "description": "The side of its sub graph a 'tunnel' node is." },
				"pins": {
					"type": "object",
					"additionalProperties": false,
					"description": "The pins of a 'composite' node, by direction. Its tunnel nodes have the same pins.",
					"properties": {
						"in": { "type": "array", "items": { "type": "string", "minLength": 1 } },
						"out": { "type": "array", "items": { "type": "string", "minLength": 1 } }
					}
				},
				"comment": { "type": "string" },
				"wraps": { "type": "array", "items": { "type": "string", "minLength": 1 }, "description": "The top level nodes a 'comment' box goes around. A box without a layout is fitted around them." },
				"meta": { "type": "object", "additionalProperties": { "type": "string" }, "description": "Data of the format that wrote the node. Joint keeps it and writes it back, and never reads it." },
				"props": { "type": "object", "description": "Node instance properties that differ from the class defaults." },
				"ed": { "type": "object", "description": "Editor node properties that differ from the editor class defaults." },
				"layout": { "$ref": "#/$defs/layout" },
				"fragments": { "type": "array", "items": { "$ref": "#/$defs/node" }, "description": "Attached fragments in execution order." }
			}
		},
		"layout": {
			"type": "object",
			"required": ["x", "y"],
			"additionalProperties": false,
			"properties": {
				"x": { "type": "number" },
				"y": { "type": "number" },
				"w": { "type": "number" },
				"h": { "type": "number" }
			}
		},
		"link": {
			"type": "object",
			"required": ["from", "fromPin", "to", "toPin"],
			"additionalProperties": false,
			"properties": {
				"from": { "type": "string", "description": "Id of the node that owns the output pin (a fragment id when the pin comes from a fragment)." },
				"fromPin": { "type": "string", "description": "Pin name. '#index' is appended when the name repeats on the same node." },
				"to": { "type": "string" },
				"toPin": { "type": "string" },
				"via": {
					"type": "array",
					"items": { "type": "array", "items": { "type": "number" }, "minItems": 2, "maxItems": 2 },
					"description": "The points of the link: the positions of the reroute nodes the layout placed on it. Missing: the link keeps its route."
				}
			}
		}
	}
}
)JSON");
}
