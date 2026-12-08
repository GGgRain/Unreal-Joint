//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Tests/JointScriptingTestTypes.h"

#include "JointEdGraph.h"
#include "JointEdGraphNode.h"
#include "JointEditorFunctionLibrary.h"
#include "JointManager.h"
#include "JointManagerFactory.h"
#include "Dom/JsonObject.h"
#include "Editor/Script/JointScriptCall.h"
#include "Editor/Script/JointScriptingLibrary.h"
#include "Misc/AutomationTest.h"
#include "Node/Derived/JN_Foundation.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

#if WITH_DEV_AUTOMATION_TESTS

namespace JointScriptCallTests
{
	UJointManager* CreateTransientJointManager()
	{
		UJointManager* Manager = NewObject<UJointManager>(GetTransientPackage(), NAME_None, RF_Transactional);
		UJointManagerFactory::CreateDefaultRootGraphForJointManager(Manager);
		return Manager;
	}

	TSharedPtr<FJsonObject> Parse(const FString& Text)
	{
		TSharedPtr<FJsonObject> Object;
		FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Object);
		return Object;
	}

	int32 CountNodes(const UJointManager* Manager)
	{
		const UJointEdGraph* Graph = Manager->GetJointGraphAs<UJointEdGraph>();
		return Graph ? Graph->Nodes.Num() : 0;
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptCallListTest, "Joint.Editor.Scripting.Call.List", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptCallListTest::RunTest(const FString& Parameters)
{
	TArray<FString> Names;
	for (const UFunction* Function : FJointScriptCall::GetFunctions()) Names.Add(Function->GetOwnerClass()->GetName() + TEXT(".") + Function->GetName());

	//Both libraries are reached: the operations and the graph editing.
	TestTrue(TEXT("Scripting operations are callable"), Names.Contains(TEXT("JointScriptingLibrary.Apply")));
	TestTrue(TEXT("File roots are callable"), Names.Contains(TEXT("JointScriptingLibrary.DeclareFileRoot")));
	TestTrue(TEXT("Graph editing is callable"), Names.Contains(TEXT("JointEditorFunctionLibrary.AddBaseNode")));
	TestFalse(TEXT("UI-only functions are hidden"), Names.Contains(TEXT("JointEditorFunctionLibrary.FireNotification")));
	TestFalse(TEXT("The call itself is hidden"), Names.Contains(TEXT("JointScriptingLibrary.CallFunction")));

	//The description lists the parameters, their direction and their defaults.
	const TSharedPtr<FJsonObject> Description = JointScriptCallTests::Parse(UJointScriptingLibrary::GetCallableFunctions());
	if (!TestTrue(TEXT("The description is JSON"), Description.IsValid())) return false;

	bool bFoundAddBaseNode = false;
	for (const TSharedPtr<FJsonValue>& Function : Description->GetArrayField(TEXT("functions")))
	{
		const TSharedPtr<FJsonObject> Object = Function->AsObject();
		if (Object->GetStringField(TEXT("name")) != TEXT("AddBaseNode")) continue;
		bFoundAddBaseNode = true;

		const TArray<TSharedPtr<FJsonValue>>& Params = Object->GetArrayField(TEXT("parameters"));
		TestEqual(TEXT("AddBaseNode has five parameters"), Params.Num(), 5);
		TestTrue(TEXT("It returns its node"), Object->HasField(TEXT("returns")));

		for (const TSharedPtr<FJsonValue>& Param : Params)
		{
			if (Param->AsObject()->GetStringField(TEXT("name")) == TEXT("NodeSize"))
			{
				TestTrue(TEXT("A default value is listed"), Param->AsObject()->HasField(TEXT("default")));
			}
		}
	}
	TestTrue(TEXT("AddBaseNode is described"), bFoundAddBaseNode);

	FString Error;
	TestNotNull(TEXT("A function is found by its name"), FJointScriptCall::FindFunction(TEXT("addbasenode"), Error));
	TestNotNull(TEXT("A function is found by Library.Function"), FJointScriptCall::FindFunction(TEXT("UJointScriptingLibrary.Compile"), Error));
	TestNull(TEXT("An unknown function is not"), FJointScriptCall::FindFunction(TEXT("NoSuchFunction"), Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointScriptCallGraphTest, "Joint.Editor.Scripting.Call.Graph", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointScriptCallGraphTest::RunTest(const FString& Parameters)
{
	using namespace JointScriptCallTests;

	UJointManager* Manager = CreateTransientJointManager();
	const int32 InitialNodes = CountNodes(Manager);

	//A base node: the manager by path, the class by name, a struct as an object, the default size.
	TSharedRef<FJsonObject> Arguments = MakeShared<FJsonObject>();
	Arguments->SetStringField(TEXT("TargetJointManager"), Manager->GetPathName());
	Arguments->SetStringField(TEXT("NodeClass"), TEXT("JN_Foundation"));
	TSharedRef<FJsonObject> Position = MakeShared<FJsonObject>();
	Position->SetNumberField(TEXT("X"), 100);
	Position->SetNumberField(TEXT("Y"), 200);
	Arguments->SetObjectField(TEXT("nodePosition"), Position);

	const FJointScriptCallResult Added = FJointScriptCall::Call(TEXT("AddBaseNode"), Arguments);
	if (!TestTrue(TEXT("AddBaseNode ran: ") + Added.Error, Added.bCalled)) return false;
	TestEqual(TEXT("It added a node"), CountNodes(Manager), InitialNodes + 1);

	const TSharedPtr<FJsonObject>* Node = nullptr;
	if (!TestTrue(TEXT("It returns the node as an object"), Added.Outputs->TryGetObjectField(TEXT("returnValue"), Node))) return false;
	FString NodeGuid;
	TestTrue(TEXT("The node has its guid"), (*Node)->TryGetStringField(TEXT("nodeGuid"), NodeGuid));
	TestTrue(TEXT("The node has its path"), (*Node)->HasField(TEXT("$object")));

	UJointEdGraphNode* EdNode = Cast<UJointEdGraphNode>(StaticFindObject(UObject::StaticClass(), nullptr, *(*Node)->GetStringField(TEXT("$object"))));
	if (!TestNotNull(TEXT("The path names the node"), EdNode)) return false;
	TestEqual(TEXT("The position was given"), UJointEditorFunctionLibrary::GetNodePosition(EdNode), FVector2D(100, 200));

	//A fragment under it: the parent by its node guid.
	TSharedRef<FJsonObject> ParentRef = MakeShared<FJsonObject>();
	ParentRef->SetStringField(TEXT("manager"), Manager->GetPathName());
	ParentRef->SetStringField(TEXT("node"), NodeGuid);

	TSharedRef<FJsonObject> FragmentArguments = MakeShared<FJsonObject>();
	FragmentArguments->SetStringField(TEXT("TargetJointManager"), Manager->GetPathName());
	FragmentArguments->SetObjectField(TEXT("ParentEdNode"), ParentRef);
	FragmentArguments->SetStringField(TEXT("NodeClass"), UJointScriptingTestFragment::StaticClass()->GetPathName());

	const FJointScriptCallResult Fragment = FJointScriptCall::Call(TEXT("JointEditorFunctionLibrary.AddFragment"), FragmentArguments);
	TestTrue(TEXT("AddFragment ran: ") + Fragment.Error, Fragment.bCalled);
	TestEqual(TEXT("The fragment is under the node"), EdNode->SubNodes.Num(), 1);

	//The output object can be passed back as it is.
	TSharedRef<FJsonObject> PositionArguments = MakeShared<FJsonObject>();
	PositionArguments->SetObjectField(TEXT("TargetEdNode"), *Node);
	const FJointScriptCallResult Read = FJointScriptCall::Call(TEXT("GetNodePosition"), PositionArguments);
	TestTrue(TEXT("An output object is an argument"), Read.bCalled);

	//Mistakes are said, and nothing runs.
	TSharedRef<FJsonObject> Unknown = MakeShared<FJsonObject>(*Arguments);
	Unknown->SetStringField(TEXT("NoSuchParameter"), TEXT("x"));
	const FJointScriptCallResult UnknownResult = FJointScriptCall::Call(TEXT("AddBaseNode"), Unknown);
	TestFalse(TEXT("An unknown parameter fails"), UnknownResult.bCalled);

	TSharedRef<FJsonObject> Missing = MakeShared<FJsonObject>();
	Missing->SetStringField(TEXT("TargetJointManager"), Manager->GetPathName());
	const FJointScriptCallResult MissingResult = FJointScriptCall::Call(TEXT("AddBaseNode"), Missing);
	TestFalse(TEXT("A missing argument without a default fails"), MissingResult.bCalled);

	TSharedRef<FJsonObject> WrongClass = MakeShared<FJsonObject>(*Arguments);
	WrongClass->SetStringField(TEXT("TargetJointManager"), TEXT("/Engine/Transient.NoSuchManager"));
	const FJointScriptCallResult WrongResult = FJointScriptCall::Call(TEXT("AddBaseNode"), WrongClass);
	TestFalse(TEXT("A missing object fails"), WrongResult.bCalled);
	TestEqual(TEXT("Nothing was added by the mistakes"), CountNodes(Manager), InitialNodes + 1);

	//The same contract from Python and Blueprint (UJointScriptingLibrary::CallFunction), with a FJointScriptResult.
	FString Outputs;
	const FJointScriptResult Compiled = UJointScriptingLibrary::CallFunction(TEXT("Compile"), FString::Printf(TEXT("{\"Manager\": \"%s\"}"), *Manager->GetPathName()), Outputs);
	TestTrue(TEXT("CallFunction returns the result of Compile: ") + Compiled.Message, Compiled.bSucceeded);
	TestTrue(TEXT("Its outputs are JSON"), Parse(Outputs).IsValid() && Parse(Outputs)->HasField(TEXT("returnValue")));

	const FJointScriptResult Bad = UJointScriptingLibrary::CallFunction(TEXT("Compile"), TEXT("not json"), Outputs);
	TestFalse(TEXT("Arguments that are not JSON fail"), Bad.bSucceeded);
	return true;
}

#endif
