//Copyright 2022~2024 DevGrain. All Rights Reserved.


#include "VariableActions/VoltVariableActions.h"

#include "Variables/VoltVariables.h"

#include "Widgets/Images/SImage.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWrapBox.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SBorder.h"
#include "Misc/EngineVersionComparison.h"
#include "Widgets/Text/STextBlock.h"
#include "Widgets/Input/SButton.h"

bool UVoltVarAction_Opacity::CheckSupportWidget(TWeakPtr<SWidget> Slate)
{
	return true;
}

void UVoltVarAction_Opacity::ApplyVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToApply)
{
	if (!SlateToApply.IsValid()) return;

	if (!Variable) return;

	UVoltVar_Opacity* CastedVar = Cast<UVoltVar_Opacity>(Variable);

	if (!CastedVar) return;

	SlateToApply.Pin()->SetRenderOpacity(CastedVar->Value);
}

bool UVoltVarAction_WidgetTransform::CheckSupportWidget(TWeakPtr<SWidget> Slate)
{
	return true;
}

void UVoltVarAction_WidgetTransform::ApplyVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToApply)
{
	if (!SlateToApply.IsValid()) return;

	if (!Variable) return;

	UVoltVar_WidgetTransform* CastedVar = Cast<UVoltVar_WidgetTransform>(Variable);

	if (!CastedVar) return;

	SlateToApply.Pin()->SetRenderTransform(CastedVar->Value.ToSlateRenderTransform());
}

bool UVoltVarAction_WidgetTransformPivot::CheckSupportWidget(TWeakPtr<SWidget> Slate)
{
	return true;
}

void UVoltVarAction_WidgetTransformPivot::ApplyVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToApply)
{
	if (!SlateToApply.IsValid()) return;

	if (!Variable) return;

	UVoltVar_WidgetTransformPivot* CastedVar = Cast<UVoltVar_WidgetTransformPivot>(Variable);

	if (!CastedVar) return;

	SlateToApply.Pin()->SetRenderTransformPivot(CastedVar->Value);
}

bool UVoltVarAction_ColorAndOpacity::CheckSupportWidget(TWeakPtr<SWidget> Slate)
{
	if (Slate.IsValid())
	{
		const FName SlateType = Slate.Pin()->GetType();
		if (SlateType == "SImage") return true;
		if (SlateType == "SBorder") return true;
		if (SlateType == "STextBlock") return true;

	}

	return false;
}

void UVoltVarAction_ColorAndOpacity::ApplyVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToApply)
{
	if (!SlateToApply.IsValid()) return;

	if (!Variable) return;

	UVoltVar_ColorAndOpacity* CastedVar = Cast<UVoltVar_ColorAndOpacity>(Variable);

	if (!CastedVar) return;
	
	if (SlateToApply.Pin()->GetType() == "SImage")
	{
		const TSharedPtr<SImage> CastedWidget = StaticCastSharedPtr<SImage>(SlateToApply.Pin());

		CastedWidget->SetColorAndOpacity(CastedVar->Value);

		return;
	}

	if (SlateToApply.Pin()->GetType() == "SBorder")
	{
		const TSharedPtr<SBorder> CastedWidget = StaticCastSharedPtr<SBorder>(SlateToApply.Pin());

		CastedWidget->SetColorAndOpacity(CastedVar->Value);

		return;
	}

	if (SlateToApply.Pin()->GetType() == "STextBlock")
	{
		const TSharedPtr<STextBlock> CastedWidget = StaticCastSharedPtr<STextBlock>(SlateToApply.Pin());

		CastedWidget->SetColorAndOpacity(CastedVar->Value);

		return;
	}
}

bool UVoltVarAction_BackgroundColor::CheckSupportWidget(TWeakPtr<SWidget> Slate)
{
	if (Slate.IsValid())
	{
		const FName SlateType = Slate.Pin()->GetType();
		if (SlateType == "SBorder") return true;
		if (SlateType == "SButton") return true;
	}

	return false;
}

