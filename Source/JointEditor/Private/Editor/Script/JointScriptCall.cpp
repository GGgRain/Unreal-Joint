//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Script/JointScriptCall.h"
#include "Editor/JointEngineCompat.h"

#include "JointEdGraphNode.h"
#include "JointEditorFunctionLibrary.h"
#include "JointManager.h"
#include "JsonObjectConverter.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "Misc/PackageName.h"
#include "Node/JointNodeBase.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "UObject/UObjectIterator.h"

namespace JointScriptCallHelpers
{
	const FName ScriptableMeta(TEXT("JointScriptable"));
	const FName HiddenMeta(TEXT("JointScriptHidden"));

	bool IsInput(const FProperty* Property)
	{
		if (Property->HasAnyPropertyFlags(CPF_ReturnParm)) return false;
		return !Property->HasAnyPropertyFlags(CPF_OutParm) || Property->HasAnyPropertyFlags(CPF_ConstParm);
	}

	bool IsOutput(const FProperty* Property)
	{
		return Property->HasAnyPropertyFlags(CPF_ReturnParm) || (Property->HasAnyPropertyFlags(CPF_OutParm) && !Property->HasAnyPropertyFlags(CPF_ConstParm));
	}

	const TCHAR* GetDirection(const FProperty* Property)
	{
		if (Property->HasAnyPropertyFlags(CPF_ReturnParm)) return TEXT("return");
		if (IsInput(Property)) return TEXT("in");
		//A non-const reference: an output, that can also be given.
		return TEXT("out");
	}

	FString GetLibraryName(const UClass* Class)
	{
		return Class ? Class->GetName() : FString();
	}

