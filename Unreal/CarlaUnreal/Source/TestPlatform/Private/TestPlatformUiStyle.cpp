#include "TestPlatformUiStyle.h"

#include "Engine/Font.h"
#include "Styling/CoreStyle.h"
#include "Brushes/SlateColorBrush.h"
#include "TestPlatformSettings.h"

#define LOCTEXT_NAMESPACE "TestPlatformUI"

namespace TestPlatformUi
{
	namespace
	{
		FMetrics ReadMetrics()
		{
			const UTestPlatformSettings* Settings = GetDefault<UTestPlatformSettings>();
			FMetrics M;
			M.TypeScale = Settings->UiTypeScale;
			M.LeftColumnWidth = Settings->UiLeftColumnWidth;
			M.RightColumnWidth = Settings->UiRightColumnWidth;
			M.RightColumnPadding = Settings->UiRightColumnPadding;
			M.CardPadding = Settings->UiCardPadding;
			M.CardPaddingY = Settings->UiCardPaddingY;

			M.Shell = Settings->UiColorShell;
			M.Panel = Settings->UiColorPanel;
			M.Card = Settings->UiColorCard;
			M.CardHover = Settings->UiColorCardHover;
			M.CardSel = Settings->UiColorCardSelected;
			M.Line = Settings->UiColorLine;
			M.Accent = Settings->UiColorAccent;
			M.Warn = Settings->UiColorWarn;
			M.Text = Settings->UiColorText;
			M.Muted = Settings->UiColorMuted;
			M.Dim = Settings->UiColorDim;
			M.Ink = Settings->UiColorInk;

			M.ChipOnNormal = Settings->UiChipOnNormal;
			M.ChipOnHovered = Settings->UiChipOnHovered;
			M.ChipOnPressed = Settings->UiChipOnPressed;
			M.GhostNormal = Settings->UiGhostNormal;
			M.GhostHovered = Settings->UiGhostHovered;
			M.GhostPressed = Settings->UiGhostPressed;
			M.PrimaryNormal = Settings->UiPrimaryNormal;
			M.PrimaryHovered = Settings->UiPrimaryHovered;
			M.PrimaryPressed = Settings->UiPrimaryPressed;
			return M;
		}

		int32 ScaledSize(int32 Size)
		{
			return FMath::RoundToInt(Size * Metrics().TypeScale);
		}

		const UFont* RobotoAsset()
		{
			static TWeakObjectPtr<const UFont> Cached;
			if (!Cached.IsValid())
			{
				Cached = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/Roboto.Roboto"));
			}
			return Cached.Get();
		}
	}

	const FMetrics& Metrics()
	{
		static const FMetrics Cached = ReadMetrics();
		return Cached;
	}

	FSlateFontInfo Font(int32 Size, bool bBold)
	{
		return FCoreStyle::GetDefaultFontStyle(bBold ? TEXT("Bold") : TEXT("Regular"), ScaledSize(Size));
	}

	FSlateFontInfo AssetFont(int32 Size, bool bBold)
	{
		const UFont* FontAsset = RobotoAsset();
		if (FontAsset == nullptr)
		{
			// No asset (a stripped build): the CoreStyle face still renders, it
			// just would not survive being saved into a WBP.
			return Font(Size, bBold);
		}
		return FSlateFontInfo(FontAsset, static_cast<float>(ScaledSize(Size)),
			bBold ? FName(TEXT("Bold")) : FName(TEXT("Regular")));
	}

	const FSlateBrush& Brush(const FLinearColor& Color)
	{
		static TMap<FString, TSharedPtr<FSlateColorBrush>> Cache;
		const FString Key = Color.ToString();
		if (TSharedPtr<FSlateColorBrush>* Found = Cache.Find(Key))
		{
			return *Found->Get();
		}
		TSharedPtr<FSlateColorBrush> Created = MakeShared<FSlateColorBrush>(Color);
		Cache.Add(Key, Created);
		return *Created.Get();
	}

	FSlateBrush ColorBrush(const FLinearColor& Color)
	{
		return FSlateBrush(FSlateColorBrush(Color));
	}

	FButtonStyle MakeFlatButtonStyle(const FLinearColor& Normal, const FLinearColor& Hovered,
		const FLinearColor& Pressed)
	{
		FButtonStyle Style;
		Style.SetNormal(Brush(Normal));
		Style.SetHovered(Brush(Hovered));
		Style.SetPressed(Brush(Pressed));
		Style.SetNormalPadding(FMargin(0.f));
		Style.SetPressedPadding(FMargin(0.f));
		return Style;
	}

	FButtonStyle ChipButtonStyle(bool bSelected)
	{
		const FMetrics& M = Metrics();
		return bSelected
			? MakeFlatButtonStyle(M.ChipOnNormal, M.ChipOnHovered, M.ChipOnPressed)
			: MakeFlatButtonStyle(M.Card, M.CardHover, M.CardHover);
	}

	FButtonStyle GhostButtonStyle()
	{
		const FMetrics& M = Metrics();
		return MakeFlatButtonStyle(M.GhostNormal, M.GhostHovered, M.GhostPressed);
	}

	FButtonStyle PrimaryButtonStyle()
	{
		const FMetrics& M = Metrics();
		return MakeFlatButtonStyle(M.PrimaryNormal, M.PrimaryHovered, M.PrimaryPressed);
	}

	int32 DecimalsForStep(float Step)
	{
		if (Step >= 1.f)
		{
			return 0;
		}
		if (Step >= 0.1f)
		{
			return 1;
		}
		if (Step >= 0.01f)
		{
			return 2;
		}
		return 3;
	}

	FString FormatParamNumber(float Value, float Step, const FString& Unit)
	{
		const FString Number = FString::Printf(TEXT("%.*f"), DecimalsForStep(Step), Value);
		return Unit.IsEmpty() ? Number : FString::Printf(TEXT("%s %s"), *Number, *Unit);
	}

	namespace Text
	{
		FText WeatherTitle()
		{
			return LOCTEXT("WeatherTitle", "天气");
		}

		FText WeatherAside()
		{
			return LOCTEXT("WeatherAside", "CARLA 预设");
		}

		FText CustomWeatherTitle()
		{
			return LOCTEXT("CustomWeatherTitle", "自定义天气");
		}

		FText CustomWeatherName()
		{
			return LOCTEXT("CustomWeatherName", "自定义");
		}

		FText CustomWeatherChipTip()
		{
			return LOCTEXT("CustomWeatherChipTip",
				"自定义天气：9 项参数由后端 /weather 的 custom 段提供，拖动松手后下发");
		}

		FText CustomWeatherReset()
		{
			return LOCTEXT("CustomWeatherReset", "恢复默认");
		}

		FText CustomWeatherResetTip()
		{
			return LOCTEXT("CustomWeatherResetTip",
				"把 9 项参数恢复到 ClearNoon 基线（后端 catalog 的 default），已进入世界时立即下发");
		}

		FText CustomWeatherUnavailable()
		{
			return LOCTEXT("CustomWeatherUnavailable",
				"后端 /weather 没有返回 custom 参数段：无法显示自定义滑块。");
		}

		FText CustomWeatherHint()
		{
			return LOCTEXT("CustomWeatherHint",
				"拖动时只改数值显示；松手才下发一次。未进入世界时值只记在「本次配置」里，随下次进入世界一起生效。");
		}

		FText CustomWeatherAside(int32 ParamCount)
		{
			return FText::FromString(FString::Printf(TEXT("%d 项参数 · 松开鼠标后下发"), ParamCount));
		}
	}
}

#undef LOCTEXT_NAMESPACE
