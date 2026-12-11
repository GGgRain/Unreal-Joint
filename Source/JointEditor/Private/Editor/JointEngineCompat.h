//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

// Editor APIs that changed after UE 5.0, behind one call each: every engine version from 5.0 on behaves the same.
// Boundaries were checked against 5.0 and 5.8; versions in between follow the release that introduced the newer API.

#include "CoreMinimal.h"
#include "AssetRegistry/AssetData.h"
#include "AssetRegistry/AssetRegistryModule.h"
#include "Dom/JsonObject.h"
#include "Serialization/JsonSerializer.h"
#include "Serialization/JsonWriter.h"
#include "ContentBrowserMenuContexts.h"
#include "Misc/EngineVersionComparison.h"
#include "Misc/MessageDialog.h"
#include "ToolMenus.h"
#include "UObject/UObjectGlobals.h"

#if UE_VERSION_OLDER_THAN(5, 1, 0)
#include "ContentBrowserDataSubsystem.h"
#include "ContentBrowserModule.h"
#include "IContentBrowserDataModule.h"
#include "IContentBrowserSingleton.h"
#endif

namespace JointEngineCompat
{
	/** The tool menu of the content browser's context menu for assets of this class. */
	inline UToolMenu* ExtendAssetContextMenu(const UClass* AssetClass)
	{
#if UE_VERSION_OLDER_THAN(5, 1, 0)
		return UToolMenus::Get()->ExtendMenu(UToolMenus::JoinMenuPaths(TEXT("ContentBrowser.AssetContextMenu"), AssetClass->GetFName()));
#else
		return UE::ContentBrowser::ExtendToolMenu_AssetContextMenu(const_cast<UClass*>(AssetClass));
#endif
	}

	/** The assets the content browser's context menu is for. */
	inline TArray<FAssetData> GetSelectedAssets(const UContentBrowserAssetContextMenuContext* Context)
	{
		TArray<FAssetData> Assets;
		if (!Context) return Assets;
#if UE_VERSION_OLDER_THAN(5, 1, 0)
		for (UObject* Object : Context->GetSelectedObjects()) if (Object) Assets.Add(FAssetData(Object));
#else
		Assets = Context->SelectedAssets;
#endif
		return Assets;
	}

	/** Tests: a context as the content browser makes it for one asset. */
	inline void AddSelectedAsset(UContentBrowserAssetContextMenuContext* Context, UObject* Asset)
	{
#if UE_VERSION_OLDER_THAN(5, 1, 0)
		Context->SelectedObjects.Add(Asset);
#else
		Context->SelectedAssets.Add(FAssetData(Asset));
#endif
	}

	inline FToolMenuSection& FindOrAddSection(UToolMenu* Menu, const FName Name, const FText& Label)
	{
#if UE_VERSION_OLDER_THAN(5, 1, 0)
		FToolMenuSection& Section = Menu->FindOrAddSection(Name);
		if (Section.Label.Get().IsEmpty()) Section.Label = Label;
		return Section;
#else
		return Menu->FindOrAddSection(Name, Label);
#endif
	}

	/** The package paths (/Game/...) a folder context menu is for. */
	inline TArray<FString> GetSelectedPackagePaths(const UContentBrowserFolderContext* Context)
	{
#if UE_VERSION_OLDER_THAN(5, 1, 0)
		// The 5.0 context has no paths: the content browser's selection is the one the menu was opened on.
		TArray<FString> Selected;
		IContentBrowserSingleton& ContentBrowser = FModuleManager::LoadModuleChecked<FContentBrowserModule>("ContentBrowser").Get();
		ContentBrowser.GetSelectedFolders(Selected);
		if (Selected.Num() == 0) ContentBrowser.GetSelectedPathViewFolders(Selected);

		TArray<FString> Paths;
		UContentBrowserDataSubsystem* Data = IContentBrowserDataModule::Get().GetSubsystem();
		for (const FString& Path : Selected)
		{
			FString Internal;
			if (Data && Data->TryConvertVirtualPath(Path, Internal) == EContentBrowserPathType::Internal) Paths.Add(Internal);
		}
		return Paths;
#else
		return Context ? Context->GetSelectedPackagePaths() : TArray<FString>();
#endif
	}

