//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "JointScriptParser.h"
#include "JointEdGraphNode_Fragment.h"
#include "JointActor.h"
#include "JointFunctionLibrary.h"
#include "Net/UnrealNetwork.h"
#include "Node/JointFragment.h"
#include "JointScriptingTestTypes.generated.h"

/*
 * Node and parser types used only by the Joint scripting automation tests.
 * They are Hidden, so the graph schema does not list them in the node menus.
 */

UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment : public UJointFragment
{
	GENERATED_BODY()
};

/** Denies being attached to any parent node. */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment_RejectParent : public UJointFragment
{
	GENERATED_BODY()

public:

	virtual const FJointEdPinConnectionResponse CanAttachThisAtParentNode_Implementation(const UObject* InParentNode) const override
	{
		return FJointEdPinConnectionResponse(EJointEdCanCreateConnectionResponse::CONNECT_RESPONSE_DISALLOW, INVTEXT("Rejected by the test fragment."));
	}
};

/** Always reports a compile error. */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment_CompileError : public UJointFragment
{
	GENERATED_BODY()

public:

	virtual void OnCompileNode_Implementation(TArray<FJointEdLogMessage>& LogMessages) override
	{
		LogMessages.Add(FJointEdLogMessage(EJointEdMessageSeverity::Error, INVTEXT("Compile error from the test fragment.")));
	}
};

/** Provides two output pins with the same name, like the option fragments do. */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment_Pins : public UJointFragment
{
	GENERATED_BODY()

public:

	virtual void OnUpdatePinData_Implementation(TArray<FJointEdPinData>& PinData) override
	{
		TArray<FJointEdPinData> NewPinData;
		NewPinData.Add(FJointEdPinData(TEXT("Option"), EGPD_Output));
		NewPinData.Add(FJointEdPinData(TEXT("Option"), EGPD_Output));
		PinData = UJointFunctionLibrary::ImplementPins(PinData, NewPinData);
	}
};

/**
 * Plays the nodes linked to its "Pass" pin with the given chance, else the nodes linked to its "Fail" pin.
 */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment_Branch : public UJointFragment
{
	GENERATED_BODY()

public:

	UJointScriptingTestFragment_Branch()
	{
		//The result is decided on the authority and replicated, so every machine plays the same branch.
		SetReplicates(true);
	}

	/** Chance (0..1) to play the nodes linked to the Pass pin. */
	UPROPERTY(EditAnywhere, BlueprintReadOnly, Category = "Chance Branch", meta = (ClampMin = "0", ClampMax = "1"))
	float PassChance = 0.5f;

	/** Nodes linked to the Pass pin. Filled from the graph links - text documents describe them with "links", not "props". */
	UPROPERTY(VisibleAnywhere, Category = "Chance Branch")
	FJointNodes PassNodes;

	/** Nodes linked to the Fail pin. */
	UPROPERTY(VisibleAnywhere, Category = "Chance Branch")
	FJointNodes FailNodes;

public:

	virtual void PostNodeBeginPlay_Implementation() override
	{
		Super::PostNodeBeginPlay_Implementation();

		if (const AJointActor* JointActor = GetHostingJointInstance(); JointActor && JointActor->HasAuthority())
		{
			bPassed = FMath::FRand() < PassChance;
		}

		//Nothing to wait for: let the parent node finish.
		MarkNodePendingByForce();
	}

	virtual TArray<UJointNodeBase*> SelectNextNodes_Implementation(AJointActor* InHostingJointInstance) override
	{
		return ObjectPtrDecay(bPassed ? PassNodes.Nodes : FailNodes.Nodes);
	}

	virtual void OnUpdatePinData_Implementation(TArray<FJointEdPinData>& PinData) override
	{
#if WITH_EDITOR
		TArray<FJointEdPinData> NeededPins;
		NeededPins.Add(FJointEdPinData(TEXT("Pass"), EGPD_Output));
		NeededPins.Add(FJointEdPinData(TEXT("Fail"), EGPD_Output));
		PinData = UJointFunctionLibrary::ImplementPins(PinData, NeededPins);
#endif
	}

	virtual void OnPinConnectionChanged_Implementation(const TMap<FJointEdPinData, FJointNodes>& PinToConnections) override
	{
#if WITH_EDITOR
		PassNodes = FJointNodes();
		FailNodes = FJointNodes();

		for (const TPair<FJointEdPinData, FJointNodes>& Pair : PinToConnections)
		{
			if (Pair.Key.PinName == TEXT("Pass")) PassNodes = Pair.Value;
			else if (Pair.Key.PinName == TEXT("Fail")) FailNodes = Pair.Value;
		}
#endif
	}

	virtual void OnCompileNode_Implementation(TArray<FJointEdLogMessage>& LogMessages) override
	{
		if (PassNodes.Nodes.IsEmpty() && FailNodes.Nodes.IsEmpty())
		{
			LogMessages.Add(FJointEdLogMessage(EJointEdMessageSeverity::Warning, INVTEXT("Chance Branch: nothing is linked to Pass or Fail.")));
		}
	}

	virtual void GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const override
	{
		Super::GetLifetimeReplicatedProps(OutLifetimeProps);
		DOREPLIFETIME(UJointScriptingTestFragment_Branch, bPassed);
	}

private:

	UPROPERTY(Replicated)
	bool bPassed = false;
};

