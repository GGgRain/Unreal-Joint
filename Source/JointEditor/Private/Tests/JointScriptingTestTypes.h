//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Editor/Script/JointFileFormat.h"
#include "Misc/FileHelper.h"
#include "JointEdGraphNode_Fragment.h"
#include "JointActor.h"
#include "JointFunctionLibrary.h"
#include "Net/UnrealNetwork.h"
#include "GameFramework/PlayerController.h"
#include "Components/ActorComponent.h"
#include "Networking/JointPlayerMessageReceiver.h"
#include "Node/JointFragment.h"
#include "Node/Derived/JN_Foundation.h"
#include "Engine/Texture2D.h"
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

/** Waits, and records the messages of players. */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment_Message : public UJointFragment
{
	GENERATED_BODY()

public:

	virtual void PostNodeBeginPlay_Implementation() override {}

	virtual void OnPlayerMessage_Implementation(APlayerController* Player, FGameplayTag Message, UJointNodeBase* Argument) override
	{
		Senders.Add(Player);
		Arguments.Add(Argument);
	}

	TArray<TWeakObjectPtr<APlayerController>> Senders;
	TArray<TWeakObjectPtr<UJointNodeBase>> Arguments;
};

/** A replicated component that records the messages of players (IJointPlayerMessageReceiver). */
UCLASS(Hidden, HideDropdown, NotBlueprintable)
class UJointPlayerMessageTestComponent : public UActorComponent, public IJointPlayerMessageReceiver
{
	GENERATED_BODY()

public:

	UJointPlayerMessageTestComponent() { SetIsReplicatedByDefault(true); }

	virtual bool CanReceivePlayerMessage_Implementation(APlayerController* Player, FGameplayTag Message) const override { return !bRefuse; }

	virtual void ReceivePlayerMessage_Implementation(APlayerController* Player, FGameplayTag Message, UObject* Argument) override
	{
		Senders.Add(Player);
		Arguments.Add(Argument);
	}

	bool bRefuse = false;
	TArray<TWeakObjectPtr<APlayerController>> Senders;
	TArray<TWeakObjectPtr<UObject>> Arguments;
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
		//Only the authority selects the next node. The result is replicated for the clients that show it.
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
		if (const AJointActor* JointActor = GetHostingJointInstance(); JointActor && JointActor->HasAuthority())
		{
			bPassed = FMath::FRand() < PassChance;
		}