void UVoltVarAction_BackgroundColor::ApplyVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToApply)
{
	if (!SlateToApply.IsValid()) return;

	if (!Variable) return;

	UVoltVar_BackgroundColor* CastedVar = Cast<UVoltVar_BackgroundColor>(Variable);

	if (!CastedVar) return;
	
	if (SlateToApply.Pin()->GetType() == "SBorder")
	{
		const TSharedPtr<SBorder> CastedWidget = StaticCastSharedPtr<SBorder>(SlateToApply.Pin());

		CastedWidget->SetBorderBackgroundColor(CastedVar->Value);
		
		return;
	}

	if (SlateToApply.Pin()->GetType() == "SButton")
	{
		
		const TSharedPtr<SButton> CastedWidget = StaticCastSharedPtr<SButton>(SlateToApply.Pin());

		CastedWidget->SetBorderBackgroundColor(CastedVar->Value);
		
		return;
	}
}

bool UVoltVarAction_ForegroundColor::CheckSupportWidget(TWeakPtr<SWidget> Slate)
{
	if (Slate.IsValid())
	{
		const FName SlateType = Slate.Pin()->GetType();
		if (SlateType == "SBorder") return true;
		if (SlateType == "SButton") return true;
	}

	return false;
}

void UVoltVarAction_ForegroundColor::ApplyVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToApply)
{
	if (!SlateToApply.IsValid()) return;

	if (!Variable) return;

	UVoltVar_ForegroundColor* CastedVar = Cast<UVoltVar_ForegroundColor>(Variable);

	if (!CastedVar) return;
	
	if (SlateToApply.Pin()->GetType() == "SBorder")
	{
		const TSharedPtr<SBorder> CastedWidget = StaticCastSharedPtr<SBorder>(SlateToApply.Pin());

		CastedWidget->SetForegroundColor(CastedVar->Value);
		
		return;
	}

	if (SlateToApply.Pin()->GetType() == "SButton")
	{
		
		const TSharedPtr<SButton> CastedWidget = StaticCastSharedPtr<SButton>(SlateToApply.Pin());

		CastedWidget->SetForegroundColor(CastedVar->Value);
		
		return;
	}

	
}

//Capture: the slate's current value as the variable's start (see UVoltVariableActionBase::CaptureVariable).

namespace VoltVariableCapture
{
	/** An image's color and opacity: its getter is protected, reached through a member pointer taken in a derived class. */
	struct FImageColorAccess : public SImage
	{
		static FSlateColor Get(const SImage& Image)
		{
			TSlateAttributeRef<FSlateColor> (SImage::*Getter)() const = &FImageColorAccess::GetColorAndOpacityAttribute;
			return (Image.*Getter)().Get();
		}
	};

	/** A border's background color: its getter is protected before 5.1, reached the same way. */
	struct FBorderColorAccess : public SBorder
	{
		static FSlateColor Get(const SBorder& Border)
		{
			FSlateColor (SBorder::*Getter)() const = &FBorderColorAccess::GetBorderBackgroundColor;
			return (Border.*Getter)();
		}
	};

	/** A color the slate states (not one that follows the foreground or another style color). */
	bool GetSpecifiedColor(const FSlateColor& Color, FLinearColor& OutColor)
	{
		if (!Color.IsColorSpecified()) return false;
		OutColor = Color.GetSpecifiedColor();
		return true;
	}
}

bool UVoltVarAction_Opacity::CaptureVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToRead)
{
	UVoltVar_Opacity* CastedVar = Cast<UVoltVar_Opacity>(Variable);
	if (!CastedVar || !SlateToRead.IsValid()) return false;

	CastedVar->Value = SlateToRead.Pin()->GetRenderOpacity();
	return true;
}

