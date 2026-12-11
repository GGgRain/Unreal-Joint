//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "GraphNode/JointTreeNodeStyle.h"

#include "JointEditorSettings.h"
#include "JointEditorStyle.h"
#include "Node/JointNodeBase.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace JointTreeNodeStyle
{
	static FLinearColor FromHex(const uint8 R, const uint8 G, const uint8 B) { return FLinearColor::FromSRGBColor(FColor(R, G, B)); }

	static FLinearColor FromOkLch(const float L, const float C, const float Hue)
	{
		const float A = C * FMath::Cos(Hue);
		const float B = C * FMath::Sin(Hue);
		const float l = FMath::Cube(L + 0.3963377774f * A + 0.2158037573f * B);
		const float m = FMath::Cube(L - 0.1055613458f * A - 0.0638541728f * B);
		const float s = FMath::Cube(L - 0.0894841775f * A - 1.2914855480f * B);

		return FLinearColor(
			4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
			-1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
			-0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s);
	}

	FLinearColor NormalizeAccent(const FLinearColor& Color, const float MinChroma)
	{
		const auto Root = [](const float Value) { return FMath::Pow(FMath::Max(Value, 0.f), 1.f / 3.f); };

		const float l = Root(0.4122214708f * Color.R + 0.5363325363f * Color.G + 0.0514459929f * Color.B);
		const float m = Root(0.2119034982f * Color.R + 0.6806995451f * Color.G + 0.1073969566f * Color.B);
		const float s = Root(0.0883024619f * Color.R + 0.2817188376f * Color.G + 0.6299787005f * Color.B);
		const float A = 1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s;
		const float B = 0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s;

		if (FMath::Sqrt(A * A + B * B) < MinChroma) return FromHex(0xB0, 0xB0, 0xB0);

		const float Hue = FMath::Atan2(B, A);

		//Less chroma where the hue has no such color on the screen.
		FLinearColor Result;
		for (float C = 0.13f; C > 0.f; C -= 0.005f)
		{
			Result = FromOkLch(0.80f, C, Hue);

			if (Result.GetMin() >= -0.001f && Result.GetMax() <= 1.001f) break;
		}

		return Result.GetClamped();
	}

	bool IsTreeStyle() { return UJointEditorSettings::Get()->NodeVisualStyle == EJointNodeVisualStyle::Tree; }

	FLinearColor GetAccent(const FJointEdNodeSetting& Setting, const FJointEdTreeNodeSetting& TreeSetting)
	{
		FLinearColor Color = Setting.NodeIconicColor;
		const bool bDefaultIconic = Color.Equals(FJointEdNodeSetting().NodeIconicColor);
		//Whether the class gives itself a color (else the default iconic one, a dark gray).
		bool bGiven = !bDefaultIconic;

		if (TreeSetting.bUseCustomAccentColor)
		{
			Color = TreeSetting.AccentColor;
			bGiven = true;
		}
		//Many classes give a body color only, and leave the iconic one as it is.
		else if (Setting.bUseSpecifiedGraphNodeBodyColor && bDefaultIconic)
		{
			Color = Setting.NodeBodyColor;
			bGiven = true;
		}

		return TreeSetting.bNormalizeAccentColor ? NormalizeAccent(Color, bGiven ? GivenColorMinChroma : 0.04f) : Color;
	}

	FLinearColor GetAccentOf(const UJointNodeBase* Node)
	{
		return Node ? GetAccent(Node->EdNodeSetting, Node->EdTreeNodeSetting) : FromHex(0x60, 0x60, 0x60);
	}

	TSharedRef<SWidget> MakeWell(const TSharedRef<SWidget>& Content)
	{
		return SNew(SBox)
			.MinDesiredHeight(WellHeight)
			[
				SNew(SBorder)
				.BorderImage(FJointEditorStyle::Get().GetBrush("JointUI.Tree.Well"))
				.Padding(FMargin(6.f, 2.f))
				.VAlign(VAlign_Center)
				[
					Content
				]
			];
	}

	TSharedRef<SWidget> MakeValueText(const TAttribute<FText>& Text)
	{
		return SNew(STextBlock)
			.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.TreeValue")
			.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
			.Text(Text);
	}

	TSharedRef<SWidget> MakeMutedText(const TAttribute<FText>& Text)
	{
		return SNew(STextBlock)
			.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.TreeMuted")
			.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
			.Text(Text);
	}

	TSharedRef<SWidget> MakePropertyRow(const FText& Name, const TSharedRef<SWidget>& Value)
	{
		return SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.FillWidth(NameColumnRatio)
			.VAlign(VAlign_Top)
			.Padding(4, 2, 4, 2)
			[
				SNew(SBox)
				.HeightOverride(WellHeight)
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.TextStyle(FJointEditorStyle::Get(), "JointUI.TextBlock.TreeLabel")
					.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
					.Text(Name)
				]
			]
			+ SHorizontalBox::Slot()
			.FillWidth(1.f - NameColumnRatio)
			.Padding(2, 2, 2, 2)
			[
				Value
			];
	}

	FLinearColor NodeColor() { return FromHex(0x24, 0x24, 0x24); }
	FLinearColor NodeHoverColor() { return FromHex(0x27, 0x27, 0x27); }
	FLinearColor NodeOutlineColor() { return FromHex(0x38, 0x38, 0x38); }
	FLinearColor NodeOutlineHoverColor() { return FromHex(0x57, 0x57, 0x57); }
	FLinearColor RowColor() { return FromHex(0x26, 0x26, 0x26); }
	FLinearColor RowHoverColor() { return FromHex(0x2F, 0x2F, 0x2F); }
	//The selection color at 35% over the row. Solid: the outline's border is filled behind it.
	FLinearColor RowSelectedColor() { return FromHex(0x19, 0x40, 0x67); }
	FLinearColor SelectionColor() { return FromHex(0x00, 0x70, 0xE0); }
	//The type color of the Joint manager asset (FJointManagerActions::GetTypeColor).
	FLinearColor RootColor() { return FLinearColor(FColor::Turquoise); }
}