		//Nothing to wait for. Without fragments, the default ends this fragment, which also marks it pending.
		Super::PostNodeBeginPlay_Implementation();
	}

	virtual TArray<UJointNodeBase*> SelectNextNodes_Implementation(AJointActor* InHostingJointInstance) override
	{
		TArray<UJointNodeBase*> Next;
		for (UJointNodeBase* Node : bPassed ? PassNodes.Nodes : FailNodes.Nodes) Next.Add(Node);
		return Next;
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

/**
 * Holds one property of each main encoding of the text format.
 * It is pending as soon as it begins.
 */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment_Properties : public UJointFragment
{
	GENERATED_BODY()

public:

	/**
	 * A whole number.
	 * Read when the node begins.
	 */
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

	/**
	 * Edited on the class only: the details panel of a node hides it, and documents can't set it.
	 * The catalog lists it in classDefaultOnly.
	 */
	UPROPERTY(EditDefaultsOnly, Category = "Test")
	int32 DefaultsOnlyValue = 0;
};

/**
 * Fills an editable property from the links of its "Next" pin, like older classes that store their connections in EditAnywhere properties.
 */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment_EditableLinks : public UJointFragment
{
	GENERATED_BODY()

public:

	UPROPERTY(EditAnywhere, Category = "Test")
	FJointNodes NextNodes;

	virtual void OnUpdatePinData_Implementation(TArray<FJointEdPinData>& PinData) override
	{
#if WITH_EDITOR
		TArray<FJointEdPinData> NeededPins;
		NeededPins.Add(FJointEdPinData(TEXT("Next"), EGPD_Output));
		PinData = UJointFunctionLibrary::ImplementPins(PinData, NeededPins);
#endif
	}

	virtual void OnPinConnectionChanged_Implementation(const TMap<FJointEdPinData, FJointNodes>& PinToConnections) override
	{
#if WITH_EDITOR
		NextNodes = FJointNodes();
		for (const TPair<FJointEdPinData, FJointNodes>& Pair : PinToConnections)
		{
			if (Pair.Key.PinName == TEXT("Next")) NextNodes = Pair.Value;
		}
#endif
	}
};

/**
 * Read only test formats that both read ".jointtest" files: a file of that extension can be linked only with a given format.
 * The files hold joint-text documents. B adds an info message, so a test can tell which format read a file.
 */
UCLASS(Hidden, HideDropdown, NotBlueprintable)
class UJointScriptingTestFormat_A : public UJointFileFormat
{
	GENERATED_BODY()

public:

	UJointScriptingTestFormat_A()
	{
		Extensions = {TEXT(".jointtest")};
		WriteSupport = EJointFormatWrite::None;
	}

	virtual FJointFormatResult Read_Implementation(const FString& FilePath) override
	{
		FJointFormatResult Result;
		Result.bSucceeded = FFileHelper::LoadFileToString(Result.Document, *FilePath);
		return Result;
	}
};

UCLASS(Hidden, HideDropdown, NotBlueprintable)
class UJointScriptingTestFormat_B : public UJointScriptingTestFormat_A
{
	GENERATED_BODY()

public:

	static constexpr const TCHAR* ReadMessage = TEXT("Read by test format B.");

	virtual FJointFormatResult Read_Implementation(const FString& FilePath) override
	{
		FJointFormatResult Result = Super::Read_Implementation(FilePath);
		Result.Messages.Emplace(EJointScriptMessageSeverity::Info, ReadMessage);
		return Result;
	}
};

/**
 * A test format with options: it reads and creates ".jointopt" files that hold joint-text documents.
 * Its read message carries Marker, so a test can see the options of the link reach the instance.
 * With bReportSources it reports the line and column of every "id" in the file as the node sources.
 */
UCLASS(Hidden, HideDropdown, NotBlueprintable)
class UJointScriptingTestFormat_Options : public UJointFileFormat
{
	GENERATED_BODY()

public:

	UJointScriptingTestFormat_Options()
	{
		Extensions = {TEXT(".jointopt")};
		WriteSupport = EJointFormatWrite::CreateOnly;
	}

	UPROPERTY(EditAnywhere, Category = "Test")
	int32 Marker = 0;

	UPROPERTY(EditAnywhere, Category = "Test")
	bool bReportSources = false;

	/** Not an option: it can't be edited on an instance. */
	UPROPERTY(EditDefaultsOnly, Category = "Test")
	int32 DefaultsOnly = 0;

	static FString MarkerMessage(const int32 Value)
	{
		return FString::Printf(TEXT("Test format marker %d."), Value);
	}

	virtual FJointFormatResult Read_Implementation(const FString& FilePath) override
	{
		FJointFormatResult Result;
		Result.bSucceeded = FFileHelper::LoadFileToString(Result.Document, *FilePath);
		Result.Messages.Emplace(EJointScriptMessageSeverity::Info, MarkerMessage(Marker));

		if (Result.bSucceeded && bReportSources)
		{
			TArray<FString> Lines;
			Result.Document.ParseIntoArrayLines(Lines, false);

			for (int32 LineIndex = 0; LineIndex < Lines.Num(); ++LineIndex)
			{
				const FString& Line = Lines[LineIndex];
				int32 Key = Line.Find(TEXT("\"id\""), ESearchCase::CaseSensitive);

				while (Key != INDEX_NONE)
				{
					const int32 Open = Line.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, Key + 4);
					const int32 Close = Open == INDEX_NONE ? INDEX_NONE : Line.Find(TEXT("\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, Open + 1);
					if (Close == INDEX_NONE) break;

					FJointSourceLocation Location;
					Location.File = FilePath;
					Location.Line = LineIndex + 1;
					Location.Column = Key + 1;
					Result.SourceMap.Add(Line.Mid(Open + 1, Close - Open - 1), Location);

					Key = Line.Find(TEXT("\"id\""), ESearchCase::CaseSensitive, ESearchDir::FromStart, Close + 1);
				}
			}
		}

		return Result;
	}

	virtual FJointFormatResult Write_Implementation(const FString& Document, const FString& FilePath, bool bNewFile) override
	{
		FJointFormatResult Result;
		Result.bSucceeded = FFileHelper::SaveStringToFile(Document, *FilePath, FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
		return Result;
	}
};

/**
 * A read only test format with an include: ".jointinc" files hold a joint-text document whose first line may be "#include <file>".
 * The include's text replaces %INCLUDE% in the document, and the included file is reported as a dependency.
 */
UCLASS(Hidden, HideDropdown, NotBlueprintable)
class UJointScriptingTestFormat_Include : public UJointFileFormat
{
	GENERATED_BODY()

public:

	UJointScriptingTestFormat_Include()
	{
		Extensions = {TEXT(".jointinc")};
		WriteSupport = EJointFormatWrite::None;
	}

	virtual FJointFormatResult Read_Implementation(const FString& FilePath) override
	{
		FJointFormatResult Result;

		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *FilePath)) return Result;

		FString IncludeLine;
		FString Document = Text;
		if (Text.StartsWith(TEXT("#include ")) && Text.Split(TEXT("\n"), &IncludeLine, &Document))
		{
			const FString Include = IncludeLine.RightChop(9).TrimStartAndEnd();
			Result.Dependencies.Add(Include);

			FString Included;
			if (!FFileHelper::LoadFileToString(Included, *(FPaths::GetPath(FilePath) / Include)))
			{
				Result.Messages.Emplace(EJointScriptMessageSeverity::Error, FString::Printf(TEXT("Can't read the include [%s]."), *Include));
				return Result;
			}

			Document.ReplaceInline(TEXT("%INCLUDE%"), *Included.TrimStartAndEnd(), ESearchCase::CaseSensitive);
		}

		Result.Document = Document;
		Result.bSucceeded = true;
		return Result;
	}
};

UENUM()
enum class EJointScriptingTestChoice : uint8
{
	First,
	Second,
	Third
};

USTRUCT()
struct FJointScriptingTestEntry
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere, Category = "Entry")
	FString Name = TEXT("Entry");

	UPROPERTY(EditAnywhere, Category = "Entry")
	int32 Count = 1;

	UPROPERTY(EditAnywhere, Category = "Entry")
	FLinearColor Color = FLinearColor::White;
};