bool UVoltVarAction_WidgetTransform::CaptureVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToRead)
{
	UVoltVar_WidgetTransform* CastedVar = Cast<UVoltVar_WidgetTransform>(Variable);
	if (!CastedVar || !SlateToRead.IsValid()) return false;

	const TOptional<FSlateRenderTransform>& RenderTransform = SlateToRead.Pin()->GetRenderTransform();
	if (!RenderTransform.IsSet())
	{
		CastedVar->Value = FWidgetTransform();
		return true;
	}

	//Back to translation, scale and angle (no shear: a sheared transform is read as the nearest one without).
	//The matrix is the scale then the rotation: [Sx*cos, Sx*sin; -Sy*sin, Sy*cos].
	float A = 1.f, B = 0.f, C = 0.f, D = 1.f;
	RenderTransform->GetMatrix().GetMatrix(A, B, C, D);
	const float ScaleX = FMath::Sqrt(A * A + B * B);
	const float ScaleY = ScaleX > 1.e-6f ? (A * D - B * C) / ScaleX : FMath::Sqrt(C * C + D * D);
	const float Angle = ScaleX > 1.e-6f ? FMath::RadiansToDegrees(FMath::Atan2(B, A)) : 0.f;
	const FVector2D Translation(RenderTransform->GetTranslation());
	CastedVar->Value = FWidgetTransform(Translation, FVector2D(ScaleX, ScaleY), FVector2D::ZeroVector, Angle);
	return true;
}

bool UVoltVarAction_WidgetTransformPivot::CaptureVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToRead)
{
	UVoltVar_WidgetTransformPivot* CastedVar = Cast<UVoltVar_WidgetTransformPivot>(Variable);
	if (!CastedVar || !SlateToRead.IsValid()) return false;

	CastedVar->Value = FVector2D(SlateToRead.Pin()->GetRenderTransformPivot());
	return true;
}

bool UVoltVarAction_ColorAndOpacity::CaptureVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToRead)
{
	UVoltVar_ColorAndOpacity* CastedVar = Cast<UVoltVar_ColorAndOpacity>(Variable);
	const TSharedPtr<SWidget> Slate = SlateToRead.Pin();
	if (!CastedVar || !Slate.IsValid()) return false;

	const FName SlateType = Slate->GetType();
	if (SlateType == "SImage") return VoltVariableCapture::GetSpecifiedColor(VoltVariableCapture::FImageColorAccess::Get(*StaticCastSharedPtr<SImage>(Slate)), CastedVar->Value);
#if !UE_VERSION_OLDER_THAN(5, 1, 0)
	//Before 5.1 a text block's color is private: it keeps the variable's default.
	if (SlateType == "STextBlock") return VoltVariableCapture::GetSpecifiedColor(StaticCastSharedPtr<STextBlock>(Slate)->GetColorAndOpacity(), CastedVar->Value);
#endif
	if (SlateType == "SBorder")
	{
		CastedVar->Value = StaticCastSharedPtr<SBorder>(Slate)->GetColorAndOpacity();
		return true;
	}
	return false;
}

bool UVoltVarAction_BackgroundColor::CaptureVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToRead)
{
	UVoltVar_BackgroundColor* CastedVar = Cast<UVoltVar_BackgroundColor>(Variable);
	const TSharedPtr<SWidget> Slate = SlateToRead.Pin();
	if (!CastedVar || !Slate.IsValid()) return false;

	//An SButton is an SBorder.
	const FName SlateType = Slate->GetType();
	if (SlateType == "SBorder" || SlateType == "SButton") return VoltVariableCapture::GetSpecifiedColor(VoltVariableCapture::FBorderColorAccess::Get(*StaticCastSharedPtr<SBorder>(Slate)), CastedVar->Value);
	return false;
}

bool UVoltVarAction_ForegroundColor::CaptureVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToRead)
{
	UVoltVar_ForegroundColor* CastedVar = Cast<UVoltVar_ForegroundColor>(Variable);
	const TSharedPtr<SWidget> Slate = SlateToRead.Pin();
	if (!CastedVar || !Slate.IsValid()) return false;

	const FName SlateType = Slate->GetType();
	if (SlateType == "SBorder" || SlateType == "SButton") return VoltVariableCapture::GetSpecifiedColor(Slate->GetForegroundColor(), CastedVar->Value);
	return false;
}