	inline EAppReturnType::Type OpenMessageDialog(const EAppMsgType::Type Type, const FText& Message, const FText& Title)
	{
#if UE_VERSION_OLDER_THAN(5, 3, 0)
		return FMessageDialog::Open(Type, Message, &Title);
#else
		return FMessageDialog::Open(Type, Message, Title);
#endif
	}

	inline FAssetData GetAssetByObjectPath(const FString& ObjectPath)
	{
		const IAssetRegistry& Registry = FModuleManager::LoadModuleChecked<FAssetRegistryModule>("AssetRegistry").Get();
#if UE_VERSION_OLDER_THAN(5, 1, 0)
		return Registry.GetAssetByObjectPath(FName(*ObjectPath));
#else
		return Registry.GetAssetByObjectPath(FSoftObjectPath(ObjectPath));
#endif
	}

	/** A class by its short name, native classes first. */
	inline UClass* FindClassByName(const TCHAR* Name)
	{
#if UE_VERSION_OLDER_THAN(5, 1, 0)
		UClass* Found = nullptr;
		for (TObjectIterator<UClass> It; It; ++It)
		{
			if (It->GetFName() != Name) continue;
			if (It->HasAnyClassFlags(CLASS_Native)) return *It;
			if (!Found) Found = *It;
		}
		return Found;
#else
		return FindFirstObject<UClass>(Name, EFindFirstObjectOptions::NativeFirst);
#endif
	}
#if UE_VERSION_OLDER_THAN(5, 1, 0)
	/** FJsonValue::GetType is protected before 5.1. */
	struct FJsonValueTypeAccess : public FJsonValue
	{
		static FString GetTypeOf(const FJsonValue& Value)
		{
			FString (FJsonValue::*GetTypeFunction)() const = &FJsonValueTypeAccess::GetType;
			return (Value.*GetTypeFunction)();
		}
	};

	template <class CharType, class PrintPolicy>
	void WriteJsonValue(TJsonWriter<CharType, PrintPolicy>& Writer, const FString* Identifier, const TSharedPtr<FJsonValue>& Value)
	{
		switch (Value->Type)
		{
		case EJson::Number:
			//A number kept as its text (FJsonValueNumberString) is written as that text, as the serializer of later versions does.
			if (FJsonValueTypeAccess::GetTypeOf(*Value) == TEXT("NumberString"))
			{
				if (Identifier) Writer.WriteRawJSONValue(*Identifier, Value->AsString()); else Writer.WriteRawJSONValue(Value->AsString());
			}
			else
			{
				if (Identifier) Writer.WriteValue(*Identifier, Value->AsNumber()); else Writer.WriteValue(Value->AsNumber());
			}
			break;
		case EJson::Boolean:
			if (Identifier) Writer.WriteValue(*Identifier, Value->AsBool()); else Writer.WriteValue(Value->AsBool());
			break;
		case EJson::String:
			if (Identifier) Writer.WriteValue(*Identifier, Value->AsString()); else Writer.WriteValue(Value->AsString());
			break;
		case EJson::Null:
			if (Identifier) Writer.WriteNull(*Identifier); else Writer.WriteNull();
			break;
		case EJson::Array:
			if (Identifier) Writer.WriteArrayStart(*Identifier); else Writer.WriteArrayStart();
			for (const TSharedPtr<FJsonValue>& Element : Value->AsArray()) WriteJsonValue(Writer, nullptr, Element);
			Writer.WriteArrayEnd();
			break;
		case EJson::Object:
			if (Identifier) Writer.WriteObjectStart(*Identifier); else Writer.WriteObjectStart();
			for (const TPair<FString, TSharedPtr<FJsonValue>>& Pair : Value->AsObject()->Values) WriteJsonValue(Writer, &Pair.Key, Pair.Value);
			Writer.WriteObjectEnd();
			break;
		default:
			break;
		}
	}
#endif

	/** FJsonSerializer::Serialize, with numbers kept as text written as that text in every version. Closes the writer. */
	template <class CharType, class PrintPolicy>
	bool SerializeJson(const TSharedRef<FJsonObject>& Object, const TSharedRef<TJsonWriter<CharType, PrintPolicy>>& Writer)
	{
#if UE_VERSION_OLDER_THAN(5, 1, 0)
		WriteJsonValue(*Writer, nullptr, MakeShared<FJsonValueObject>(Object));
		return Writer->Close();
#else
		return FJsonSerializer::Serialize(Object, Writer);
#endif
	}
}