/** A node that shows properties of common kinds on its graph node (Simple Property Display), for the simple display tests. */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestSimpleDisplayNode : public UJN_Foundation
{
	GENERATED_BODY()

public:

	UJointScriptingTestSimpleDisplayNode()
	{
#if WITH_EDITORONLY_DATA
		for (const TCHAR* Name : {TEXT("Line"), TEXT("Speaker"), TEXT("Count"), TEXT("Weight"), TEXT("bEnabled"), TEXT("Tint"), TEXT("Choice"), TEXT("Numbers"), TEXT("Entry"), TEXT("Texture"), TEXT("bWaitUntilAllPlayersSkip"), TEXT("Target")})
		{
			EdNodeSetting.PropertyDataForSimpleDisplayOnGraphNode.Add(FJointGraphNodePropertyData(Name));
		}
#endif
	}

	UPROPERTY(EditAnywhere, Category = "Display")
	FText Line = INVTEXT("Hello there.");

	UPROPERTY(EditAnywhere, Category = "Display")
	FString Speaker = TEXT("Speaker");

	UPROPERTY(EditAnywhere, Category = "Display")
	int32 Count = 3;

	UPROPERTY(EditAnywhere, Category = "Display")
	float Weight = 0.5f;

	UPROPERTY(EditAnywhere, Category = "Display")
	bool bEnabled = true;

	UPROPERTY(EditAnywhere, Category = "Display")
	FLinearColor Tint = FLinearColor(0.2f, 0.4f, 0.8f);

	UPROPERTY(EditAnywhere, Category = "Display")
	EJointScriptingTestChoice Choice = EJointScriptingTestChoice::Second;

	UPROPERTY(EditAnywhere, Category = "Display")
	TArray<int32> Numbers = {1, 2, 3};

	UPROPERTY(EditAnywhere, Category = "Display")
	FJointScriptingTestEntry Entry;

	/** An asset reference: its value widget wants 250 to 350 wide. */
	UPROPERTY(EditAnywhere, Category = "Settings")
	TObjectPtr<UTexture2D> Texture;

	/** A long name. */
	UPROPERTY(EditAnywhere, Category = "Settings")
	bool bWaitUntilAllPlayersSkip = false;

	/** A node pointer: its customization shows a picker. */
	UPROPERTY(EditAnywhere, Category = "Settings")
	FJointNodePointer Target;

	/** Not listed: not shown on the graph node. */
	UPROPERTY(EditAnywhere, Category = "Other")
	int32 NotShown = 0;
};

