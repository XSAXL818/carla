#include "RuntimeHudWidget.h"

#include "Blueprint/WidgetTree.h"
#include "Components/Border.h"
#include "Components/Button.h"
#include "Components/ButtonSlot.h"
#include "Components/CanvasPanel.h"
#include "Components/CanvasPanelSlot.h"
#include "Components/EditableTextBox.h"
#include "Components/HorizontalBox.h"
#include "Components/HorizontalBoxSlot.h"
#include "Components/Image.h"
#include "Components/Overlay.h"
#include "Components/OverlaySlot.h"
#include "Components/ProgressBar.h"
#include "Components/ScrollBox.h"
#include "Components/SizeBox.h"
#include "Components/Spacer.h"
#include "Components/TextBlock.h"
#include "Components/VerticalBox.h"
#include "Components/VerticalBoxSlot.h"
#include "Components/WrapBox.h"
#include "Engine/Font.h"
#include "Engine/Texture.h"
#include "Engine/Texture2D.h"
#include "Materials/MaterialInterface.h"
#include "Styling/CoreStyle.h"
#include "Styling/SlateBrush.h"
#include "Styling/SlateColor.h"
#include "Styling/SlateTypes.h"
#include "TestPlatformUiStyle.h"

namespace
{
	// ---- Verified UE5 Holo Color Token Helper (sRGB RGB + Linear Alpha) --- //
	FLinearColor HoloHex(uint8 R, uint8 G, uint8 B, float LinearAlpha = 1.f)
	{
		FLinearColor C = FLinearColor::FromSRGBColor(FColor(R, G, B, 255));
		C.A = LinearAlpha;
		return C;
	}

	// ---- Holo Font Loader (/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHolo*) - //
	// Matches TYPOGRAPHY_SPEC.md (T1-T7) and Config Cockpit apply_layout.py
	enum class ERuntimeFontRole : uint8
	{
		Display,
		Sans,
		Mono,
	};

	enum class ERuntimeFontWeight : uint8
	{
		Regular,
		Medium,
		Bold,
	};

	enum class ERuntimeFontMat : uint8
	{
		None,
		Metallic,
		Cyan,
	};

	FSlateFontInfo HoloFont(ERuntimeFontRole Role, float SizePt,
		ERuntimeFontWeight Weight = ERuntimeFontWeight::Regular,
		ERuntimeFontMat Mat = ERuntimeFontMat::None,
		int32 LetterSpacing = 0)
	{
		static TWeakObjectPtr<UFont> CachedDisplay;
		static TWeakObjectPtr<UFont> CachedSans;
		static TWeakObjectPtr<UFont> CachedMono;
		static TWeakObjectPtr<UMaterialInterface> CachedMetallicMat;
		static TWeakObjectPtr<UMaterialInterface> CachedCyanMat;

		auto LoadFont = [](TWeakObjectPtr<UFont>& Cache, const TCHAR* Path) -> UFont*
		{
			if (!Cache.IsValid())
			{
				Cache = LoadObject<UFont>(nullptr, Path);
			}
			return Cache.Get();
		};
		auto LoadMat = [](TWeakObjectPtr<UMaterialInterface>& Cache, const TCHAR* Path) -> UMaterialInterface*
		{
			if (!Cache.IsValid())
			{
				Cache = LoadObject<UMaterialInterface>(nullptr, Path);
			}
			return Cache.Get();
		};

		UFont* FontObj = nullptr;
		FName Typeface = FName("Regular");
		if (Weight == ERuntimeFontWeight::Bold)
		{
			Typeface = FName("Bold");
		}
		else if (Weight == ERuntimeFontWeight::Medium && Role == ERuntimeFontRole::Sans)
		{
			Typeface = FName("Medium");
		}

		switch (Role)
		{
		case ERuntimeFontRole::Display:
			FontObj = LoadFont(CachedDisplay, TEXT("/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloDisplay.UF_CarlaHoloDisplay"));
			break;
		case ERuntimeFontRole::Mono:
			FontObj = LoadFont(CachedMono, TEXT("/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloMono.UF_CarlaHoloMono"));
			break;
		case ERuntimeFontRole::Sans:
		default:
			FontObj = LoadFont(CachedSans, TEXT("/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloSans.UF_CarlaHoloSans"));
			break;
		}

		FSlateFontInfo Info = (FontObj != nullptr)
			? FSlateFontInfo(FontObj, FMath::RoundToInt(SizePt), Typeface)
			: TestPlatformUi::AssetFont(FMath::RoundToInt(SizePt), Weight == ERuntimeFontWeight::Bold);
		Info.Size = SizePt;
		Info.LetterSpacing = LetterSpacing;

		if (Mat == ERuntimeFontMat::Metallic)
		{
			if (UMaterialInterface* M = LoadMat(CachedMetallicMat,
				TEXT("/Game/TestPlatform/UI/Holo/Fonts/M_HoloFontMetallic.M_HoloFontMetallic")))
			{
				Info.FontMaterial = M;
			}
		}
		else if (Mat == ERuntimeFontMat::Cyan)
		{
			if (UMaterialInterface* M = LoadMat(CachedCyanMat,
				TEXT("/Game/TestPlatform/UI/Holo/Fonts/M_HoloFontCyan.M_HoloFontCyan")))
			{
				Info.FontMaterial = M;
			}
		}

		// TYPOGRAPHY_SPEC §3.3 & apply_layout.py: large metallic/cyan titles (>= 22px / 16.5pt)
		// carry a 1px cyan rim outline for crisp holographic edge lift.
		if (Mat != ERuntimeFontMat::None && SizePt >= 16.0f)
		{
			Info.OutlineSettings.OutlineSize = 1;
			Info.OutlineSettings.OutlineColor = HoloHex(34, 211, 238, 0.35f);
		}
		return Info;
	}

	// ---- 6-View Camera Spec (AD-120° removed; 4CH centered 2x2) ----------- //
	struct FViewCardSpec
	{
		int32 Index;
		const TCHAR* Code;
		const TCHAR* Subtitle;
		const TCHAR* AssetKey;
	};

	static const FViewCardSpec GViewCardSpecs[6] =
	{
		{ 0, TEXT("3RD"),   TEXT("追车视角"), TEXT("T_ViewThumb_3RD") },
		{ 1, TEXT("1ST"),   TEXT("主驾视角"), TEXT("T_ViewThumb_1ST") },
		{ 2, TEXT("BEV"),   TEXT("鸟瞰俯视"), TEXT("T_ViewThumb_BEV") },
		{ 3, TEXT("4CH"),   TEXT("四路环视"), TEXT("T_ViewThumb_PIP") },
		{ 4, TEXT("LiDAR"), TEXT("激光点云"), TEXT("T_ViewThumb_LiDAR") },
		{ 5, TEXT("SEG"),   TEXT("语义分割"), TEXT("T_ViewThumb_SEG") },
	};

	FSlateBrush RoundedBrush(const FLinearColor& Fill, const FLinearColor& Outline,
		float Radius = 4.f, float OutlineWidth = 1.f)
	{
		FSlateBrush Brush;
		Brush.DrawAs = ESlateBrushDrawType::RoundedBox;
		Brush.TintColor = FSlateColor(Fill);
		Brush.OutlineSettings.CornerRadii = FVector4(Radius, Radius, Radius, Radius);
		Brush.OutlineSettings.RoundingType = ESlateBrushRoundingType::FixedRadius;
		Brush.OutlineSettings.Color = FSlateColor(Outline);
		Brush.OutlineSettings.Width = OutlineWidth;
		return Brush;
	}

	FButtonStyle MakeHudButtonStyle(
		const FLinearColor& NormalFill, const FLinearColor& NormalOutline,
		const FLinearColor& HoverFill, const FLinearColor& HoverOutline,
		const FLinearColor& PressFill, float Radius = 4.f, float OutlineW = 1.f)
	{
		FButtonStyle Style;
		Style.SetNormal(RoundedBrush(NormalFill, NormalOutline, Radius, OutlineW));
		Style.SetHovered(RoundedBrush(HoverFill, HoverOutline, Radius, OutlineW));
		Style.SetPressed(RoundedBrush(PressFill, HoverOutline, Radius, OutlineW));
		Style.SetDisabled(RoundedBrush(HoloHex(16, 26, 40, 0.55f), HoloHex(60, 82, 106, 0.35f), Radius, OutlineW));
		Style.SetNormalPadding(FMargin(0.f));
		Style.SetPressedPadding(FMargin(0.f));
		return Style;
	}

	FButtonStyle CyanGhostBtnStyle()
	{
		return MakeHudButtonStyle(
			HoloHex(7, 20, 36, 0.90f), HoloHex(34, 211, 238, 0.72f),
			HoloHex(14, 40, 66, 0.94f), HoloHex(103, 232, 249, 0.85f),
			HoloHex(5, 16, 30, 0.96f), 4.f, 1.5f);
	}

	FButtonStyle CyanPrimaryBtnStyle()
	{
		return MakeHudButtonStyle(
			HoloHex(10, 68, 92, 0.92f), HoloHex(34, 211, 238, 0.88f),
			HoloHex(16, 94, 124, 0.96f), HoloHex(103, 232, 249, 1.0f),
			HoloHex(8, 52, 72, 0.96f), 4.f, 1.5f);
	}

	// Dark Amber stop button matching CARLA-HOLO-STYLE-GUIDE.md (#301E08 α 0.94 + #F59E0B)
	FButtonStyle AmberStopBtnStyle()
	{
		return MakeHudButtonStyle(
			HoloHex(48, 30, 8, 0.94f), HoloHex(245, 158, 11, 0.95f),
			HoloHex(72, 44, 10, 0.96f), HoloHex(251, 191, 36, 1.0f),
			HoloHex(38, 24, 6, 0.98f), 4.f, 1.5f);
	}

	FButtonStyle DrawerHandleBtnStyle()
	{
		return MakeHudButtonStyle(
			HoloHex(5, 14, 28, 0.86f), HoloHex(34, 211, 238, 0.78f),
			HoloHex(10, 30, 54, 0.94f), HoloHex(103, 232, 249, 0.92f),
			HoloHex(4, 11, 22, 0.96f), 3.f, 1.5f);
	}

	FButtonStyle TabBtnStyle(bool bActive)
	{
		if (bActive)
		{
			return MakeHudButtonStyle(
				HoloHex(12, 42, 66, 0.65f), HoloHex(34, 211, 238, 0.0f),
				HoloHex(16, 54, 82, 0.78f), HoloHex(34, 211, 238, 0.0f),
				HoloHex(10, 34, 54, 0.80f), 2.f, 0.f);
		}
		return MakeHudButtonStyle(
			HoloHex(6, 17, 31, 0.30f), HoloHex(34, 211, 238, 0.0f),
			HoloHex(10, 30, 50, 0.55f), HoloHex(34, 211, 238, 0.0f),
			HoloHex(6, 20, 36, 0.65f), 2.f, 0.f);
	}

	FButtonStyle WeatherChipStyle(bool bSelected)
	{
		if (bSelected)
		{
			return MakeHudButtonStyle(
				HoloHex(12, 62, 88, 0.92f), HoloHex(34, 211, 238, 0.90f),
				HoloHex(18, 82, 114, 0.96f), HoloHex(103, 232, 249, 1.0f),
				HoloHex(8, 48, 70, 0.96f), 4.f, 1.6f);
		}
		return MakeHudButtonStyle(
			HoloHex(7, 20, 36, 0.90f), HoloHex(45, 212, 191, 0.52f),
			HoloHex(12, 34, 56, 0.94f), HoloHex(34, 211, 238, 0.72f),
			HoloHex(5, 16, 30, 0.96f), 4.f, 1.4f);
	}

	FButtonStyle ViewCardBtnStyle(bool bSelected)
	{
		if (bSelected)
		{
			return MakeHudButtonStyle(
				HoloHex(8, 32, 52, 0.95f), HoloHex(103, 232, 249, 0.96f),
				HoloHex(12, 42, 68, 0.98f), HoloHex(180, 245, 255, 1.0f),
				HoloHex(6, 24, 42, 0.98f), 4.f, 1.8f);
		}
		return MakeHudButtonStyle(
			HoloHex(6, 17, 31, 0.88f), HoloHex(34, 211, 238, 0.48f),
			HoloHex(10, 28, 48, 0.94f), HoloHex(34, 211, 238, 0.72f),
			HoloHex(5, 14, 26, 0.96f), 4.f, 1.4f);
	}

	// All text stays RenderOpacity = 1.0 with subtle #020812 α 0.85 drop shadow
	UTextBlock* MakeHudText(UWidgetTree* Tree, const FName& Name, const FString& Text,
		float SizePt, ERuntimeFontWeight Weight, const FLinearColor& Color,
		ERuntimeFontRole Role = ERuntimeFontRole::Sans, float WrapWidth = 0.f,
		ERuntimeFontMat Mat = ERuntimeFontMat::None, int32 LetterSpacing = 0)
	{
		UTextBlock* Block = Tree->ConstructWidget<UTextBlock>(UTextBlock::StaticClass(), Name);
		Block->SetText(FText::FromString(Text));
		Block->SetFont(HoloFont(Role, SizePt, Weight, Mat, LetterSpacing));
		// When using Metallic/Cyan FontMaterial, keep VertexColor white so the
		// vertical gradient shader isn't darkened by vertex multiplication.
		Block->SetColorAndOpacity(FSlateColor(Mat != ERuntimeFontMat::None ? FLinearColor::White : Color));
		Block->SetShadowOffset(FVector2D(0.f, 1.5f));
		Block->SetShadowColorAndOpacity(HoloHex(2, 8, 18, 0.85f));
		if (WrapWidth > 0.f)
		{
			Block->SetWrapTextAt(WrapWidth);
			Block->SetAutoWrapText(true);
		}
		return Block;
	}

	UTextBlock* MakeHudText(UWidgetTree* Tree, const FName& Name, const FString& Text,
		float SizePt, bool bBold, const FLinearColor& Color,
		ERuntimeFontRole Role = ERuntimeFontRole::Sans, float WrapWidth = 0.f)
	{
		return MakeHudText(Tree, Name, Text, SizePt,
			bBold ? ERuntimeFontWeight::Bold : ERuntimeFontWeight::Regular,
			Color, Role, WrapWidth);
	}

	UBorder* MakeGlassPanel(UWidgetTree* Tree, const FName& Name, const FMargin& Padding,
		float Radius = 5.f,
		const FLinearColor& Fill = HoloHex(7, 19, 36, 0.58f),
		const FLinearColor& Outline = HoloHex(45, 212, 191, 0.58f),
		float OutlineW = 1.5f)
	{
		UBorder* Border = Tree->ConstructWidget<UBorder>(UBorder::StaticClass(), Name);
		Border->SetBrush(RoundedBrush(Fill, Outline, Radius, OutlineW));
		Border->SetBrushColor(FLinearColor::White);
		Border->SetPadding(Padding);
		return Border;
	}

	// Baked 45-deg chamfered glowing holo plate (/Game/TestPlatform/UI/Holo/RuntimePlates/T_Runtime*)
	UBorder* MakeHoloPlatePanel(UWidgetTree* Tree, const FName& Name, const TCHAR* PlateAssetName,
		const FVector2D& DesignSize, const FMargin& Padding,
		const FLinearColor& FallbackFill = HoloHex(7, 19, 36, 0.72f),
		const FLinearColor& FallbackOutline = HoloHex(45, 212, 191, 0.52f))
	{
		UBorder* Border = Tree->ConstructWidget<UBorder>(UBorder::StaticClass(), Name);
		const FString AssetPath = FString::Printf(
			TEXT("/Game/TestPlatform/UI/Holo/RuntimePlates/%s.%s"), PlateAssetName, PlateAssetName);
		if (UTexture2D* PlateTex = LoadObject<UTexture2D>(nullptr, *AssetPath))
		{
			FSlateBrush TexBrush;
			TexBrush.SetResourceObject(PlateTex);
			TexBrush.DrawAs = ESlateBrushDrawType::Image;
			TexBrush.ImageSize = DesignSize;
			TexBrush.TintColor = FSlateColor(FLinearColor::White);
			Border->SetBrush(TexBrush);
		}
		else
		{
			Border->SetBrush(RoundedBrush(FallbackFill, FallbackOutline, 4.f, 1.2f));
		}
		Border->SetBrushColor(FLinearColor::White);
		Border->SetPadding(Padding);
		return Border;
	}

