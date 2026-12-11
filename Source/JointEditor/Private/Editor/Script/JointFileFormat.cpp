//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Editor/Script/JointFileFormat.h"

#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "UObject/UObjectHash.h"
#if __has_include("Misc/StringOutputDevice.h")
#include "Misc/StringOutputDevice.h" // FStringOutputDevice; before 5.1 it is in Containers/UnrealString.h
#endif
#include "UObject/UnrealType.h"
#include "Misc/EngineVersionComparison.h"

FJointFormatResult UJointFileFormat::Read_Implementation(const FString& FilePath)
{
	FJointFormatResult Result;
	Result.Messages.Emplace(EJointScriptMessageSeverity::Error, FString::Printf(TEXT("[%s] doesn't implement Read."), *GetClass()->GetName()));
	return Result;
}

FJointFormatResult UJointFileFormat::Write_Implementation(const FString& Document, const FString& FilePath, const bool bNewFile)
{
	FJointFormatResult Result;
	Result.Messages.Emplace(EJointScriptMessageSeverity::Error, FString::Printf(TEXT("[%s] can't write files."), *GetClass()->GetName()));
	return Result;
}

bool UJointFileFormat::IsDocument_Implementation(const FString& FilePath) const
{
	return true;
}

bool UJointFileFormat::IsDocumentOfAnyFormat(const FString& FilePath)
{
	for (const UClass* FormatClass : GetFormatClasses())
	{
		const UJointFileFormat* Format = FormatClass->GetDefaultObject<UJointFileFormat>();
		if (Format->MatchesFile(FilePath) && Format->IsDocument(FilePath)) return true;
	}

	return false;
}

bool UJointFileFormat::MatchesFile(const FString& FilePath) const
{
	const FString FileName = FPaths::GetCleanFilename(FilePath);

	for (const FString& Extension : Extensions)
	{
		if (!Extension.IsEmpty() && FileName.EndsWith(Extension, ESearchCase::IgnoreCase)) return true;
	}

	return false;
}

bool UJointFileFormat::IsCompatibleWith(const int32 RecordedVersion) const
{
	return RecordedVersion >= CompatibleSinceVersion && RecordedVersion <= FormatVersion;
}

TArray<UClass*> UJointFileFormat::GetFormatClasses()
{
	TArray<UClass*> Classes;
	GetDerivedClasses(StaticClass(), Classes, true);

	Classes.RemoveAll([](const UClass* Class)
	{
		//Blueprint compiles leave skeleton and replaced classes behind.
		return Class->HasAnyClassFlags(CLASS_Abstract | CLASS_Deprecated | CLASS_NewerVersionExists)
			|| Class->GetName().StartsWith(TEXT("SKEL_"))
			|| Class->GetName().StartsWith(TEXT("REINST_"));
	});

	Classes.Sort([](const UClass& A, const UClass& B) { return A.GetPathName() < B.GetPathName(); });
	return Classes;
}

TArray<UClass*> UJointFileFormat::FindFormatsForFile(const FString& FilePath)
{
	TArray<UClass*> Classes = GetFormatClasses();
	Classes.RemoveAll([&FilePath](const UClass* Class)
	{
		return !Class->GetDefaultObject<UJointFileFormat>()->MatchesFile(FilePath);
	});
	return Classes;
}

bool UJointFileFormat::IsOption(const FProperty* Property)
{
	return Property && Property->HasAnyPropertyFlags(CPF_Edit) && !Property->HasAnyPropertyFlags(CPF_DisableEditOnInstance | CPF_EditConst | CPF_Deprecated);
}