/**
 * Records the playback events of Joint actors for the debugger tests, by the node ids of the text format.
 */
UCLASS(Hidden)
class UJointDebuggerTestTrace : public UObject
{
	GENERATED_BODY()

public:

	/** Node guid (digits with hyphens, lower case) to node id. */
	TMap<FString, FString> Ids;

	TArray<FString> Events;

	/** The nodes that began as part of a catch-up, by id. */
	TArray<FString> CaughtUp;

	/** The reason of each catch-up begin, by id. */
	TMap<FString, EJointCatchUpReason> Reasons;

	bool bEnded = false;

	void Watch(AJointActor* Actor)
	{
		if (!Actor) return;

		Actor->OnJointNodeBeginPlayDelegate.AddDynamic(this, &UJointDebuggerTestTrace::OnBegin);
		Actor->OnJointNodeEndPlayDelegate.AddDynamic(this, &UJointDebuggerTestTrace::OnEnd);
		Actor->OnJointEndedDelegate.AddDynamic(this, &UJointDebuggerTestTrace::OnEnded);
	}

	FString Describe(const UJointNodeBase* Node) const
	{
		const FString* Id = Node ? Ids.Find(Node->GetNodeGuid().ToString(EGuidFormats::DigitsWithHyphens).ToLower()) : nullptr;
		return Id ? *Id : GetNameSafe(Node);
	}

	bool Has(const FString& Event) const { return Events.Contains(Event); }

	int32 IndexOf(const FString& Event) const { return Events.IndexOfByKey(Event); }

	FString Joined() const { return FString::Join(Events, TEXT(" ")); }

	UFUNCTION()
	void OnBegin(AJointActor* Actor, UJointNodeBase* Node)
	{
		Events.Add(TEXT("begin:") + Describe(Node));
		if (Node && Node->IsCatchingUp())
		{
			CaughtUp.Add(Describe(Node));
			Reasons.Add(Describe(Node), Node->GetCatchUpContext().Reason);
		}
	}

	UFUNCTION()
	void OnEnd(AJointActor* Actor, UJointNodeBase* Node) { Events.Add(TEXT("end:") + Describe(Node)); }

	UFUNCTION()
	void OnEnded(AJointActor* Actor)
	{
		bEnded = true;
		Events.Add(TEXT("ended"));
	}
};

/**
 * A fragment that waits: it never completes by itself, so its base node keeps playing. Has a SaveGame property.
 */
UCLASS(Hidden, HideDropdown, NotBlueprintable, Category = "Joint|Tests")
class UJointScriptingTestFragment_Wait : public UJointFragment
{
	GENERATED_BODY()

public:

	UPROPERTY(EditAnywhere, SaveGame, Category = "Test")
	int32 Counter = 0;

	virtual void PostNodeBeginPlay_Implementation() override {}

	virtual bool CheckCanMarkNodeAsPending_Implementation() override { return false; }
};