	/** The object of a path: a package name means its asset of the same name. */
	UObject* ResolveObject(FString Path, const UClass* Class)
	{
		Path.TrimStartAndEndInline();
		if (Path.IsEmpty() || Path.Equals(TEXT("None"), ESearchCase::IgnoreCase)) return nullptr;

		if (!Path.Contains(TEXT(".")) && FPackageName::IsValidLongPackageName(Path))
		{
			Path = Path + TEXT(".") + FPackageName::GetShortName(Path);
		}

		UObject* Object = StaticFindObject(UObject::StaticClass(), nullptr, *Path);
		if (!Object) Object = StaticLoadObject(UObject::StaticClass(), nullptr, *Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
		return Object;
	}

	/** A class by its path, its Blueprint asset, or its name. */
	UClass* ResolveClass(FString Name)
	{
		Name.TrimStartAndEndInline();
		if (Name.IsEmpty() || Name.Equals(TEXT("None"), ESearchCase::IgnoreCase)) return nullptr;

		if (Name.StartsWith(TEXT("/")))
		{
			if (UClass* Class = LoadObject<UClass>(nullptr, *Name, nullptr, LOAD_NoWarn | LOAD_Quiet)) return Class;

			//A Blueprint asset: its generated class.
			FString ClassPath = Name;
			if (!ClassPath.Contains(TEXT("."))) ClassPath = ClassPath + TEXT(".") + FPackageName::GetShortName(ClassPath);
			if (!ClassPath.EndsWith(TEXT("_C"))) ClassPath += TEXT("_C");
			return LoadObject<UClass>(nullptr, *ClassPath, nullptr, LOAD_NoWarn | LOAD_Quiet);
		}

		if (UClass* Class = JointEngineCompat::FindClassByName(*Name)) return Class;

		//The C++ name with its prefix (UJointNodeBase).
		if (Name.Len() > 1 && (Name[0] == TEXT('U') || Name[0] == TEXT('A')) && FChar::IsUpper(Name[1]))
		{
			return JointEngineCompat::FindClassByName(*Name.Mid(1));
		}

		return nullptr;
	}

	/** A node of a Joint manager by its node guid: the editor node, or the node instance, as the parameter wants. */
	UObject* ResolveNode(const TSharedPtr<FJsonObject>& Object, const UClass* Class, FString& OutError)
	{
		FString ManagerPath;
		FString NodeText;
		Object->TryGetStringField(TEXT("manager"), ManagerPath);
		Object->TryGetStringField(TEXT("node"), NodeText);

		UJointManager* Manager = Cast<UJointManager>(ResolveObject(ManagerPath, UJointManager::StaticClass()));
		if (!Manager)
		{
			OutError = FString::Printf(TEXT("No Joint manager [%s]."), *ManagerPath);
			return nullptr;
		}

		FGuid Guid;
		if (!FGuid::Parse(NodeText, Guid))
		{
			OutError = FString::Printf(TEXT("[%s] is not a node guid."), *NodeText);
			return nullptr;
		}

		UJointEdGraphNode* EdNode = UJointEditorFunctionLibrary::FindGraphNodeWithProvidedNodeInstanceGuid(Manager, Guid);
		if (!EdNode)
		{
			OutError = FString::Printf(TEXT("[%s] has no node [%s]."), *Manager->GetPathName(), *NodeText);
			return nullptr;
		}

		if (EdNode->IsA(Class)) return EdNode;
		if (UObject* Instance = EdNode->GetNodeInstance(); Instance && Instance->IsA(Class)) return Instance;

		OutError = FString::Printf(TEXT("The node [%s] is not a %s."), *NodeText, *Class->GetName());
		return nullptr;
	}

	bool ReadObject(const FObjectProperty* Property, void* ValuePtr, const TSharedPtr<FJsonValue>& Value, FString& OutError)
	{
		const bool bClass = Property->IsA<FClassProperty>();
		const UClass* Expected = bClass ? CastField<FClassProperty>(Property)->MetaClass : Property->PropertyClass;

		UObject* Object = nullptr;

		if (!Value.IsValid() || Value->IsNull())
		{
			Object = nullptr;
		}
		else if (Value->Type == EJson::String)
		{
			Object = bClass ? ResolveClass(Value->AsString()) : ResolveObject(Value->AsString(), Expected);
			if (!Object && !Value->AsString().IsEmpty() && !Value->AsString().Equals(TEXT("None"), ESearchCase::IgnoreCase))
			{
				OutError = FString::Printf(TEXT("No %s [%s]."), bClass ? TEXT("class") : TEXT("object"), *Value->AsString());
				return false;
			}
		}
		else if (Value->Type == EJson::Object)
		{
			const TSharedPtr<FJsonObject> JsonObject = Value->AsObject();
			FString Path;
			if (JsonObject->TryGetStringField(TEXT("$object"), Path))
			{
				Object = bClass ? ResolveClass(Path) : ResolveObject(Path, Expected);
				if (!Object)
				{
					OutError = FString::Printf(TEXT("No object [%s]."), *Path);
					return false;
				}
			}
			else if (JsonObject->HasField(TEXT("manager")) && JsonObject->HasField(TEXT("node")) && !bClass)
			{
				Object = ResolveNode(JsonObject, Expected, OutError);
				if (!Object) return false;
			}
			else
			{
				OutError = TEXT("An object is a path, {\"$object\": path}, or {\"manager\": path, \"node\": guid}.");
				return false;
			}
		}
		else
		{
			OutError = TEXT("An object is a path, {\"$object\": path}, or {\"manager\": path, \"node\": guid}.");
			return false;
		}

		if (Object)
		{
			const bool bMatches = bClass ? (Cast<UClass>(Object) && Cast<UClass>(Object)->IsChildOf(Expected)) : Object->IsA(Expected);
			if (!bMatches)
			{
				OutError = FString::Printf(TEXT("[%s] is not a %s%s."), *Object->GetPathName(), bClass ? TEXT("subclass of ") : TEXT(""), *Expected->GetName());
				return false;
			}
		}

		Property->SetObjectPropertyValue(ValuePtr, Object);
		return true;
	}

	TSharedPtr<FJsonValue> WriteObject(const UObject* Object)
	{
		if (!Object) return MakeShared<FJsonValueNull>();

		TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
		Json->SetStringField(TEXT("$object"), Object->GetPathName());
		Json->SetStringField(TEXT("class"), Object->GetClass()->GetName());

		if (const UJointEdGraphNode* EdNode = Cast<UJointEdGraphNode>(Object))
		{
			if (const UJointNodeBase* Instance = EdNode->GetCastedNodeInstance()) Json->SetStringField(TEXT("nodeGuid"), Instance->GetNodeGuid().ToString(EGuidFormats::DigitsWithHyphens));
		}
		else if (const UJointNodeBase* Node = Cast<UJointNodeBase>(Object))
		{
			Json->SetStringField(TEXT("nodeGuid"), Node->GetNodeGuid().ToString(EGuidFormats::DigitsWithHyphens));
		}

		return MakeShared<FJsonValueObject>(Json);
	}
}

TArray<UFunction*> FJointScriptCall::GetFunctions()
{
	using namespace JointScriptCallHelpers;

	TArray<UFunction*> Functions;

	for (TObjectIterator<UClass> It; It; ++It)
	{
		UClass* Class = *It;
		if (!Class->IsChildOf(UBlueprintFunctionLibrary::StaticClass()) || Class->HasAnyClassFlags(CLASS_Abstract | CLASS_NewerVersionExists | CLASS_Deprecated)) continue;
		if (!Class->HasMetaData(ScriptableMeta)) continue;

		for (TFieldIterator<UFunction> FunctionIt(Class, EFieldIteratorFlags::ExcludeSuper); FunctionIt; ++FunctionIt)
		{
			UFunction* Function = *FunctionIt;
			if (!Function->HasAnyFunctionFlags(FUNC_Static) || !Function->HasAnyFunctionFlags(FUNC_BlueprintCallable | FUNC_BlueprintPure)) continue;
			if (Function->HasMetaData(HiddenMeta) || Function->HasMetaData(TEXT("DeprecatedFunction"))) continue;
			Functions.Add(Function);
		}
	}

	Functions.Sort([](const UFunction& A, const UFunction& B)
	{
		const FString LibraryA = GetLibraryName(A.GetOwnerClass());
		const FString LibraryB = GetLibraryName(B.GetOwnerClass());
		return LibraryA != LibraryB ? LibraryA < LibraryB : A.GetName() < B.GetName();
	});

	return Functions;
}

UFunction* FJointScriptCall::FindFunction(const FString& Name, FString& OutError)
{
	using namespace JointScriptCallHelpers;

	FString Library;
	FString FunctionName = Name.TrimStartAndEnd();
	if (FunctionName.Split(TEXT("."), &Library, &FunctionName, ESearchCase::IgnoreCase, ESearchDir::FromEnd))
	{
		//UJointScriptingLibrary and JointScriptingLibrary both name the library.
		if (Library.Len() > 1 && Library[0] == TEXT('U') && FChar::IsUpper(Library[1])) Library = Library.Mid(1);
	}

	TArray<UFunction*> Matches;
	for (UFunction* Function : GetFunctions())
	{
		if (!Function->GetName().Equals(FunctionName, ESearchCase::IgnoreCase)) continue;
		if (!Library.IsEmpty() && !GetLibraryName(Function->GetOwnerClass()).Equals(Library, ESearchCase::IgnoreCase)) continue;
		Matches.Add(Function);
	}

	if (Matches.Num() == 1) return Matches[0];

	if (Matches.Num() == 0)
	{
		OutError = FString::Printf(TEXT("No callable function [%s]. -list shows them."), *Name);
		return nullptr;
	}

	TArray<FString> Names;
	for (const UFunction* Function : Matches) Names.Add(GetLibraryName(Function->GetOwnerClass()) + TEXT(".") + Function->GetName());
	OutError = FString::Printf(TEXT("[%s] is in more than one library: name one of %s."), *Name, *FString::Join(Names, TEXT(", ")));
	return nullptr;
}

TSharedRef<FJsonObject> FJointScriptCall::DescribeFunction(const UFunction* Function)
{
	using namespace JointScriptCallHelpers;

	TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetStringField(TEXT("name"), Function->GetName());
	Json->SetStringField(TEXT("library"), GetLibraryName(Function->GetOwnerClass()));

#if WITH_EDITOR
	const FString Description = Function->GetToolTipText().ToString();
	if (!Description.IsEmpty()) Json->SetStringField(TEXT("description"), Description);
#endif

	TArray<TSharedPtr<FJsonValue>> Parameters;
	for (TFieldIterator<FProperty> It(Function); It; ++It)
	{
		const FProperty* Property = *It;
		if (!Property->HasAnyPropertyFlags(CPF_Parm)) continue;

		TSharedRef<FJsonObject> Parameter = MakeShared<FJsonObject>();
		Parameter->SetStringField(TEXT("type"), Property->GetCPPType());

		if (const FClassProperty* ClassProperty = CastField<FClassProperty>(Property))
		{
			Parameter->SetStringField(TEXT("class"), ClassProperty->MetaClass->GetPathName());
		}
		else if (const FObjectPropertyBase* ObjectProperty = CastField<FObjectPropertyBase>(Property))
		{
			Parameter->SetStringField(TEXT("class"), ObjectProperty->PropertyClass->GetPathName());
		}

		if (Property->HasAnyPropertyFlags(CPF_ReturnParm))
		{
			Json->SetObjectField(TEXT("returns"), Parameter);
			continue;
		}

		Parameter->SetStringField(TEXT("name"), Property->GetName());
		Parameter->SetStringField(TEXT("direction"), GetDirection(Property));

		const FString DefaultKey = FString(TEXT("CPP_Default_")) + Property->GetName();
		if (Function->HasMetaData(*DefaultKey)) Parameter->SetStringField(TEXT("default"), Function->GetMetaData(*DefaultKey));

		Parameters.Add(MakeShared<FJsonValueObject>(Parameter));
	}

	Json->SetArrayField(TEXT("parameters"), Parameters);
	return Json;
}

FString FJointScriptCall::DescribeFunctions()
{
	TArray<TSharedPtr<FJsonValue>> Functions;
	for (const UFunction* Function : GetFunctions()) Functions.Add(MakeShared<FJsonValueObject>(DescribeFunction(Function)));

	TSharedRef<FJsonObject> Json = MakeShared<FJsonObject>();
	Json->SetArrayField(TEXT("functions"), Functions);

	FString Text;
	const TSharedRef<TJsonWriter<>> Writer = TJsonWriterFactory<>::Create(&Text);
	JointEngineCompat::SerializeJson(Json, Writer);
	return Text;
}

TSharedPtr<FJsonValue> FJointScriptCall::ToJson(const FProperty* Property, const void* ValuePtr)
{
	using namespace JointScriptCallHelpers;

	if (const FObjectProperty* ObjectProperty = CastField<FObjectProperty>(Property))
	{
		return WriteObject(ObjectProperty->GetObjectPropertyValue(ValuePtr));
	}

	if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property); ArrayProperty && ArrayProperty->Inner->IsA<FObjectProperty>())
	{
		FScriptArrayHelper Helper(ArrayProperty, ValuePtr);
		TArray<TSharedPtr<FJsonValue>> Values;
		for (int32 Index = 0; Index < Helper.Num(); ++Index) Values.Add(ToJson(ArrayProperty->Inner, Helper.GetRawPtr(Index)));
		return MakeShared<FJsonValueArray>(Values);
	}

	//Objects in structs and containers are written as objects too, so they can be passed back.
	const FJsonObjectConverter::CustomExportCallback ExportObjects = FJsonObjectConverter::CustomExportCallback::CreateLambda([](FProperty* InnerProperty, const void* InnerValue) -> TSharedPtr<FJsonValue>
	{
		const FObjectProperty* InnerObject = CastField<FObjectProperty>(InnerProperty);
		if (!InnerObject || InnerProperty->IsA<FClassProperty>()) return nullptr;
		return WriteObject(InnerObject->GetObjectPropertyValue(InnerValue));
	});

	return FJsonObjectConverter::UPropertyToJsonValue(const_cast<FProperty*>(Property), ValuePtr, 0, 0, &ExportObjects);
}