bool UVoltVarAction_ChildSlotPadding::CheckSupportWidget(TWeakPtr<SWidget> Slate)
{
	if (Slate.IsValid())
	{
		const FName SlateType = Slate.Pin()->GetType();
		if (SlateType == "SBorder") return true;
		if (SlateType == "SHorizontalBox") return true;
		if (SlateType == "SVerticalBox") return true;
	}

	return false;
}

void UVoltVarAction_ChildSlotPadding::ApplyVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToApply)
{
	if (!SlateToApply.IsValid()) return;

	if (!Variable) return;

	UVoltVar_ChildSlotPadding* CastedVar = Cast<UVoltVar_ChildSlotPadding>(Variable);

	if (!CastedVar) return;
	
	if (SlateToApply.Pin()->GetType() == "SBorder")
	{
		const TSharedPtr<SBorder> CastedWidget = StaticCastSharedPtr<SBorder>(SlateToApply.Pin());

		CastedWidget->SetPadding(CastedVar->Value);
		
		return;
	}

	if (SlateToApply.Pin()->GetType() == "SHorizontalBox")
	{
		const TSharedPtr<SHorizontalBox> CastedWidget = StaticCastSharedPtr<SHorizontalBox>(SlateToApply.Pin());

		const int SlotNum = CastedWidget->NumSlots();
		
		for(int i = 0; i < SlotNum; i++)
		{
			SHorizontalBox::FSlot* Slot = &CastedWidget->GetSlot(i);
			
			Slot->SetPadding(CastedVar->Value);
		}
		
		return;
	}

	if (SlateToApply.Pin()->GetType() == "SVerticalBox")
	{
		const TSharedPtr<SVerticalBox> CastedWidget = StaticCastSharedPtr<SVerticalBox>(SlateToApply.Pin());

		const int SlotNum = CastedWidget->NumSlots();
		
		for(int i = 0; i < SlotNum; i++)
		{
			SVerticalBox::FSlot* Slot = &CastedWidget->GetSlot(i);
			
			Slot->SetPadding(CastedVar->Value);
		}
		
		return;
	}
}

bool UVoltVarAction_ParentSlotPadding::CheckSupportWidget(TWeakPtr<SWidget> Slate)
{
	if (Slate.IsValid())
	{
		const FName SlateType = Slate.Pin()->GetType();
		if (SlateType == "SBorder") return true;
		if (SlateType == "SHorizontalBox") return true;
		if (SlateType == "SVerticalBox") return true;
		if (SlateType == "SScrollBox") return true;
		if (SlateType == "SWrapBox") return true;
	}

	return false;
}

