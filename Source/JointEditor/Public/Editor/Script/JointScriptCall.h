//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Editor/Script/JointScriptingTypes.h"

/**
 * The result of a call by name (FJointScriptCall::Call).
 */
struct JOINTEDITOR_API FJointScriptCallResult
{
	/** The function ran. False when it was not found or an argument could not be read (Error). */
	bool bCalled = false;

	/** Why the function didn't run. */
	FString Error;

	/** The function's library and name: Library.Function. */
	FString Function;

	/** "returnValue" and the output parameters by name, as JSON. */
	TSharedPtr<FJsonObject> Outputs;

	/** The FJointScriptResult the function returned (as its return value or an output parameter), if it returns one. */
	TOptional<FJointScriptResult> ScriptResult;

	/** It ran, and the FJointScriptResult it returned (if any) succeeded. */
	bool Succeeded() const { return bCalled && (!ScriptResult.IsSet() || ScriptResult->bSucceeded); }
};

/**
 * Calls the functions of the Joint scripting libraries by name, with JSON arguments, and returns their outputs as JSON.
 * This is how the JointScript commandlet (-call, -batch, -list) reaches every function that C++, Blueprint and Python reach,
 * so the libraries are the one place where an operation is added.
 *
 * The functions: the static BlueprintCallable and BlueprintPure functions of the function libraries marked UCLASS(meta=(JointScriptable)),
 * except those marked UFUNCTION(meta=(JointScriptHidden)). Other plugins mark their own libraries to add functions.
 *
 * Arguments, by parameter name (case is ignored):
 * - an object: its path ("/Game/Dialogue/JM_Intro", "/Game/Dialogue/JM_Intro.JM_Intro:JointEdGraph_0.JointEdGraphNode_3"),
 *   an output of an earlier call ({"$object": path, ...}), or a node of a Joint manager by its node guid ({"manager": path, "node": guid});
 * - a class (TSubclassOf): its path ("/Script/Joint.JointNodeBase", "/Game/Nodes/BP_Line" for a Blueprint) or its name ("JointNodeBase");
 * - anything else: the JSON of FJsonObjectConverter (structs as objects, enums by name, FText as a string).
 * A missing argument takes the parameter's default value, or null for an object; else the call fails.
 *
 * Outputs: objects are {"$object": path, "class": name} (with "nodeGuid" for a Joint node), which can be passed back as arguments.
 */
struct JOINTEDITOR_API FJointScriptCall
{
	/** The functions that can be called. */
	static TArray<UFunction*> GetFunctions();

	/**
	 * Find a function by its name, or by Library.Function when two libraries have a function of the same name.
	 * @return nullptr with OutError when there is none, or more than one.
	 */
	static UFunction* FindFunction(const FString& Name, FString& OutError);

	/** Every function as JSON: {"functions": [{"name", "library", "description", "parameters": [{"name", "type", "direction", "default"}], "returns"}]}. */
	static FString DescribeFunctions();

	static TSharedRef<FJsonObject> DescribeFunction(const UFunction* Function);

	/** Call a function by its name with the arguments. Objects it changes are not saved. */
	static FJointScriptCallResult Call(const FString& Name, const TSharedPtr<FJsonObject>& Arguments);

	/** A value as JSON (objects as {"$object": path, ...}). */
	static TSharedPtr<FJsonValue> ToJson(const FProperty* Property, const void* ValuePtr);

	/** Read a value from JSON (objects by path or node guid, classes by path or name). */
	static bool FromJson(const FProperty* Property, void* ValuePtr, const TSharedPtr<FJsonValue>& Value, FString& OutError);
};