	// Bespoke Holo Section Header matching Config Cockpit TYPOGRAPHY_SPEC (T2 + T3):
	// T2 ModuleNum (18pt Display Bold + M_HoloFontCyan + ls 62) + "/" +
	// T3 ModuleTitle (16.5pt Display Bold + M_HoloFontMetallic + ls 45) + cyan bar
	UVerticalBox* MakeSectionHeader(UWidgetTree* Tree, const FString& Prefix,
		const FString& NumStr, const FString& TitleStr)
	{
		UVerticalBox* Box = Tree->ConstructWidget<UVerticalBox>(
			UVerticalBox::StaticClass(), FName(*(Prefix + TEXT("_HdrBox"))));

		UHorizontalBox* Row = Tree->ConstructWidget<UHorizontalBox>(
			UHorizontalBox::StaticClass(), FName(*(Prefix + TEXT("_HdrRow"))));

		{
			UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(
				MakeHudText(Tree, FName(*(Prefix + TEXT("_Num"))), NumStr, 20.f,
					ERuntimeFontWeight::Bold, FLinearColor::White,
					ERuntimeFontRole::Display, 0.f, ERuntimeFontMat::Cyan, 48));
			S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
			S->SetVerticalAlignment(VAlign_Center);
		}
		{
			UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(
				MakeHudText(Tree, FName(*(Prefix + TEXT("_Slash"))), TEXT(" / "), 18.5f,
					ERuntimeFontWeight::Bold, FLinearColor::White,
					ERuntimeFontRole::Display, 0.f, ERuntimeFontMat::Cyan, 0));
			S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
			S->SetVerticalAlignment(VAlign_Center);
		}
		{
			UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(
				MakeHudText(Tree, FName(*(Prefix + TEXT("_Title"))), TitleStr, 18.5f,
					ERuntimeFontWeight::Bold, FLinearColor::White,
					ERuntimeFontRole::Display, 0.f, ERuntimeFontMat::Metallic, 36));
			S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			S->SetVerticalAlignment(VAlign_Center);
		}

		if (UVerticalBoxSlot* RS = Box->AddChildToVerticalBox(Row))
		{
			RS->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
			RS->SetPadding(FMargin(0.f, 0.f, 0.f, 6.f));
		}

		// 2px cyan accent fade bar below title
		USizeBox* LineBox = Tree->ConstructWidget<USizeBox>(
			USizeBox::StaticClass(), FName(*(Prefix + TEXT("_LineBox"))));
		LineBox->SetHeightOverride(2.f);
		UBorder* Line = Tree->ConstructWidget<UBorder>(
			UBorder::StaticClass(), FName(*(Prefix + TEXT("_Line"))));
		Line->SetBrush(TestPlatformUi::ColorBrush(HoloHex(34, 211, 238, 0.55f)));
		Line->SetBrushColor(FLinearColor::White);
		LineBox->SetContent(Line);
		if (UVerticalBoxSlot* LS = Box->AddChildToVerticalBox(LineBox))
		{
			LS->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		}

		return Box;
	}

	UButton* MakeActionButton(UWidgetTree* Tree, const FName& BtnName, const FName& LabelName,
		const FString& Label, const FButtonStyle& Style, const FLinearColor& TextColor,
		const FMargin& ContentPadding = FMargin(9.f, 3.f), float FontSize = 12.f,
		ERuntimeFontWeight Weight = ERuntimeFontWeight::Medium, ERuntimeFontRole Role = ERuntimeFontRole::Sans)
	{
		UButton* Btn = Tree->ConstructWidget<UButton>(UButton::StaticClass(), BtnName);
		Btn->SetStyle(Style);
		Btn->SetCursor(EMouseCursor::Hand);
		Btn->IsFocusable = false;
		UTextBlock* Txt = MakeHudText(Tree, LabelName, Label, FontSize, Weight, TextColor, Role);
		Btn->SetContent(Txt);
		if (UButtonSlot* Slot = Cast<UButtonSlot>(Btn->GetContentSlot()))
		{
			Slot->SetPadding(ContentPadding);
		}
		return Btn;
	}

	void ApplyHoloScrollBarStyle(UScrollBox* Scroll)
	{
		if (Scroll == nullptr)
		{
			return;
		}
		FScrollBarStyle BarStyle = Scroll->GetWidgetBarStyle();
		const FSlateBrush Track = RoundedBrush(HoloHex(6, 17, 31, 0.45f), HoloHex(34, 211, 238, 0.16f), 2.f, 0.5f);
		const FSlateBrush ThumbN = RoundedBrush(HoloHex(34, 211, 238, 0.42f), HoloHex(103, 232, 249, 0.55f), 2.f, 0.5f);
		const FSlateBrush ThumbH = RoundedBrush(HoloHex(56, 224, 248, 0.72f), HoloHex(165, 243, 252, 0.85f), 2.f, 0.6f);
		const FSlateBrush ThumbD = RoundedBrush(HoloHex(103, 232, 249, 0.90f), HoloHex(224, 248, 255, 0.95f), 2.f, 0.6f);
		BarStyle.SetVerticalBackgroundImage(Track);
		BarStyle.SetHorizontalBackgroundImage(Track);
		BarStyle.SetNormalThumbImage(ThumbN);
		BarStyle.SetHoveredThumbImage(ThumbH);
		BarStyle.SetDraggedThumbImage(ThumbD);
		Scroll->SetWidgetBarStyle(BarStyle);
		Scroll->SetScrollbarThickness(FVector2D(5.f, 5.f));
		Scroll->SetScrollBarVisibility(ESlateVisibility::Visible);
	}

	UButton* MakeActionButton(UWidgetTree* Tree, const FName& BtnName, const FName& LabelName,
		const FString& Label, const FButtonStyle& Style, const FLinearColor& TextColor,
		const FMargin& ContentPadding, float FontSize, bool bBold, ERuntimeFontRole Role = ERuntimeFontRole::Sans)
	{
		return MakeActionButton(Tree, BtnName, LabelName, Label, Style, TextColor, ContentPadding,
			FontSize, bBold ? ERuntimeFontWeight::Bold : ERuntimeFontWeight::Medium, Role);
	}

	UProgressBar* MakeHudBar(UWidgetTree* Tree, const FName& Name, const FLinearColor& FillColor)
	{
		UProgressBar* Bar = Tree->ConstructWidget<UProgressBar>(UProgressBar::StaticClass(), Name);
		FProgressBarStyle Style = Bar->GetWidgetStyle();
		Style.BackgroundImage = RoundedBrush(HoloHex(4, 16, 30, 0.96f), HoloHex(34, 211, 238, 0.25f), 2.f, 0.6f);
		Style.FillImage = RoundedBrush(FillColor, FillColor, 2.f, 0.f);
		Bar->SetWidgetStyle(Style);
		Bar->SetFillColorAndOpacity(FLinearColor::White);
		Bar->SetPercent(0.f);
		return Bar;
	}

	UBorder* MakeMetricTile(UWidgetTree* Tree, const FName& TileName, const FString& Label,
		const FName& ValueName, const FString& DefaultValue, const FLinearColor& ValueColor)
	{
		UBorder* Tile = MakeGlassPanel(Tree, TileName, FMargin(10.f, 8.f), 4.f,
			HoloHex(6, 17, 31, 0.88f), HoloHex(45, 212, 191, 0.42f), 1.25f);
		UVerticalBox* Col = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		Tile->SetContent(Col);

		// Key label (11.5pt Sans Medium) + telemetry value (12.8pt Mono Regular)
		Col->AddChildToVerticalBox(MakeHudText(Tree, NAME_None, Label, 11.5f,
			ERuntimeFontWeight::Medium, HoloHex(143, 178, 204, 1.0f), ERuntimeFontRole::Sans));
		if (UVerticalBoxSlot* VS = Col->AddChildToVerticalBox(
			MakeHudText(Tree, ValueName, DefaultValue, 12.8f, ERuntimeFontWeight::Regular,
				ValueColor, ERuntimeFontRole::Mono, 0.f, ERuntimeFontMat::None, 8)))
		{
			VS->SetPadding(FMargin(0.f, 4.f, 0.f, 0.f));
		}
		return Tile;
	}

	FString FormatClock(float Seconds)
	{
		const float Clamped = FMath::Max(0.f, Seconds);
		const int32 TotalSec = FMath::FloorToInt(Clamped);
		const int32 Mins = TotalSec / 60;
		const int32 Secs = TotalSec % 60;
		const int32 Tenths = FMath::FloorToInt((Clamped - float(TotalSec)) * 10.f);
		return FString::Printf(TEXT("%02d:%02d.%d"), Mins, Secs, Tenths);
	}

	FString CameraModeLabel(int32 Mode)
	{
		const int32 Idx = FMath::Clamp(Mode, 0, 5);
		return FString::Printf(TEXT("视角：%s"), GViewCardSpecs[Idx].Code);
	}

	FString RendererDisplayLabel(const FString& RendererId)
	{
		if (RendererId == TEXT("debug")) return TEXT("渲染：调试线");
		if (RendererId == TEXT("mesh")) return TEXT("渲染：网格带");
		return TEXT("渲染：赛车线");
	}

	FString EventTypeLabel(const FString& Type)
	{
		if (Type == TEXT("collision")) return TEXT("碰撞告警");
		if (Type == TEXT("lane_invasion")) return TEXT("压线 / 越线");
		if (Type == TEXT("ego_stalled")) return TEXT("主车停滞");
		if (Type == TEXT("ego_arrived")) return TEXT("到达终点");
		if (Type == TEXT("planner_fallback")) return TEXT("规划回退");
		if (Type == TEXT("sync_lost")) return TEXT("同步丢失");
		if (Type == TEXT("run_degraded")) return TEXT("降频运行");
		if (Type == TEXT("route_draw_error")) return TEXT("路线绘制异常");
		return Type.IsEmpty() ? TEXT("事件") : Type;
	}

	bool IsWarningEvent(const FString& Type, const FString& Severity)
	{
		return Severity == TEXT("error") || Severity == TEXT("warn")
			|| Type == TEXT("collision") || Type == TEXT("lane_invasion")
			|| Type == TEXT("ego_stalled") || Type == TEXT("sync_lost")
			|| Type == TEXT("planner_fallback") || Type == TEXT("run_degraded");
	}

	FLinearColor EventSeverityColor(const FString& Type, const FString& Severity)
	{
		if (Severity == TEXT("error") || Type == TEXT("collision") || Type == TEXT("sync_lost"))
		{
			return HoloHex(248, 113, 113, 1.0f); // critical alert
		}
		if (Severity == TEXT("warn") || Type == TEXT("lane_invasion") || Type == TEXT("ego_stalled")
			|| Type == TEXT("planner_fallback") || Type == TEXT("run_degraded"))
		{
			return HoloHex(251, 191, 36, 1.0f); // amber warn
		}
		if (Type == TEXT("ego_arrived"))
		{
			return HoloHex(45, 212, 191, 1.0f); // teal ok
		}
		return HoloHex(34, 211, 238, 1.0f); // cyan info
	}
}

// -------------------------------------------------------------------------- //
// Helper Button Subclasses
// -------------------------------------------------------------------------- //

TSharedRef<SWidget> URuntimeWeatherChipButton::RebuildWidget()
{
	OnClicked.RemoveDynamic(this, &URuntimeWeatherChipButton::HandleClicked);
	OnClicked.AddDynamic(this, &URuntimeWeatherChipButton::HandleClicked);
	return Super::RebuildWidget();
}

void URuntimeWeatherChipButton::HandleClicked()
{
	OnRuntimeWeatherClicked.ExecuteIfBound(WeatherId);
}

TSharedRef<SWidget> URuntimeViewCardButton::RebuildWidget()
{
	OnClicked.RemoveDynamic(this, &URuntimeViewCardButton::HandleClicked);
	OnClicked.AddDynamic(this, &URuntimeViewCardButton::HandleClicked);
	return Super::RebuildWidget();
}

void URuntimeViewCardButton::HandleClicked()
{
	OnRuntimeViewClicked.ExecuteIfBound(ViewIndex);
}

TSharedRef<SWidget> URuntimeQuickChipButton::RebuildWidget()
{
	OnClicked.RemoveDynamic(this, &URuntimeQuickChipButton::HandleClicked);
	OnClicked.AddDynamic(this, &URuntimeQuickChipButton::HandleClicked);
	return Super::RebuildWidget();
}

void URuntimeQuickChipButton::HandleClicked()
{
	OnRuntimeQuickPromptClicked.ExecuteIfBound(PromptText);
}

// -------------------------------------------------------------------------- //
// URuntimeHudWidget::PopulateDefaultWidgetTree (Variant A Holo Layout)
// -------------------------------------------------------------------------- //