/**
 * Allowed only when a UJointScriptingTestFragment is somewhere above it, like the showcase's break source fragments.
 * The rule looks at its own parent hierarchy, so it only passes when the node is judged as attached.
 */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment_RequiresAncestor : public UJointFragment
{
	GENERATED_BODY()

public:

	virtual const FJointEdPinConnectionResponse CanAttachThisAtParentNode_Implementation(const UObject* InParentNode) const override
	{
		for (const UJointNodeBase* Ancestor : GetParentNodesOnHierarchy())
		{
			if (Ancestor && Ancestor->IsA<UJointScriptingTestFragment>()) return FJointEdPinConnectionResponse(EJointEdCanCreateConnectionResponse::CONNECT_RESPONSE_MAKE, FText::GetEmpty());
		}

		return FJointEdPinConnectionResponse(EJointEdCanCreateConnectionResponse::CONNECT_RESPONSE_DISALLOW, INVTEXT("Needs a test fragment above it."));
	}
};

/** Fragment that has a dedicated editor node class. */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment_DedicatedEd : public UJointFragment
{
	GENERATED_BODY()
};

UCLASS(Hidden)
class UJointScriptingTestEdFragment : public UJointEdGraphNode_Fragment
{
	GENERATED_BODY()

public:

	virtual TSubclassOf<UJointNodeBase> SupportedNodeClass() override
	{
		return UJointScriptingTestFragment_DedicatedEd::StaticClass();
	}
};

UENUM()
enum class EJointScriptingTestEnum : uint8
{
	First,
	Second
};

USTRUCT()
struct FJointScriptingTestStruct
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Test")
	int32 Number = 1;

	UPROPERTY(EditAnywhere, Category = "Test")
	FString Label;
};

UCLASS(Hidden, HideDropdown, NotBlueprintable, EditInlineNew)
class UJointScriptingTestInstancedObject : public UObject
{
	GENERATED_BODY()

public:

	UPROPERTY(EditAnywhere, Category = "Test")
	int32 Value = 0;
};

/** Holds one property of each main encoding of the text format. */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment_Properties : public UJointFragment
{
	GENERATED_BODY()

public:

	UPROPERTY(EditAnywhere, Category = "Test")
	int32 IntValue = 0;

	UPROPERTY(EditAnywhere, Category = "Test")
	uint8 ByteValue = 0;

	UPROPERTY(EditAnywhere, Category = "Test")
	int64 LargeValue = 0;

	UPROPERTY(EditAnywhere, Category = "Test")
	float FloatValue = 0.f;

	UPROPERTY(EditAnywhere, Category = "Test")
	FText LocalizedText;

	UPROPERTY(EditAnywhere, Category = "Test")
	FText InvariantText;

	UPROPERTY(EditAnywhere, Category = "Test")
	EJointScriptingTestEnum EnumValue = EJointScriptingTestEnum::First;

	UPROPERTY(EditAnywhere, Category = "Test")
	TArray<FJointScriptingTestStruct> Structs;

	UPROPERTY(EditAnywhere, Instanced, Category = "Test")
	TObjectPtr<UJointScriptingTestInstancedObject> Instanced;

	UPROPERTY(EditAnywhere, Category = "Test")
	FJointNodePointer Pointer;

	/** Derived values are VisibleAnywhere and must not be exported. */
	UPROPERTY(VisibleAnywhere, Category = "Test")
	int32 VisibleValue = 0;
};

UCLASS(Hidden, HideDropdown, NotBlueprintable)
class UJointScriptingTestParser : public UJointScriptParser
{
	GENERATED_BODY()

public:

	UPROPERTY(SaveGame)
	int32 TestOption = 0;
};
