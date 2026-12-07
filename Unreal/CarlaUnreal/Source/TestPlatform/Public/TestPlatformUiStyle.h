#pragma once

#include "CoreMinimal.h"
#include "Fonts/SlateFontInfo.h"
#include "Layout/Margin.h"
#include "Styling/SlateBrush.h"
#include "Styling/SlateTypes.h"

/**
 * One source of truth for the config panel's palette, metrics, button skins and
 * fixed copy, shared by the Slate panel (STestPlatformUI) and the UMG weather
 * cards (UConfigPageWidget, WBP_WeatherPresets, WBP_WeatherCustom).
 *
 * Two implementations of the same screen can only be compared pixel for pixel
 * if they read the same numbers from the same place. Phase A of
 * Docs/UI-MIGRATION-BRIEF.md moved those numbers into UTestPlatformSettings;
 * this is the single snapshot both sides read, plus the helpers that turn it
 * into fonts, brushes and button styles.
 *
 * Everything here is read once, lazily, on first use: the settings CDO is
 * already populated by the time any widget is built, and a value that changed
 * in Project Settings needs a restart anyway (like every other project
 * setting the runtime caches).
 */
namespace TestPlatformUi
{
	/** The panel's palette and metrics, straight from UTestPlatformSettings. */
	struct FMetrics
	{
		float TypeScale = 1.28f;

		float LeftColumnWidth = 300.f;
		float RightColumnWidth = 384.f;
		float RightColumnPadding = 10.f;
		/** Horizontal padding of one Card()'s two nested borders. */
		float CardPadding = 12.f;
		/** Vertical padding of the same two borders. */
		float CardPaddingY = 10.f;

		FLinearColor Shell;
		FLinearColor Panel;
		FLinearColor Card;
		FLinearColor CardHover;
		FLinearColor CardSel;
		FLinearColor Line;
		FLinearColor Accent;
		FLinearColor Warn;
		FLinearColor Text;
		FLinearColor Muted;
		FLinearColor Dim;
		FLinearColor Ink;

		FLinearColor ChipOnNormal;
		FLinearColor ChipOnHovered;
		FLinearColor ChipOnPressed;
		FLinearColor GhostNormal;
		FLinearColor GhostHovered;
		FLinearColor GhostPressed;
		FLinearColor PrimaryNormal;
		FLinearColor PrimaryHovered;
		FLinearColor PrimaryPressed;

		/** Content width of a section directly inside the right column. */
		float RightColumnContentWidth() const { return RightColumnWidth - 2.f * RightColumnPadding; }
		/** Content width inside one Card() of that column. */
		float RightCardContentWidth() const { return RightColumnContentWidth() - 2.f * CardPadding; }
		/** The padding one Card() applies on each axis. */
		FMargin CardPaddingMargin() const { return FMargin(CardPadding, CardPaddingY); }
	};

	/** The snapshot every widget reads. Thread-safe, initialised on first use. */
	const FMetrics& Metrics();

	/**
	 * The panel's font at a prototype size: scaled by TypeScale and rounded,
	 * from Slate's own default face. This is what the Slate panel has always
	 * used, so it is what runtime-built widgets use too.
	 */
	FSlateFontInfo Font(int32 Size, bool bBold = false);

	/**
	 * The same face as an asset reference (/Engine/EngineFonts/Roboto), for
	 * widgets that are saved into a Widget Blueprint. FSlateFontInfo's
	 * CompositeFont is not a UPROPERTY, so a CoreStyle font written into a WBP
	 * would come back as the fallback face after a reload; the font asset
	 * serialises.
	 */
	FSlateFontInfo AssetFont(int32 Size, bool bBold = false);

	/** A cached solid-colour brush. The reference stays valid for the process. */
	const FSlateBrush& Brush(const FLinearColor& Color);

	/** The same brush by value, for UMG widgets that store an FSlateBrush. */
	FSlateBrush ColorBrush(const FLinearColor& Color);

	/**
	 * A flat three-state button skin with no padding of its own.
	 *
	 * SButton adds ContentPadding and the style's Normal / Pressed padding
	 * together (SButton::GetCombinedPadding), so the skin must not carry any:
	 * the content padding belongs to the caller -- SButton::ContentPadding on
	 * the Slate side, UButtonSlot::SetPadding on the UMG side. A skin that also
	 * carried padding would silently double it in UMG, where UButtonSlot
	 * defaults to FMargin(4, 2).
	 */
	FButtonStyle MakeFlatButtonStyle(const FLinearColor& Normal, const FLinearColor& Hovered,
		const FLinearColor& Pressed);

	/** Chip skin: selected = ChipOn, otherwise card / card-hover. */
	FButtonStyle ChipButtonStyle(bool bSelected);
	FButtonStyle GhostButtonStyle();
	FButtonStyle PrimaryButtonStyle();

	/** Decimal places a step implies: 5 -> 0, 0.5 -> 1, 0.05 -> 2. */
	int32 DecimalsForStep(float Step);
	/** "50 km/h" / "2.0 m" / "3" -- the value as the schema's unit demands. */
	FString FormatParamNumber(float Value, float Step, const FString& Unit);

	/**
	 * The fixed copy both implementations show. They live together so the Slate
	 * card and the WBP built from the same strings cannot drift apart.
	 */
	namespace Text
	{
		FText WeatherTitle();
		FText WeatherAside();
		FText CustomWeatherTitle();
		FText CustomWeatherName();
		FText CustomWeatherChipTip();
		FText CustomWeatherReset();
		FText CustomWeatherResetTip();
		FText CustomWeatherUnavailable();
		FText CustomWeatherHint();
		/** "<n> 项参数 · 松开鼠标后下发" */
		FText CustomWeatherAside(int32 ParamCount);
	}
}