void URuntimeHudWidget::PopulateDefaultWidgetTree(UWidgetTree* Tree)
{
	if (Tree == nullptr)
	{
		return;
	}

	const FLinearColor TextTitle = HoloHex(238, 248, 255, 1.0f);
	const FLinearColor TextBody = HoloHex(207, 227, 242, 1.0f);
	const FLinearColor TextSecondary = HoloHex(143, 178, 204, 1.0f);
	const FLinearColor TextCyan = HoloHex(34, 211, 238, 1.0f);
	const FLinearColor TextTeal = HoloHex(45, 212, 191, 1.0f);
	const FLinearColor TextAmber = HoloHex(251, 191, 36, 1.0f);

	// Root Canvas: SelfHitTestInvisible so the central 3D viewport stays 100% clear
	UCanvasPanel* RootCanvas = Tree->ConstructWidget<UCanvasPanel>(UCanvasPanel::StaticClass(), TEXT("RootCanvas"));
	RootCanvas->SetVisibility(ESlateVisibility::SelfHitTestInvisible);

	// ====================================================================== //
	// 0. Full-viewport Semantic Segmentation Backdrop (lowest Z, Collapsed)
	// ====================================================================== //
	UImage* SegFullImg = Tree->ConstructWidget<UImage>(UImage::StaticClass(), TEXT("SegFullViewImage"));
	SegFullImg->SetVisibility(ESlateVisibility::Collapsed);
	SegFullImg->SetColorAndOpacity(FLinearColor::White);
	if (UCanvasPanelSlot* SegSlot = RootCanvas->AddChildToCanvas(SegFullImg))
	{
		SegSlot->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
		SegSlot->SetOffsets(FMargin(0.f));
	}

	// ====================================================================== //
	// 1. Top Bar (Clean T_RuntimeHeader 1920x86 matching T_HoloHeader canopy
	//    with zero baked button frames — 3+3 unified ±5° wing buttons on top)
	// ====================================================================== //
	UBorder* TopBar = MakeHoloPlatePanel(Tree, TEXT("TopBarBorder"), TEXT("T_RuntimeHeader"),
		FVector2D(1920.f, 86.f), FMargin(0.f),
		HoloHex(5, 14, 28, 0.90f), HoloHex(34, 211, 238, 0.65f));

	UOverlay* TopOverlay = Tree->ConstructWidget<UOverlay>(UOverlay::StaticClass(), TEXT("TopBarOverlay"));
	TopBar->SetContent(TopOverlay);

	const FButtonStyle GhostStyle = CyanGhostBtnStyle();
	auto AddWingBtn = [&](UHorizontalBox* Box, const FName& BtnName, const FName& LabelName,
		const FString& Label, const FButtonStyle& Style, const FLinearColor& Color, float RightPad,
		bool bBold = false, const TCHAR* Tooltip = nullptr)
	{
		UButton* Btn = MakeActionButton(Tree, BtnName, LabelName, Label, Style, Color,
			FMargin(16.f, 7.f), 14.5f, bBold);
		if (Tooltip != nullptr)
		{
			Btn->SetToolTipText(FText::FromString(Tooltip));
		}
		UHorizontalBoxSlot* S = Box->AddChildToHorizontalBox(Btn);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Center);
		S->SetPadding(FMargin(0.f, 0.f, RightPad, 0.f));
	};

	// Left Wing Controls (horizontal 0° pixel-aligned for crisp edges — unified racing-line toggle + camera)
	UHorizontalBox* LeftWing = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("TopLeftWing"));
	AddWingBtn(LeftWing, TEXT("BtnToggleRoute"), TEXT("ToggleRouteLabel"), TEXT("赛车线：开"), GhostStyle, TextCyan, 10.f, false,
		TEXT("切换地面全息赛车线显示/隐藏"));
	AddWingBtn(LeftWing, TEXT("BtnCycleCamera"), TEXT("CycleCameraLabel"), TEXT("视角：3RD"), GhostStyle, TextBody, 0.f, false,
		TEXT("轮切视角模式（或按数字键 1-6 直达）"));
	if (UOverlaySlot* OS = TopOverlay->AddChildToOverlay(LeftWing))
	{
		OS->SetHorizontalAlignment(HAlign_Left);
		OS->SetVerticalAlignment(VAlign_Top);
		OS->SetPadding(FMargin(24.f, 38.f, 0.f, 0.f));
	}

	// Center Command Arch (Hero Title + Live Status / Map·Algo / Clock)
	UVerticalBox* CenterArch = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("TopCenterArch"));
	{
		UVerticalBoxSlot* HS = CenterArch->AddChildToVerticalBox(
			MakeHudText(Tree, TEXT("TopHeroTitleText"), TEXT("CARLA 自动驾驶云端仿真测试中心"),
				18.5f, ERuntimeFontWeight::Bold, FLinearColor::White,
				ERuntimeFontRole::Display, 0.f, ERuntimeFontMat::Metallic, 36));
		HS->SetHorizontalAlignment(HAlign_Center);
		HS->SetPadding(FMargin(0.f, 0.f, 0.f, 3.f));
	}

	UHorizontalBox* CenterTrough = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("TopBarRow"));
	UBorder* StatePill = MakeGlassPanel(Tree, TEXT("RunStatePill"), FMargin(9.f, 1.5f), 3.f,
		HoloHex(8, 48, 46, 0.92f), HoloHex(45, 212, 191, 0.88f), 1.4f);
	UTextBlock* StateText = MakeHudText(Tree, TEXT("RunStateText"), TEXT("运行中 RUNNING"),
		11.5f, ERuntimeFontWeight::Bold, TextTeal, ERuntimeFontRole::Mono, 0.f, ERuntimeFontMat::None, 16);
	StatePill->SetContent(StateText);
	{
		UHorizontalBoxSlot* S = CenterTrough->AddChildToHorizontalBox(StatePill);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Center);
		S->SetPadding(FMargin(0.f, 0.f, 10.f, 0.f));
	}
	{
		UHorizontalBoxSlot* S = CenterTrough->AddChildToHorizontalBox(
			MakeHudText(Tree, TEXT("SessionMetaText"), TEXT("Town10HD_Opt · 等待遥测"),
				12.5f, ERuntimeFontWeight::Medium, TextBody,
				ERuntimeFontRole::Sans, 0.f, ERuntimeFontMat::None, 8));
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Center);
		S->SetPadding(FMargin(0.f, 0.f, 10.f, 0.f));
	}
	{
		UHorizontalBoxSlot* S = CenterTrough->AddChildToHorizontalBox(
			MakeHudText(Tree, TEXT("TopClockText"), TEXT("00:00.0"),
				13.f, ERuntimeFontWeight::Bold, FLinearColor::White,
				ERuntimeFontRole::Mono, 0.f, ERuntimeFontMat::Cyan, 16));
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Center);
	}
	if (UVerticalBoxSlot* RS = CenterArch->AddChildToVerticalBox(CenterTrough))
	{
		RS->SetHorizontalAlignment(HAlign_Center);
	}
	if (UOverlaySlot* OS = TopOverlay->AddChildToOverlay(CenterArch))
	{
		OS->SetHorizontalAlignment(HAlign_Center);
		OS->SetVerticalAlignment(VAlign_Top);
		OS->SetPadding(FMargin(0.f, 10.f, 0.f, 0.f));
	}

	// Right Wing Controls (horizontal 0° pixel-aligned 3-button control cluster: 暂停 | 当前配置 | 停止测试)
	UHorizontalBox* RightWing = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("TopRightWing"));
	AddWingBtn(RightWing, TEXT("BtnTogglePause"), TEXT("TogglePauseLabel"), TEXT("暂停 ||"), GhostStyle, TextCyan, 10.f, true,
		TEXT("暂停或恢复 CARLA 世界仿真  [Space]"));
	AddWingBtn(RightWing, TEXT("BtnReturnConfig"), TEXT("ReturnConfigLabel"), TEXT("当前配置"), GhostStyle, TextTitle, 10.f, false,
		TEXT("以只读模式查看当前运行配置  [Esc]"));
	AddWingBtn(RightWing, TEXT("BtnStopRun"), TEXT("StopRunLabel"), TEXT("停止测试 ■"), AmberStopBtnStyle(), TextAmber, 0.f, true,
		TEXT("弹出停止确认框：继续运行 / 停止返回配置 / 结束进入评估"));
	if (UOverlaySlot* OS = TopOverlay->AddChildToOverlay(RightWing))
	{
		OS->SetHorizontalAlignment(HAlign_Right);
		OS->SetVerticalAlignment(VAlign_Top);
		OS->SetPadding(FMargin(0.f, 38.f, 24.f, 0.f));
	}

	if (UCanvasPanelSlot* TopSlot = RootCanvas->AddChildToCanvas(TopBar))
	{
		TopSlot->SetAnchors(FAnchors(0.f, 0.f, 1.f, 0.f));
		TopSlot->SetOffsets(FMargin(0.f, 0.f, 0.f, 86.f));
		TopSlot->SetAutoSize(false);
	}

	// ====================================================================== //
	// 2. Left Collapsible Drawer (01/ 智驾监控舱) + Inner-Edge Collapse Handle
	// ====================================================================== //
	UHorizontalBox* LeftContainer = Tree->ConstructWidget<UHorizontalBox>(
		UHorizontalBox::StaticClass(), TEXT("LeftDrawerContainer"));
	LeftContainer->SetVisibility(ESlateVisibility::SelfHitTestInvisible);

	USizeBox* LeftPanelSize = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("LeftDrawerPanel"));
	LeftPanelSize->SetWidthOverride(404.f);
	LeftPanelSize->SetMaxDesiredWidth(404.f);
	LeftPanelSize->SetHeightOverride(860.f);

	UBorder* LeftCard = MakeHoloPlatePanel(Tree, TEXT("LeftDrawerCard"), TEXT("T_RuntimeCardLeft"),
		FVector2D(404.f, 860.f), FMargin(20.f, 18.f));
	LeftPanelSize->SetContent(LeftCard);

	UVerticalBox* LeftBody = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("LeftDrawerBody"));
	LeftCard->SetContent(LeftBody);

	// Header: 01 / 智驾监控舱 (TYPOGRAPHY_SPEC T2 + T3)
	if (UVerticalBoxSlot* HS = LeftBody->AddChildToVerticalBox(
		MakeSectionHeader(Tree, TEXT("Left01"), TEXT("01"), TEXT("智驾监控舱"))))
	{
		HS->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		HS->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
	}

	// 2-Tab Bar: AI 智驾助手 | 实时事件
	UHorizontalBox* TabRow = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("LeftTabRow"));
	auto BuildTab = [&](const FName& BtnName, const FName& LblName, const FName& LineName,
		const FString& Label, bool bActive) -> UVerticalBox*
	{
		UVerticalBox* TabCol = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		UButton* TabBtn = MakeActionButton(Tree, BtnName, LblName, Label, TabBtnStyle(bActive),
			bActive ? HoloHex(255, 255, 255, 1.0f) : HoloHex(194, 220, 240, 1.0f),
			FMargin(10.f, 7.f), 14.f, bActive ? ERuntimeFontWeight::Bold : ERuntimeFontWeight::Medium);
		if (UVerticalBoxSlot* BS = TabCol->AddChildToVerticalBox(TabBtn))
		{
			BS->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		}
		USizeBox* LineSz = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		LineSz->SetHeightOverride(2.5f);
		UBorder* Underline = Tree->ConstructWidget<UBorder>(UBorder::StaticClass(), LineName);
		Underline->SetBrush(TestPlatformUi::ColorBrush(
			bActive ? HoloHex(79, 232, 252, 1.0f) : HoloHex(34, 211, 238, 0.14f)));
		Underline->SetBrushColor(FLinearColor::White);
		LineSz->SetContent(Underline);
		TabCol->AddChildToVerticalBox(LineSz);
		return TabCol;
	};
	{
		UHorizontalBoxSlot* S = TabRow->AddChildToHorizontalBox(
			BuildTab(TEXT("BtnTabCopilot"), TEXT("TabCopilotLabel"), TEXT("TabCopilotUnderline"), TEXT("AI 智驾助手"), true));
		S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		S->SetPadding(FMargin(0.f, 0.f, 5.f, 0.f));
	}
	{
		UHorizontalBoxSlot* S = TabRow->AddChildToHorizontalBox(
			BuildTab(TEXT("BtnTabEvents"), TEXT("TabEventsLabel"), TEXT("TabEventsUnderline"), TEXT("实时事件 (0)"), false));
		S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		S->SetPadding(FMargin(5.f, 0.f, 0.f, 0.f));
	}
	if (UVerticalBoxSlot* TS = LeftBody->AddChildToVerticalBox(TabRow))
	{
		TS->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		TS->SetPadding(FMargin(0.f, 0.f, 0.f, 12.f));
	}

	// ---- Tab 0: AI Copilot Content ---- //
	UVerticalBox* CopilotContent = Tree->ConstructWidget<UVerticalBox>(
		UVerticalBox::StaticClass(), TEXT("CopilotTabContent"));

	UBorder* AdviceCard = MakeGlassPanel(Tree, TEXT("CopilotAdviceCard"), FMargin(13.f, 10.f), 4.f,
		HoloHex(6, 17, 31, 0.88f), HoloHex(34, 211, 238, 0.42f), 1.f);
	UVerticalBox* AdviceCol = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	AdviceCard->SetContent(AdviceCol);
	AdviceCol->AddChildToVerticalBox(MakeHudText(Tree, TEXT("CopilotAdviceTitle"),
		TEXT("策略建议 · LIVE STRATEGY"), 11.5f, ERuntimeFontWeight::Bold, TextCyan,
		ERuntimeFontRole::Mono, 0.f, ERuntimeFontMat::None, 24));
	if (UVerticalBoxSlot* AS = AdviceCol->AddChildToVerticalBox(MakeHudText(Tree, TEXT("CopilotAdviceText"),
		TEXT("主车正在等待遥测数据接入。启动后将自动监测速度、时钟同步与异常事件。"),
		13.8f, false, TextBody, ERuntimeFontRole::Sans, 338.f)))
	{
		AS->SetPadding(FMargin(0.f, 5.f, 0.f, 0.f));
	}
	if (UVerticalBoxSlot* CS = CopilotContent->AddChildToVerticalBox(AdviceCard))
	{
		CS->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		CS->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
	}

	// Quick prompt chips
	UWrapBox* QuickChips = Tree->ConstructWidget<UWrapBox>(UWrapBox::StaticClass(), TEXT("CopilotQuickChips"));
	QuickChips->SetInnerSlotPadding(FVector2D(7.f, 7.f));
	static const TCHAR* GQuickPrompts[3] = {
		TEXT("分析当前路况"),
		TEXT("评估安全余量"),
		TEXT("检查同步与帧率"),
	};
	for (int32 i = 0; i < 3; ++i)
	{
		URuntimeQuickChipButton* Chip = Tree->ConstructWidget<URuntimeQuickChipButton>(
			URuntimeQuickChipButton::StaticClass(), FName(*FString::Printf(TEXT("BtnQuickChip_%d"), i)));
		Chip->PromptText = GQuickPrompts[i];
		Chip->SetStyle(WeatherChipStyle(false));
		Chip->SetContent(MakeHudText(Tree, NAME_None, GQuickPrompts[i], 13.f,
			ERuntimeFontWeight::Medium, TextBody, ERuntimeFontRole::Sans));
		if (UButtonSlot* BS = Cast<UButtonSlot>(Chip->GetContentSlot()))
		{
			BS->SetPadding(FMargin(10.f, 5.f));
		}
		QuickChips->AddChildToWrapBox(Chip);
	}
	if (UVerticalBoxSlot* QS = CopilotContent->AddChildToVerticalBox(QuickChips))
	{
		QS->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		QS->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
	}

	// Chat transcript scrollbox
	UScrollBox* ChatScroll = Tree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass(), TEXT("CopilotChatScrollBox"));
	ApplyHoloScrollBarStyle(ChatScroll);
	UVerticalBox* ChatList = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("CopilotChatListBox"));
	ChatScroll->AddChild(ChatList);
	if (UVerticalBoxSlot* SS = CopilotContent->AddChildToVerticalBox(ChatScroll))
	{
		SS->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		SS->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
	}

	// Chat input row
	UHorizontalBox* InputRow = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass(), TEXT("CopilotInputRow"));
	UEditableTextBox* InputBox = Tree->ConstructWidget<UEditableTextBox>(
		UEditableTextBox::StaticClass(), TEXT("CopilotInputBox"));
	InputBox->SetHintText(FText::FromString(TEXT("输入指令或询问当前遥测...")));
	{
		FEditableTextBoxStyle BoxStyle = InputBox->GetWidgetStyle();
		BoxStyle.SetBackgroundImageNormal(RoundedBrush(HoloHex(4, 16, 30, 0.96f), HoloHex(34, 211, 238, 0.36f), 4.f, 1.f));
		BoxStyle.SetBackgroundImageHovered(RoundedBrush(HoloHex(6, 22, 40, 0.98f), HoloHex(34, 211, 238, 0.65f), 4.f, 1.f));
		BoxStyle.SetBackgroundImageFocused(RoundedBrush(HoloHex(6, 22, 40, 1.0f), HoloHex(103, 232, 249, 0.90f), 4.f, 1.2f));
		BoxStyle.SetForegroundColor(FSlateColor(TextTitle));
		BoxStyle.SetFont(HoloFont(ERuntimeFontRole::Sans, 13.5f, ERuntimeFontWeight::Regular));
		InputBox->SetWidgetStyle(BoxStyle);
	}
	{
		UHorizontalBoxSlot* S = InputRow->AddChildToHorizontalBox(InputBox);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		S->SetVerticalAlignment(VAlign_Center);
		S->SetPadding(FMargin(0.f, 0.f, 8.f, 0.f));
	}
	{
		UButton* SendBtn = MakeActionButton(Tree, TEXT("BtnCopilotSend"), TEXT("CopilotSendLabel"),
			TEXT("发送"), CyanPrimaryBtnStyle(), TextTitle, FMargin(14.f, 6.f), 14.f, true);
		UHorizontalBoxSlot* S = InputRow->AddChildToHorizontalBox(SendBtn);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Center);
	}
	if (UVerticalBoxSlot* IS = CopilotContent->AddChildToVerticalBox(InputRow))
	{
		IS->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
	}

	if (UVerticalBoxSlot* Tab0Slot = LeftBody->AddChildToVerticalBox(CopilotContent))
	{
		Tab0Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	}

	// ---- Tab 1: Live Events Content (Collapsed by default) ---- //
	UVerticalBox* EventsContent = Tree->ConstructWidget<UVerticalBox>(
		UVerticalBox::StaticClass(), TEXT("EventsTabContent"));
	EventsContent->SetVisibility(ESlateVisibility::Collapsed);

	UHorizontalBox* EventFilterRow = Tree->ConstructWidget<UHorizontalBox>(
		UHorizontalBox::StaticClass(), TEXT("EventFilterRow"));
	auto AddFilterBtn = [&](const FName& BtnName, const FString& Label, bool bActive)
	{
		UButton* Btn = MakeActionButton(Tree, BtnName, NAME_None, Label, WeatherChipStyle(bActive),
			bActive ? TextTitle : TextSecondary, FMargin(11.f, 5.f), 13.f, bActive);
		UHorizontalBoxSlot* S = EventFilterRow->AddChildToHorizontalBox(Btn);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetPadding(FMargin(0.f, 0.f, 6.f, 0.f));
	};
	AddFilterBtn(TEXT("BtnEventFilterAll"), TEXT("全部"), true);
	AddFilterBtn(TEXT("BtnEventFilterWarn"), TEXT("告警"), false);
	AddFilterBtn(TEXT("BtnEventFilterSys"), TEXT("系统"), false);
	{
		USpacer* Sp = Tree->ConstructWidget<USpacer>(USpacer::StaticClass());
		UHorizontalBoxSlot* S = EventFilterRow->AddChildToHorizontalBox(Sp);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	}
	{
		UHorizontalBoxSlot* S = EventFilterRow->AddChildToHorizontalBox(
			MakeHudText(Tree, TEXT("EventCountText"), TEXT("0 条"), 13.f, true, TextCyan, ERuntimeFontRole::Mono));
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Center);
	}
	if (UVerticalBoxSlot* EFS = EventsContent->AddChildToVerticalBox(EventFilterRow))
	{
		EFS->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		EFS->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
	}

	UTextBlock* EmptyText = MakeHudText(Tree, TEXT("EventEmptyText"),
		TEXT("暂无异常事件，主车平稳行驶中"), 13.5f, false, TextSecondary, ERuntimeFontRole::Sans, 340.f);
	if (UVerticalBoxSlot* ES = EventsContent->AddChildToVerticalBox(EmptyText))
	{
		ES->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		ES->SetPadding(FMargin(2.f, 6.f, 0.f, 4.f));
	}

	UScrollBox* EventScroll = Tree->ConstructWidget<UScrollBox>(UScrollBox::StaticClass(), TEXT("EventScrollBox"));
	ApplyHoloScrollBarStyle(EventScroll);
	UVerticalBox* EventList = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("EventListBox"));
	EventScroll->AddChild(EventList);
	if (UVerticalBoxSlot* ELS = EventsContent->AddChildToVerticalBox(EventScroll))
	{
		ELS->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	}

	if (UVerticalBoxSlot* Tab1Slot = LeftBody->AddChildToVerticalBox(EventsContent))
	{
		Tab1Slot->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	}

	// Add Left Panel + Inner-Edge Collapse Handle to LeftContainer
	{
		UHorizontalBoxSlot* S = LeftContainer->AddChildToHorizontalBox(LeftPanelSize);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Top);
	}
	{
		USizeBox* HandleSz = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("LeftHandleSize"));
		HandleSz->SetWidthOverride(24.f);
		HandleSz->SetHeightOverride(84.f);
		UButton* HandleBtn = MakeActionButton(Tree, TEXT("BtnToggleLeftDrawer"), TEXT("ToggleLeftDrawerLabel"),
			TEXT("◀"), DrawerHandleBtnStyle(), TextCyan, FMargin(2.f, 4.f), 11.5f, true);
		HandleSz->SetContent(HandleBtn);
		UHorizontalBoxSlot* S = LeftContainer->AddChildToHorizontalBox(HandleSz);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Center);
		S->SetPadding(FMargin(5.f, 0.f, 0.f, 0.f));
	}

	if (UCanvasPanelSlot* LeftSlot = RootCanvas->AddChildToCanvas(LeftContainer))
	{
		LeftSlot->SetAnchors(FAnchors(0.f, 0.f, 0.f, 0.f));
		LeftSlot->SetPosition(FVector2D(16.f, 96.f));
		LeftSlot->SetAutoSize(true);
	}

	// ====================================================================== //
	// 3. Right Collapsible Drawer (Modular 3-Card Stack) + Inner-Edge Handle
	//    Card 02: 核心驾驶仪表 | Card 03: OnSite 遥测 | Card 04: 环境与气象
	// ====================================================================== //
	UHorizontalBox* RightContainer = Tree->ConstructWidget<UHorizontalBox>(
		UHorizontalBox::StaticClass(), TEXT("RightDrawerContainer"));
	RightContainer->SetVisibility(ESlateVisibility::SelfHitTestInvisible);

	// Inner-edge collapse handle on left side of right drawer
	{
		USizeBox* HandleSz = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("RightHandleSize"));
		HandleSz->SetWidthOverride(24.f);
		HandleSz->SetHeightOverride(84.f);
		UButton* HandleBtn = MakeActionButton(Tree, TEXT("BtnToggleRightDrawer"), TEXT("ToggleRightDrawerLabel"),
			TEXT("▶"), DrawerHandleBtnStyle(), TextCyan, FMargin(2.f, 4.f), 11.5f, true);
		HandleSz->SetContent(HandleBtn);
		UHorizontalBoxSlot* S = RightContainer->AddChildToHorizontalBox(HandleSz);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Center);
		S->SetPadding(FMargin(0.f, 0.f, 5.f, 0.f));
	}

	USizeBox* RightStackSize = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("RightDrawerPanel"));
	RightStackSize->SetWidthOverride(404.f);
	RightStackSize->SetMaxDesiredWidth(404.f);
	UVerticalBox* RightStack = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("RightCardsStack"));
	RightStackSize->SetContent(RightStack);

	// ---- Card 02: 核心驾驶仪表 ---- //
	UBorder* Card02 = MakeHoloPlatePanel(Tree, TEXT("Card02Driving"), TEXT("T_RuntimeCard02"),
		FVector2D(404.f, 268.f), FMargin(20.f, 16.f));
	UVerticalBox* C02Body = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	Card02->SetContent(C02Body);

	if (UVerticalBoxSlot* S = C02Body->AddChildToVerticalBox(
		MakeSectionHeader(Tree, TEXT("Right02"), TEXT("02"), TEXT("核心驾驶仪表"))))
	{
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
	}

	// Speed + Gear Row (T2/Cyan metallic large speed readout + Display Metallic gear)
	UHorizontalBox* SpeedHeaderRow = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	{
		UHorizontalBoxSlot* S = SpeedHeaderRow->AddChildToHorizontalBox(
			MakeHudText(Tree, TEXT("SpeedValueText"), TEXT("0.0"), 42.f,
				ERuntimeFontWeight::Bold, FLinearColor::White,
				ERuntimeFontRole::Mono, 0.f, ERuntimeFontMat::Cyan, 18));
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Bottom);
	}
	{
		UHorizontalBoxSlot* S = SpeedHeaderRow->AddChildToHorizontalBox(
			MakeHudText(Tree, TEXT("SpeedUnitText"), TEXT(" km/h"), 14.5f,
				ERuntimeFontWeight::Regular, TextSecondary, ERuntimeFontRole::Mono));
		S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
		S->SetVerticalAlignment(VAlign_Bottom);
		S->SetPadding(FMargin(4.f, 0.f, 0.f, 7.f));
	}
	{
		UBorder* GearBadge = MakeGlassPanel(Tree, TEXT("GearBadge"), FMargin(14.f, 5.f), 4.f,
			HoloHex(6, 17, 31, 0.90f), HoloHex(34, 211, 238, 0.65f), 1.3f);
		GearBadge->SetContent(MakeHudText(Tree, TEXT("GearValueText"), TEXT("P"), 22.f,
			ERuntimeFontWeight::Bold, FLinearColor::White,
			ERuntimeFontRole::Display, 0.f, ERuntimeFontMat::Metallic, 24));
		UHorizontalBoxSlot* S = SpeedHeaderRow->AddChildToHorizontalBox(GearBadge);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Center);
	}
	if (UVerticalBoxSlot* S = C02Body->AddChildToVerticalBox(SpeedHeaderRow))
	{
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 7.f));
	}

	// Speed Bar
	{
		USizeBox* BarSz = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		BarSz->SetHeightOverride(7.f);
		BarSz->SetContent(MakeHudBar(Tree, TEXT("SpeedProgressBar"), TextCyan));
		if (UVerticalBoxSlot* S = C02Body->AddChildToVerticalBox(BarSz))
		{
			S->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
		}
	}

	// Throttle (Cyan) & Brake (Amber) Bars
	auto AddPedalRow = [&](const FString& Label, const FName& ValName, const FName& BarName, const FLinearColor& Fill)
	{
		UHorizontalBox* Row = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		{
			USizeBox* LblSz = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			LblSz->SetWidthOverride(56.f);
			LblSz->SetContent(MakeHudText(Tree, NAME_None, Label, 13.5f, ERuntimeFontWeight::Medium, TextSecondary));
			UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(LblSz);
			S->SetVerticalAlignment(VAlign_Center);
		}
		{
			USizeBox* BarSz = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			BarSz->SetHeightOverride(7.f);
			BarSz->SetContent(MakeHudBar(Tree, BarName, Fill));
			UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(BarSz);
			S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			S->SetVerticalAlignment(VAlign_Center);
			S->SetPadding(FMargin(6.f, 0.f, 8.f, 0.f));
		}
		{
			USizeBox* ValSz = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			ValSz->SetWidthOverride(54.f);
			ValSz->SetContent(MakeHudText(Tree, ValName, TEXT("0%"), 13.5f, ERuntimeFontWeight::Regular,
				Fill, ERuntimeFontRole::Mono, 0.f, ERuntimeFontMat::None, 12));
			UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(ValSz);
			S->SetVerticalAlignment(VAlign_Center);
		}
		if (UVerticalBoxSlot* VS = C02Body->AddChildToVerticalBox(Row))
		{
			VS->SetPadding(FMargin(0.f, 0.f, 0.f, 7.f));
		}
	};
	AddPedalRow(TEXT("油门"), TEXT("ThrottleValueText"), TEXT("ThrottleProgressBar"), TextCyan);
	AddPedalRow(TEXT("刹车"), TEXT("BrakeValueText"), TEXT("BrakeProgressBar"), HoloHex(245, 158, 11, 1.0f));

	// Sim Duration + Progress Bar
	{
		UVerticalBoxSlot* S = C02Body->AddChildToVerticalBox(
			MakeHudText(Tree, TEXT("SimTimeText"), TEXT("仿真时长 00:00.0"), 13.f, false, TextSecondary, ERuntimeFontRole::Mono));
		S->SetPadding(FMargin(0.f, 3.f, 0.f, 5.f));
	}
	{
		USizeBox* TimeBarSz = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		TimeBarSz->SetHeightOverride(6.f);
		TimeBarSz->SetContent(MakeHudBar(Tree, TEXT("TimeProgressBar"), TextTeal));
		C02Body->AddChildToVerticalBox(TimeBarSz);
	}

	if (UVerticalBoxSlot* S = RightStack->AddChildToVerticalBox(Card02))
	{
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 12.f));
	}

	// ---- Card 03: OnSite 遥测 ---- //
	UBorder* Card03 = MakeHoloPlatePanel(Tree, TEXT("Card03Telemetry"), TEXT("T_RuntimeCard03"),
		FVector2D(404.f, 346.f), FMargin(20.f, 16.f));
	UVerticalBox* C03Body = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	Card03->SetContent(C03Body);

	if (UVerticalBoxSlot* S = C03Body->AddChildToVerticalBox(
		MakeSectionHeader(Tree, TEXT("Right03"), TEXT("03"), TEXT("OnSite 遥测"))))
	{
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
	}

	auto AddMetricRow = [&](UBorder* LeftTile, UBorder* RightTile, float BottomPad)
	{
		UHorizontalBox* Row = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		{
			UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(LeftTile);
			S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			S->SetPadding(FMargin(0.f, 0.f, 4.f, 0.f));
		}
		{
			UHorizontalBoxSlot* S = Row->AddChildToHorizontalBox(RightTile);
			S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			S->SetPadding(FMargin(4.f, 0.f, 0.f, 0.f));
		}
		if (UVerticalBoxSlot* VS = C03Body->AddChildToVerticalBox(Row))
		{
			VS->SetPadding(FMargin(0.f, 0.f, 0.f, BottomPad));
		}
	};

	AddMetricRow(
		MakeMetricTile(Tree, TEXT("TileTick"), TEXT("帧步 / SIM HZ"), TEXT("TelemetryTickText"), TEXT("0 · — Hz"), TextCyan),
		MakeMetricTile(Tree, TEXT("TileSync"), TEXT("时钟同步"), TEXT("TelemetrySyncText"), TEXT("等待同步"), TextBody),
		8.f);
	AddMetricRow(
		MakeMetricTile(Tree, TEXT("TileTraffic"), TEXT("交通流"), TEXT("TelemetryTrafficText"), TEXT("车 0 · 人 0"), TextBody),
		MakeMetricTile(Tree, TEXT("TileRoute"), TEXT("规划路线"), TEXT("TelemetryRouteText"), TEXT("— m"), TextBody),
		8.f);
	AddMetricRow(
		MakeMetricTile(Tree, TEXT("TileSteer"), TEXT("转向角 STEER"), TEXT("TelemetrySteerText"), TEXT("0.0°"), TextTeal),
		MakeMetricTile(Tree, TEXT("TileEvents"), TEXT("事件计数"), TEXT("TelemetryEventsMetricText"), TEXT("0 条"), TextTitle),
		0.f);

	if (UVerticalBoxSlot* S = RightStack->AddChildToVerticalBox(Card03))
	{
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 12.f));
	}

	// ---- Card 04: 环境与气象 ---- //
	UBorder* Card04 = MakeHoloPlatePanel(Tree, TEXT("Card04Weather"), TEXT("T_RuntimeCard04"),
		FVector2D(404.f, 220.f), FMargin(20.f, 16.f));
	UVerticalBox* C04Body = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	Card04->SetContent(C04Body);

	if (UVerticalBoxSlot* S = C04Body->AddChildToVerticalBox(
		MakeSectionHeader(Tree, TEXT("Right04"), TEXT("04"), TEXT("环境与气象"))))
	{
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
	}

	UWrapBox* WeatherWrap = Tree->ConstructWidget<UWrapBox>(UWrapBox::StaticClass(), TEXT("WeatherChipsBox"));
	WeatherWrap->SetInnerSlotPadding(FVector2D(6.f, 7.f));
	WeatherWrap->SetExplicitWrapSize(false);
	C04Body->AddChildToVerticalBox(WeatherWrap);

	RightStack->AddChildToVerticalBox(Card04);

	{
		UHorizontalBoxSlot* S = RightContainer->AddChildToHorizontalBox(RightStackSize);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
		S->SetVerticalAlignment(VAlign_Top);
	}

	if (UCanvasPanelSlot* RightSlot = RootCanvas->AddChildToCanvas(RightContainer))
	{
		RightSlot->SetAnchors(FAnchors(1.f, 0.f, 1.f, 0.f));
		RightSlot->SetAlignment(FVector2D(1.f, 0.f));
		RightSlot->SetPosition(FVector2D(-16.f, 96.f));
		RightSlot->SetAutoSize(true);
	}

	// ====================================================================== //
	// 4. Bottom-Center 6-View Thumbnail Card Bar (larger cards & readable font)
	// ====================================================================== //
	UBorder* BottomDock = MakeHoloPlatePanel(Tree, TEXT("BottomGaugePanel"), TEXT("T_RuntimeBottomDock"),
		FVector2D(1112.f, 112.f), FMargin(16.f, 10.f),
		HoloHex(5, 14, 28, 0.88f), HoloHex(34, 211, 238, 0.55f));
	UHorizontalBox* CardsRow = Tree->ConstructWidget<UHorizontalBox>(
		UHorizontalBox::StaticClass(), TEXT("ViewCardsRow"));
	BottomDock->SetContent(CardsRow);

	if (UCanvasPanelSlot* BottomSlot = RootCanvas->AddChildToCanvas(BottomDock))
	{
		BottomSlot->SetAnchors(FAnchors(0.5f, 1.f, 0.5f, 1.f));
		BottomSlot->SetAlignment(FVector2D(0.5f, 1.f));
		BottomSlot->SetPosition(FVector2D(0.f, -16.f));
		BottomSlot->SetAutoSize(true);
	}

	// ====================================================================== //
	// 4b. Centered 2x2 Quad Surround Grid (Mode 3: 4CH)
	// ====================================================================== //
	UVerticalBox* QuadGrid = Tree->ConstructWidget<UVerticalBox>(
		UVerticalBox::StaticClass(), TEXT("PipStripContainer"));
	QuadGrid->SetVisibility(ESlateVisibility::Collapsed);
	auto BuildQuadTile = [&](UHorizontalBox* Row, const FName& ImgName, const FString& Caption, float RightPad)
	{
		UBorder* Card = MakeGlassPanel(Tree, NAME_None, FMargin(6.f, 5.f), 4.f,
			HoloHex(5, 14, 28, 0.94f), HoloHex(34, 211, 238, 0.78f), 1.6f);
		Card->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		UVerticalBox* Col = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		Card->SetContent(Col);
		if (UVerticalBoxSlot* CS = Col->AddChildToVerticalBox(
			MakeHudText(Tree, NAME_None, Caption, 11.5f, ERuntimeFontWeight::Bold, TextCyan,
				ERuntimeFontRole::Mono, 0.f, ERuntimeFontMat::None, 18)))
		{
			CS->SetPadding(FMargin(4.f, 0.f, 0.f, 4.f));
		}
		USizeBox* ImgSize = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		ImgSize->SetWidthOverride(460.f);
		ImgSize->SetHeightOverride(258.f);
		UImage* Img = Tree->ConstructWidget<UImage>(UImage::StaticClass(), ImgName);
		Img->SetVisibility(ESlateVisibility::SelfHitTestInvisible);
		Img->SetColorAndOpacity(FLinearColor::White);
		ImgSize->SetContent(Img);
		Col->AddChildToVerticalBox(ImgSize);
		if (UHorizontalBoxSlot* HS = Row->AddChildToHorizontalBox(Card))
		{
			HS->SetPadding(FMargin(0.f, 0.f, RightPad, 0.f));
		}
	};
	UHorizontalBox* QuadRowTop = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	BuildQuadTile(QuadRowTop, TEXT("PipImageFront"), TEXT("CAM-1 · 前向广角"), 12.f);
	BuildQuadTile(QuadRowTop, TEXT("PipImageRear"), TEXT("CAM-2 · 正后倒车"), 0.f);
	if (UVerticalBoxSlot* RS = QuadGrid->AddChildToVerticalBox(QuadRowTop))
	{
		RS->SetPadding(FMargin(0.f, 0.f, 0.f, 12.f));
	}
	UHorizontalBox* QuadRowBot = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	BuildQuadTile(QuadRowBot, TEXT("PipImageLeft"), TEXT("CAM-3 · 左翼侧视"), 12.f);
	BuildQuadTile(QuadRowBot, TEXT("PipImageRight"), TEXT("CAM-4 · 右翼侧视"), 0.f);
	QuadGrid->AddChildToVerticalBox(QuadRowBot);
	if (UCanvasPanelSlot* PipSlot = RootCanvas->AddChildToCanvas(QuadGrid))
	{
		PipSlot->SetAnchors(FAnchors(0.5f, 0.5f, 0.5f, 0.5f));
		PipSlot->SetAlignment(FVector2D(0.5f, 0.5f));
		PipSlot->SetPosition(FVector2D(0.f, -12.f));
		PipSlot->SetAutoSize(true);
	}

	// ====================================================================== //
	// 4c. BEV Heading Orientation Switcher (Mode 2: 上/右/下/左)
	// ====================================================================== //
	UBorder* BevBar = MakeGlassPanel(Tree, TEXT("BevOrientBar"), FMargin(14.f, 6.f), 4.f,
		HoloHex(5, 14, 28, 0.92f), HoloHex(34, 211, 238, 0.72f), 1.4f);
	BevBar->SetVisibility(ESlateVisibility::Collapsed);
	UHorizontalBox* BevRow = Tree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
	BevBar->SetContent(BevRow);
	{
		UHorizontalBoxSlot* S = BevRow->AddChildToHorizontalBox(
			MakeHudText(Tree, NAME_None, TEXT("BEV 车头朝向"), 13.5f, ERuntimeFontWeight::Bold, TextCyan,
				ERuntimeFontRole::Mono, 0.f, ERuntimeFontMat::None, 12));
		S->SetVerticalAlignment(VAlign_Center);
		S->SetPadding(FMargin(0.f, 0.f, 12.f, 0.f));
	}
	auto AddBevBtn = [&](const FName& BtnName, const FName& LblName, const FString& Label, bool bActive, float RightPad)
	{
		UButton* Btn = MakeActionButton(Tree, BtnName, LblName, Label,
			WeatherChipStyle(bActive), bActive ? TextTitle : TextBody,
			FMargin(13.f, 6.f), 13.5f, bActive ? ERuntimeFontWeight::Bold : ERuntimeFontWeight::Medium);
		if (UHorizontalBoxSlot* S = BevRow->AddChildToHorizontalBox(Btn))
		{
			S->SetVerticalAlignment(VAlign_Center);
			S->SetPadding(FMargin(0.f, 0.f, RightPad, 0.f));
		}
	};
	AddBevBtn(TEXT("BtnBevUp"), TEXT("BevUpLabel"), TEXT("朝上 ↑"), true, 8.f);
	AddBevBtn(TEXT("BtnBevRight"), TEXT("BevRightLabel"), TEXT("朝右 →"), false, 8.f);
	AddBevBtn(TEXT("BtnBevDown"), TEXT("BevDownLabel"), TEXT("朝下 ↓"), false, 8.f);
	AddBevBtn(TEXT("BtnBevLeft"), TEXT("BevLeftLabel"), TEXT("朝左 ←"), false, 0.f);
	if (UCanvasPanelSlot* BevSlot = RootCanvas->AddChildToCanvas(BevBar))
	{
		BevSlot->SetAnchors(FAnchors(0.5f, 1.f, 0.5f, 1.f));
		BevSlot->SetAlignment(FVector2D(0.5f, 1.f));
		BevSlot->SetPosition(FVector2D(0.f, -134.f));
		BevSlot->SetAutoSize(true);
	}

	// ====================================================================== //
	// 4d. Sensor Mode Banner (LiDAR stats / SEG legend, Modes 4 & 5)
	// ====================================================================== //
	UBorder* SensorBanner = MakeGlassPanel(Tree, TEXT("SensorModeBanner"), FMargin(16.f, 7.f), 4.f,
		HoloHex(5, 14, 28, 0.90f), HoloHex(34, 211, 238, 0.72f), 1.4f);
	SensorBanner->SetVisibility(ESlateVisibility::Collapsed);
	SensorBanner->SetContent(MakeHudText(Tree, TEXT("SensorModeBannerText"),
		TEXT(""), 13.f, ERuntimeFontWeight::Medium, TextTitle, ERuntimeFontRole::Mono, 0.f, ERuntimeFontMat::None, 10));
	if (UCanvasPanelSlot* BannerSlot = RootCanvas->AddChildToCanvas(SensorBanner))
	{
		BannerSlot->SetAnchors(FAnchors(0.5f, 1.f, 0.5f, 1.f));
		BannerSlot->SetAlignment(FVector2D(0.5f, 1.f));
		BannerSlot->SetPosition(FVector2D(0.f, -134.f));
		BannerSlot->SetAutoSize(true);
	}

	// ====================================================================== //
	// 5. Minimal Test-Finished Modal (Collapsed by default)
	// ====================================================================== //
	UOverlay* ModalOverlay = Tree->ConstructWidget<UOverlay>(UOverlay::StaticClass(), TEXT("FinishedModalOverlay"));
	ModalOverlay->SetVisibility(ESlateVisibility::Collapsed);

	UBorder* ModalBackdrop = Tree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("FinishedModalBackdrop"));
	ModalBackdrop->SetBrush(TestPlatformUi::ColorBrush(HoloHex(3, 9, 20, 0.78f)));
	ModalBackdrop->SetBrushColor(FLinearColor::White);
	if (UOverlaySlot* BgSlot = ModalOverlay->AddChildToOverlay(ModalBackdrop))
	{
		BgSlot->SetHorizontalAlignment(HAlign_Fill);
		BgSlot->SetVerticalAlignment(VAlign_Fill);
	}

	USizeBox* ModalSize = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("FinishedModalSize"));
	ModalSize->SetWidthOverride(560.f);
	UBorder* ModalCard = MakeGlassPanel(Tree, TEXT("FinishedModalCard"), FMargin(28.f, 24.f), 6.f,
		HoloHex(6, 17, 31, 0.94f), HoloHex(34, 211, 238, 0.80f), 1.3f);
	ModalSize->SetContent(ModalCard);

	UVerticalBox* ModalBody = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("FinishedModalBody"));
	ModalCard->SetContent(ModalBody);

	{
		UVerticalBoxSlot* S = ModalBody->AddChildToVerticalBox(
			MakeHudText(Tree, TEXT("FinishedTitleText"), TEXT("测试已结束"), 22.f,
				ERuntimeFontWeight::Bold, FLinearColor::White,
				ERuntimeFontRole::Display, 0.f, ERuntimeFontMat::Metallic, 36));
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 12.f));
	}
	{
		UVerticalBoxSlot* S = ModalBody->AddChildToVerticalBox(
			MakeHudText(Tree, TEXT("FinishedSummaryText"), TEXT("本次仿真已停止，数据已归档。"),
				15.f, false, TextTitle, ERuntimeFontRole::Sans, 500.f));
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
	}
	{
		UVerticalBoxSlot* S = ModalBody->AddChildToVerticalBox(
			MakeHudText(Tree, TEXT("FinishedHintText"), TEXT("运行结束后的详细指标分析将在评估界面展示。"),
				13.5f, false, TextSecondary, ERuntimeFontRole::Sans, 500.f));
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 22.f));
	}

	UHorizontalBox* ModalActions = Tree->ConstructWidget<UHorizontalBox>(
		UHorizontalBox::StaticClass(), TEXT("FinishedModalActions"));
	{
		USpacer* ModalSpacer = Tree->ConstructWidget<USpacer>(USpacer::StaticClass(), TEXT("FinishedModalSpacer"));
		UHorizontalBoxSlot* S = ModalActions->AddChildToHorizontalBox(ModalSpacer);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	}
	{
		UButton* DismissBtn = MakeActionButton(Tree, TEXT("BtnFinishedDismiss"), TEXT("FinishedDismissLabel"),
			TEXT("关闭"), GhostStyle, TextBody, FMargin(18.f, 8.f), 14.f, false);
		UHorizontalBoxSlot* S = ModalActions->AddChildToHorizontalBox(DismissBtn);
		S->SetPadding(FMargin(0.f, 0.f, 10.f, 0.f));
	}
	{
		UButton* ReturnBtn = MakeActionButton(Tree, TEXT("BtnFinishedReturnConfig"), TEXT("FinishedReturnConfigLabel"),
			TEXT("返回配置界面"), CyanPrimaryBtnStyle(), TextTitle, FMargin(20.f, 8.f), 14.f, true);
		ModalActions->AddChildToHorizontalBox(ReturnBtn);
	}
	ModalBody->AddChildToVerticalBox(ModalActions);

	if (UOverlaySlot* CardSlot = ModalOverlay->AddChildToOverlay(ModalSize))
	{
		CardSlot->SetHorizontalAlignment(HAlign_Center);
		CardSlot->SetVerticalAlignment(VAlign_Center);
	}

	if (UCanvasPanelSlot* ModalSlot = RootCanvas->AddChildToCanvas(ModalOverlay))
	{
		ModalSlot->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
		ModalSlot->SetOffsets(FMargin(0.f));
	}

	// ====================================================================== //
	// 6. Stop Confirmation Modal (asks before terminating the live session)
	// ====================================================================== //
	UOverlay* StopOverlay = Tree->ConstructWidget<UOverlay>(UOverlay::StaticClass(), TEXT("StopConfirmOverlay"));
	StopOverlay->SetVisibility(ESlateVisibility::Collapsed);

	UBorder* StopBackdrop = Tree->ConstructWidget<UBorder>(UBorder::StaticClass(), TEXT("StopConfirmBackdrop"));
	StopBackdrop->SetBrush(TestPlatformUi::ColorBrush(HoloHex(3, 9, 20, 0.72f)));
	StopBackdrop->SetBrushColor(FLinearColor::White);
	if (UOverlaySlot* BgSlot = StopOverlay->AddChildToOverlay(StopBackdrop))
	{
		BgSlot->SetHorizontalAlignment(HAlign_Fill);
		BgSlot->SetVerticalAlignment(VAlign_Fill);
	}

	USizeBox* StopSize = Tree->ConstructWidget<USizeBox>(USizeBox::StaticClass(), TEXT("StopConfirmSize"));
	StopSize->SetWidthOverride(600.f);
	UBorder* StopCard = MakeGlassPanel(Tree, TEXT("StopConfirmCard"), FMargin(26.f, 22.f), 6.f,
		HoloHex(6, 17, 31, 0.96f), HoloHex(245, 158, 11, 0.80f), 1.3f);
	StopSize->SetContent(StopCard);

	UVerticalBox* StopBody = Tree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass(), TEXT("StopConfirmBody"));
	StopCard->SetContent(StopBody);

	{
		UVerticalBoxSlot* S = StopBody->AddChildToVerticalBox(
			MakeHudText(Tree, TEXT("StopConfirmTitle"), TEXT("结束或中断本次测试？"), 22.f,
				ERuntimeFontWeight::Bold, FLinearColor::White,
				ERuntimeFontRole::Display, 0.f, ERuntimeFontMat::Metallic, 36));
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 10.f));
	}
	{
		UVerticalBoxSlot* S = StopBody->AddChildToVerticalBox(
			MakeHudText(Tree, TEXT("StopConfirmDesc"),
				TEXT("请选择后续操作：「停止并返回配置」将中止仿真并直接回到参数配置界面；「结束运行并评估」将归档本次遥测与事件数据并进入评估界面。"),
				14.f, ERuntimeFontWeight::Regular, TextBody, ERuntimeFontRole::Sans, 540.f));
		S->SetPadding(FMargin(0.f, 0.f, 0.f, 20.f));
	}

	UHorizontalBox* StopActions = Tree->ConstructWidget<UHorizontalBox>(
		UHorizontalBox::StaticClass(), TEXT("StopConfirmActions"));
	{
		USpacer* Sp = Tree->ConstructWidget<USpacer>(USpacer::StaticClass());
		UHorizontalBoxSlot* S = StopActions->AddChildToHorizontalBox(Sp);
		S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
	}
	{
		UButton* CancelBtn = MakeActionButton(Tree, TEXT("BtnStopConfirmCancel"), TEXT("StopConfirmCancelLabel"),
			TEXT("继续运行"), GhostStyle, TextBody, FMargin(16.f, 7.f), 13.5f, ERuntimeFontWeight::Medium);
		UHorizontalBoxSlot* S = StopActions->AddChildToHorizontalBox(CancelBtn);
		S->SetPadding(FMargin(0.f, 0.f, 10.f, 0.f));
	}
	{
		UButton* ReturnConfigBtn = MakeActionButton(Tree, TEXT("BtnStopConfirmReturnConfig"), TEXT("StopConfirmReturnConfigLabel"),
			TEXT("停止并返回配置"), CyanPrimaryBtnStyle(), TextTitle, FMargin(16.f, 7.f), 13.5f, ERuntimeFontWeight::Medium);
		UHorizontalBoxSlot* S = StopActions->AddChildToHorizontalBox(ReturnConfigBtn);
		S->SetPadding(FMargin(0.f, 0.f, 10.f, 0.f));
	}
	{
		UButton* YesBtn = MakeActionButton(Tree, TEXT("BtnStopConfirmYes"), TEXT("StopConfirmYesLabel"),
			TEXT("结束运行并评估"), AmberStopBtnStyle(), TextAmber, FMargin(16.f, 7.f), 13.5f, ERuntimeFontWeight::Bold);
		StopActions->AddChildToHorizontalBox(YesBtn);
	}
	StopBody->AddChildToVerticalBox(StopActions);

	if (UOverlaySlot* CardSlot = StopOverlay->AddChildToOverlay(StopSize))
	{
		CardSlot->SetHorizontalAlignment(HAlign_Center);
		CardSlot->SetVerticalAlignment(VAlign_Center);
	}
	if (UCanvasPanelSlot* StopSlot = RootCanvas->AddChildToCanvas(StopOverlay))
	{
		StopSlot->SetAnchors(FAnchors(0.f, 0.f, 1.f, 1.f));
		StopSlot->SetOffsets(FMargin(0.f));
	}

	Tree->RootWidget = RootCanvas;
}