bool FJointScriptCall::FromJson(const FProperty* Property, void* ValuePtr, const TSharedPtr<FJsonValue>& Value, FString& OutError)
{
	using namespace JointScriptCallHelpers;

	if (const FObjectProperty* ObjectProperty = CastField<FObjectProperty>(Property))
	{
		return ReadObject(ObjectProperty, ValuePtr, Value, OutError);
	}

	if (const FArrayProperty* ArrayProperty = CastField<FArrayProperty>(Property); ArrayProperty && ArrayProperty->Inner->IsA<FObjectProperty>())
	{
		const TArray<TSharedPtr<FJsonValue>>* Values = nullptr;
		if (!Value.IsValid() || !Value->TryGetArray(Values))
		{
			OutError = TEXT("An array is expected.");
			return false;
		}

		FScriptArrayHelper Helper(ArrayProperty, ValuePtr);
		Helper.Resize(Values->Num());
		for (int32 Index = 0; Index < Values->Num(); ++Index)
		{
			if (!FromJson(ArrayProperty->Inner, Helper.GetRawPtr(Index), (*Values)[Index], OutError))
			{
				OutError = FString::Printf(TEXT("[%d]: %s"), Index, *OutError);
				return false;
			}
		}
		return true;
	}

	if (!Value.IsValid() || !FJsonObjectConverter::JsonValueToUProperty(Value, const_cast<FProperty*>(Property), ValuePtr))
	{
		OutError = FString::Printf(TEXT("A %s is expected."), *Property->GetCPPType());
		return false;
	}

	return true;
}