void UVoltVarAction_ParentSlotPadding::ApplyVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToApply)
{
		
	if (!SlateToApply.IsValid()) return;

	if (!Variable) return;

	UVoltVar_ParentSlotPadding* CastedVar = Cast<UVoltVar_ParentSlotPadding>(Variable);
	
	if (!CastedVar) return;
	
	TSharedPtr<SWidget> ParentSlate = SlateToApply.Pin()->GetParentWidget();

	if (SlateToApply.Pin()->GetParentWidget() == nullptr) return;
	
	if (ParentSlate->GetType() == "SBorder")
	{
		const TSharedPtr<SBorder> CastedParentWidget = StaticCastSharedPtr<SBorder>(ParentSlate);
		
		CastedParentWidget->SetPadding(CastedVar->Value);

		return;
	}

	if (ParentSlate->GetType() == "SHorizontalBox")
	{
		const TSharedPtr<SHorizontalBox> CastedParentWidget = StaticCastSharedPtr<SHorizontalBox>(ParentSlate);

		const int NumSlot = CastedParentWidget->NumSlots();

		for (int Index = 0; Index < NumSlot; ++Index)
		{
			SHorizontalBox::FSlot* Slot = &CastedParentWidget->GetSlot(Index);

			if (Slot->GetWidget() != SlateToApply) continue;

			Slot->SetPadding(CastedVar->Value);

			return;
		}

		return;
	}

	if (ParentSlate->GetType() == "SVerticalBox")
	{
		const TSharedPtr<SVerticalBox> CastedParentWidget = StaticCastSharedPtr<SVerticalBox>(ParentSlate);

		const int NumSlot = CastedParentWidget->NumSlots();

		for (int Index = 0; Index < NumSlot; ++Index)
		{
			SVerticalBox::FSlot* Slot = &CastedParentWidget->GetSlot(Index);

			if (Slot->GetWidget() != SlateToApply) continue;

			Slot->SetPadding(CastedVar->Value);

			return;
		}

		return;
	}

	if (ParentSlate->GetType() == "SScrollBox")
	{
		const TSharedPtr<SScrollBox> CastedParentWidget = StaticCastSharedPtr<SScrollBox>(ParentSlate);

		TPanelChildren<SScrollBox::FSlot>* Slots = static_cast<TPanelChildren<SScrollBox::FSlot>*>(CastedParentWidget->
			GetChildren());

		const int NumSlot = Slots->Num();

		for (int Index = 0; Index < NumSlot; ++Index)
		{
			SScrollBox::FSlot* Slot = &(*Slots)[Index];

			if (Slot->GetWidget() != SlateToApply) continue;

			Slot->SetPadding(CastedVar->Value);

			return;
		}

		return;
	}


	if (ParentSlate->GetType() == "SWrapBox")
	{
		const TSharedPtr<SWrapBox> CastedParentWidget = StaticCastSharedPtr<SWrapBox>(ParentSlate);

		TPanelChildren<SWrapBox::FSlot>* Slots = static_cast<TPanelChildren<SWrapBox::FSlot>*>(CastedParentWidget->
			GetChildren());

		const int NumSlot = Slots->Num();

		for (int Index = 0; Index < NumSlot; ++Index)
		{
			SWrapBox::FSlot* Slot = &(*Slots)[Index];

			if (Slot->GetWidget() != SlateToApply) continue;

			Slot->SetPadding(CastedVar->Value);

			return;
		}

		return;
	}
}


bool UVoltVarAction_Box::CheckSupportWidget(TWeakPtr<SWidget> Slate)
{
	if (Slate.IsValid())
	{
		const FName SlateType = Slate.Pin()->GetType();
		if (SlateType == "SBox") return true;
	}

	return false;
}

void UVoltVarAction_Box::ApplyVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToApply)
{
	if (!SlateToApply.IsValid()) return;

	if (!Variable) return;

	UVoltVar_Box* CastedVar = Cast<UVoltVar_Box>(Variable);

	if (!CastedVar) return;
	
	if (SlateToApply.Pin()->GetType() == "SBox")
	{
		const TSharedPtr<SBox> CastedParentWidget = StaticCastSharedPtr<SBox>(SlateToApply.Pin());

		if(CastedVar->bOverride_HeightOverride) CastedParentWidget->SetHeightOverride(CastedVar->HeightOverride);
		if(CastedVar->bOverride_WidthOverride) CastedParentWidget->SetWidthOverride(CastedVar->WidthOverride);

		if(CastedVar->bOverride_MinDesiredHeight) CastedParentWidget->SetMinDesiredHeight(CastedVar->MinDesiredHeight);
		if(CastedVar->bOverride_MinDesiredWidth) CastedParentWidget->SetMinDesiredWidth(CastedVar->MinDesiredWidth);

		if(CastedVar->bOverride_MaxDesiredHeight) CastedParentWidget->SetMaxDesiredHeight(CastedVar->MaxDesiredHeight);
		if(CastedVar->bOverride_MaxDesiredWidth) CastedParentWidget->SetMaxDesiredWidth(CastedVar->MaxDesiredWidth);
		
		if(CastedVar->bOverride_MinAspectRatio) CastedParentWidget->SetMinAspectRatio(CastedVar->MinAspectRatio);
		if(CastedVar->bOverride_MaxAspectRatio) CastedParentWidget->SetMaxAspectRatio(CastedVar->MaxAspectRatio);

		return;
	}

}
