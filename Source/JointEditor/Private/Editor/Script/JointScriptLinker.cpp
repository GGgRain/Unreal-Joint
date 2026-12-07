// Fill out your copyright notice in the Description page of Project Settings.


#include "Script/JointScriptLinker.h"

#include "JointScriptParser.h"
#include "Serialization/ObjectAndNameAsStringProxyArchive.h"

FJointScriptLinkerFileEntry::FJointScriptLinkerFileEntry() 
	: FilePath(TEXT(""))
{
}

FJointScriptLinkerNodeSet::FJointScriptLinkerNodeSet()
{
}

FJointScriptLinkerMapping::FJointScriptLinkerMapping()
{
}

FJointScriptLinkerParserData::FJointScriptLinkerParserData()
{
}

UJointScriptParser* FJointScriptLinkerParserData::CreateParserInstance() const
{
	//Load the parser class if it is not loaded yet (ex, Blueprint parsers that have not been touched in this session).
 	if (!ScriptParser.LoadSynchronous()) return nullptr;

	//Return the deserialized instance so the saved parser options are applied. (Returning the CDO discarded them.)
	return DeserializeParserInstanceFromData(ParserInstanceData, ScriptParser);
}

void FJointScriptLinkerParserData::SaveParserInstance(UJointScriptParser* ParserInstance)
{
	if (!ParserInstance) return;
	
	ScriptParser = TSoftClassPtr<UJointScriptParser>(ParserInstance->GetClass());
	SerializeParserInstanceToData(ParserInstance, ParserInstanceData);
}

void FJointScriptLinkerParserData::SerializeParserInstanceToData(UJointScriptParser* ParserInstance, TArray<uint8>& OutData)
{
	OutData.Empty();
		
	if (ParserInstance)
	{
		FMemoryWriter MemoryWriter(OutData, true);
		FObjectAndNameAsStringProxyArchive Ar(MemoryWriter, true);
		Ar.ArIsSaveGame = true;
		ParserInstance->Serialize(Ar);
	}
}

UJointScriptParser* FJointScriptLinkerParserData::DeserializeParserInstanceFromData(const TArray<uint8>& InData, TSoftClassPtr<UJointScriptParser> ParserClass)
{
	if (!ParserClass.IsValid()) return nullptr;
		
	UJointScriptParser* ParserInstance = NewObject<UJointScriptParser>(GetTransientPackage(), ParserClass.Get());
	
	DeserializeParserInstanceFromDataToExistingParser(ParserInstance, InData);
	
	return ParserInstance;
}

void FJointScriptLinkerParserData::DeserializeParserInstanceFromDataToExistingParser(UJointScriptParser* ParserInstance, const TArray<uint8>& InData)
{
	if (!ParserInstance) return;
		
	if (InData.Num() > 0)
	{
		FMemoryReader MemoryReader(InData, true);
		FObjectAndNameAsStringProxyArchive Ar(MemoryReader, true);
		Ar.ArIsSaveGame = true;
		ParserInstance->Serialize(Ar);
	}
}

FJointScriptLinkerDataElement::FJointScriptLinkerDataElement()
{
}

//introduced for FindByKey usage
FJointScriptLinkerDataElement::FJointScriptLinkerDataElement(const FJointScriptLinkerFileEntry& InFileEntry)
{
	FileEntry = InFileEntry;
}

FJointScriptLinkerData::FJointScriptLinkerData()
{
	
}