FJointScriptCallResult FJointScriptCall::Call(const FString& Name, const TSharedPtr<FJsonObject>& Arguments)
{
	using namespace JointScriptCallHelpers;

	FJointScriptCallResult Result;

	UFunction* Function = FindFunction(Name, Result.Error);
	if (!Function) return Result;

	Result.Function = GetLibraryName(Function->GetOwnerClass()) + TEXT(".") + Function->GetName();

	//Every argument the function doesn't have is a mistake of the caller: say so, rather than ignoring it.
	if (Arguments.IsValid())
	{
		for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Arguments->Values)
		{
			const FProperty* Property = Function->FindPropertyByName(FName(*Pair.Key));
			bool bFound = Property && Property->HasAnyPropertyFlags(CPF_Parm) && !Property->HasAnyPropertyFlags(CPF_ReturnParm);
			if (!bFound)
			{
				for (TFieldIterator<FProperty> It(Function); It; ++It)
				{
					if (It->HasAnyPropertyFlags(CPF_Parm) && !It->HasAnyPropertyFlags(CPF_ReturnParm) && It->GetName().Equals(Pair.Key, ESearchCase::IgnoreCase)) bFound = true;
				}
			}

			if (!bFound)
			{
				Result.Error = FString::Printf(TEXT("%s has no parameter [%s]. -list shows its parameters."), *Result.Function, *Pair.Key);
				return Result;
			}
		}
	}

	uint8* Params = static_cast<uint8*>(FMemory::Malloc(FMath::Max<int32>(Function->ParmsSize, 1), Function->GetMinAlignment()));
	FMemory::Memzero(Params, Function->ParmsSize);

	TArray<FProperty*> Parameters;
	for (TFieldIterator<FProperty> It(Function); It; ++It)
	{
		if (!It->HasAnyPropertyFlags(CPF_Parm)) continue;
		It->InitializeValue_InContainer(Params);
		Parameters.Add(*It);
	}

	bool bArgumentsRead = true;

	for (FProperty* Property : Parameters)
	{
		if (Property->HasAnyPropertyFlags(CPF_ReturnParm)) continue;

		void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Params);

		//The argument, by the parameter's name with any case.
		TSharedPtr<FJsonValue> Value;
		if (Arguments.IsValid())
		{
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Arguments->Values)
			{
				if (Pair.Key.Equals(Property->GetName(), ESearchCase::IgnoreCase)) Value = Pair.Value;
			}
		}

		if (Value.IsValid())
		{
			FString Error;
			if (!FromJson(Property, ValuePtr, Value, Error))
			{
				Result.Error = FString::Printf(TEXT("%s: argument [%s]: %s"), *Result.Function, *Property->GetName(), *Error);
				bArgumentsRead = false;
				break;
			}
			continue;
		}

		//Not given: an output, the default value, or null for an object.
		if (!IsInput(Property)) continue;

		const FString DefaultKey = FString(TEXT("CPP_Default_")) + Property->GetName();
		if (Function->HasMetaData(*DefaultKey))
		{
#if UE_VERSION_OLDER_THAN(5, 1, 0)
			Property->ImportText(*Function->GetMetaData(*DefaultKey), ValuePtr, PPF_None, nullptr);
#else
			Property->ImportText_Direct(*Function->GetMetaData(*DefaultKey), ValuePtr, nullptr, PPF_None);
#endif
			continue;
		}

		if (Property->IsA<FObjectPropertyBase>()) continue;

		Result.Error = FString::Printf(TEXT("%s needs the argument [%s] (%s)."), *Result.Function, *Property->GetName(), *Property->GetCPPType());
		bArgumentsRead = false;
		break;
	}

	if (bArgumentsRead)
	{
		Function->GetOwnerClass()->GetDefaultObject()->ProcessEvent(Function, Params);
		Result.bCalled = true;

		Result.Outputs = MakeShared<FJsonObject>();
		for (FProperty* Property : Parameters)
		{
			if (!IsOutput(Property)) continue;

			const void* ValuePtr = Property->ContainerPtrToValuePtr<void>(Params);
			Result.Outputs->SetField(Property->HasAnyPropertyFlags(CPF_ReturnParm) ? TEXT("returnValue") : Property->GetName(), ToJson(Property, ValuePtr));

			if (const FStructProperty* StructProperty = CastField<FStructProperty>(Property); StructProperty && StructProperty->Struct == FJointScriptResult::StaticStruct())
			{
				Result.ScriptResult = *static_cast<const FJointScriptResult*>(ValuePtr);
			}
		}
	}

	for (FProperty* Property : Parameters) Property->DestroyValue_InContainer(Params);
	FMemory::Free(Params);

	return Result;
}