// -------------------------------------------------------------------------- //
// URuntimeHudWidget Lifecycle & Binding
// -------------------------------------------------------------------------- //

TSharedRef<SWidget> URuntimeHudWidget::RebuildWidget()
{
	if (WidgetTree != nullptr)
	{
		const bool bStaleRuntimeTree = !IsDesignTime()
			&& WidgetTree->RootWidget != nullptr
			&& WidgetTree->FindWidget(TEXT("ViewCardsRow")) == nullptr;
		if (WidgetTree->RootWidget == nullptr || bStaleRuntimeTree)
		{
			if (WidgetTree->RootWidget != nullptr)
			{
				WidgetTree->RemoveWidget(WidgetTree->RootWidget);
				WidgetTree->RootWidget = nullptr;
			}
			PopulateDefaultWidgetTree(WidgetTree);
			BindNamedWidgetsFromTree();
		}
	}
	return Super::RebuildWidget();
}

void URuntimeHudWidget::NativeConstruct()
{
	Super::NativeConstruct();
	BindNamedWidgetsFromTree();
	BindButtonDelegates();
	RefreshDrawerVisibility();
	RefreshLeftTabState();
	RefreshEventFilterButtons();
	RebuildWeatherChips();
	RebuildEventRows();
	RebuildViewCards();

	if (CopilotChatListBox != nullptr && CopilotChatListBox->GetChildrenCount() == 0)
	{
		AppendCopilotMessage(TEXT("AI 智驾助手"),
			TEXT("已就绪。可点击上方快捷指令或直接提问，实时诊断当前车速、同步与事件状态。"), false);
	}

	if (FinishedModalOverlay != nullptr)
	{
		FinishedModalOverlay->SetVisibility(bFinishedModalVisible ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	}
	if (StopConfirmOverlay != nullptr)
	{
		StopConfirmOverlay->SetVisibility(bStopConfirmVisible ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	}
}

void URuntimeHudWidget::BindNamedWidgetsFromTree()
{
	if (WidgetTree == nullptr)
	{
		return;
	}
	auto BindIfNull = [this](auto& Member, const TCHAR* Name)
	{
		if (Member == nullptr)
		{
			using WidgetType = typename TRemovePointer<decltype(Member.Get())>::Type;
			Member = Cast<WidgetType>(WidgetTree->FindWidget(FName(Name)));
		}
	};

	// Top bar
	BindIfNull(TopBarBorder, TEXT("TopBarBorder"));
	BindIfNull(RunStatePill, TEXT("RunStatePill"));
	BindIfNull(RunStateText, TEXT("RunStateText"));
	BindIfNull(SessionMetaText, TEXT("SessionMetaText"));
	BindIfNull(TopClockText, TEXT("TopClockText"));
	BindIfNull(BtnToggleLeftDrawer, TEXT("BtnToggleLeftDrawer"));
	BindIfNull(ToggleLeftDrawerLabel, TEXT("ToggleLeftDrawerLabel"));
	BindIfNull(BtnToggleRightDrawer, TEXT("BtnToggleRightDrawer"));
	BindIfNull(ToggleRightDrawerLabel, TEXT("ToggleRightDrawerLabel"));
	BindIfNull(BtnToggleRoute, TEXT("BtnToggleRoute"));
	BindIfNull(ToggleRouteLabel, TEXT("ToggleRouteLabel"));
	BindIfNull(BtnCycleRenderer, TEXT("BtnCycleRenderer"));
	BindIfNull(CycleRendererLabel, TEXT("CycleRendererLabel"));
	BindIfNull(BtnCycleCamera, TEXT("BtnCycleCamera"));
	BindIfNull(CycleCameraLabel, TEXT("CycleCameraLabel"));
	BindIfNull(BtnTogglePause, TEXT("BtnTogglePause"));
	BindIfNull(TogglePauseLabel, TEXT("TogglePauseLabel"));
	BindIfNull(BtnReturnConfig, TEXT("BtnReturnConfig"));
	BindIfNull(BtnStopRun, TEXT("BtnStopRun"));

	// Left drawer
	BindIfNull(LeftDrawerContainer, TEXT("LeftDrawerContainer"));
	BindIfNull(LeftDrawerPanel, TEXT("LeftDrawerPanel"));
	BindIfNull(BtnTabCopilot, TEXT("BtnTabCopilot"));
	BindIfNull(TabCopilotLabel, TEXT("TabCopilotLabel"));
	BindIfNull(TabCopilotUnderline, TEXT("TabCopilotUnderline"));
	BindIfNull(BtnTabEvents, TEXT("BtnTabEvents"));
	BindIfNull(TabEventsLabel, TEXT("TabEventsLabel"));
	BindIfNull(TabEventsUnderline, TEXT("TabEventsUnderline"));
	BindIfNull(CopilotTabContent, TEXT("CopilotTabContent"));
	BindIfNull(CopilotAdviceText, TEXT("CopilotAdviceText"));
	BindIfNull(CopilotChatScrollBox, TEXT("CopilotChatScrollBox"));
	BindIfNull(CopilotChatListBox, TEXT("CopilotChatListBox"));
	BindIfNull(CopilotInputBox, TEXT("CopilotInputBox"));
	BindIfNull(BtnCopilotSend, TEXT("BtnCopilotSend"));
	BindIfNull(EventsTabContent, TEXT("EventsTabContent"));
	BindIfNull(BtnEventFilterAll, TEXT("BtnEventFilterAll"));
	BindIfNull(BtnEventFilterWarn, TEXT("BtnEventFilterWarn"));
	BindIfNull(BtnEventFilterSys, TEXT("BtnEventFilterSys"));
	BindIfNull(EventCountText, TEXT("EventCountText"));
	BindIfNull(EventScrollBox, TEXT("EventScrollBox"));
	BindIfNull(EventListBox, TEXT("EventListBox"));
	BindIfNull(EventEmptyText, TEXT("EventEmptyText"));

	// Right drawer
	BindIfNull(RightDrawerContainer, TEXT("RightDrawerContainer"));
	BindIfNull(RightDrawerPanel, TEXT("RightDrawerPanel"));
	BindIfNull(SpeedValueText, TEXT("SpeedValueText"));
	BindIfNull(GearValueText, TEXT("GearValueText"));
	BindIfNull(SpeedProgressBar, TEXT("SpeedProgressBar"));
	BindIfNull(SimTimeText, TEXT("SimTimeText"));
	BindIfNull(TimeProgressBar, TEXT("TimeProgressBar"));
	BindIfNull(ThrottleValueText, TEXT("ThrottleValueText"));
	BindIfNull(ThrottleProgressBar, TEXT("ThrottleProgressBar"));
	BindIfNull(BrakeValueText, TEXT("BrakeValueText"));
	BindIfNull(BrakeProgressBar, TEXT("BrakeProgressBar"));
	BindIfNull(TelemetryTickText, TEXT("TelemetryTickText"));
	BindIfNull(TelemetrySyncText, TEXT("TelemetrySyncText"));
	BindIfNull(TelemetryTrafficText, TEXT("TelemetryTrafficText"));
	BindIfNull(TelemetryRouteText, TEXT("TelemetryRouteText"));
	BindIfNull(TelemetrySteerText, TEXT("TelemetrySteerText"));
	BindIfNull(TelemetryEventsMetricText, TEXT("TelemetryEventsMetricText"));
	BindIfNull(WeatherChipsBox, TEXT("WeatherChipsBox"));

	// Bottom 7-view dock
	BindIfNull(BottomGaugePanel, TEXT("BottomGaugePanel"));
	BindIfNull(ViewCardsRow, TEXT("ViewCardsRow"));
	BindIfNull(BottomStatusText, TEXT("BottomStatusText"));

	// Multi-view sensor feeds
	BindIfNull(SegFullViewImage, TEXT("SegFullViewImage"));
	BindIfNull(PipStripContainer, TEXT("PipStripContainer"));
	BindIfNull(PipImageFront, TEXT("PipImageFront"));
	BindIfNull(PipImageRear, TEXT("PipImageRear"));
	BindIfNull(PipImageLeft, TEXT("PipImageLeft"));
	BindIfNull(PipImageRight, TEXT("PipImageRight"));
	BindIfNull(BevOrientBar, TEXT("BevOrientBar"));
	BindIfNull(BtnBevUp, TEXT("BtnBevUp"));
	BindIfNull(BtnBevRight, TEXT("BtnBevRight"));
	BindIfNull(BtnBevDown, TEXT("BtnBevDown"));
	BindIfNull(BtnBevLeft, TEXT("BtnBevLeft"));
	BindIfNull(SensorModeBanner, TEXT("SensorModeBanner"));
	BindIfNull(SensorModeBannerText, TEXT("SensorModeBannerText"));

	// Finished & Stop confirmation modals
	BindIfNull(FinishedModalOverlay, TEXT("FinishedModalOverlay"));
	BindIfNull(FinishedTitleText, TEXT("FinishedTitleText"));
	BindIfNull(FinishedSummaryText, TEXT("FinishedSummaryText"));
	BindIfNull(BtnFinishedReturnConfig, TEXT("BtnFinishedReturnConfig"));
	BindIfNull(BtnFinishedDismiss, TEXT("BtnFinishedDismiss"));
	BindIfNull(StopConfirmOverlay, TEXT("StopConfirmOverlay"));
	BindIfNull(BtnStopConfirmCancel, TEXT("BtnStopConfirmCancel"));
	BindIfNull(BtnStopConfirmReturnConfig, TEXT("BtnStopConfirmReturnConfig"));
	BindIfNull(BtnStopConfirmYes, TEXT("BtnStopConfirmYes"));
}

void URuntimeHudWidget::BindButtonDelegates()
{
	if (bDelegatesBound)
	{
		return;
	}
	bDelegatesBound = true;

#define WIRE_HUD_BTN(Btn, Handler) \
	if ((Btn) != nullptr) \
	{ \
		(Btn)->OnClicked.RemoveDynamic(this, Handler); \
		(Btn)->OnClicked.AddDynamic(this, Handler); \
	}

	WIRE_HUD_BTN(BtnToggleLeftDrawer, &URuntimeHudWidget::HandleToggleLeftDrawer);
	WIRE_HUD_BTN(BtnToggleRightDrawer, &URuntimeHudWidget::HandleToggleRightDrawer);
	WIRE_HUD_BTN(BtnTabCopilot, &URuntimeHudWidget::HandleSelectTabCopilot);
	WIRE_HUD_BTN(BtnTabEvents, &URuntimeHudWidget::HandleSelectTabEvents);
	WIRE_HUD_BTN(BtnEventFilterAll, &URuntimeHudWidget::HandleEventFilterAll);
	WIRE_HUD_BTN(BtnEventFilterWarn, &URuntimeHudWidget::HandleEventFilterWarn);
	WIRE_HUD_BTN(BtnEventFilterSys, &URuntimeHudWidget::HandleEventFilterSys);
	WIRE_HUD_BTN(BtnCopilotSend, &URuntimeHudWidget::HandleCopilotSend);
	WIRE_HUD_BTN(BtnToggleRoute, &URuntimeHudWidget::HandleToggleRoute);
	WIRE_HUD_BTN(BtnCycleRenderer, &URuntimeHudWidget::HandleCycleRenderer);
	WIRE_HUD_BTN(BtnCycleCamera, &URuntimeHudWidget::HandleCycleCamera);
	WIRE_HUD_BTN(BtnBevUp, &URuntimeHudWidget::HandleBevUp);
	WIRE_HUD_BTN(BtnBevRight, &URuntimeHudWidget::HandleBevRight);
	WIRE_HUD_BTN(BtnBevDown, &URuntimeHudWidget::HandleBevDown);
	WIRE_HUD_BTN(BtnBevLeft, &URuntimeHudWidget::HandleBevLeft);
	WIRE_HUD_BTN(BtnTogglePause, &URuntimeHudWidget::HandleTogglePause);
	WIRE_HUD_BTN(BtnReturnConfig, &URuntimeHudWidget::HandleReturnConfig);
	WIRE_HUD_BTN(BtnStopRun, &URuntimeHudWidget::HandleStopRun);
	WIRE_HUD_BTN(BtnStopConfirmCancel, &URuntimeHudWidget::HandleStopConfirmCancel);
	WIRE_HUD_BTN(BtnStopConfirmReturnConfig, &URuntimeHudWidget::HandleStopConfirmReturnConfig);
	WIRE_HUD_BTN(BtnStopConfirmYes, &URuntimeHudWidget::HandleStopConfirmYes);
	WIRE_HUD_BTN(BtnFinishedReturnConfig, &URuntimeHudWidget::HandleFinishedReturnConfig);
	WIRE_HUD_BTN(BtnFinishedDismiss, &URuntimeHudWidget::HandleFinishedDismiss);

#undef WIRE_HUD_BTN

	if (CopilotInputBox != nullptr)
	{
		CopilotInputBox->OnTextCommitted.RemoveDynamic(this, &URuntimeHudWidget::HandleCopilotTextCommitted);
		CopilotInputBox->OnTextCommitted.AddDynamic(this, &URuntimeHudWidget::HandleCopilotTextCommitted);
	}

	// Bind quick prompt chips inside CopilotQuickChips
	if (WidgetTree != nullptr)
	{
		for (int32 i = 0; i < 3; ++i)
		{
			if (URuntimeQuickChipButton* Chip = Cast<URuntimeQuickChipButton>(
				WidgetTree->FindWidget(FName(*FString::Printf(TEXT("BtnQuickChip_%d"), i)))))
			{
				Chip->OnRuntimeQuickPromptClicked.BindUObject(this, &URuntimeHudWidget::HandleQuickPromptClicked);
			}
		}
	}
}

// -------------------------------------------------------------------------- //
// Data Updates
// -------------------------------------------------------------------------- //

void URuntimeHudWidget::UpdateLiveState(const FRuntimeHudSnapshot& Snapshot)
{
	LastSnapshot = Snapshot;
	const FSessionStatus& S = Snapshot.Status;

	// ---- Top Bar ---- //
	if (RunStateText != nullptr)
	{
		if (Snapshot.bStopping || S.State == TEXT("stopping"))
		{
			RunStateText->SetText(FText::FromString(TEXT("正在停止…")));
			RunStateText->SetColorAndOpacity(FSlateColor(HoloHex(251, 191, 36, 1.0f)));
		}
		else if (S.bArrived)
		{
			RunStateText->SetText(FText::FromString(TEXT("已到达终点")));
			RunStateText->SetColorAndOpacity(FSlateColor(HoloHex(45, 212, 191, 1.0f)));
		}
		else if (S.State == TEXT("paused"))
		{
			RunStateText->SetText(FText::FromString(TEXT("已暂停 PAUSED")));
			RunStateText->SetColorAndOpacity(FSlateColor(HoloHex(251, 191, 36, 1.0f)));
		}
		else if (S.State == TEXT("running"))
		{
			RunStateText->SetText(FText::FromString(TEXT("运行中 RUNNING")));
			RunStateText->SetColorAndOpacity(FSlateColor(HoloHex(45, 212, 191, 1.0f)));
		}
		else
		{
			RunStateText->SetText(FText::FromString(S.State.IsEmpty() ? TEXT("就绪 READY") : S.State));
			RunStateText->SetColorAndOpacity(FSlateColor(HoloHex(143, 178, 204, 1.0f)));
		}
	}

	if (SessionMetaText != nullptr)
	{
		const FString MapLabel = S.MapId.IsEmpty() ? TEXT("未加载地图") : S.MapId;
		const FString AlgoLabel = Snapshot.AlgoName.IsEmpty() ? TEXT("内置智驾") : Snapshot.AlgoName;
		SessionMetaText->SetText(FText::FromString(FString::Printf(TEXT("%s · %s"), *MapLabel, *AlgoLabel)));
	}

	if (TopClockText != nullptr)
	{
		TopClockText->SetText(FText::FromString(FormatClock(S.SimTime)));
	}

	if (ToggleRouteLabel != nullptr)
	{
		ToggleRouteLabel->SetText(FText::FromString(Snapshot.bShowRoute ? TEXT("赛车线：开") : TEXT("赛车线：关")));
		ToggleRouteLabel->SetColorAndOpacity(FSlateColor(
			Snapshot.bShowRoute ? HoloHex(34, 211, 238, 1.0f) : HoloHex(143, 178, 204, 1.0f)));
	}
	if (CycleRendererLabel != nullptr)
	{
		CycleRendererLabel->SetText(FText::FromString(RendererDisplayLabel(Snapshot.RendererId)));
	}
	if (CycleCameraLabel != nullptr)
	{
		CycleCameraLabel->SetText(FText::FromString(CameraModeLabel(Snapshot.CameraMode)));
	}
	if (BtnTogglePause != nullptr)
	{
		const bool bPaused = (S.State == TEXT("paused"));
		BtnTogglePause->SetIsEnabled(!Snapshot.bStopping && (S.State == TEXT("running") || bPaused));
		const int8 PauseVisualState = bPaused ? 1 : 0;
		if (PauseVisualState != LastPauseBtnVisualState)
		{
			LastPauseBtnVisualState = PauseVisualState;
			BtnTogglePause->SetStyle(bPaused ? AmberStopBtnStyle() : CyanGhostBtnStyle());
			if (TogglePauseLabel != nullptr)
			{
				TogglePauseLabel->SetText(FText::FromString(bPaused ? TEXT("继续 ▶") : TEXT("暂停 ||")));
				TogglePauseLabel->SetColorAndOpacity(FSlateColor(
					bPaused ? HoloHex(251, 191, 36, 1.0f) : HoloHex(34, 211, 238, 1.0f)));
			}
		}
	}
	if (BtnStopRun != nullptr)
	{
		BtnStopRun->SetIsEnabled(!Snapshot.bStopping);
	}

	// Sync 6-view dock selection when camera mode changed externally
	if (Snapshot.CameraMode != ActiveCameraMode)
	{
		ActiveCameraMode = FMath::Clamp(Snapshot.CameraMode, 0, 5);
		RebuildViewCards();
		RefreshCameraOverlayVisibility();
	}

	// ---- Card 02: Core Driving Gauge ---- //
	if (SpeedValueText != nullptr)
	{
		SpeedValueText->SetText(FText::FromString(FString::Printf(TEXT("%.1f"), FMath::Max(0.f, S.SpeedKmh))));
	}
	if (GearValueText != nullptr)
	{
		FString GearStr = TEXT("P");
		if (S.Gear < 0) GearStr = TEXT("R");
		else if (S.Gear > 0) GearStr = FString::Printf(TEXT("D%d"), S.Gear);
		else if (S.SpeedKmh > 0.5f) GearStr = TEXT("D");
		GearValueText->SetText(FText::FromString(GearStr));
	}
	if (SpeedProgressBar != nullptr)
	{
		SpeedProgressBar->SetPercent(FMath::Clamp(S.SpeedKmh / 130.f, 0.f, 1.f));
	}
	const float ThrottlePct = FMath::Clamp(S.Throttle, 0.f, 1.f);
	const float BrakePct = FMath::Clamp(S.Brake, 0.f, 1.f);
	if (ThrottleProgressBar != nullptr)
	{
		ThrottleProgressBar->SetPercent(ThrottlePct);
	}
	if (ThrottleValueText != nullptr)
	{
		ThrottleValueText->SetText(FText::FromString(FString::Printf(TEXT("%d%%"), FMath::RoundToInt(ThrottlePct * 100.f))));
	}
	if (BrakeProgressBar != nullptr)
	{
		BrakeProgressBar->SetPercent(BrakePct);
	}
	if (BrakeValueText != nullptr)
	{
		BrakeValueText->SetText(FText::FromString(FString::Printf(TEXT("%d%%"), FMath::RoundToInt(BrakePct * 100.f))));
	}
	if (SimTimeText != nullptr)
	{
		if (S.MaxDurationS > 1.f)
		{
			SimTimeText->SetText(FText::FromString(FString::Printf(
				TEXT("仿真时长 %s / %s"), *FormatClock(S.SimTime), *FormatClock(S.MaxDurationS))));
		}
		else
		{
			SimTimeText->SetText(FText::FromString(FString::Printf(
				TEXT("仿真时长 %s"), *FormatClock(S.SimTime))));
		}
	}
	if (TimeProgressBar != nullptr)
	{
		const float Ratio = (S.MaxDurationS > 1.f) ? FMath::Clamp(S.SimTime / S.MaxDurationS, 0.f, 1.f) : 0.f;
		TimeProgressBar->SetPercent(Ratio);
	}

	// ---- Card 03: OnSite Telemetry ---- //
	if (TelemetryTickText != nullptr)
	{
		FString HzStr;
		if (S.TickRate == ETestPlatformTickRate::Measuring)
		{
			HzStr = TEXT("测量中");
		}
		else if (S.TickHz > 0.01f)
		{
			HzStr = (S.TargetTickHz > 0.01f && FMath::Abs(S.TickHz - S.TargetTickHz) >= 1.5f)
				? FString::Printf(TEXT("%.1f/%.0f Hz"), S.TickHz, S.TargetTickHz)
				: FString::Printf(TEXT("%.1f Hz"), S.TickHz);
		}
		else if (S.FixedDelta > 0.0001f)
		{
			HzStr = FString::Printf(TEXT("%.0f Hz"), 1.f / S.FixedDelta);
		}
		else
		{
			HzStr = TEXT("—");
		}
		TelemetryTickText->SetText(FText::FromString(FString::Printf(TEXT("%d · %s"), S.Tick, *HzStr)));
	}

	if (TelemetrySyncText != nullptr)
	{
		if (S.bSyncLost)
		{
			TelemetrySyncText->SetText(FText::FromString(TEXT("同步丢失")));
			TelemetrySyncText->SetColorAndOpacity(FSlateColor(HoloHex(248, 113, 113, 1.0f)));
		}
		else if (S.bSyncMode)
		{
			TelemetrySyncText->SetText(FText::FromString(FString::Printf(TEXT("同步 %.0fms"), S.FixedDelta * 1000.f)));
			TelemetrySyncText->SetColorAndOpacity(FSlateColor(HoloHex(45, 212, 191, 1.0f)));
		}
		else
		{
			TelemetrySyncText->SetText(FText::FromString(TEXT("异步模式")));
			TelemetrySyncText->SetColorAndOpacity(FSlateColor(HoloHex(251, 191, 36, 1.0f)));
		}
	}

	if (TelemetryTrafficText != nullptr)
	{
		TelemetryTrafficText->SetText(FText::FromString(FString::Printf(TEXT("车 %d · 人 %d"), S.TrafficCount, S.WalkerCount)));
	}

	if (TelemetryRouteText != nullptr)
	{
		TelemetryRouteText->SetText(FText::FromString(
			S.PlanLengthM > 0.5f ? FString::Printf(TEXT("%.0f m"), S.PlanLengthM) : TEXT("— m")));
	}

	if (TelemetrySteerText != nullptr)
	{
		TelemetrySteerText->SetText(FText::FromString(FString::Printf(TEXT("%+.1f°"), S.Steer * 35.f)));
	}

	if (TelemetryEventsMetricText != nullptr)
	{
		TelemetryEventsMetricText->SetText(FText::FromString(FString::Printf(TEXT("%d 条"), S.Events)));
		TelemetryEventsMetricText->SetColorAndOpacity(FSlateColor(
			S.Events > 0 ? HoloHex(251, 191, 36, 1.0f) : HoloHex(238, 248, 255, 1.0f)));
	}

	// ---- Card 01: Live Copilot Strategy Summary ---- //
	if (CopilotAdviceText != nullptr)
	{
		FString Advice;
		if (S.bSyncLost)
		{
			Advice = TEXT("检测到仿真时钟同步丢失，建议检查 CARLA RPC 负载或降低交通流密度。");
		}
		else if (S.Events > 0)
		{
			Advice = FString::Printf(TEXT("当前已记录 %d 条运行事件，主车速度 %.1f km/h，建议切换「实时事件」排查告警。"),
				S.Events, FMath::Max(0.f, S.SpeedKmh));
		}
		else if (S.SpeedKmh < 0.8f && S.State == TEXT("running"))
		{
			Advice = TEXT("主车当前处于静止/等灯状态，油门刹车控制正常，暂无异常告警。");
		}
		else
		{
			Advice = FString::Printf(TEXT("主车平稳巡航 %.1f km/h，交通流 %d 车 / %d 行人，系统同步稳定。"),
				FMath::Max(0.f, S.SpeedKmh), S.TrafficCount, S.WalkerCount);
		}
		CopilotAdviceText->SetText(FText::FromString(Advice));
	}

	// Sync active weather highlight if changed externally
	if (!Snapshot.ActiveWeatherId.IsEmpty() && Snapshot.ActiveWeatherId != CachedActiveWeatherId)
	{
		CachedActiveWeatherId = Snapshot.ActiveWeatherId;
		RebuildWeatherChips();
	}
}

void URuntimeHudWidget::SetWeatherCatalog(const TArray<FWeatherInfo>& InPresets, const FString& ActiveWeatherId)
{
	bool bSame = (InPresets.Num() == CachedWeatherPresets.Num()) && (ActiveWeatherId == CachedActiveWeatherId);
	if (bSame)
	{
		for (int32 i = 0; i < InPresets.Num(); ++i)
		{
			if (InPresets[i].Id != CachedWeatherPresets[i].Id)
			{
				bSame = false;
				break;
			}
		}
	}
	if (bSame)
	{
		return;
	}
	CachedWeatherPresets = InPresets;
	CachedActiveWeatherId = ActiveWeatherId;
	RebuildWeatherChips();
}

void URuntimeHudWidget::UpdateEvents(const TArray<FSessionEventItem>& InEvents)
{
	CachedEvents = InEvents;
	RebuildEventRows();
}

void URuntimeHudWidget::SetRuntimeSensorFeeds(UTexture* CamFront, UTexture* CamRear, UTexture* CamLeft,
	UTexture* CamRight, UTexture* SegTex, int32 LidarPoints, int32 LidarTotalPoints)
{
	auto BindTex = [](UImage* Img, UTexture* Tex)
	{
		if (Img != nullptr && Tex != nullptr && Img->GetBrush().GetResourceObject() != Tex)
		{
			Img->SetBrushResourceObject(Tex);
		}
	};

	const bool bBev = (ActiveCameraMode == 2);
	const bool bQuad = (ActiveCameraMode == 3);
	const bool bLidar = (ActiveCameraMode == 4);
	const bool bSeg = (ActiveCameraMode == 5);

	if (BevOrientBar != nullptr)
	{
		BevOrientBar->SetVisibility(bBev ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	}
	if (PipStripContainer != nullptr)
	{
		PipStripContainer->SetVisibility(bQuad ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	}
	if (bQuad)
	{
		BindTex(PipImageFront, CamFront);
		BindTex(PipImageRear, CamRear);
		BindTex(PipImageLeft, CamLeft);
		BindTex(PipImageRight, CamRight);
	}

	if (SegFullViewImage != nullptr)
	{
		const bool bShowSeg = bSeg && (SegTex != nullptr);
		SegFullViewImage->SetVisibility(bShowSeg ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
		if (bShowSeg)
		{
			BindTex(SegFullViewImage, SegTex);
		}
	}

	if (SensorModeBanner != nullptr)
	{
		SensorModeBanner->SetVisibility((bLidar || bSeg) ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
		if (SensorModeBannerText != nullptr)
		{
			if (bLidar)
			{
				SensorModeBannerText->SetText(FText::FromString(FString::Printf(
					TEXT("CARLA LiDAR 32-CH · 50m · 实时点云：%d / %d pts  |  蓝=地面  青=障碍/车辆  琥珀=高反射/建筑"),
					LidarPoints, LidarTotalPoints)));
			}
			else if (bSeg)
			{
				SensorModeBannerText->SetText(FText::FromString(
					TEXT("SEG 语义分割 · CityScapes  |  紫=道路  粉=人行道  蓝=车辆  红=行人  绿=植被  灰=建筑  天蓝=天空")));
			}
		}
	}
}

void URuntimeHudWidget::AppendCopilotMessage(const FString& RoleLabel, const FString& Message, bool bIsUser)
{
	if (CopilotChatListBox == nullptr || WidgetTree == nullptr)
	{
		return;
	}

	UBorder* Bubble = MakeGlassPanel(WidgetTree, NAME_None, FMargin(12.f, 8.f), 4.f,
		bIsUser ? HoloHex(12, 46, 70, 0.88f) : HoloHex(6, 17, 31, 0.88f),
		bIsUser ? HoloHex(34, 211, 238, 0.55f) : HoloHex(45, 212, 191, 0.28f), 0.9f);

	UVerticalBox* Col = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
	Bubble->SetContent(Col);

	Col->AddChildToVerticalBox(MakeHudText(WidgetTree, NAME_None, RoleLabel, 12.5f, true,
		bIsUser ? HoloHex(103, 232, 249, 1.0f) : HoloHex(45, 212, 191, 1.0f), ERuntimeFontRole::Mono));
	if (UVerticalBoxSlot* MS = Col->AddChildToVerticalBox(MakeHudText(WidgetTree, NAME_None, Message,
		13.5f, false, HoloHex(207, 227, 242, 1.0f), ERuntimeFontRole::Sans, 332.f)))
	{
		MS->SetPadding(FMargin(0.f, 3.f, 0.f, 0.f));
	}

	if (UVerticalBoxSlot* BS = CopilotChatListBox->AddChildToVerticalBox(Bubble))
	{
		BS->SetPadding(FMargin(0.f, 0.f, 0.f, 8.f));
	}

	if (CopilotChatScrollBox != nullptr)
	{
		CopilotChatScrollBox->ScrollToEnd();
	}
}

void URuntimeHudWidget::ShowFinishedModal(const FSessionStatus& FinalStatus)
{
	bFinishedModalVisible = true;
	if (TopBarBorder != nullptr) { TopBarBorder->SetVisibility(ESlateVisibility::Collapsed); }
	if (LeftDrawerContainer != nullptr) { LeftDrawerContainer->SetVisibility(ESlateVisibility::Collapsed); }
	else if (LeftDrawerPanel != nullptr) { LeftDrawerPanel->SetVisibility(ESlateVisibility::Collapsed); }
	if (RightDrawerContainer != nullptr) { RightDrawerContainer->SetVisibility(ESlateVisibility::Collapsed); }
	else if (RightDrawerPanel != nullptr) { RightDrawerPanel->SetVisibility(ESlateVisibility::Collapsed); }
	if (BottomGaugePanel != nullptr) { BottomGaugePanel->SetVisibility(ESlateVisibility::Collapsed); }

	if (FinishedTitleText != nullptr)
	{
		const bool bIsError = (FinalStatus.State == TEXT("error"));
		FinishedTitleText->SetText(FText::FromString(bIsError ? TEXT("测试异常结束") : TEXT("测试已结束")));
		FinishedTitleText->SetColorAndOpacity(FSlateColor(
			bIsError ? HoloHex(248, 113, 113, 1.0f) : HoloHex(45, 212, 191, 1.0f)));
	}
	if (FinishedSummaryText != nullptr)
	{
		FString Reason = FinalStatus.StopReason;
		if (Reason.IsEmpty())
		{
			if (!FinalStatus.Error.IsEmpty()) Reason = FinalStatus.Error;
			else if (FinalStatus.bArrived) Reason = TEXT("主车已到达规划终点");
			else Reason = TEXT("手动停止或达到时长上限");
		}
		FString Summary = FString::Printf(
			TEXT("地图：%s\n结束原因：%s\n仿真时长：%s  ·  记录事件：%d 条"),
			FinalStatus.MapId.IsEmpty() ? TEXT("—") : *FinalStatus.MapId,
			*Reason,
			*FormatClock(FinalStatus.SimTime),
			FinalStatus.Events);
		if (!FinalStatus.OutputDir.IsEmpty())
		{
			Summary += FString::Printf(TEXT("\n输出目录：%s"), *FinalStatus.OutputDir);
		}
		FinishedSummaryText->SetText(FText::FromString(Summary));
	}
	if (FinishedModalOverlay != nullptr)
	{
		FinishedModalOverlay->SetVisibility(ESlateVisibility::Visible);
	}
}

void URuntimeHudWidget::HideFinishedModal()
{
	bFinishedModalVisible = false;
	if (FinishedModalOverlay != nullptr)
	{
		FinishedModalOverlay->SetVisibility(ESlateVisibility::Collapsed);
	}
	if (TopBarBorder != nullptr) { TopBarBorder->SetVisibility(ESlateVisibility::SelfHitTestInvisible); }
	if (LeftDrawerContainer != nullptr) { LeftDrawerContainer->SetVisibility(ESlateVisibility::SelfHitTestInvisible); }
	if (RightDrawerContainer != nullptr) { RightDrawerContainer->SetVisibility(ESlateVisibility::SelfHitTestInvisible); }
	if (BottomGaugePanel != nullptr) { BottomGaugePanel->SetVisibility(ESlateVisibility::SelfHitTestInvisible); }
	RefreshDrawerVisibility();
}

// -------------------------------------------------------------------------- //
// Dynamic Child Builders & State Sync
// -------------------------------------------------------------------------- //

void URuntimeHudWidget::RefreshDrawerVisibility()
{
	if (LeftDrawerPanel != nullptr)
	{
		LeftDrawerPanel->SetVisibility(bLeftDrawerOpen ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	}
	if (ToggleLeftDrawerLabel != nullptr)
	{
		ToggleLeftDrawerLabel->SetText(FText::FromString(bLeftDrawerOpen ? TEXT("◀") : TEXT("▶")));
	}
	if (RightDrawerPanel != nullptr)
	{
		RightDrawerPanel->SetVisibility(bRightDrawerOpen ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	}
	if (ToggleRightDrawerLabel != nullptr)
	{
		ToggleRightDrawerLabel->SetText(FText::FromString(bRightDrawerOpen ? TEXT("▶") : TEXT("◀")));
	}
}

void URuntimeHudWidget::RefreshLeftTabState()
{
	const bool bCopilot = (ActiveLeftTab == 0);
	if (CopilotTabContent != nullptr)
	{
		CopilotTabContent->SetVisibility(bCopilot ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	}
	if (EventsTabContent != nullptr)
	{
		EventsTabContent->SetVisibility(bCopilot ? ESlateVisibility::Collapsed : ESlateVisibility::SelfHitTestInvisible);
	}
	if (BtnTabCopilot != nullptr) { BtnTabCopilot->SetStyle(TabBtnStyle(bCopilot)); }
	if (BtnTabEvents != nullptr) { BtnTabEvents->SetStyle(TabBtnStyle(!bCopilot)); }
	if (TabCopilotLabel != nullptr)
	{
		TabCopilotLabel->SetFont(HoloFont(ERuntimeFontRole::Sans, 14.f,
			bCopilot ? ERuntimeFontWeight::Bold : ERuntimeFontWeight::Medium));
		TabCopilotLabel->SetColorAndOpacity(FSlateColor(
			bCopilot ? HoloHex(255, 255, 255, 1.0f) : HoloHex(194, 220, 240, 1.0f)));
	}
	if (TabEventsLabel != nullptr)
	{
		TabEventsLabel->SetFont(HoloFont(ERuntimeFontRole::Sans, 14.f,
			!bCopilot ? ERuntimeFontWeight::Bold : ERuntimeFontWeight::Medium));
		TabEventsLabel->SetColorAndOpacity(FSlateColor(
			!bCopilot ? HoloHex(255, 255, 255, 1.0f) : HoloHex(194, 220, 240, 1.0f)));
	}
	if (TabCopilotUnderline != nullptr)
	{
		TabCopilotUnderline->SetBrush(TestPlatformUi::ColorBrush(
			bCopilot ? HoloHex(79, 232, 252, 1.0f) : HoloHex(34, 211, 238, 0.14f)));
	}
	if (TabEventsUnderline != nullptr)
	{
		TabEventsUnderline->SetBrush(TestPlatformUi::ColorBrush(
			!bCopilot ? HoloHex(79, 232, 252, 1.0f) : HoloHex(34, 211, 238, 0.14f)));
	}
}

void URuntimeHudWidget::RefreshEventFilterButtons()
{
	auto ApplyChip = [](UButton* Btn, bool bActive)
	{
		if (Btn == nullptr)
		{
			return;
		}
		Btn->SetStyle(WeatherChipStyle(bActive));
		if (UTextBlock* Label = Cast<UTextBlock>(Btn->GetContent()))
		{
			Label->SetColorAndOpacity(FSlateColor(
				bActive ? HoloHex(238, 248, 255, 1.0f) : HoloHex(143, 178, 204, 1.0f)));
			Label->SetFont(HoloFont(ERuntimeFontRole::Sans, 13.f,
				bActive ? ERuntimeFontWeight::Bold : ERuntimeFontWeight::Regular));
		}
	};
	ApplyChip(BtnEventFilterAll, ActiveEventFilter == 0);
	ApplyChip(BtnEventFilterWarn, ActiveEventFilter == 1);
	ApplyChip(BtnEventFilterSys, ActiveEventFilter == 2);
}

void URuntimeHudWidget::RebuildWeatherChips()
{
	if (WeatherChipsBox == nullptr || WidgetTree == nullptr)
	{
		return;
	}
	WeatherChipsBox->ClearChildren();

	for (const FWeatherInfo& Info : CachedWeatherPresets)
	{
		const bool bSelected = (Info.Id == CachedActiveWeatherId);
		URuntimeWeatherChipButton* Chip = WidgetTree->ConstructWidget<URuntimeWeatherChipButton>(
			URuntimeWeatherChipButton::StaticClass());
		Chip->WeatherId = Info.Id;
		Chip->SetStyle(WeatherChipStyle(bSelected));
		Chip->OnRuntimeWeatherClicked.BindUObject(this, &URuntimeHudWidget::HandleWeatherChipClicked);

		UTextBlock* Label = MakeHudText(WidgetTree, NAME_None,
			Info.Name.IsEmpty() ? Info.Id : Info.Name, 13.f,
			bSelected ? ERuntimeFontWeight::Bold : ERuntimeFontWeight::Medium,
			bSelected ? HoloHex(255, 255, 255, 1.0f) : HoloHex(207, 227, 242, 1.0f));
		Chip->SetContent(Label);
		if (UButtonSlot* BtnSlot = Cast<UButtonSlot>(Chip->GetContentSlot()))
		{
			BtnSlot->SetPadding(FMargin(9.f, 6.f));
		}
		WeatherChipsBox->AddChildToWrapBox(Chip);
	}
}

void URuntimeHudWidget::RebuildEventRows()
{
	if (TabEventsLabel != nullptr)
	{
		TabEventsLabel->SetText(FText::FromString(FString::Printf(TEXT("实时事件 (%d)"), CachedEvents.Num())));
	}
	if (EventCountText != nullptr)
	{
		EventCountText->SetText(FText::FromString(FString::Printf(TEXT("%d 条"), CachedEvents.Num())));
	}
	if (EventListBox == nullptr || WidgetTree == nullptr)
	{
		return;
	}
	EventListBox->ClearChildren();

	int32 VisibleCount = 0;
	const int32 StartIdx = FMath::Max(0, CachedEvents.Num() - 50);
	for (int32 i = CachedEvents.Num() - 1; i >= StartIdx; --i)
	{
		const FSessionEventItem& Ev = CachedEvents[i];
		const bool bWarn = IsWarningEvent(Ev.Type, Ev.Severity);
		if (ActiveEventFilter == 1 && !bWarn) { continue; }
		if (ActiveEventFilter == 2 && bWarn) { continue; }
		++VisibleCount;

		const FLinearColor Accent = EventSeverityColor(Ev.Type, Ev.Severity);
		UBorder* RowBorder = MakeGlassPanel(WidgetTree, NAME_None, FMargin(11.f, 7.f), 4.f,
			HoloHex(6, 17, 31, 0.88f), FLinearColor(Accent.R, Accent.G, Accent.B, 0.48f), 1.f);

		UVerticalBox* RowCol = WidgetTree->ConstructWidget<UVerticalBox>(UVerticalBox::StaticClass());
		RowBorder->SetContent(RowCol);

		const FString HeaderStr = FString::Printf(TEXT("[%s] %s"),
			*FormatClock(Ev.SimTime), *EventTypeLabel(Ev.Type));
		RowCol->AddChildToVerticalBox(MakeHudText(WidgetTree, NAME_None, HeaderStr,
			13.5f, true, Accent, ERuntimeFontRole::Mono));

		if (!Ev.Detail.IsEmpty())
		{
			if (UVerticalBoxSlot* DS = RowCol->AddChildToVerticalBox(MakeHudText(WidgetTree, NAME_None, Ev.Detail,
				12.8f, false, HoloHex(194, 220, 240, 1.0f), ERuntimeFontRole::Sans, 336.f)))
			{
				DS->SetPadding(FMargin(0.f, 3.f, 0.f, 0.f));
			}
		}

		if (UVerticalBoxSlot* RS = EventListBox->AddChildToVerticalBox(RowBorder))
		{
			RS->SetPadding(FMargin(0.f, 0.f, 0.f, 7.f));
		}
	}

	if (EventEmptyText != nullptr)
	{
		EventEmptyText->SetVisibility(VisibleCount == 0 ? ESlateVisibility::Visible : ESlateVisibility::Collapsed);
	}
}

void URuntimeHudWidget::RebuildViewCards()
{
	if (ViewCardsRow == nullptr || WidgetTree == nullptr)
	{
		return;
	}
	ViewCardsRow->ClearChildren();

	for (int32 i = 0; i < 6; ++i)
	{
		const FViewCardSpec& Spec = GViewCardSpecs[i];
		const bool bSelected = (Spec.Index == ActiveCameraMode);

		USizeBox* CardSize = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
		CardSize->SetWidthOverride(172.f);
		CardSize->SetHeightOverride(92.f);

		URuntimeViewCardButton* CardBtn = WidgetTree->ConstructWidget<URuntimeViewCardButton>(
			URuntimeViewCardButton::StaticClass());
		CardBtn->ViewIndex = Spec.Index;
		CardBtn->SetStyle(ViewCardBtnStyle(bSelected));
		CardBtn->SetCursor(EMouseCursor::Hand);
		CardBtn->IsFocusable = false;
		CardBtn->SetToolTipText(FText::FromString(FString::Printf(
			TEXT("切换至 %s · %s  [快捷键 %d]"), Spec.Code, Spec.Subtitle, i + 1)));
		CardBtn->OnRuntimeViewClicked.BindUObject(this, &URuntimeHudWidget::HandleViewCardClicked);

		UOverlay* CardOverlay = WidgetTree->ConstructWidget<UOverlay>(UOverlay::StaticClass());
		CardBtn->SetContent(CardOverlay);
		if (UButtonSlot* BS = Cast<UButtonSlot>(CardBtn->GetContentSlot()))
		{
			BS->SetPadding(FMargin(2.f));
			BS->SetHorizontalAlignment(HAlign_Fill);
			BS->SetVerticalAlignment(VAlign_Fill);
		}

		// Layer 0: Static 2x thumbnail texture cached across camera switches (zero LoadObject churn)
		static TWeakObjectPtr<UTexture2D> CachedViewThumbs[6];
		if (!CachedViewThumbs[i].IsValid())
		{
			const FString AssetPath = FString::Printf(
				TEXT("/Game/TestPlatform/UI/Holo/ViewThumbs/%s.%s"), Spec.AssetKey, Spec.AssetKey);
			CachedViewThumbs[i] = LoadObject<UTexture2D>(nullptr, *AssetPath);
		}
		if (UTexture2D* ThumbTex = CachedViewThumbs[i].Get())
		{
			UImage* ThumbImg = WidgetTree->ConstructWidget<UImage>(UImage::StaticClass());
			ThumbImg->SetBrushFromTexture(ThumbTex, false);
			ThumbImg->SetColorAndOpacity(bSelected
				? FLinearColor(1.f, 1.f, 1.f, 1.f)
				: FLinearColor(0.72f, 0.80f, 0.88f, 0.92f));
			if (UOverlaySlot* OS = CardOverlay->AddChildToOverlay(ThumbImg))
			{
				OS->SetHorizontalAlignment(HAlign_Fill);
				OS->SetVerticalAlignment(VAlign_Fill);
			}
		}

		// Layer 1: Bottom obsidian label strip + code + subtitle
		UBorder* LabelVeil = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
		LabelVeil->SetBrush(TestPlatformUi::ColorBrush(HoloHex(4, 11, 22, bSelected ? 0.72f : 0.82f)));
		LabelVeil->SetBrushColor(FLinearColor::White);
		LabelVeil->SetPadding(FMargin(8.f, 4.f));

		UHorizontalBox* LabelRow = WidgetTree->ConstructWidget<UHorizontalBox>(UHorizontalBox::StaticClass());
		LabelVeil->SetContent(LabelRow);
		{
			UHorizontalBoxSlot* S = LabelRow->AddChildToHorizontalBox(MakeHudText(WidgetTree, NAME_None,
				Spec.Code, 14.5f, ERuntimeFontWeight::Bold,
				bSelected ? HoloHex(255, 255, 255, 1.0f) : HoloHex(194, 220, 240, 1.0f),
				ERuntimeFontRole::Display, 0.f,
				bSelected ? ERuntimeFontMat::Metallic : ERuntimeFontMat::None, 12));
			S->SetSize(FSlateChildSize(ESlateSizeRule::Fill));
			S->SetVerticalAlignment(VAlign_Center);
		}
		{
			UHorizontalBoxSlot* S = LabelRow->AddChildToHorizontalBox(MakeHudText(WidgetTree, NAME_None,
				Spec.Subtitle, 13.f,
				bSelected ? ERuntimeFontWeight::Medium : ERuntimeFontWeight::Regular,
				bSelected ? HoloHex(103, 232, 249, 1.0f) : HoloHex(143, 178, 204, 1.0f),
				ERuntimeFontRole::Sans));
			S->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
			S->SetVerticalAlignment(VAlign_Center);
		}

		if (UOverlaySlot* OS = CardOverlay->AddChildToOverlay(LabelVeil))
		{
			OS->SetHorizontalAlignment(HAlign_Fill);
			OS->SetVerticalAlignment(VAlign_Bottom);
		}

		// Layer 2: Active bottom-right cyan light bar indicator
		if (bSelected)
		{
			USizeBox* BarSz = WidgetTree->ConstructWidget<USizeBox>(USizeBox::StaticClass());
			BarSz->SetWidthOverride(44.f);
			BarSz->SetHeightOverride(3.f);
			UBorder* LightBar = WidgetTree->ConstructWidget<UBorder>(UBorder::StaticClass());
			LightBar->SetBrush(TestPlatformUi::ColorBrush(HoloHex(103, 232, 249, 1.0f)));
			LightBar->SetBrushColor(FLinearColor::White);
			BarSz->SetContent(LightBar);
			if (UOverlaySlot* OS = CardOverlay->AddChildToOverlay(BarSz))
			{
				OS->SetHorizontalAlignment(HAlign_Right);
				OS->SetVerticalAlignment(VAlign_Bottom);
			}
		}

		CardSize->SetContent(CardBtn);
		if (UHorizontalBoxSlot* HS = ViewCardsRow->AddChildToHorizontalBox(CardSize))
		{
			HS->SetSize(FSlateChildSize(ESlateSizeRule::Automatic));
			HS->SetPadding(FMargin(i == 0 ? 0.f : 8.f, 0.f, 0.f, 0.f));
		}
	}
}

void URuntimeHudWidget::SubmitCopilotPrompt(const FString& Prompt)
{
	const FString Trimmed = Prompt.TrimStartAndEnd();
	if (Trimmed.IsEmpty())
	{
		return;
	}
	AppendCopilotMessage(TEXT("操作员"), Trimmed, true);

	if (OnCopilotQuery.IsBound())
	{
		OnCopilotQuery.Execute(Trimmed);
		return;
	}

	// Grounded local telemetry response when no external LLM hook is bound yet
	const FSessionStatus& S = LastSnapshot.Status;
	FString Reply;
	if (Trimmed.Contains(TEXT("同步")) || Trimmed.Contains(TEXT("帧率")))
	{
		Reply = FString::Printf(TEXT("当前帧步 %d，观测频率 %.1f Hz，%s。"),
			S.Tick, S.TickHz, S.bSyncLost ? TEXT("时钟同步已丢失") : (S.bSyncMode ? TEXT("同步模式正常") : TEXT("异步模式")));
	}
	else if (Trimmed.Contains(TEXT("安全")) || Trimmed.Contains(TEXT("余量")))
	{
		Reply = FString::Printf(TEXT("当前车速 %.1f km/h，油门 %d%% / 刹车 %d%%，累计事件 %d 条。"),
			FMath::Max(0.f, S.SpeedKmh),
			FMath::RoundToInt(FMath::Clamp(S.Throttle, 0.f, 1.f) * 100.f),
			FMath::RoundToInt(FMath::Clamp(S.Brake, 0.f, 1.f) * 100.f),
			S.Events);
	}
	else
	{
		Reply = FString::Printf(TEXT("地图 %s · 车速 %.1f km/h · 交通流 %d 车 / %d 行人 · 当前视角 %s。"),
			S.MapId.IsEmpty() ? TEXT("未加载") : *S.MapId,
			FMath::Max(0.f, S.SpeedKmh), S.TrafficCount, S.WalkerCount,
			GViewCardSpecs[FMath::Clamp(ActiveCameraMode, 0, 5)].Code);
	}
	AppendCopilotMessage(TEXT("AI 智驾助手"), Reply, false);
}

// -------------------------------------------------------------------------- //
// Button Handlers
// -------------------------------------------------------------------------- //

void URuntimeHudWidget::HandleToggleLeftDrawer()
{
	bLeftDrawerOpen = !bLeftDrawerOpen;
	RefreshDrawerVisibility();
}

void URuntimeHudWidget::HandleToggleRightDrawer()
{
	bRightDrawerOpen = !bRightDrawerOpen;
	RefreshDrawerVisibility();
}

void URuntimeHudWidget::HandleSelectTabCopilot()
{
	ActiveLeftTab = 0;
	RefreshLeftTabState();
}

void URuntimeHudWidget::HandleSelectTabEvents()
{
	ActiveLeftTab = 1;
	RefreshLeftTabState();
}

void URuntimeHudWidget::HandleEventFilterAll()
{
	ActiveEventFilter = 0;
	RefreshEventFilterButtons();
	RebuildEventRows();
}

void URuntimeHudWidget::HandleEventFilterWarn()
{
	ActiveEventFilter = 1;
	RefreshEventFilterButtons();
	RebuildEventRows();
}

void URuntimeHudWidget::HandleEventFilterSys()
{
	ActiveEventFilter = 2;
	RefreshEventFilterButtons();
	RebuildEventRows();
}

void URuntimeHudWidget::HandleCopilotSend()
{
	if (CopilotInputBox == nullptr)
	{
		return;
	}
	const FString Query = CopilotInputBox->GetText().ToString();
	CopilotInputBox->SetText(FText::GetEmpty());
	SubmitCopilotPrompt(Query);
}

void URuntimeHudWidget::HandleCopilotTextCommitted(const FText& Text, ETextCommit::Type CommitMethod)
{
	if (CommitMethod == ETextCommit::OnEnter)
	{
		const FString Query = Text.ToString();
		if (CopilotInputBox != nullptr)
		{
			CopilotInputBox->SetText(FText::GetEmpty());
		}
		SubmitCopilotPrompt(Query);
	}
}

void URuntimeHudWidget::HandleToggleRoute()
{
	OnToggleRouteHint.ExecuteIfBound();
}

void URuntimeHudWidget::HandleCycleRenderer()
{
	OnCycleRenderer.ExecuteIfBound();
}

void URuntimeHudWidget::HandleCycleCamera()
{
	OnCycleCamera.ExecuteIfBound();
}

void URuntimeHudWidget::ShowStopConfirmModal()
{
	bStopConfirmVisible = true;
	if (StopConfirmOverlay != nullptr)
	{
		StopConfirmOverlay->SetVisibility(ESlateVisibility::Visible);
	}
}

void URuntimeHudWidget::HideStopConfirmModal()
{
	bStopConfirmVisible = false;
	if (StopConfirmOverlay != nullptr)
	{
		StopConfirmOverlay->SetVisibility(ESlateVisibility::Collapsed);
	}
}

void URuntimeHudWidget::HandleTogglePause()
{
	OnTogglePause.ExecuteIfBound();
}

void URuntimeHudWidget::HandleReturnConfig()
{
	HideStopConfirmModal();
	OnReturnToConfig.ExecuteIfBound();
}

void URuntimeHudWidget::HandleStopRun()
{
	ShowStopConfirmModal();
}

void URuntimeHudWidget::HandleStopConfirmCancel()
{
	HideStopConfirmModal();
}

void URuntimeHudWidget::HandleStopConfirmReturnConfig()
{
	HideStopConfirmModal();
	OnStopAndReturnConfig.ExecuteIfBound();
}

void URuntimeHudWidget::HandleStopConfirmYes()
{
	HideStopConfirmModal();
	OnStopRun.ExecuteIfBound();
}

void URuntimeHudWidget::HandleFinishedReturnConfig()
{
	HideFinishedModal();
	OnFinishedReturnConfig.ExecuteIfBound();
}

void URuntimeHudWidget::HandleFinishedDismiss()
{
	HideFinishedModal();
	OnFinishedDismiss.ExecuteIfBound();
}

void URuntimeHudWidget::HandleWeatherChipClicked(const FString& WeatherId)
{
	CachedActiveWeatherId = WeatherId;
	RebuildWeatherChips();
	OnSelectWeather.ExecuteIfBound(WeatherId);
}

void URuntimeHudWidget::RefreshBevOrientButtons()
{
	auto ApplyChip = [](UButton* Btn, bool bActive)
	{
		if (Btn == nullptr)
		{
			return;
		}
		Btn->SetStyle(WeatherChipStyle(bActive));
		if (UTextBlock* Label = Cast<UTextBlock>(Btn->GetContent()))
		{
			Label->SetColorAndOpacity(FSlateColor(
				bActive ? HoloHex(238, 248, 255, 1.0f) : HoloHex(143, 178, 204, 1.0f)));
			Label->SetFont(HoloFont(ERuntimeFontRole::Sans, 13.f,
				bActive ? ERuntimeFontWeight::Bold : ERuntimeFontWeight::Regular));
		}
	};
	ApplyChip(BtnBevUp, ActiveBevOrient == 0);
	ApplyChip(BtnBevRight, ActiveBevOrient == 1);
	ApplyChip(BtnBevDown, ActiveBevOrient == 2);
	ApplyChip(BtnBevLeft, ActiveBevOrient == 3);
}

void URuntimeHudWidget::RefreshCameraOverlayVisibility()
{
	if (BevOrientBar != nullptr)
	{
		BevOrientBar->SetVisibility(ActiveCameraMode == 2 ? ESlateVisibility::SelfHitTestInvisible : ESlateVisibility::Collapsed);
	}
	if (ActiveCameraMode != 3 && PipStripContainer != nullptr)
	{
		PipStripContainer->SetVisibility(ESlateVisibility::Collapsed);
	}
	if (ActiveCameraMode != 5 && SegFullViewImage != nullptr)
	{
		SegFullViewImage->SetVisibility(ESlateVisibility::Collapsed);
	}
	if (ActiveCameraMode != 4 && ActiveCameraMode != 5 && SensorModeBanner != nullptr)
	{
		SensorModeBanner->SetVisibility(ESlateVisibility::Collapsed);
	}
}

void URuntimeHudWidget::HandleBevUp() { ActiveBevOrient = 0; RefreshBevOrientButtons(); OnSelectBevOrient.ExecuteIfBound(0); }
void URuntimeHudWidget::HandleBevRight() { ActiveBevOrient = 1; RefreshBevOrientButtons(); OnSelectBevOrient.ExecuteIfBound(1); }
void URuntimeHudWidget::HandleBevDown() { ActiveBevOrient = 2; RefreshBevOrientButtons(); OnSelectBevOrient.ExecuteIfBound(2); }
void URuntimeHudWidget::HandleBevLeft() { ActiveBevOrient = 3; RefreshBevOrientButtons(); OnSelectBevOrient.ExecuteIfBound(3); }

void URuntimeHudWidget::HandleViewCardClicked(int32 ViewIndex)
{
	ActiveCameraMode = FMath::Clamp(ViewIndex, 0, 5);
	RebuildViewCards();
	RefreshCameraOverlayVisibility();
	if (CycleCameraLabel != nullptr)
	{
		CycleCameraLabel->SetText(FText::FromString(CameraModeLabel(ActiveCameraMode)));
	}
	if (OnSelectCameraMode.IsBound())
	{
		OnSelectCameraMode.Execute(ActiveCameraMode);
	}
	else
	{
		OnCycleCamera.ExecuteIfBound();
	}
}

void URuntimeHudWidget::HandleQuickPromptClicked(const FString& PromptText)
{
	SubmitCopilotPrompt(PromptText);
}