bool UJointFileFormat::NormalizeOptions(UClass* FormatClass, const TMap<FName, FString>& Options, TMap<FName, FString>& OutOptions, FString& OutError)
{
	OutOptions.Reset();
	if (Options.Num() == 0) return true;

	UJointFileFormat* Format = CreateFormat(FormatClass, Options, OutError);
	if (!Format) return false;

	const UObject* Defaults = FormatClass->GetDefaultObject();

	for (const TPair<FName, FString>& Pair : Options)
	{
		const FProperty* Property = FindFProperty<FProperty>(FormatClass, Pair.Key);

		//Only the options that differ from the defaults are kept, as the property exports them.
		if (Property->Identical_InContainer(Format, Defaults)) continue;

		FString Value;
		Property->ExportText_InContainer(0, Value, Format, nullptr, nullptr, PPF_None);
		OutOptions.Add(Pair.Key, Value);
	}

	OutOptions.KeySort([](const FName& A, const FName& B) { return A.LexicalLess(B); });
	return true;
}

UJointFileFormat* UJointFileFormat::CreateFormat(UClass* FormatClass, const TMap<FName, FString>& Options, FString& OutError)
{
	if (!FormatClass || !FormatClass->IsChildOf(StaticClass()) || FormatClass->HasAnyClassFlags(CLASS_Abstract))
	{
		OutError = FString::Printf(TEXT("[%s] is not a Joint file format that can be used."), FormatClass ? *FormatClass->GetPathName() : TEXT("None"));
		return nullptr;
	}

	UJointFileFormat* Format = NewObject<UJointFileFormat>(GetTransientPackage(), FormatClass);

	for (const TPair<FName, FString>& Pair : Options)
	{
		FProperty* Property = FindFProperty<FProperty>(FormatClass, Pair.Key);

		if (!IsOption(Property))
		{
			OutError = FString::Printf(TEXT("[%s] is not an option of [%s]."), *Pair.Key.ToString(), *FormatClass->GetName());
			return nullptr;
		}

		FStringOutputDevice ImportErrors;
#if UE_VERSION_OLDER_THAN(5, 1, 0)
		if (!Property->ImportText(*Pair.Value, Property->ContainerPtrToValuePtr<void>(Format), PPF_None, Format, &ImportErrors))
#else
		if (!Property->ImportText_InContainer(*Pair.Value, Format, Format, PPF_None, &ImportErrors))
#endif
		{
			OutError = FString::Printf(TEXT("[%s] is not a valid value of the option [%s] of [%s]. %s"), *Pair.Value, *Pair.Key.ToString(), *FormatClass->GetName(), *ImportErrors);
			return nullptr;
		}
	}

	return Format;
}

UJointFileFormat_JointText::UJointFileFormat_JointText()
{
	Extensions = {TEXT(".joint.json")};
	WriteSupport = EJointFormatWrite::Full;
}

FJointFormatResult UJointFileFormat_JointText::Read_Implementation(const FString& FilePath)
{
	FJointFormatResult Result;

	if (!FFileHelper::LoadFileToString(Result.Document, *FilePath))
	{
		Result.Messages.Emplace(EJointScriptMessageSeverity::Error, FString::Printf(TEXT("Failed to read [%s]."), *FilePath));
		return Result;
	}

	Result.bSucceeded = true;
	return Result;
}

FJointFormatResult UJointFileFormat_JointText::Write_Implementation(const FString& Document, const FString& FilePath, const bool bNewFile)
{
	FJointFormatResult Result;

	//Leave an unchanged file alone, so file watchers don't see a change.
	FString Existing;
	if (FFileHelper::LoadFileToString(Existing, *FilePath) && Existing.Equals(Document, ESearchCase::CaseSensitive))
	{
		Result.bSucceeded = true;
		return Result;
	}

	IFileManager::Get().MakeDirectory(*FPaths::GetPath(FilePath), true);

	if (!FFileHelper::SaveStringToFile(Document, *FilePath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM))
	{
		Result.Messages.Emplace(EJointScriptMessageSeverity::Error, FString::Printf(TEXT("Failed to write [%s]."), *FilePath));
		return Result;
	}

	Result.bSucceeded = true;
	return Result;
}
