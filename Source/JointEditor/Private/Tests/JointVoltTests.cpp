//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Misc/AutomationTest.h"
#include "VoltDecl.h"
#include "VoltInterface.h"
#include "VoltVariableCollection.h"
#include "Variables/VoltVariables.h"
#include "Widgets/Layout/SBorder.h"
#include "Module/Volt_ASM_InterpBackgroundColor.h"

#if WITH_DEV_AUTOMATION_TESTS

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FJointVoltCaptureTest, "Joint.Editor.Volt.CaptureStart", EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

/**
 * A Volt variable made for a slate starts from what the slate shows (its color, opacity, transform, pivot), not from the variable's
 * default: the first animation of a node's color doesn't start from black.
 */
bool FJointVoltCaptureTest::RunTest(const FString& Parameters)
{
	const FLinearColor Background(0.6f, 0.2f, 0.1f, 1.f);
	const FLinearColor Tint(0.3f, 0.7f, 0.4f, 0.9f);
	const FWidgetTransform Transform(FVector2D(5.f, -7.f), FVector2D(1.5f, 0.5f), FVector2D::ZeroVector, 30.f);

	const TSharedRef<SBorder> Border = SNew(SBorder).BorderBackgroundColor(Background).ColorAndOpacity(Tint);
	Border->SetRenderOpacity(0.4f);
	Border->SetRenderTransform(Transform.ToSlateRenderTransform());
	Border->SetRenderTransformPivot(FVector2D(0.25f, 0.75f));

	const TScriptInterface<IVoltInterface> Volt = VOLT_FIND_OR_ASSIGN_INTERFACE_FOR(Border);
	UVoltVariableCollection* Variables = Volt ? Volt->GetVoltVariableCollection() : nullptr;
	if (!TestNotNull(TEXT("The slate's Volt variables"), Variables)) return false;

	const UVoltVar_BackgroundColor* BackgroundVar = Cast<UVoltVar_BackgroundColor>(Variables->FindOrAddVariable(UVoltVar_BackgroundColor::StaticClass()));
	TestTrue(TEXT("The background color starts from the border's"), BackgroundVar && BackgroundVar->Value.Equals(Background, 1.e-4f));

	const UVoltVar_ColorAndOpacity* TintVar = Cast<UVoltVar_ColorAndOpacity>(Variables->FindOrAddVariable(UVoltVar_ColorAndOpacity::StaticClass()));
	TestTrue(TEXT("The color and opacity start from the border's"), TintVar && TintVar->Value.Equals(Tint, 1.e-4f));

	const UVoltVar_Opacity* OpacityVar = Cast<UVoltVar_Opacity>(Variables->FindOrAddVariable(UVoltVar_Opacity::StaticClass()));
	TestTrue(TEXT("The opacity starts from the slate's"), OpacityVar && FMath::IsNearlyEqual(OpacityVar->Value, 0.4f));

	const UVoltVar_WidgetTransformPivot* PivotVar = Cast<UVoltVar_WidgetTransformPivot>(Variables->FindOrAddVariable(UVoltVar_WidgetTransformPivot::StaticClass()));
	TestTrue(TEXT("The pivot starts from the slate's"), PivotVar && PivotVar->Value.Equals(FVector2D(0.25f, 0.75f), 1.e-4f));

	//The transform is read back as translation, scale and angle: the same render transform again.
	const UVoltVar_WidgetTransform* TransformVar = Cast<UVoltVar_WidgetTransform>(Variables->FindOrAddVariable(UVoltVar_WidgetTransform::StaticClass()));
	if (TestNotNull(TEXT("The transform variable"), TransformVar))
	{
		const FVector2D Point(3.f, 4.f);
		const FVector2D Expected(Transform.ToSlateRenderTransform().TransformPoint(Point));
		const FVector2D Captured(TransformVar->Value.ToSlateRenderTransform().TransformPoint(Point));
		AddInfo(FString::Printf(TEXT("VOLTCAPTURE transform %s, angle %.2f, scale %s"), *TransformVar->Value.Translation.ToString(), TransformVar->Value.Angle, *TransformVar->Value.Scale.ToString()));
		TestTrue(TEXT("The transform starts from the slate's"), Captured.Equals(Expected, 1.e-3f));
	}

	//Playing an animation makes its variables on the game thread from what the slate shows, even when Volt updates the modules on
	//another thread (where a variable made later would start from black): a node's first hover starts from its color.
	const TSharedRef<SBorder> Hovered = SNew(SBorder).BorderBackgroundColor(Background);
	VOLT_PLAY_ANIM(Hovered, VOLT_MAKE_ANIMATION()(
		VOLT_MAKE_MODULE(UVolt_ASM_InterpBackgroundColor)
		.TargetColor(FLinearColor::Blue)
		.RateBasedInterpSpeed(9)));
	const TScriptInterface<IVoltInterface> HoveredVolt = VOLT_FIND_OR_ASSIGN_INTERFACE_FOR(Hovered);
	const UVoltVar_BackgroundColor* HoveredVar = HoveredVolt && HoveredVolt->GetVoltVariableCollection()
		? Cast<UVoltVar_BackgroundColor>(HoveredVolt->GetVoltVariableCollection()->FindVariable(UVoltVar_BackgroundColor::StaticClass())) : nullptr;
	TestTrue(TEXT("Played: the color starts from the border's"), HoveredVar && HoveredVar->Value.Equals(Background, 1.e-4f));
	return true;
}

#endif
