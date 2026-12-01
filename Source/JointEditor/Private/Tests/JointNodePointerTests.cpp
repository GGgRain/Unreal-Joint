//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "JointManager.h"
#include "Misc/AutomationTest.h"
#include "SharedType/JointSharedTypes.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointNodePointerExternalReferenceTest, "Joint.Editor.NodePointer.ExternalReferenceReset", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FJointNodePointerExternalReferenceTest::RunTest(const FString& Parameters)
{
	UPackage* ManagerPackage = CreatePackage(TEXT("/Game/JointScriptingTests/JM_PointerA"));
	UJointManager* Manager = NewObject<UJointManager>(ManagerPackage, TEXT("JM_PointerA"), RF_Transient);

	//A package without a Joint manager, like a level sequence with a Joint section.
	UPackage* SequencePackage = CreatePackage(TEXT("/Game/JointScriptingTests/LS_Pointer"));

	const FSoftObjectPath SameManager(TEXT("/Game/JointScriptingTests/JM_PointerA.JM_PointerA:Node_0"));
	const FSoftObjectPath OtherManager(TEXT("/Game/JointScriptingTests/JM_PointerB.JM_PointerB:Node_0"));
	const FSoftObjectPath PrefixedManager(TEXT("/Game/JointScriptingTests/JM_PointerAB.JM_PointerAB:Node_0"));

	TestFalse(TEXT("A node of the same manager is kept"), FJointNodePointer::IsExternalReferenceToReset(ManagerPackage, SameManager));
	TestTrue(TEXT("A node of another manager is reset"), FJointNodePointer::IsExternalReferenceToReset(ManagerPackage, OtherManager));
	TestTrue(TEXT("A package whose name only starts with the manager's is another package"), FJointNodePointer::IsExternalReferenceToReset(ManagerPackage, PrefixedManager));
	TestFalse(TEXT("A pointer outside of a Joint manager may point into a manager"), FJointNodePointer::IsExternalReferenceToReset(SequencePackage, OtherManager));
	TestFalse(TEXT("An empty pointer is kept"), FJointNodePointer::IsExternalReferenceToReset(ManagerPackage, FSoftObjectPath()));

	Manager->MarkAsGarbage();
	ManagerPackage->MarkAsGarbage();
	SequencePackage->MarkAsGarbage();
	return true;
}

#endif
