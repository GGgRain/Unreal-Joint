//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Misc/Attribute.h"

class SWidget;
class UJointNodeBase;
struct FJointEdNodeSetting;
struct FJointEdTreeNodeSetting;

/** The colors and the sizes of the Tree visual style of the graph nodes (EJointNodeVisualStyle::Tree). */
namespace JointTreeNodeStyle
{
	/**
	 * Keep the hue of the color, with the lightness and chroma all the accents share (OKLCH 0.80 / 0.13).
	 * A color of less chroma than MinChroma (OKLab) becomes a neutral gray.
	 */
	JOINTEDITOR_API FLinearColor NormalizeAccent(const FLinearColor& Color, float MinChroma = 0.04f);

	/**
	 * The least chroma of a color a node class gives itself (an iconic or body color, or a custom accent) to keep its hue: dark,
	 * muted colors have little chroma (a dark slate blue: 0.03), and the class meant them as its color. 0.04 for the others.
	 */
	constexpr float GivenColorMinChroma = 0.015f;

	JOINTEDITOR_API FLinearColor NodeColor();
	JOINTEDITOR_API FLinearColor NodeHoverColor();
	JOINTEDITOR_API FLinearColor NodeOutlineColor();
	JOINTEDITOR_API FLinearColor NodeOutlineHoverColor();
	JOINTEDITOR_API FLinearColor RowColor();
	JOINTEDITOR_API FLinearColor RowHoverColor();
	JOINTEDITOR_API FLinearColor RowSelectedColor();
	JOINTEDITOR_API FLinearColor SelectionColor();

	/** The color of the root node (the Joint manager's): the color of the Joint manager asset. */
	JOINTEDITOR_API FLinearColor RootColor();

	/** Whether the editor shows the graph nodes on the Tree style (UJointEditorSettings::NodeVisualStyle). */
	JOINTEDITOR_API bool IsTreeStyle();

	/** The accent the settings give: the custom one, or the iconic color, or the body color where only that is given. */
	JOINTEDITOR_API FLinearColor GetAccent(const FJointEdNodeSetting& Setting, const FJointEdTreeNodeSetting& TreeSetting);

	/** The accent of the node (a dark gray for none). */
	JOINTEDITOR_API FLinearColor GetAccentOf(const UJointNodeBase* Node);

	//The parts of the content under a row, for the editor nodes that add their own.

	/** A dark box a line high, for a value. */
	JOINTEDITOR_API TSharedRef<SWidget> MakeWell(const TSharedRef<SWidget>& Content);

	/** The text of a value, cut with an ellipsis where it has no room. */
	JOINTEDITOR_API TSharedRef<SWidget> MakeValueText(const TAttribute<FText>& Text);

	/** A muted text. */
	JOINTEDITOR_API TSharedRef<SWidget> MakeMutedText(const TAttribute<FText>& Text);

	/** A row of a name and a value, in the columns of the property rows. */
	JOINTEDITOR_API TSharedRef<SWidget> MakePropertyRow(const FText& Name, const TSharedRef<SWidget>& Value);

	/** The part of a property row's width for the name. */
	constexpr float NameColumnRatio = 0.35f;
	constexpr float WellHeight = 20.f;

	constexpr float HeaderHeight = 28.f;
	constexpr float RowHeight = 24.f;
	constexpr float AccentWidth = 3.f;
	constexpr float AccentLeft = 4.f;
	constexpr float AccentInset = 4.f;
	constexpr float ChevronWidth = 18.f;
	constexpr float Indent = 14.f;
	constexpr float LineWidth = 2.f;
	constexpr float MinNodeWidth = 220.f;

	/** The band over the root node's title row. */
	constexpr float RootBandHeight = 3.f;

	/** A pin: a tab on the edge of the node, in the color of the node it comes from. */
	constexpr float PinTabWidth = 6.f;
	constexpr float PinTabHeight = 16.f;
}
