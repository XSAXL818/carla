#include "SEvaluationReportView.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Engine/Font.h"
#include "HAL/PlatformProcess.h"
#include "Materials/MaterialInterface.h"
#include "Misc/Paths.h"
#include "Rendering/DrawElements.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Styling/CoreStyle.h"
#include "Styling/SlateTypes.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SSpacer.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SLeafWidget.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

namespace
{
	/** sRGB hex -> Slate Linear color (strictly follows CARLA-HOLO-STYLE-GUIDE.md). */
	FLinearColor EvalHex(uint8 R, uint8 G, uint8 B, float A = 1.f)
	{
		FLinearColor C = FLinearColor::FromSRGBColor(FColor(R, G, B, 255));
		C.A = A;
		return C;
	}

	enum class EEvalFontRole : uint8
	{
		Display,
		Sans,
		Mono,
	};

	FSlateFontInfo EvalFont(EEvalFontRole Role, float SizePt, bool bBold = false,
		bool bMetallic = false, bool bCyanMat = false, int32 LetterSpacing = 0)
	{
		static TWeakObjectPtr<UFont> CachedDisplay;
		static TWeakObjectPtr<UFont> CachedSans;
		static TWeakObjectPtr<UFont> CachedMono;
		static TWeakObjectPtr<UMaterialInterface> CachedMetallic;
		static TWeakObjectPtr<UMaterialInterface> CachedCyan;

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

		UFont* Obj = nullptr;
		switch (Role)
		{
		case EEvalFontRole::Display:
			Obj = LoadFont(CachedDisplay, TEXT("/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloDisplay.UF_CarlaHoloDisplay"));
			break;
		case EEvalFontRole::Mono:
			Obj = LoadFont(CachedMono, TEXT("/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloMono.UF_CarlaHoloMono"));
			break;
		case EEvalFontRole::Sans:
		default:
			Obj = LoadFont(CachedSans, TEXT("/Game/TestPlatform/UI/Holo/Fonts/UF_CarlaHoloSans.UF_CarlaHoloSans"));
			break;
		}
		FSlateFontInfo Info = (Obj != nullptr)
			? FSlateFontInfo(Obj, FMath::RoundToInt(SizePt), FName(bBold ? "Bold" : "Regular"))
			: FCoreStyle::GetDefaultFontStyle(bBold ? "Bold" : "Regular", FMath::RoundToInt(SizePt));
		Info.Size = SizePt;
		Info.LetterSpacing = LetterSpacing;
		if (bMetallic)
		{
			if (UMaterialInterface* M = LoadMat(CachedMetallic,
				TEXT("/Game/TestPlatform/UI/Holo/Fonts/M_HoloFontMetallic.M_HoloFontMetallic")))
			{
				Info.FontMaterial = M;
			}
		}
		else if (bCyanMat)
		{
			if (UMaterialInterface* M = LoadMat(CachedCyan,
				TEXT("/Game/TestPlatform/UI/Holo/Fonts/M_HoloFontCyan.M_HoloFontCyan")))
			{
				Info.FontMaterial = M;
			}
		}
		return Info;
	}

	FString FormatClock(float Seconds)
	{
		const float Clamped = FMath::Max(0.f, Seconds);
		const int32 TotalTenths = FMath::RoundToInt(Clamped * 10.f);
		const int32 Mins = TotalTenths / 600;
		const int32 Secs = (TotalTenths / 10) % 60;
		const int32 Tenths = TotalTenths % 10;
		return FString::Printf(TEXT("%02d:%02d.%d"), Mins, Secs, Tenths);
	}

	FString FormatClockShort(float Seconds)
	{
		const float Clamped = FMath::Max(0.f, Seconds);
		const int32 TotalSec = FMath::RoundToInt(Clamped);
		return FString::Printf(TEXT("%02d:%02d"), TotalSec / 60, TotalSec % 60);
	}

	int32 ClassifyEventKind(const FString& Kind)
	{
		const FString L = Kind.ToLower();
		if (L.Contains(TEXT("collision")) || L.Contains(TEXT("red_light"))
			|| L.Contains(TEXT("invasion")) || L.Contains(TEXT("off_road"))
			|| L.Contains(TEXT("violation")) || L.Contains(TEXT("error")))
		{
			return 2; // Violation / Error
		}
		if (L.Contains(TEXT("stalled")) || L.Contains(TEXT("warn"))
			|| L.Contains(TEXT("degrad")) || L.Contains(TEXT("sync_lost"))
			|| L.Contains(TEXT("brake")) || L.Contains(TEXT("close"))
			|| L.Contains(TEXT("overrun")) || L.Contains(TEXT("rebound")))
		{
			return 1; // Warning
		}
		return 0; // System / Info
	}

	FString PrettyEventKind(const FString& Kind)
	{
		if (Kind == TEXT("map_ready")) return TEXT("地图就绪");
		if (Kind == TEXT("route_plan")) return TEXT("路线规划");
		if (Kind == TEXT("ego_spawn")) return TEXT("主车出生");
		if (Kind == TEXT("traffic_spawn")) return TEXT("交通流生成");
		if (Kind == TEXT("traffic_spawn_failed")) return TEXT("交通流生成失败");
		if (Kind == TEXT("traffic_manager")) return TEXT("交通管理器");
		if (Kind == TEXT("agent_params")) return TEXT("算法参数下发");
		if (Kind == TEXT("agent_params_readback")) return TEXT("算法参数回读");
		if (Kind == TEXT("weather_set")) return TEXT("天气切换");
		if (Kind == TEXT("ego_control")) return TEXT("主车控制");
		if (Kind == TEXT("ego_arrived")) return TEXT("抵达终点");
		if (Kind == TEXT("ego_stalled")) return TEXT("主车停滞告警");
		if (Kind == TEXT("tm_port_rebound")) return TEXT("TM 端口改绑");
		if (Kind == TEXT("run_end_arrived")) return TEXT("自动结束 · 到达终点");
		if (Kind == TEXT("run_end_max_duration")) return TEXT("自动结束 · 达到时长上限");
		if (Kind == TEXT("sync_lost")) return TEXT("同步时钟丢失");
		if (Kind == TEXT("tick_error")) return TEXT("仿真步异常");
		if (Kind == TEXT("recorder_error")) return TEXT("录屏异常");
		return Kind;
	}

	const FButtonStyle& EvalGhostBtnStyle()
	{
		static const FButtonStyle Style = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(FSlateRoundedBoxBrush(EvalHex(7, 20, 36, 0.90f), 2.f, EvalHex(34, 211, 238, 0.42f), 1.f));
			S.SetHovered(FSlateRoundedBoxBrush(EvalHex(14, 42, 68, 0.96f), 2.f, EvalHex(103, 232, 249, 0.88f), 1.2f));
			S.SetPressed(FSlateRoundedBoxBrush(EvalHex(6, 20, 34, 0.98f), 2.f, EvalHex(34, 211, 238, 0.92f), 1.2f));
			return S;
		}();
		return Style;
	}

	const FButtonStyle& EvalPrimaryBtnStyle()
	{
		static const FButtonStyle Style = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(FSlateRoundedBoxBrush(EvalHex(10, 68, 92, 0.94f), 2.f, EvalHex(103, 232, 249, 0.80f), 1.2f));
			S.SetHovered(FSlateRoundedBoxBrush(EvalHex(16, 94, 124, 0.98f), 2.f, EvalHex(180, 245, 255, 1.0f), 1.4f));
			S.SetPressed(FSlateRoundedBoxBrush(EvalHex(8, 52, 72, 0.98f), 2.f, EvalHex(34, 211, 238, 0.95f), 1.2f));
			return S;
		}();
		return Style;
	}

	const FButtonStyle& EvalFilterBtnStyle(bool bActive, int32 Cat)
	{
		static const FButtonStyle ActiveStyle = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(FSlateRoundedBoxBrush(EvalHex(10, 68, 92, 0.92f), 2.f, EvalHex(103, 232, 249, 0.88f), 1.2f));
			S.SetHovered(FSlateRoundedBoxBrush(EvalHex(16, 90, 120, 0.96f), 2.f, EvalHex(180, 245, 255, 1.0f), 1.2f));
			S.SetPressed(FSlateRoundedBoxBrush(EvalHex(8, 52, 72, 0.96f), 2.f, EvalHex(34, 211, 238, 0.95f), 1.2f));
			return S;
		}();
		static const FButtonStyle IdleSys = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(FSlateRoundedBoxBrush(EvalHex(7, 20, 36, 0.88f), 2.f, EvalHex(34, 211, 238, 0.28f), 1.f));
			S.SetHovered(FSlateRoundedBoxBrush(EvalHex(12, 34, 58, 0.95f), 2.f, EvalHex(56, 224, 248, 0.68f), 1.f));
			S.SetPressed(FSlateRoundedBoxBrush(EvalHex(5, 16, 30, 0.98f), 2.f, EvalHex(34, 211, 238, 0.85f), 1.f));
			return S;
		}();
		static const FButtonStyle IdleWarn = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(FSlateRoundedBoxBrush(EvalHex(32, 22, 10, 0.88f), 2.f, EvalHex(245, 158, 11, 0.45f), 1.f));
			S.SetHovered(FSlateRoundedBoxBrush(EvalHex(56, 36, 12, 0.95f), 2.f, EvalHex(251, 191, 36, 0.85f), 1.f));
			S.SetPressed(FSlateRoundedBoxBrush(EvalHex(28, 18, 6, 0.98f), 2.f, EvalHex(245, 158, 11, 0.95f), 1.f));
			return S;
		}();
		static const FButtonStyle IdleViol = []()
		{
			FButtonStyle S = FCoreStyle::Get().GetWidgetStyle<FButtonStyle>("Button");
			S.SetNormal(FSlateRoundedBoxBrush(EvalHex(42, 14, 20, 0.88f), 2.f, EvalHex(248, 113, 113, 0.45f), 1.f));
			S.SetHovered(FSlateRoundedBoxBrush(EvalHex(68, 20, 28, 0.95f), 2.f, EvalHex(248, 113, 113, 0.85f), 1.f));
			S.SetPressed(FSlateRoundedBoxBrush(EvalHex(34, 10, 14, 0.98f), 2.f, EvalHex(248, 113, 113, 0.95f), 1.f));
			return S;
		}();
		if (bActive) return ActiveStyle;
		if (Cat == 1) return IdleWarn;
		if (Cat == 2) return IdleViol;
		return IdleSys;
	}

	const FScrollBarStyle& EvalScrollBarStyle()
	{
		static const FScrollBarStyle Style = []()
		{
			FScrollBarStyle S = FCoreStyle::Get().GetWidgetStyle<FScrollBarStyle>("ScrollBar");
			const FSlateRoundedBoxBrush Track(EvalHex(4, 16, 30, 0.72f), 2.f, EvalHex(34, 211, 238, 0.16f), 0.5f);
			const FSlateRoundedBoxBrush ThumbN(EvalHex(34, 211, 238, 0.38f), 2.f, EvalHex(103, 232, 249, 0.52f), 0.5f);
			const FSlateRoundedBoxBrush ThumbH(EvalHex(56, 224, 248, 0.72f), 2.f, EvalHex(165, 243, 252, 0.85f), 0.6f);
			const FSlateRoundedBoxBrush ThumbD(EvalHex(103, 232, 249, 0.90f), 2.f, EvalHex(224, 248, 255, 0.95f), 0.6f);
			S.SetVerticalBackgroundImage(Track);
			S.SetHorizontalBackgroundImage(Track);
			S.SetNormalThumbImage(ThumbN);
			S.SetHoveredThumbImage(ThumbH);
			S.SetDraggedThumbImage(ThumbD);
			return S;
		}();
		return Style;
	}

	/** 45-degree chamfered translucent obsidian panel with cyan hairline + L-brackets.
	 *  Supports FillAlphaTop/Bot = 0.f to act as a pure transparent window frame over the live 3D world. */
	class SHoloEvalPanel : public SCompoundWidget
	{
	public:
		SLATE_BEGIN_ARGS(SHoloEvalPanel)
			: _Chamfer(12.f)
			, _Padding(FMargin(16.f, 12.f))
			, _BorderColor(EvalHex(34, 211, 238, 0.36f))
			, _DrawBrackets(true)
			, _DrawGrid(false)
			, _FillAlphaTop(0.74f)
			, _FillAlphaBot(0.84f)
			, _HeaderBarHeight(0.f)
			, _HeaderBarAlpha(0.68f)
		{}
			SLATE_ARGUMENT(float, Chamfer)
			SLATE_ARGUMENT(FMargin, Padding)
			SLATE_ARGUMENT(FLinearColor, BorderColor)
			SLATE_ARGUMENT(bool, DrawBrackets)
			SLATE_ARGUMENT(bool, DrawGrid)
			SLATE_ARGUMENT(float, FillAlphaTop)
			SLATE_ARGUMENT(float, FillAlphaBot)
			SLATE_ARGUMENT(float, HeaderBarHeight)
			SLATE_ARGUMENT(float, HeaderBarAlpha)
			SLATE_DEFAULT_SLOT(FArguments, Content)
		SLATE_END_ARGS()

		void Construct(const FArguments& InArgs)
		{
			Chamfer = InArgs._Chamfer;
			BorderColor = InArgs._BorderColor;
			bDrawBrackets = InArgs._DrawBrackets;
			bDrawGrid = InArgs._DrawGrid;
			FillAlphaTop = InArgs._FillAlphaTop;
			FillAlphaBot = InArgs._FillAlphaBot;
			HeaderBarHeight = InArgs._HeaderBarHeight;
			HeaderBarAlpha = InArgs._HeaderBarAlpha;
			ChildSlot
			.Padding(InArgs._Padding)
			[
				InArgs._Content.Widget
			];
		}

		virtual int32 OnPaint(const FPaintArgs& Args, const FGeometry& AllottedGeometry,
			const FSlateRect& MyCullingRect, FSlateWindowElementList& OutDrawElements,
			int32 LayerId, const FWidgetStyle& InWidgetStyle, bool bParentEnabled) const override
		{
			const FVector2f Size(AllottedGeometry.GetLocalSize());
			const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
			const float C = FMath::Min(Chamfer, FMath::Min(Size.X, Size.Y) * 0.25f);

			if (White != nullptr && Size.X > 2.f && Size.Y > 2.f)
			{
				const FVector2f Pts[8] = {
					FVector2f(C, 0.f), FVector2f(Size.X - C, 0.f),
					FVector2f(Size.X, C), FVector2f(Size.X, Size.Y - C),
					FVector2f(Size.X - C, Size.Y), FVector2f(C, Size.Y),
					FVector2f(0.f, Size.Y - C), FVector2f(0.f, C),
				};

				// Fill chamfered glass body only when alpha > 0 (transparent window frame skips fill completely).
				if (FillAlphaTop > 0.005f || FillAlphaBot > 0.005f)
				{
					const FSlateResourceHandle Handle = FSlateApplication::Get().GetRenderer()->GetResourceHandle(*White);
					const FLinearColor TopCol = EvalHex(7, 19, 36, FillAlphaTop);
					const FLinearColor BotCol = EvalHex(4, 11, 22, FillAlphaBot);
					auto LerpColor = [&](float Y)
					{
						const float T = FMath::Clamp(Y / FMath::Max(1.f, Size.Y), 0.f, 1.f);
						return FColor(
							FMath::RoundToInt(FMath::Lerp(TopCol.R, BotCol.R, T) * 255.f),
							FMath::RoundToInt(FMath::Lerp(TopCol.G, BotCol.G, T) * 255.f),
							FMath::RoundToInt(FMath::Lerp(TopCol.B, BotCol.B, T) * 255.f),
							FMath::RoundToInt(FMath::Lerp(TopCol.A, BotCol.A, T) * 255.f));
					};
					const FSlateRenderTransform& RT = AllottedGeometry.GetAccumulatedRenderTransform();
					TArray<FSlateVertex> Verts;
					TArray<SlateIndex> Indices;
					Verts.Reserve(9);
					Indices.Reserve(24);
					const FVector2f Center = Size * 0.5f;
					Verts.Add(FSlateVertex::Make<ESlateVertexRounding::Disabled>(
						RT, Center, FVector2f(0.5f, 0.5f), LerpColor(Center.Y)));
					for (int32 i = 0; i < 8; ++i)
					{
						Verts.Add(FSlateVertex::Make<ESlateVertexRounding::Disabled>(
							RT, Pts[i], FVector2f(0.f, 0.f), LerpColor(Pts[i].Y)));
					}
					for (int32 i = 0; i < 8; ++i)
					{
						Indices.Add(0);
						Indices.Add(static_cast<SlateIndex>(1 + i));
						Indices.Add(static_cast<SlateIndex>(1 + ((i + 1) & 7)));
					}
					FSlateDrawElement::MakeCustomVerts(OutDrawElements, LayerId, Handle, Verts, Indices, nullptr, 0, 0);
				}

				// Optional translucent header strip so transparent Panel 01's title stays readable over bright tarmac.
				if (HeaderBarHeight > 1.f && HeaderBarAlpha > 0.005f)
				{
					const float HH = FMath::Min(HeaderBarHeight, Size.Y);
					FSlateDrawElement::MakeBox(OutDrawElements, LayerId,
						AllottedGeometry.ToPaintGeometry(FVector2f(FMath::Max(1.f, Size.X - C * 0.6f), HH),
							FSlateLayoutTransform(FVector2f(C * 0.3f, 1.f))),
						White, ESlateDrawEffect::None, EvalHex(5, 15, 29, HeaderBarAlpha));
				}

				// Subtle engineering micro-grid
				if (bDrawGrid)
				{
					const FLinearColor GridCol = EvalHex(34, 211, 238, 0.045f);
					TArray<FVector2f> Seg;
					Seg.SetNumUninitialized(2);
					for (float x = 32.f; x < Size.X - 4.f; x += 32.f)
					{
						Seg[0] = FVector2f(x, 4.f);
						Seg[1] = FVector2f(x, Size.Y - 4.f);
						FSlateDrawElement::MakeLines(OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(), Seg, ESlateDrawEffect::None, GridCol, false, 1.f);
					}
					for (float y = 32.f; y < Size.Y - 4.f; y += 32.f)
					{
						Seg[0] = FVector2f(4.f, y);
						Seg[1] = FVector2f(Size.X - 4.f, y);
						FSlateDrawElement::MakeLines(OutDrawElements, LayerId, AllottedGeometry.ToPaintGeometry(), Seg, ESlateDrawEffect::None, GridCol, false, 1.f);
					}
				}

				// Outer chamfered hairline border
				TArray<FVector2f> Loop;
				Loop.Reserve(9);
				for (int32 i = 0; i < 8; ++i) Loop.Add(Pts[i]);
				Loop.Add(Pts[0]);
				FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1,
					AllottedGeometry.ToPaintGeometry(), Loop, ESlateDrawEffect::None, BorderColor, true, 1.25f);

				// Top specular hairline highlight
				TArray<FVector2f> Spec = { FVector2f(C + 8.f, 1.f), FVector2f(Size.X - C - 8.f, 1.f) };
				FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1,
					AllottedGeometry.ToPaintGeometry(), Spec, ESlateDrawEffect::None, EvalHex(180, 245, 255, 0.42f), true, 1.2f);

				// Luminous corner L-brackets (top-left & bottom-right)
				if (bDrawBrackets)
				{
					const FLinearColor Brk = EvalHex(103, 232, 249, 0.88f);
					const float L = 12.f;
					TArray<FVector2f> TL = { FVector2f(3.f, C + L), FVector2f(3.f, C), FVector2f(C, 3.f), FVector2f(C + L, 3.f) };
					TArray<FVector2f> BR = { FVector2f(Size.X - 3.f, Size.Y - C - L), FVector2f(Size.X - 3.f, Size.Y - C), FVector2f(Size.X - C, Size.Y - 3.f), FVector2f(Size.X - C - L, Size.Y - 3.f) };
					FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(), TL, ESlateDrawEffect::None, Brk, true, 1.8f);
					FSlateDrawElement::MakeLines(OutDrawElements, LayerId + 1, AllottedGeometry.ToPaintGeometry(), BR, ESlateDrawEffect::None, Brk, true, 1.8f);
				}
			}

			return SCompoundWidget::OnPaint(Args, AllottedGeometry, MyCullingRect, OutDrawElements, LayerId + 2, InWidgetStyle, bParentEnabled);
		}

	private:
		float Chamfer = 12.f;
		FLinearColor BorderColor;
		bool bDrawBrackets = true;
		bool bDrawGrid = false;
		float FillAlphaTop = 0.74f;
		float FillAlphaBot = 0.84f;
		float HeaderBarHeight = 0.f;
		float HeaderBarAlpha = 0.68f;
	};

	/** Full-viewport transparent frame — lets the live 3D CARLA world show right behind the glass cards. */
	class SHoloEvalBackdrop : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SHoloEvalBackdrop) {}
		SLATE_END_ARGS()
		void Construct(const FArguments&) {}
		virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1920.f, 1080.f); }
		virtual int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&,
			FSlateWindowElementList& Out, int32 LayerId, const FWidgetStyle&, bool) const override
		{
			const FVector2f Sz(G.GetLocalSize());
			const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
			// Subtle translucent dark wash along outer top/bottom edges only (no opaque blocking).
			FSlateDrawElement::MakeBox(Out, LayerId,
				G.ToPaintGeometry(FVector2f(Sz.X, 92.f), FSlateLayoutTransform(FVector2f(0.f, 0.f))),
				White, ESlateDrawEffect::None, EvalHex(3, 9, 20, 0.36f));
			FSlateDrawElement::MakeBox(Out, LayerId,
				G.ToPaintGeometry(FVector2f(Sz.X, 24.f), FSlateLayoutTransform(FVector2f(0.f, FMath::Max(0.f, Sz.Y - 24.f)))),
				White, ESlateDrawEffect::None, EvalHex(3, 9, 20, 0.24f));
			return LayerId + 1;
		}
	};

	/** Centered inverted trapezoid command arch header background (1920 x 86). */
	class SHoloEvalHeaderArch : public SLeafWidget
	{
	public:
		SLATE_BEGIN_ARGS(SHoloEvalHeaderArch) {}
		SLATE_END_ARGS()
		void Construct(const FArguments&) {}
		virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1920.f, 86.f); }
		virtual int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&,
			FSlateWindowElementList& Out, int32 LayerId, const FWidgetStyle&, bool) const override
		{
			const FVector2f Sz(G.GetLocalSize());
			const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
			const float Cx = Sz.X * 0.5f;
			// Inverted trapezoid canopy (top width 760, bottom width 660, height 72)
			const float TopHalf = 380.f;
			const float BotHalf = 330.f;
			const float H = 72.f;
			const FSlateRenderTransform& RT = G.GetAccumulatedRenderTransform();
			const FSlateResourceHandle Handle = FSlateApplication::Get().GetRenderer()->GetResourceHandle(*White);
			const FColor TopC = FColor(7, 20, 38, 212);
			const FColor BotC = FColor(4, 13, 26, 198);
			TArray<FSlateVertex> Verts = {
				FSlateVertex::Make<ESlateVertexRounding::Disabled>(RT, FVector2f(Cx - TopHalf, 0.f), FVector2f::ZeroVector, TopC),
				FSlateVertex::Make<ESlateVertexRounding::Disabled>(RT, FVector2f(Cx + TopHalf, 0.f), FVector2f::ZeroVector, TopC),
				FSlateVertex::Make<ESlateVertexRounding::Disabled>(RT, FVector2f(Cx + BotHalf, H), FVector2f::ZeroVector, BotC),
				FSlateVertex::Make<ESlateVertexRounding::Disabled>(RT, FVector2f(Cx - BotHalf, H), FVector2f::ZeroVector, BotC),
			};
			TArray<SlateIndex> Idx = { 0, 1, 2, 0, 2, 3 };
			FSlateDrawElement::MakeCustomVerts(Out, LayerId, Handle, Verts, Idx, nullptr, 0, 0);

			TArray<FVector2f> Outline = {
				FVector2f(Cx - TopHalf, 0.f), FVector2f(Cx - BotHalf, H),
				FVector2f(Cx + BotHalf, H), FVector2f(Cx + TopHalf, 0.f)
			};
			FSlateDrawElement::MakeLines(Out, LayerId + 1, G.ToPaintGeometry(), Outline, ESlateDrawEffect::None, EvalHex(34, 211, 238, 0.65f), true, 1.5f);

			// Center flare along bottom arch edge
			TArray<FVector2f> Flare = { FVector2f(Cx - 160.f, H), FVector2f(Cx + 160.f, H) };
			FSlateDrawElement::MakeLines(Out, LayerId + 1, G.ToPaintGeometry(), Flare, ESlateDrawEffect::None, EvalHex(180, 245, 255, 0.85f), true, 2.2f);

			// Symmetrical wing hairlines
			TArray<FVector2f> LWing = { FVector2f(24.f, 44.f), FVector2f(Cx - TopHalf - 16.f, 44.f), FVector2f(Cx - BotHalf - 6.f, 58.f) };
			TArray<FVector2f> RWing = { FVector2f(Sz.X - 24.f, 44.f), FVector2f(Cx + TopHalf + 16.f, 44.f), FVector2f(Cx + BotHalf + 6.f, 58.f) };
			FSlateDrawElement::MakeLines(Out, LayerId + 1, G.ToPaintGeometry(), LWing, ESlateDrawEffect::None, EvalHex(34, 211, 238, 0.42f), true, 1.2f);
			FSlateDrawElement::MakeLines(Out, LayerId + 1, G.ToPaintGeometry(), RWing, ESlateDrawEffect::None, EvalHex(34, 211, 238, 0.42f), true, 1.2f);
			return LayerId + 2;
		}
	};

	/** Builds the signature "01 / 中文标题" section header with 72° slash and cyan-teal underline. */
	TSharedRef<SWidget> MakeEvalSectionHeader(const FString& Num, const FString& Title, TSharedRef<SWidget> RightSlot,
		TSharedPtr<STextBlock>* OutTitleBlock = nullptr)
	{
		TSharedRef<STextBlock> TitleTxt = SNew(STextBlock)
			.Text(FText::FromString(Title))
			.Font(EvalFont(EEvalFontRole::Display, 16.5f, true, true, false, 18))
			.ShadowOffset(FVector2D(0.f, 1.5f))
			.ShadowColorAndOpacity(EvalHex(2, 8, 18, 0.85f))
			.ColorAndOpacity(FLinearColor::White);
		if (OutTitleBlock != nullptr)
		{
			*OutTitleBlock = TitleTxt;
		}
		TSharedRef<SBorder> Slash = SNew(SBorder)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(EvalHex(34, 211, 238, 0.92f))
			.Padding(0.f);
		Slash->SetRenderTransformPivot(FVector2D(0.5f, 0.5f));
		Slash->SetRenderTransform(FSlateRenderTransform(FQuat2D(FMath::DegreesToRadians(18.f))));

		return SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(Num))
					.Font(EvalFont(EEvalFontRole::Display, 18.f, true, false, true, 16))
					.ColorAndOpacity(FLinearColor::White)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				.Padding(FMargin(10.f, 0.f, 10.f, 0.f))
				[
					SNew(SBox)
					.WidthOverride(2.f)
					.HeightOverride(18.f)
					[
						Slash
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					TitleTxt
				]
				+ SHorizontalBox::Slot()
				.FillWidth(1.f)
				[
					SNew(SSpacer)
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					RightSlot
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FMargin(0.f, 6.f, 0.f, 0.f))
			[
				SNew(SBox)
				.HeightOverride(1.5f)
				[
					SNew(SBorder)
					.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.BorderBackgroundColor(EvalHex(34, 211, 238, 0.36f))
					.Padding(0.f)
				]
			];
	}

	/** Closest distance from point P to segment AB in 2D. */
	float PointToSegmentDist(const FVector2D& P, const FVector2D& A, const FVector2D& B)
	{
		const FVector2D AB = B - A;
		const double LenSq = AB.SizeSquared();
		if (LenSq <= 1e-8)
		{
			return static_cast<float>(FVector2D::Distance(P, A));
		}
		const double T = FMath::Clamp(FVector2D::DotProduct(P - A, AB) / LenSq, 0.0, 1.0);
		return static_cast<float>(FVector2D::Distance(P, A + AB * T));
	}

	/** Projects P onto polyline and returns best arc-length along polyline + perpendicular distance. */
	float ProjectOnPolyline(const FVector2D& P, const TArray<FVector2D>& Poly, const TArray<float>& Arc, float* OutDist)
	{
		float BestDist = FLT_MAX;
		float BestArc = 0.f;
		for (int32 i = 0; i + 1 < Poly.Num(); ++i)
		{
			const FVector2D& A = Poly[i];
			const FVector2D& B = Poly[i + 1];
			const FVector2D AB = B - A;
			const double LenSq = AB.SizeSquared();
			const double T = (LenSq > 1e-8) ? FMath::Clamp(FVector2D::DotProduct(P - A, AB) / LenSq, 0.0, 1.0) : 0.0;
			const FVector2D Proj = A + AB * T;
			const float D = static_cast<float>(FVector2D::Distance(P, Proj));
			if (D < BestDist)
			{
				BestDist = D;
				BestArc = Arc[i] + static_cast<float>(T) * (Arc[i + 1] - Arc[i]);
			}
		}
		if (OutDist != nullptr) *OutDist = BestDist;
		return BestArc;
	}
} // namespace

// -------------------------------------------------------------------------- //
// Custom vector plot: 01 / 全息轨迹与事件点位复盘
// -------------------------------------------------------------------------- //
class SHoloTrajectoryPlot : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SHoloTrajectoryPlot) {}
		SLATE_EVENT(TDelegate<void(int32)>, OnSelectEvent)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		OnSelectEvent = InArgs._OnSelectEvent;
	}

	void SetPlotData(const TArray<FVector2D>& InPlan, const TArray<FEvalSample>& InSamples,
		const TArray<FEvalEvent>& InEvents, int32 InSelected)
	{
		Plan = InPlan;
		Samples = InSamples;
		Events = InEvents;
		SelectedIndex = InSelected;
		Invalidate(EInvalidateWidgetReason::Paint);
	}

	void SetSelectedEvent(int32 InSelected)
	{
		if (SelectedIndex != InSelected)
		{
			SelectedIndex = InSelected;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	void Set3DMapOverlay(bool bEnable)
	{
		if (b3DMapOverlay != bEnable)
		{
			b3DMapOverlay = bEnable;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	void SetMapCameraProjection(const FEvalMapCameraProjection& Proj)
	{
		MapProj = Proj;
		Invalidate(EInvalidateWidgetReason::Paint);
	}

	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(1100.f, 380.f); }

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&,
		FSlateWindowElementList& Out, int32 LayerId, const FWidgetStyle&, bool) const override
	{
		const FVector2f Sz(G.GetLocalSize());
		const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
		const bool bLive3D = b3DMapOverlay && MapProj.bValid;

		if (!b3DMapOverlay)
		{
			FSlateDrawElement::MakeBox(Out, LayerId, G.ToPaintGeometry(), White, ESlateDrawEffect::None, EvalHex(4, 14, 26, 0.88f));

			// Subtle plot grid in 2D vector mode
			const FLinearColor GridCol = EvalHex(34, 211, 238, 0.08f);
			TArray<FVector2f> Seg;
			Seg.SetNumUninitialized(2);
			for (float x = 36.f; x < Sz.X; x += 36.f)
			{
				Seg[0] = FVector2f(x, 0.f); Seg[1] = FVector2f(x, Sz.Y);
				FSlateDrawElement::MakeLines(Out, LayerId, G.ToPaintGeometry(), Seg, ESlateDrawEffect::None, GridCol, false, 1.f);
			}
			for (float y = 36.f; y < Sz.Y; y += 36.f)
			{
				Seg[0] = FVector2f(0.f, y); Seg[1] = FVector2f(Sz.X, y);
				FSlateDrawElement::MakeLines(Out, LayerId, G.ToPaintGeometry(), Seg, ESlateDrawEffect::None, GridCol, false, 1.f);
			}
		}
		else if (!MapProj.bValid)
		{
			// Camera is still zooming smoothly into the top-down frame: keep window clear & show hairline frame only.
			TArray<FVector2f> Border = {
				FVector2f(0.f, 0.f), FVector2f(Sz.X, 0.f), FVector2f(Sz.X, Sz.Y), FVector2f(0.f, Sz.Y), FVector2f(0.f, 0.f)
			};
			FSlateDrawElement::MakeLines(Out, LayerId + 6, G.ToPaintGeometry(), Border, ESlateDrawEffect::None, EvalHex(34, 211, 238, 0.25f), false, 1.f);
			return LayerId + 7;
		}

		// Compute bounding box (used in 2D mode, and as data presence check in 3D mode)
		double MinX = DBL_MAX, MaxX = -DBL_MAX, MinY = DBL_MAX, MaxY = -DBL_MAX;
		auto Expand = [&](double X, double Y)
		{
			MinX = FMath::Min(MinX, X); MaxX = FMath::Max(MaxX, X);
			MinY = FMath::Min(MinY, Y); MaxY = FMath::Max(MaxY, Y);
		};
		for (const FVector2D& P : Plan) Expand(P.X, P.Y);
		for (const FEvalSample& S : Samples) Expand(S.Xm, S.Ym);
		if (MinX > MaxX)
		{
			const FSlateFontInfo Font = EvalFont(EEvalFontRole::Mono, 12.f);
			FSlateDrawElement::MakeText(Out, LayerId + 1,
				G.ToPaintGeometry(FVector2f(320.f, 24.f), FSlateLayoutTransform(FVector2f(Sz.X * 0.5f - 100.f, Sz.Y * 0.5f - 10.f))),
				TEXT("等待轨迹数据…"), Font, ESlateDrawEffect::None, EvalHex(143, 178, 204, 0.85f));
			return LayerId + 2;
		}

		const double Pad = 52.0;
		const double SpanX = FMath::Max(MaxX - MinX, 10.0);
		const double SpanY = FMath::Max(MaxY - MinY, 10.0);
		const double Scale = FMath::Min((Sz.X - Pad * 2.0) / SpanX, (Sz.Y - Pad * 2.0) / SpanY);
		const double MidX = (MinX + MaxX) * 0.5;
		const double MidY = (MinY + MaxY) * 0.5;
		auto ToScreen = [&](double X, double Y) -> FVector2f
		{
			if (bLive3D)
			{
				const double Dx = X * 100.0 - MapProj.CamLocCm.X;
				const double Dy = Y * 100.0 - MapProj.CamLocCm.Y;
				const double Dz = MapProj.AvgRouteZCm - MapProj.CamLocCm.Z;
				const double PitchRad = FMath::DegreesToRadians(double(MapProj.PitchDeg));
				const double CosP = FMath::Cos(PitchRad);
				const double SinP = FMath::Sin(PitchRad);
				const double Depth = FMath::Max(1.0, CosP * Dx + SinP * Dz);
				const double Up = -SinP * Dx + CosP * Dz;
				const double HalfFovRad = FMath::DegreesToRadians(double(MapProj.FovDeg) * 0.5);
				const double FocalPx = (MapProj.ViewportPx.X * 0.5) / FMath::Max(0.01, FMath::Tan(HalfFovRad));
				const double SxNorm = 0.5 + (FocalPx * Dy / Depth) / FMath::Max(1.0, MapProj.ViewportPx.X);
				const double SyNorm = 0.5 - (FocalPx * Up / Depth) / FMath::Max(1.0, MapProj.ViewportPx.Y);
				return FVector2f(
					static_cast<float>((SxNorm - MapProj.PlotNormRect.X) / FMath::Max(0.001, double(MapProj.PlotNormRect.Z)) * Sz.X),
					static_cast<float>((SyNorm - MapProj.PlotNormRect.Y) / FMath::Max(0.001, double(MapProj.PlotNormRect.W)) * Sz.Y));
			}
			return FVector2f(
				static_cast<float>(Sz.X * 0.5 + (X - MidX) * Scale),
				static_cast<float>(Sz.Y * 0.5 - (Y - MidY) * Scale));
		};

		// Planned route (cyan dashed segments — drawn in 2D mode; 3D mode already shows the real glowing racing line!)
		if (!bLive3D && Plan.Num() >= 2)
		{
			const FLinearColor PlanCol = EvalHex(34, 211, 238, 0.72f);
			for (int32 i = 0; i + 1 < Plan.Num(); ++i)
			{
				if ((i & 1) == 0)
				{
					TArray<FVector2f> Dash = { ToScreen(Plan[i].X, Plan[i].Y), ToScreen(Plan[i + 1].X, Plan[i + 1].Y) };
					FSlateDrawElement::MakeLines(Out, LayerId + 1, G.ToPaintGeometry(), Dash, ESlateDrawEffect::None, PlanCol, true, 2.2f);
				}
			}
		}

		// Driven trajectory (bright ice-white cyan continuous curve)
		if (Samples.Num() >= 2)
		{
			TArray<FVector2f> Path;
			Path.Reserve(Samples.Num());
			for (const FEvalSample& S : Samples) Path.Add(ToScreen(S.Xm, S.Ym));
			if (bLive3D)
			{
				// Subtle crisp highlight over the real 3D tarmac showing the exact driven path
				FSlateDrawElement::MakeLines(Out, LayerId + 2, G.ToPaintGeometry(), Path, ESlateDrawEffect::None, EvalHex(255, 255, 255, 0.92f), true, 2.6f);
			}
			else
			{
				FSlateDrawElement::MakeLines(Out, LayerId + 1, G.ToPaintGeometry(), Path, ESlateDrawEffect::None, EvalHex(34, 211, 238, 0.28f), true, 6.f);
				FSlateDrawElement::MakeLines(Out, LayerId + 2, G.ToPaintGeometry(), Path, ESlateDrawEffect::None, EvalHex(180, 245, 255, 0.98f), true, 2.8f);
			}

			auto DrawDot = [&](const FVector2f& Pt, float R, const FLinearColor& Fill, const FLinearColor& Ring)
			{
				FSlateDrawElement::MakeBox(Out, LayerId + 3,
					G.ToPaintGeometry(FVector2f(R * 2.f, R * 2.f), FSlateLayoutTransform(Pt - FVector2f(R, R))),
					White, ESlateDrawEffect::None, Ring);
				const float Ri = FMath::Max(1.5f, R - 2.f);
				FSlateDrawElement::MakeBox(Out, LayerId + 4,
					G.ToPaintGeometry(FVector2f(Ri * 2.f, Ri * 2.f), FSlateLayoutTransform(Pt - FVector2f(Ri, Ri))),
					White, ESlateDrawEffect::None, Fill);
			};

			const FVector2f StartPt = Path[0];
			const FVector2f EndPt = Path.Last();
			DrawDot(StartPt, 7.f, EvalHex(45, 212, 191, 1.f), EvalHex(3, 9, 20, 1.f));
			DrawDot(EndPt, 7.f, EvalHex(103, 232, 249, 1.f), EvalHex(3, 9, 20, 1.f));

			// Prevent Start/End labels from overlapping on short runs.
			const bool bClose = FVector2f::Distance(StartPt, EndPt) < 130.f;
			const FVector2f StartLblPos(
				FMath::Clamp(StartPt.X - 38.f, 6.f, FMath::Max(6.f, Sz.X - 118.f)),
				FMath::Clamp(bClose ? StartPt.Y - 27.f : StartPt.Y + 11.f, 6.f, FMath::Max(6.f, Sz.Y - 22.f)));
			const FVector2f EndLblPos(
				FMath::Clamp(EndPt.X - 38.f, 6.f, FMath::Max(6.f, Sz.X - 118.f)),
				FMath::Clamp(EndPt.Y + 11.f, 6.f, FMath::Max(6.f, Sz.Y - 22.f)));
			const FSlateFontInfo LabelFont = EvalFont(EEvalFontRole::Mono, 9.5f, true);
			auto DrawPillLabel = [&](const FVector2f& Pos, const FString& Text, const FLinearColor& TextCol)
			{
				if (bLive3D)
				{
					FSlateDrawElement::MakeBox(Out, LayerId + 3,
						G.ToPaintGeometry(FVector2f(106.f, 18.f), FSlateLayoutTransform(Pos - FVector2f(4.f, 2.f))),
						White, ESlateDrawEffect::None, EvalHex(3, 9, 20, 0.78f));
				}
				FSlateDrawElement::MakeText(Out, LayerId + 4,
					G.ToPaintGeometry(FVector2f(116.f, 18.f), FSlateLayoutTransform(Pos)),
					Text, LabelFont, ESlateDrawEffect::None, TextCol);
			};
			DrawPillLabel(StartLblPos, TEXT("起点 00:00.0"), EvalHex(45, 212, 191, 1.f));
			DrawPillLabel(EndLblPos, FString::Printf(TEXT("终点 %s"), *FormatClock(Samples.Last().T)), EvalHex(238, 248, 255, 1.f));
		}

		// Warning / violation markers
		CachedPins.Reset();
		const FSlateFontInfo PinFont = EvalFont(EEvalFontRole::Mono, 9.f, true);
		for (int32 i = 0; i < Events.Num(); ++i)
		{
			const FEvalEvent& Ev = Events[i];
			if (!Ev.bHasPos || Ev.Category == 0)
			{
				continue;
			}
			const FVector2f Pt = ToScreen(Ev.Xm, Ev.Ym);
			const bool bSel = (i == SelectedIndex);
			const FLinearColor PinCol = (Ev.Category == 2) ? EvalHex(248, 113, 113, 1.f) : EvalHex(245, 158, 11, 1.f);
			const FLinearColor HaloCol = (Ev.Category == 2) ? EvalHex(248, 113, 113, 0.25f) : EvalHex(245, 158, 11, 0.25f);
			const float HaloR = bSel ? 15.f : 11.f;
			FSlateDrawElement::MakeBox(Out, LayerId + 3,
				G.ToPaintGeometry(FVector2f(HaloR * 2.f, HaloR * 2.f), FSlateLayoutTransform(Pt - FVector2f(HaloR, HaloR))),
				White, ESlateDrawEffect::None, HaloCol);
			const float DotR = bSel ? 6.f : 4.5f;
			FSlateDrawElement::MakeBox(Out, LayerId + 4,
				G.ToPaintGeometry(FVector2f(DotR * 2.f, DotR * 2.f), FSlateLayoutTransform(Pt - FVector2f(DotR, DotR))),
				White, ESlateDrawEffect::None, PinCol);
			CachedPins.Add({ i, Pt });

			if (bSel)
			{
				const FVector2f BoxPos(FMath::Clamp(Pt.X + 16.f, 8.f, Sz.X - 208.f), FMath::Clamp(Pt.Y - 22.f, 8.f, Sz.Y - 46.f));
				FSlateDrawElement::MakeBox(Out, LayerId + 5,
					G.ToPaintGeometry(FVector2f(198.f, 38.f), FSlateLayoutTransform(BoxPos)),
					White, ESlateDrawEffect::None, (Ev.Category == 2) ? EvalHex(58, 18, 25, 0.94f) : EvalHex(48, 30, 8, 0.94f));
				FSlateDrawElement::MakeText(Out, LayerId + 6,
					G.ToPaintGeometry(FVector2f(188.f, 18.f), FSlateLayoutTransform(BoxPos + FVector2f(6.f, 4.f))),
					FString::Printf(TEXT("%s %s"), *FormatClock(Ev.SimTime), *PrettyEventKind(Ev.Kind)),
					PinFont, ESlateDrawEffect::None, (Ev.Category == 2) ? EvalHex(248, 113, 113, 1.f) : EvalHex(251, 191, 36, 1.f));
				FSlateDrawElement::MakeText(Out, LayerId + 6,
					G.ToPaintGeometry(FVector2f(188.f, 16.f), FSlateLayoutTransform(BoxPos + FVector2f(6.f, 20.f))),
					FString::Printf(TEXT("速度 %.1f km/h"), Ev.SpeedKmh),
					PinFont, ESlateDrawEffect::None, EvalHex(207, 227, 242, 0.95f));
			}
		}

		// Border hairline
		TArray<FVector2f> Border = {
			FVector2f(0.f, 0.f), FVector2f(Sz.X, 0.f), FVector2f(Sz.X, Sz.Y), FVector2f(0.f, Sz.Y), FVector2f(0.f, 0.f)
		};
		FSlateDrawElement::MakeLines(Out, LayerId + 6, G.ToPaintGeometry(), Border, ESlateDrawEffect::None, EvalHex(34, 211, 238, 0.25f), false, 1.f);
		return LayerId + 7;
	}

	virtual FReply OnMouseButtonDown(const FGeometry& G, const FPointerEvent& E) override
	{
		if (E.GetEffectingButton() == EKeys::LeftMouseButton && OnSelectEvent.IsBound())
		{
			const FVector2f Local(G.AbsoluteToLocal(E.GetScreenSpacePosition()));
			for (const FPinHit& Pin : CachedPins)
			{
				if (FVector2f::Distance(Local, Pin.Pos) <= 18.f)
				{
					OnSelectEvent.Execute(Pin.EventIndex);
					return FReply::Handled();
				}
			}
		}
		return FReply::Unhandled();
	}

private:
	struct FPinHit { int32 EventIndex; FVector2f Pos; };
	mutable TArray<FPinHit> CachedPins;
	TArray<FVector2D> Plan;
	TArray<FEvalSample> Samples;
	TArray<FEvalEvent> Events;
	int32 SelectedIndex = INDEX_NONE;
	bool b3DMapOverlay = true;
	FEvalMapCameraProjection MapProj;
	TDelegate<void(int32)> OnSelectEvent;
};

// -------------------------------------------------------------------------- //
// Custom dual-curve plot: 03 / 时序遥测曲线
// -------------------------------------------------------------------------- //
class SHoloTelemetryPlot : public SLeafWidget
{
public:
	SLATE_BEGIN_ARGS(SHoloTelemetryPlot) {}
	SLATE_END_ARGS()

	void Construct(const FArguments&) {}

	void SetChartData(const TArray<FEvalSample>& InSamples, const TArray<FEvalEvent>& InEvents, float InDurationS, float InPlayheadT)
	{
		Samples = InSamples;
		Events = InEvents;
		DurationS = FMath::Max(1.f, InDurationS);
		PlayheadT = InPlayheadT;
		Invalidate(EInvalidateWidgetReason::Paint);
	}

	void SetPlayhead(float InPlayheadT)
	{
		if (!FMath::IsNearlyEqual(PlayheadT, InPlayheadT, 0.01f))
		{
			PlayheadT = InPlayheadT;
			Invalidate(EInvalidateWidgetReason::Paint);
		}
	}

	virtual FVector2D ComputeDesiredSize(float) const override { return FVector2D(860.f, 220.f); }

	virtual int32 OnPaint(const FPaintArgs&, const FGeometry& G, const FSlateRect&,
		FSlateWindowElementList& Out, int32 LayerId, const FWidgetStyle&, bool) const override
	{
		const FVector2f Sz(G.GetLocalSize());
		const FSlateBrush* White = FCoreStyle::Get().GetBrush("WhiteBrush");
		FSlateDrawElement::MakeBox(Out, LayerId, G.ToPaintGeometry(), White, ESlateDrawEffect::None, EvalHex(4, 14, 26, 0.90f));

		const float Left = 48.f, Right = Sz.X - 18.f, Top = 22.f, Bot = Sz.Y - 26.f;
		const float PW = FMath::Max(10.f, Right - Left);
		const float PH = FMath::Max(10.f, Bot - Top);

		float MaxSpd = 60.f;
		for (const FEvalSample& S : Samples)
		{
			MaxSpd = FMath::Max(MaxSpd, S.SpeedKmh * 1.15f);
		}
		MaxSpd = FMath::CeilToFloat(MaxSpd / 15.f) * 15.f;

		const FSlateFontInfo AxisFont = EvalFont(EEvalFontRole::Mono, 8.8f);
		const FLinearColor GridCol = EvalHex(34, 211, 238, 0.11f);
		for (int32 i = 0; i <= 4; ++i)
		{
			const float T = float(i) / 4.f;
			const float Y = Top + PH * (1.f - T);
			TArray<FVector2f> Line = { FVector2f(Left, Y), FVector2f(Right, Y) };
			FSlateDrawElement::MakeLines(Out, LayerId, G.ToPaintGeometry(), Line, ESlateDrawEffect::None, GridCol, false, 1.f);
			FSlateDrawElement::MakeText(Out, LayerId + 1,
				G.ToPaintGeometry(FVector2f(38.f, 14.f), FSlateLayoutTransform(FVector2f(6.f, Y - 7.f))),
				FString::Printf(TEXT("%.0f"), MaxSpd * T), AxisFont, ESlateDrawEffect::None, EvalHex(143, 178, 204, 0.9f));
		}
		for (int32 i = 0; i <= 5; ++i)
		{
			const float T = float(i) / 5.f;
			const float X = Left + PW * T;
			const FString TickStr = (DurationS < 15.f) ? FormatClock(DurationS * T) : FormatClockShort(DurationS * T);
			FSlateDrawElement::MakeText(Out, LayerId + 1,
				G.ToPaintGeometry(FVector2f(56.f, 14.f), FSlateLayoutTransform(FVector2f(X - 20.f, Bot + 6.f))),
				TickStr, AxisFont, ESlateDrawEffect::None, EvalHex(143, 178, 204, 0.9f));
		}

		if (Samples.Num() >= 2)
		{
			TArray<FVector2f> SpeedLine;
			TArray<FVector2f> AccelLine;
			SpeedLine.Reserve(Samples.Num());
			AccelLine.Reserve(Samples.Num());
			for (const FEvalSample& S : Samples)
			{
				const float X = Left + PW * FMath::Clamp(S.T / DurationS, 0.f, 1.f);
				const float YSpd = Top + PH * (1.f - FMath::Clamp(S.SpeedKmh / MaxSpd, 0.f, 1.f));
				// Map longitudinal accel [-6, +6] m/s^2 into chart vertical span
				const float YAcc = Top + PH * (1.f - FMath::Clamp((S.AccelMps2 + 6.f) / 12.f, 0.f, 1.f));
				SpeedLine.Add(FVector2f(X, YSpd));
				AccelLine.Add(FVector2f(X, YAcc));
			}
			FSlateDrawElement::MakeLines(Out, LayerId + 1, G.ToPaintGeometry(), SpeedLine, ESlateDrawEffect::None, EvalHex(34, 211, 238, 0.95f), true, 2.2f);
			// Dashed accel curve
			for (int32 i = 0; i + 1 < AccelLine.Num(); i += 2)
			{
				TArray<FVector2f> Dash = { AccelLine[i], AccelLine[i + 1] };
				FSlateDrawElement::MakeLines(Out, LayerId + 1, G.ToPaintGeometry(), Dash, ESlateDrawEffect::None, EvalHex(45, 212, 191, 0.85f), true, 1.6f);
			}
		}

		// Event dots along timeline
		for (const FEvalEvent& Ev : Events)
		{
			if (Ev.Category == 0) continue;
			const float X = Left + PW * FMath::Clamp(Ev.SimTime / DurationS, 0.f, 1.f);
			const float Y = Top + PH * (1.f - FMath::Clamp(Ev.SpeedKmh / MaxSpd, 0.f, 1.f));
			const FLinearColor DotCol = (Ev.Category == 2) ? EvalHex(248, 113, 113, 1.f) : EvalHex(245, 158, 11, 1.f);
			FSlateDrawElement::MakeBox(Out, LayerId + 2,
				G.ToPaintGeometry(FVector2f(10.f, 10.f), FSlateLayoutTransform(FVector2f(X - 5.f, Y - 5.f))),
				White, ESlateDrawEffect::None, EvalHex(3, 9, 20, 1.f));
			FSlateDrawElement::MakeBox(Out, LayerId + 3,
				G.ToPaintGeometry(FVector2f(6.f, 6.f), FSlateLayoutTransform(FVector2f(X - 3.f, Y - 3.f))),
				White, ESlateDrawEffect::None, DotCol);
		}

		// Selected event vertical playhead crosshair
		if (PlayheadT >= 0.f)
		{
			const float Xp = Left + PW * FMath::Clamp(PlayheadT / DurationS, 0.f, 1.f);
			TArray<FVector2f> Ph = { FVector2f(Xp, Top - 4.f), FVector2f(Xp, Bot) };
			FSlateDrawElement::MakeLines(Out, LayerId + 2, G.ToPaintGeometry(), Ph, ESlateDrawEffect::None, EvalHex(103, 232, 249, 0.85f), false, 1.5f);
			FSlateDrawElement::MakeText(Out, LayerId + 3,
				G.ToPaintGeometry(FVector2f(64.f, 14.f), FSlateLayoutTransform(FVector2f(FMath::Clamp(Xp - 20.f, Left, Right - 56.f), 3.f))),
				FormatClock(PlayheadT), AxisFont, ESlateDrawEffect::None, EvalHex(251, 191, 36, 1.f));
		}

		TArray<FVector2f> Border = {
			FVector2f(0.f, 0.f), FVector2f(Sz.X, 0.f), FVector2f(Sz.X, Sz.Y), FVector2f(0.f, Sz.Y), FVector2f(0.f, 0.f)
		};
		FSlateDrawElement::MakeLines(Out, LayerId + 4, G.ToPaintGeometry(), Border, ESlateDrawEffect::None, EvalHex(34, 211, 238, 0.22f), false, 1.f);
		return LayerId + 5;
	}

private:
	TArray<FEvalSample> Samples;
	TArray<FEvalEvent> Events;
	float DurationS = 1.f;
	float PlayheadT = -1.f;
};

// -------------------------------------------------------------------------- //
// Real backend artifact parser & deterministic evaluation scoring
// -------------------------------------------------------------------------- //
namespace EvalReportCompute
{
	void PopulateFromArtifacts(
		FEvalReportData& Data,
		const FString& SummaryJson,
		const FString& MetricsCsv,
		const FString& EventsJson,
		const FString& PlanJson)
	{
		// 1) summary.json
		if (!SummaryJson.IsEmpty())
		{
			TSharedPtr<FJsonObject> Root;
			const auto Reader = TJsonReaderFactory<>::Create(SummaryJson);
			if (FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid())
			{
				Root->TryGetStringField(TEXT("session_id"), Data.SessionId);
				Root->TryGetStringField(TEXT("map"), Data.MapId);
				Root->TryGetStringField(TEXT("state"), Data.State);
				Root->TryGetStringField(TEXT("stop_reason"), Data.StopReason);
				double Val = 0.0;
				if (Root->TryGetNumberField(TEXT("duration_s"), Val)) Data.DurationS = static_cast<float>(Val);
				if (Root->TryGetNumberField(TEXT("wall_clock_s"), Val)) Data.WallClockS = static_cast<float>(Val);
				if (Root->TryGetNumberField(TEXT("measured_tick_hz"), Val)) Data.MeasuredHz = static_cast<float>(Val);
				if (Root->TryGetNumberField(TEXT("target_tick_hz"), Val)) Data.TargetHz = static_cast<float>(Val);
				Root->TryGetBoolField(TEXT("degraded"), Data.bDegraded);
				Root->TryGetBoolField(TEXT("sync_lost"), Data.bSyncLost);
				const TSharedPtr<FJsonObject>* SpdObj = nullptr;
				if (Root->TryGetObjectField(TEXT("speed_kmh"), SpdObj) && SpdObj && SpdObj->IsValid())
				{
					if ((*SpdObj)->TryGetNumberField(TEXT("avg"), Val)) Data.AvgSpeedKmh = static_cast<float>(Val);
					if ((*SpdObj)->TryGetNumberField(TEXT("max"), Val)) Data.MaxSpeedKmh = static_cast<float>(Val);
				}
			}
			Data.SummaryPreview = SummaryJson.Left(3500);
		}

		// 2) plan.json
		Data.PlanPointsM.Reset();
		TArray<float> PlanArcM;
		if (!PlanJson.IsEmpty())
		{
			TSharedPtr<FJsonObject> Root;
			const auto Reader = TJsonReaderFactory<>::Create(PlanJson);
			if (FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid())
			{
				const TSharedPtr<FJsonObject>* StatsObj = nullptr;
				if (Root->TryGetObjectField(TEXT("stats"), StatsObj) && StatsObj && StatsObj->IsValid())
				{
					double Len = 0.0;
					if ((*StatsObj)->TryGetNumberField(TEXT("length_m"), Len))
					{
						Data.PlanLengthM = static_cast<float>(Len);
					}
				}
				const TArray<TSharedPtr<FJsonValue>>* Pts = nullptr;
				if (Root->TryGetArrayField(TEXT("points"), Pts) && Pts != nullptr)
				{
					for (const auto& V : *Pts)
					{
						const TSharedPtr<FJsonObject>* O = nullptr;
						if (V.IsValid() && V->TryGetObject(O) && O && O->IsValid())
						{
							double X = 0.0, Y = 0.0;
							if ((*O)->TryGetNumberField(TEXT("x"), X) && (*O)->TryGetNumberField(TEXT("y"), Y))
							{
								Data.PlanPointsM.Emplace(X, Y);
							}
						}
					}
				}
			}
		}
		if (Data.PlanPointsM.Num() >= 2)
		{
			PlanArcM.SetNum(Data.PlanPointsM.Num());
			PlanArcM[0] = 0.f;
			for (int32 i = 1; i < Data.PlanPointsM.Num(); ++i)
			{
				PlanArcM[i] = PlanArcM[i - 1] + static_cast<float>(FVector2D::Distance(Data.PlanPointsM[i - 1], Data.PlanPointsM[i]));
			}
			if (Data.PlanLengthM <= 0.1f)
			{
				Data.PlanLengthM = PlanArcM.Last();
			}
		}

		// 3) metrics.csv
		Data.Samples.Reset();
		if (!MetricsCsv.IsEmpty())
		{
			TArray<FString> Lines;
			MetricsCsv.ParseIntoArrayLines(Lines, true);
			Data.MetricsPreview.Reset();
			const int32 PreviewLines = FMath::Min(Lines.Num(), 24);
			for (int32 i = 0; i < PreviewLines; ++i)
			{
				Data.MetricsPreview += Lines[i] + TEXT("\n");
			}
			if (Lines.Num() > PreviewLines)
			{
				Data.MetricsPreview += FString::Printf(TEXT("... (共 %d 行采样数据)"), Lines.Num() - 1);
			}
			for (int32 i = 1; i < Lines.Num(); ++i)
			{
				TArray<FString> Cols;
				Lines[i].ParseIntoArray(Cols, TEXT(","), false);
				if (Cols.Num() < 10) continue;
				FEvalSample S;
				S.T = FCString::Atof(*Cols[0]);
				S.Xm = FCString::Atof(*Cols[2]);
				S.Ym = FCString::Atof(*Cols[3]);
				S.SpeedKmh = FCString::Atof(*Cols[6]);
				S.Throttle = FCString::Atof(*Cols[7]);
				S.Brake = FCString::Atof(*Cols[8]);
				S.Steer = FCString::Atof(*Cols[9]);
				Data.Samples.Add(S);
			}
		}

		// Derive real distance, accel, decel, jerk, CTE, route completion
		float Dist = 0.f;
		float MinAccel = 0.f;
		float MaxJerk = 0.f;
		float MaxCte = 0.f;
		float MaxArc = 0.f;
		float SpdSum = 0.f;
		float SpdMax = 0.f;
		for (int32 i = 0; i < Data.Samples.Num(); ++i)
		{
			FEvalSample& S = Data.Samples[i];
			SpdSum += S.SpeedKmh;
			SpdMax = FMath::Max(SpdMax, S.SpeedKmh);
			if (i > 0)
			{
				const FEvalSample& Prev = Data.Samples[i - 1];
				Dist += static_cast<float>(FVector2D::Distance(FVector2D(Prev.Xm, Prev.Ym), FVector2D(S.Xm, S.Ym)));
				const float Dt = FMath::Max(0.02f, S.T - Prev.T);
				const float DvMs = (S.SpeedKmh - Prev.SpeedKmh) / 3.6f;
				S.AccelMps2 = FMath::Clamp(DvMs / Dt, -12.f, 12.f);
				MinAccel = FMath::Min(MinAccel, S.AccelMps2);
				if (i > 1)
				{
					const float Jerk = FMath::Abs(S.AccelMps2 - Prev.AccelMps2) / Dt;
					MaxJerk = FMath::Max(MaxJerk, FMath::Min(Jerk, 40.f));
				}
			}
			if (Data.PlanPointsM.Num() >= 2)
			{
				float Cte = 0.f;
				const float Arc = ProjectOnPolyline(FVector2D(S.Xm, S.Ym), Data.PlanPointsM, PlanArcM, &Cte);
				MaxCte = FMath::Max(MaxCte, Cte);
				MaxArc = FMath::Max(MaxArc, Arc);
			}
		}
		if (Data.Samples.Num() > 0)
		{
			Data.TotalDistanceM = Dist;
			if (Data.DurationS <= 0.01f) Data.DurationS = Data.Samples.Last().T;
			if (Data.AvgSpeedKmh <= 0.01f) Data.AvgSpeedKmh = SpdSum / Data.Samples.Num();
			if (Data.MaxSpeedKmh <= 0.01f) Data.MaxSpeedKmh = SpdMax;
			Data.MaxDecelMps2 = MinAccel;
			Data.MaxJerkMps3 = MaxJerk;
			if (Data.PlanPointsM.Num() >= 2 && Data.PlanLengthM > 1.f)
			{
				Data.bHasCte = true;
				Data.MaxCteM = MaxCte;
				Data.RouteCompletionPct = FMath::Clamp((MaxArc / Data.PlanLengthM) * 100.f, 0.f, 100.f);
			}
		}

		// 4) events.json (accept either raw JSON array or {"events":[...]})
		Data.Events.Reset();
		if (!EventsJson.IsEmpty())
		{
			TArray<TSharedPtr<FJsonValue>> Arr;
			bool bParsed = false;
			if (EventsJson.TrimStart().StartsWith(TEXT("[")))
			{
				const auto Reader = TJsonReaderFactory<>::Create(EventsJson);
				bParsed = FJsonSerializer::Deserialize(Reader, Arr);
			}
			else
			{
				TSharedPtr<FJsonObject> Root;
				const auto Reader = TJsonReaderFactory<>::Create(EventsJson);
				if (FJsonSerializer::Deserialize(Reader, Root) && Root.IsValid())
				{
					const TArray<TSharedPtr<FJsonValue>>* Ptr = nullptr;
					if (Root->TryGetArrayField(TEXT("events"), Ptr) && Ptr != nullptr)
					{
						Arr = *Ptr;
						bParsed = true;
					}
				}
			}
			if (bParsed)
			{
				for (const auto& V : Arr)
				{
					const TSharedPtr<FJsonObject>* O = nullptr;
					if (!V.IsValid() || !V->TryGetObject(O) || !O || !O->IsValid()) continue;
					FEvalEvent Ev;
					double TVal = 0.0;
					if (!(*O)->TryGetNumberField(TEXT("t"), TVal)) (*O)->TryGetNumberField(TEXT("sim_time"), TVal);
					Ev.SimTime = static_cast<float>(TVal);
					if (!(*O)->TryGetStringField(TEXT("kind"), Ev.Kind)) (*O)->TryGetStringField(TEXT("type"), Ev.Kind);
					if (!(*O)->TryGetStringField(TEXT("detail"), Ev.Detail)) (*O)->TryGetStringField(TEXT("message"), Ev.Detail);
					Ev.Category = ClassifyEventKind(Ev.Kind);
					// Attach nearest sample pose so warning/violation pins land on the trajectory map.
					if (Data.Samples.Num() > 0)
					{
						int32 BestIdx = 0;
						float BestDt = FLT_MAX;
						for (int32 s = 0; s < Data.Samples.Num(); ++s)
						{
							const float Dt = FMath::Abs(Data.Samples[s].T - Ev.SimTime);
							if (Dt < BestDt) { BestDt = Dt; BestIdx = s; }
						}
						Ev.bHasPos = true;
						Ev.Xm = Data.Samples[BestIdx].Xm;
						Ev.Ym = Data.Samples[BestIdx].Ym;
						Ev.SpeedKmh = Data.Samples[BestIdx].SpeedKmh;
					}
					Data.Events.Add(Ev);
				}
			}
			Data.EventsPreview = EventsJson.Left(3500);
		}

		// Deterministic evaluation scores derived honestly from observed metrics & events.
		int32 WarnCount = 0;
		int32 ViolCount = 0;
		for (const FEvalEvent& Ev : Data.Events)
		{
			if (Ev.Category == 1) ++WarnCount;
			else if (Ev.Category == 2) ++ViolCount;
		}
		float Penalty = FMath::Pow(0.86f, float(ViolCount)) * FMath::Pow(0.96f, float(WarnCount));
		Data.InfractionPenalty = FMath::Clamp(Penalty, 0.f, 1.f);
		Data.ScoreSafety = FMath::Clamp(100 - ViolCount * 18 - WarnCount * 6 - (Data.bSyncLost ? 8 : 0), 0, 100);
		const float CtePenalty = Data.bHasCte ? FMath::Max(0.f, (Data.MaxCteM - 0.20f) * 28.f) : 0.f;
		Data.ScoreCompliance = FMath::Clamp(FMath::RoundToInt(100.f - ViolCount * 15.f - CtePenalty), 0, 100);
		const float DecelPenalty = FMath::Max(0.f, (FMath::Abs(Data.MaxDecelMps2) - 2.5f) * 7.f);
		const float JerkPenalty = FMath::Max(0.f, (Data.MaxJerkMps3 - 2.0f) * 4.f);
		Data.ScoreComfort = FMath::Clamp(FMath::RoundToInt(100.f - DecelPenalty - JerkPenalty), 0, 100);
		const float SpdRatio = FMath::Clamp(Data.AvgSpeedKmh / 35.f, 0.f, 1.f);
		Data.ScoreEfficiency = FMath::Clamp(FMath::RoundToInt(Data.RouteCompletionPct * 0.6f + SpdRatio * 40.f), 0, 100);
		Data.ScoreComposite = FMath::Clamp(
			(Data.ScoreSafety * 0.35f + Data.ScoreCompliance * 0.25f + Data.ScoreComfort * 0.20f + Data.ScoreEfficiency * 0.20f) * (0.5f + 0.5f * Data.InfractionPenalty),
			0.f, 100.f);
		const bool bCompleted = (Data.StopReason == TEXT("arrived")) || !Data.bHasCte || Data.RouteCompletionPct >= 80.f;
		Data.bPassed = (ViolCount == 0 && Data.ScoreComposite >= 70.f && bCompleted);
		if (ViolCount > 0)
		{
			Data.Verdict = TEXT("未通过 FAIL");
		}
		else if (!bCompleted)
		{
			Data.Verdict = TEXT("未完成 INCOMPLETE");
		}
		else
		{
			Data.Verdict = Data.bPassed ? TEXT("通过 PASS") : TEXT("待复盘 REVIEW");
		}

		Data.RecorderInfo = FString::Printf(
			TEXT("CARLA RECORDER :: %s\n会话 ID：%s\n地图：%s | 时长：%s | 采样数：%d\n输出目录：%s\n提示：可使用 rec.log 在回放模式中复现本次 3D 轨迹。"),
			*Data.StopReason, *Data.SessionId, *Data.MapId, *FormatClock(Data.DurationS), Data.Samples.Num(), *Data.OutputDir);
	}
} // namespace EvalReportCompute

// -------------------------------------------------------------------------- //
// SEvaluationReportView
// -------------------------------------------------------------------------- //
void SEvaluationReportView::Construct(const FArguments& InArgs)
{
	OnReturnConfig = InArgs._OnReturnConfig;
	OnRerun = InArgs._OnRerun;
	OnExportReport = InArgs._OnExportReport;
	OnToggleFullscreen = InArgs._OnToggleFullscreen;

	auto MakeKpiCard = [](const FString& Label, TSharedPtr<STextBlock>& MainVal, const FString& MainDefault,
		const FLinearColor& MainColor, TSharedRef<SWidget> RightWidget) -> TSharedRef<SWidget>
	{
		return SNew(SHoloEvalPanel)
			.Chamfer(10.f)
			.Padding(FMargin(14.f, 10.f))
			.DrawBrackets(true)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot()
				.FillWidth(1.f)
				.VAlign(VAlign_Center)
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot()
					.AutoHeight()
					[
						SNew(STextBlock)
						.Text(FText::FromString(Label))
						.Font(EvalFont(EEvalFontRole::Sans, 10.5f))
						.ColorAndOpacity(EvalHex(143, 178, 204, 1.f))
					]
					+ SVerticalBox::Slot()
					.AutoHeight()
					.Padding(FMargin(0.f, 2.f, 0.f, 0.f))
					[
						SAssignNew(MainVal, STextBlock)
						.Text(FText::FromString(MainDefault))
						.Font(EvalFont(EEvalFontRole::Mono, 19.f, true))
						.ColorAndOpacity(MainColor)
					]
				]
				+ SHorizontalBox::Slot()
				.AutoWidth()
				.VAlign(VAlign_Center)
				[
					RightWidget
				]
			];
	};

	auto MakeBarRow = [this](const FString& Label, int32 SlotIdx, TSharedPtr<STextBlock>& ValOut,
		TSharedPtr<SBorder>& FillBorderOut, const FLinearColor& BarCol) -> TSharedRef<SWidget>
	{
		return SNew(SVerticalBox)
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f)
				[
					SNew(STextBlock)
					.Text(FText::FromString(Label))
					.Font(EvalFont(EEvalFontRole::Sans, 11.f, false))
					.ColorAndOpacity(EvalHex(238, 248, 255, 1.f))
				]
				+ SHorizontalBox::Slot().AutoWidth()
				[
					SAssignNew(ValOut, STextBlock)
					.Text(FText::FromString(TEXT("-- / 100")))
					.Font(EvalFont(EEvalFontRole::Mono, 11.f, true))
					.ColorAndOpacity(BarCol)
				]
			]
			+ SVerticalBox::Slot()
			.AutoHeight()
			.Padding(FMargin(0.f, 4.f, 0.f, 0.f))
			[
				SNew(SBox)
				.HeightOverride(8.f)
				[
					SNew(SBorder)
					.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
					.BorderBackgroundColor(EvalHex(4, 16, 30, 0.85f))
					.Padding(0.f)
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot()
						.FillWidth(TAttribute<float>::CreateLambda([this, SlotIdx]() { return FMath::Clamp(ScoreBarPct[SlotIdx], 0.f, 1.f); }))
						[
							SAssignNew(FillBorderOut, SBorder)
							.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
							.BorderBackgroundColor(BarCol)
							.Padding(0.f)
						]
						+ SHorizontalBox::Slot()
						.FillWidth(TAttribute<float>::CreateLambda([this, SlotIdx]() { return FMath::Max(0.f, 1.f - FMath::Clamp(ScoreBarPct[SlotIdx], 0.f, 1.f)); }))
						[
							SNew(SSpacer)
						]
					]
				]
			];
	};

	auto MakeLimitTile = [this](const FString& Label, TSharedPtr<STextBlock>& ValOut, const FLinearColor& ValCol) -> TSharedRef<SWidget>
	{
		TSharedPtr<FSlateBrush> Brush = MakeShared<FSlateRoundedBoxBrush>(EvalHex(7, 20, 36, 0.90f), 2.f, EvalHex(34, 211, 238, 0.22f), 1.f);
		StaticBrushes.Add(Brush);
		return SNew(SBorder)
			.BorderImage(Brush.Get())
			.Padding(FMargin(12.f, 7.f))
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
				[
					SNew(STextBlock)
					.Text(FText::FromString(Label))
					.Font(EvalFont(EEvalFontRole::Sans, 10.5f))
					.ColorAndOpacity(EvalHex(207, 227, 242, 1.f))
				]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
				[
					SAssignNew(ValOut, STextBlock)
					.Text(FText::FromString(TEXT("--")))
					.Font(EvalFont(EEvalFontRole::Mono, 11.5f, true))
					.ColorAndOpacity(ValCol)
				]
			];
	};
	TSharedPtr<FSlateBrush> RunBadgeBrush = MakeShared<FSlateRoundedBoxBrush>(EvalHex(7, 20, 36, 0.92f), 2.f, EvalHex(34, 211, 238, 0.30f), 1.f);
	TSharedPtr<FSlateBrush> StatusPillBrush = MakeShared<FSlateRoundedBoxBrush>(EvalHex(8, 48, 46, 0.92f), 2.f, EvalHex(45, 212, 191, 0.85f), 1.f);
	TSharedPtr<FSlateBrush> VerdictInitBrush = MakeShared<FSlateRoundedBoxBrush>(EvalHex(8, 48, 46, 0.90f), 2.f, EvalHex(45, 212, 191, 0.75f), 1.f);
	TSharedPtr<FSlateBrush> PreviewBoxBrush = MakeShared<FSlateRoundedBoxBrush>(EvalHex(4, 16, 30, 0.96f), 2.f, EvalHex(34, 211, 238, 0.25f), 1.f);
	TSharedPtr<FSlateBrush> ToastBgBrush = MakeShared<FSlateRoundedBoxBrush>(EvalHex(7, 20, 36, 0.95f), 3.f, EvalHex(103, 232, 249, 0.72f), 1.2f);
	StaticBrushes.Append({ RunBadgeBrush, StatusPillBrush, VerdictInitBrush, PreviewBoxBrush, ToastBgBrush });

	ChildSlot
	[
		SNew(SOverlay)
		// Background obsidian grid
		+ SOverlay::Slot()
		[
			SNew(SHoloEvalBackdrop)
		]
		// Main Scheme B layout
		+ SOverlay::Slot()
		[
			SNew(SVerticalBox)
			// ---------------- 1. Canopy Top Bar (1920 x 86) ----------------
			+ SVerticalBox::Slot()
			.AutoHeight()
			[
				SNew(SBox)
				.HeightOverride(86.f)
				[
					SNew(SOverlay)
					+ SOverlay::Slot()
					[
						SNew(SHoloEvalHeaderArch)
					]
					// Left run identity
					+ SOverlay::Slot()
					.HAlign(HAlign_Left)
					.VAlign(VAlign_Top)
					.Padding(FMargin(24.f, 16.f, 0.f, 0.f))
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
						[
							SNew(SBorder)
							.BorderImage(RunBadgeBrush.Get())
							.Padding(FMargin(10.f, 4.f))
							[
								SAssignNew(RunBadgeText, STextBlock)
								.Text(FText::FromString(TEXT("SIM-RUN #--")))
								.Font(EvalFont(EEvalFontRole::Mono, 10.f, false, false, false, 12))
								.ColorAndOpacity(EvalHex(143, 178, 204, 1.f))
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(12.f, 0.f, 0.f, 0.f))
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("MODE  DEEP-REVIEW")))
							.Font(EvalFont(EEvalFontRole::Mono, 9.5f, true, false, false, 14))
							.ColorAndOpacity(EvalHex(34, 211, 238, 0.95f))
						]
					]
					// Center arch title + live status pill
					+ SOverlay::Slot()
					.HAlign(HAlign_Center)
					.VAlign(VAlign_Top)
					.Padding(FMargin(0.f, 11.f, 0.f, 0.f))
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().HAlign(HAlign_Center).AutoHeight()
						[
							SNew(STextBlock)
							.Text(FText::FromString(TEXT("CARLA 自动驾驶云端仿真测试中心")))
							.Font(EvalFont(EEvalFontRole::Display, 18.f, true, true, false, 32))
							.ColorAndOpacity(FLinearColor::White)
						]
						+ SVerticalBox::Slot().HAlign(HAlign_Center).AutoHeight().Padding(FMargin(0.f, 4.f, 0.f, 0.f))
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
							[
								SAssignNew(StatusPillBorder, SBorder)
								.BorderImage(StatusPillBrush.Get())
								.Padding(FMargin(8.f, 2.f))
								[
									SAssignNew(StatusPillText, STextBlock)
									.Text(FText::FromString(TEXT("评估生成中…")))
									.Font(EvalFont(EEvalFontRole::Mono, 9.f, true, false, false, 12))
									.ColorAndOpacity(EvalHex(45, 212, 191, 1.f))
								]
							]
							+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(10.f, 0.f, 0.f, 0.f))
							[
								SAssignNew(MetaLineText, STextBlock)
								.Text(FText::FromString(TEXT("--")))
								.Font(EvalFont(EEvalFontRole::Mono, 10.f))
								.ColorAndOpacity(EvalHex(207, 227, 242, 1.f))
							]
						]
					]
					// Right wing actions
					+ SOverlay::Slot()
					.HAlign(HAlign_Right)
					.VAlign(VAlign_Top)
					.Padding(FMargin(0.f, 14.f, 24.f, 0.f))
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 8.f, 0.f))
						[
							SNew(SButton)
							.ButtonStyle(&EvalGhostBtnStyle())
							.ContentPadding(FMargin(12.f, 6.f))
							.Cursor(EMouseCursor::Hand)
							.IsFocusable(false)
							.ToolTipText(FText::FromString(TEXT("切换 16:9 全屏模式 [F11]")))
							.OnClicked_Lambda([this]() { OnToggleFullscreen.ExecuteIfBound(); return FReply::Handled(); })
							[
								SAssignNew(FullscreenBtnText, STextBlock)
								.Text(FText::FromString(TEXT("全屏 16:9")))
								.Font(EvalFont(EEvalFontRole::Sans, 10.5f, true))
								.ColorAndOpacity(EvalHex(103, 232, 249, 1.f))
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 8.f, 0.f))
						[
							SNew(SButton)
							.ButtonStyle(&EvalPrimaryBtnStyle())
							.ContentPadding(FMargin(14.f, 6.f))
							.Cursor(EMouseCursor::Hand)
							.IsFocusable(false)
							.ToolTipText(FText::FromString(TEXT("打开本次仿真的归档输出目录")))
							.OnClicked_Lambda([this]() { OnExportReport.ExecuteIfBound(); return FReply::Handled(); })
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("导出报告")))
								.Font(EvalFont(EEvalFontRole::Sans, 10.5f, true))
								.ColorAndOpacity(EvalHex(255, 255, 255, 1.f))
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 8.f, 0.f))
						[
							SNew(SButton)
							.ButtonStyle(&EvalGhostBtnStyle())
							.ContentPadding(FMargin(14.f, 6.f))
							.Cursor(EMouseCursor::Hand)
							.IsFocusable(false)
							.ToolTipText(FText::FromString(TEXT("使用当前配置重新启动仿真")))
							.OnClicked_Lambda([this]() { OnRerun.ExecuteIfBound(); return FReply::Handled(); })
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("重新运行")))
								.Font(EvalFont(EEvalFontRole::Sans, 10.5f, true))
								.ColorAndOpacity(EvalHex(238, 248, 255, 1.f))
							]
						]
						+ SHorizontalBox::Slot().AutoWidth()
						[
							SNew(SButton)
							.ButtonStyle(&EvalGhostBtnStyle())
							.ContentPadding(FMargin(14.f, 6.f))
							.Cursor(EMouseCursor::Hand)
							.IsFocusable(false)
							.ToolTipText(FText::FromString(TEXT("返回配置座舱 [Esc]")))
							.OnClicked_Lambda([this]() { OnReturnConfig.ExecuteIfBound(); return FReply::Handled(); })
							[
								SNew(STextBlock)
								.Text(FText::FromString(TEXT("返回配置座舱")))
								.Font(EvalFont(EEvalFontRole::Sans, 10.5f))
								.ColorAndOpacity(EvalHex(194, 220, 240, 1.f))
							]
						]
					]
				]
			]
			// ---------------- 2. Main Body ----------------
			+ SVerticalBox::Slot()
			.FillHeight(1.f)
			.Padding(FMargin(24.f, 4.f, 24.f, 16.f))
			[
				SNew(SVerticalBox)
				// Row A: 6-cell KPI Strip
				+ SVerticalBox::Slot()
				.AutoHeight()
				.Padding(FMargin(0.f, 0.f, 0.f, 12.f))
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 10.f, 0.f))
					[
						MakeKpiCard(TEXT("综合评分"), KpiCompositeText, TEXT("-- / 100"), EvalHex(255, 255, 255, 1.f),
							SAssignNew(KpiVerdictBorder, SBorder)
							.BorderImage(VerdictInitBrush.Get())
							.Padding(FMargin(8.f, 3.f))
							[
								SAssignNew(KpiVerdictText, STextBlock)
								.Text(FText::FromString(TEXT("待评估")))
								.Font(EvalFont(EEvalFontRole::Mono, 9.5f, true))
								.ColorAndOpacity(EvalHex(45, 212, 191, 1.f))
							])
					]
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 10.f, 0.f))
					[
						MakeKpiCard(TEXT("路线完成率"), KpiCompletionText, TEXT("--%"), EvalHex(45, 212, 191, 1.f),
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
							[ SNew(STextBlock).Text(FText::FromString(TEXT("扣分系数"))).Font(EvalFont(EEvalFontRole::Sans, 9.f)).ColorAndOpacity(EvalHex(143, 178, 204, 1.f)) ]
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
							[ SAssignNew(KpiPenaltyText, STextBlock).Text(FText::FromString(TEXT("--"))).Font(EvalFont(EEvalFontRole::Mono, 11.f, true)).ColorAndOpacity(EvalHex(103, 232, 249, 1.f)) ])
					]
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 10.f, 0.f))
					[
						MakeKpiCard(TEXT("安全评分"), KpiSafetyText, TEXT("--"), EvalHex(45, 212, 191, 1.f),
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
							[ SNew(STextBlock).Text(FText::FromString(TEXT("最小 TTC"))).Font(EvalFont(EEvalFontRole::Sans, 9.f)).ColorAndOpacity(EvalHex(143, 178, 204, 1.f)) ]
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
							[ SAssignNew(KpiTtcSubText, STextBlock).Text(FText::FromString(TEXT("--"))).Font(EvalFont(EEvalFontRole::Mono, 11.f, true)).ColorAndOpacity(EvalHex(207, 227, 242, 1.f)) ])
					]
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 10.f, 0.f))
					[
						MakeKpiCard(TEXT("合规评分"), KpiComplianceText, TEXT("--"), EvalHex(103, 232, 249, 1.f),
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
							[ SNew(STextBlock).Text(FText::FromString(TEXT("最大 CTE"))).Font(EvalFont(EEvalFontRole::Sans, 9.f)).ColorAndOpacity(EvalHex(143, 178, 204, 1.f)) ]
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
							[ SAssignNew(KpiCteSubText, STextBlock).Text(FText::FromString(TEXT("--"))).Font(EvalFont(EEvalFontRole::Mono, 11.f, true)).ColorAndOpacity(EvalHex(207, 227, 242, 1.f)) ])
					]
					+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 10.f, 0.f))
					[
						MakeKpiCard(TEXT("舒适度评分"), KpiComfortText, TEXT("--"), EvalHex(34, 211, 238, 1.f),
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
							[ SNew(STextBlock).Text(FText::FromString(TEXT("最大减速度"))).Font(EvalFont(EEvalFontRole::Sans, 9.f)).ColorAndOpacity(EvalHex(143, 178, 204, 1.f)) ]
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
							[ SAssignNew(KpiDecelSubText, STextBlock).Text(FText::FromString(TEXT("--"))).Font(EvalFont(EEvalFontRole::Mono, 11.f, true)).ColorAndOpacity(EvalHex(251, 191, 36, 1.f)) ])
					]
					+ SHorizontalBox::Slot().FillWidth(1.f)
					[
						MakeKpiCard(TEXT("效率评分"), KpiEfficiencyText, TEXT("--"), EvalHex(255, 255, 255, 1.f),
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
							[ SAssignNew(KpiDistSpeedText, STextBlock).Text(FText::FromString(TEXT("-- m · -- km/h"))).Font(EvalFont(EEvalFontRole::Mono, 9.2f)).ColorAndOpacity(EvalHex(207, 227, 242, 1.f)) ]
							+ SVerticalBox::Slot().AutoHeight().HAlign(HAlign_Right)
							[ SAssignNew(KpiDurationSubText, STextBlock).Text(FText::FromString(TEXT("时长 --"))).Font(EvalFont(EEvalFontRole::Mono, 9.2f)).ColorAndOpacity(EvalHex(34, 211, 238, 1.f)) ])
					]
				]
				// Row B: Middle Asymmetric Split (8 cols Transparent Live 3D Route Map + 4 cols Scores/Limits)
				+ SVerticalBox::Slot()
				.FillHeight(0.615f)
				.Padding(FMargin(0.f, 0.f, 0.f, 12.f))
				[
					SNew(SHorizontalBox)
					// 01 / 全息轨迹与事件点位复盘 (transparent live 3D map viewfinder)
					+ SHorizontalBox::Slot().FillWidth(2.f).Padding(FMargin(0.f, 0.f, 14.f, 0.f))
					[
						SNew(SHoloEvalPanel)
						.DrawGrid(false)
						.FillAlphaTop(0.0f)
						.FillAlphaBot(0.0f)
						.HeaderBarHeight(48.f)
						.HeaderBarAlpha(0.72f)
						.Padding(FMargin(16.f, 10.f, 16.f, 12.f))
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
							[
								MakeEvalSectionHeader(TEXT("01"), TEXT("全息轨迹与事件点位复盘"),
									SNew(SHorizontalBox)
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 12.f, 0.f))
									[ SNew(STextBlock).Text(FText::FromString(TEXT("— 规划路径"))).Font(EvalFont(EEvalFontRole::Sans, 9.5f)).ColorAndOpacity(EvalHex(34, 211, 238, 1.f)) ]
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 12.f, 0.f))
									[ SNew(STextBlock).Text(FText::FromString(TEXT("— 实车轨迹"))).Font(EvalFont(EEvalFontRole::Sans, 9.5f)).ColorAndOpacity(EvalHex(180, 245, 255, 1.f)) ]
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 12.f, 0.f))
									[ SAssignNew(TrajLegendWarnText, STextBlock).Text(FText::FromString(TEXT("◆ 告警 (0)"))).Font(EvalFont(EEvalFontRole::Sans, 9.5f)).ColorAndOpacity(EvalHex(251, 191, 36, 1.f)) ]
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 12.f, 0.f))
									[ SAssignNew(TrajLegendViolText, STextBlock).Text(FText::FromString(TEXT("■ 违规 (0)"))).Font(EvalFont(EEvalFontRole::Sans, 9.5f)).ColorAndOpacity(EvalHex(248, 113, 113, 1.f)) ]
									+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center)
									[
										SAssignNew(TrajModeBtn, SButton)
										.ButtonStyle(&EvalFilterBtnStyle(true, -1))
										.ContentPadding(FMargin(9.f, 2.f))
										.Cursor(EMouseCursor::Hand)
										.IsFocusable(false)
										.ToolTipText(FText::FromString(TEXT("在「3D 实景航拍」与「2D 矢量轨迹」视图间切换")))
										.OnClicked_Lambda([this]() { SetTrajectory3DMode(!bTraj3DMode); return FReply::Handled(); })
										[
											SAssignNew(TrajModeBtnText, STextBlock)
											.Text(FText::FromString(TEXT("3D 实景")))
											.Font(EvalFont(EEvalFontRole::Mono, 9.f, true))
											.ColorAndOpacity(FLinearColor::White)
										]
									],
									&TrajTitleText)
							]
							+ SVerticalBox::Slot().FillHeight(1.f)
							[
								SAssignNew(TrajectoryPlot, SHoloTrajectoryPlot)
								.OnSelectEvent_Lambda([this](int32 Idx) { SelectEvent(Idx); })
							]
						]
					]
					// 02 / 四维评分与动力学极限
					+ SHorizontalBox::Slot().FillWidth(1.f)
					[
						SNew(SHoloEvalPanel)
						[
							SNew(SVerticalBox)
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 12.f))
							[
								MakeEvalSectionHeader(TEXT("02"), TEXT("四维评分与动力学极限"),
									SNew(STextBlock).Text(FText::FromString(TEXT("LIMITS")))
									.Font(EvalFont(EEvalFontRole::Mono, 9.5f, true, false, false, 14))
									.ColorAndOpacity(EvalHex(143, 178, 204, 1.f)))
							]
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
							[ MakeBarRow(TEXT("安全评分"), 0, BarSafetyVal, BarSafetyColor, EvalHex(45, 212, 191, 1.f)) ]
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
							[ MakeBarRow(TEXT("合规评分"), 1, BarComplianceVal, BarComplianceColor, EvalHex(103, 232, 249, 1.f)) ]
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
							[ MakeBarRow(TEXT("舒适度评分"), 2, BarComfortVal, BarComfortColor, EvalHex(34, 211, 238, 1.f)) ]
							+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 16.f))
							[ MakeBarRow(TEXT("效率评分"), 3, BarEfficiencyVal, BarEfficiencyColor, EvalHex(180, 245, 255, 1.f)) ]
							+ SVerticalBox::Slot().FillHeight(1.f).VAlign(VAlign_Bottom)
							[
								SNew(SVerticalBox)
								+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
								[
									SNew(STextBlock).Text(FText::FromString(TEXT("核心动力学遥测极限值")))
									.Font(EvalFont(EEvalFontRole::Sans, 9.5f, true, false, false, 12))
									.ColorAndOpacity(EvalHex(143, 178, 204, 1.f))
								]
								+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
								[ MakeLimitTile(TEXT("最小碰撞时间 TTC"), LimTtcText, EvalHex(45, 212, 191, 1.f)) ]
								+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
								[ MakeLimitTile(TEXT("最小车头时距 THW"), LimThwText, EvalHex(251, 191, 36, 1.f)) ]
								+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
								[ MakeLimitTile(TEXT("最大横向误差 CTE"), LimCteText, EvalHex(103, 232, 249, 1.f)) ]
								+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 6.f))
								[ MakeLimitTile(TEXT("最大减速度"), LimDecelText, EvalHex(245, 158, 11, 1.f)) ]
								+ SVerticalBox::Slot().AutoHeight()
								[ MakeLimitTile(TEXT("最大纵向加加速度 Jerk"), LimJerkText, EvalHex(238, 248, 255, 1.f)) ]
							]
						]
					]
				]
				// Row C: Bottom Dual 50/50 Split (Telemetry Curve + Event Table & Export Bar)
				+ SVerticalBox::Slot()
				.FillHeight(0.385f)
				[
					SNew(SHorizontalBox)
						// 03 / 时序遥测曲线
						+ SHorizontalBox::Slot().FillWidth(1.f).Padding(FMargin(0.f, 0.f, 14.f, 0.f))
						[
							SNew(SHoloEvalPanel)
							[
								SNew(SVerticalBox)
								+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
								[
									MakeEvalSectionHeader(TEXT("03"), TEXT("时序遥测曲线"),
										SNew(SHorizontalBox)
										+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 14.f, 0.f))
										[ SNew(STextBlock).Text(FText::FromString(TEXT("— 车速 (km/h)"))).Font(EvalFont(EEvalFontRole::Sans, 9.5f)).ColorAndOpacity(EvalHex(34, 211, 238, 1.f)) ]
										+ SHorizontalBox::Slot().AutoWidth()
										[ SNew(STextBlock).Text(FText::FromString(TEXT("-- 纵向加速度"))).Font(EvalFont(EEvalFontRole::Sans, 9.5f)).ColorAndOpacity(EvalHex(45, 212, 191, 1.f)) ],
										&TelemetryTitleText)
								]
								+ SVerticalBox::Slot().FillHeight(1.f)
								[
									SAssignNew(TelemetryPlot, SHoloTelemetryPlot)
								]
							]
						]
						// 04 / 事件回溯表与数据导出
						+ SHorizontalBox::Slot().FillWidth(1.f)
						[
							SNew(SHoloEvalPanel)
							[
								SNew(SVerticalBox)
								+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
								[
									MakeEvalSectionHeader(TEXT("04"), TEXT("事件回溯表与数据导出"),
										SNew(SHorizontalBox)
										+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 5.f, 0.f))
										[
											SAssignNew(FilterAllBtn, SButton).ButtonStyle(&EvalFilterBtnStyle(true, -1)).ContentPadding(FMargin(8.f, 3.f)).Cursor(EMouseCursor::Hand).IsFocusable(false)
											.OnClicked_Lambda([this]() { SetFilterCategory(-1); return FReply::Handled(); })
											[ SAssignNew(FilterAllText, STextBlock).Text(FText::FromString(TEXT("全部 (0)"))).Font(EvalFont(EEvalFontRole::Sans, 9.f)).ColorAndOpacity(EvalHex(255, 255, 255, 1.f)) ]
										]
										+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 5.f, 0.f))
										[
											SAssignNew(FilterWarnBtn, SButton).ButtonStyle(&EvalFilterBtnStyle(false, 1)).ContentPadding(FMargin(8.f, 3.f)).Cursor(EMouseCursor::Hand).IsFocusable(false)
											.OnClicked_Lambda([this]() { SetFilterCategory(1); return FReply::Handled(); })
											[ SAssignNew(FilterWarnText, STextBlock).Text(FText::FromString(TEXT("告警 (0)"))).Font(EvalFont(EEvalFontRole::Sans, 9.f)).ColorAndOpacity(EvalHex(251, 191, 36, 1.f)) ]
										]
										+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 5.f, 0.f))
										[
											SAssignNew(FilterViolBtn, SButton).ButtonStyle(&EvalFilterBtnStyle(false, 2)).ContentPadding(FMargin(8.f, 3.f)).Cursor(EMouseCursor::Hand).IsFocusable(false)
											.OnClicked_Lambda([this]() { SetFilterCategory(2); return FReply::Handled(); })
											[ SAssignNew(FilterViolText, STextBlock).Text(FText::FromString(TEXT("违规 (0)"))).Font(EvalFont(EEvalFontRole::Sans, 9.f)).ColorAndOpacity(EvalHex(248, 113, 113, 1.f)) ]
										]
										+ SHorizontalBox::Slot().AutoWidth()
										[
											SAssignNew(FilterSysBtn, SButton).ButtonStyle(&EvalFilterBtnStyle(false, 0)).ContentPadding(FMargin(8.f, 3.f)).Cursor(EMouseCursor::Hand).IsFocusable(false)
											.OnClicked_Lambda([this]() { SetFilterCategory(0); return FReply::Handled(); })
											[ SAssignNew(FilterSysText, STextBlock).Text(FText::FromString(TEXT("系统 (0)"))).Font(EvalFont(EEvalFontRole::Sans, 9.f)).ColorAndOpacity(EvalHex(143, 178, 204, 1.f)) ]
										])
								]
								+ SVerticalBox::Slot().FillHeight(1.f)
								[
									SNew(SScrollBox)
									.ScrollBarStyle(&EvalScrollBarStyle())
									.ScrollBarThickness(FVector2f(5.f, 5.f))
									+ SScrollBox::Slot()
									[
										SAssignNew(EventListBox, SVerticalBox)
									]
								]
								// Bottom data export bar
								+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 8.f, 0.f, 0.f))
								[
									SNew(SBorder)
									.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
									.BorderBackgroundColor(EvalHex(34, 211, 238, 0.12f))
									.Padding(FMargin(0.f, 1.f, 0.f, 0.f))
									[
										SNew(SBorder)
										.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
										.BorderBackgroundColor(EvalHex(4, 11, 22, 0.55f))
										.Padding(FMargin(0.f, 7.f, 0.f, 0.f))
										[
											SNew(SHorizontalBox)
											+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
											[
												SNew(STextBlock).Text(FText::FromString(TEXT("仿真数据导出：")))
												.Font(EvalFont(EEvalFontRole::Sans, 9.5f))
												.ColorAndOpacity(EvalHex(143, 178, 204, 1.f))
											]
											+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 6.f, 0.f))
											[
												SNew(SButton).ButtonStyle(&EvalGhostBtnStyle()).ContentPadding(FMargin(9.f, 4.f)).Cursor(EMouseCursor::Hand).IsFocusable(false)
												.OnClicked_Lambda([this]() { OpenPreview(TEXT("summary.json"), Data.SummaryPreview); return FReply::Handled(); })
												[ SNew(STextBlock).Text(FText::FromString(TEXT("summary.json"))).Font(EvalFont(EEvalFontRole::Mono, 9.f)).ColorAndOpacity(EvalHex(103, 232, 249, 1.f)) ]
											]
											+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 6.f, 0.f))
											[
												SNew(SButton).ButtonStyle(&EvalGhostBtnStyle()).ContentPadding(FMargin(9.f, 4.f)).Cursor(EMouseCursor::Hand).IsFocusable(false)
												.OnClicked_Lambda([this]() { OpenPreview(TEXT("metrics.csv"), Data.MetricsPreview); return FReply::Handled(); })
												[ SNew(STextBlock).Text(FText::FromString(TEXT("metrics.csv"))).Font(EvalFont(EEvalFontRole::Mono, 9.f)).ColorAndOpacity(EvalHex(103, 232, 249, 1.f)) ]
											]
											+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 6.f, 0.f))
											[
												SNew(SButton).ButtonStyle(&EvalGhostBtnStyle()).ContentPadding(FMargin(9.f, 4.f)).Cursor(EMouseCursor::Hand).IsFocusable(false)
												.OnClicked_Lambda([this]() { OpenPreview(TEXT("events.json"), Data.EventsPreview); return FReply::Handled(); })
												[ SNew(STextBlock).Text(FText::FromString(TEXT("events.json"))).Font(EvalFont(EEvalFontRole::Mono, 9.f)).ColorAndOpacity(EvalHex(103, 232, 249, 1.f)) ]
											]
											+ SHorizontalBox::Slot().AutoWidth()
											[
												SNew(SButton).ButtonStyle(&EvalPrimaryBtnStyle()).ContentPadding(FMargin(11.f, 4.f)).Cursor(EMouseCursor::Hand).IsFocusable(false)
												.OnClicked_Lambda([this]() { OpenPreview(TEXT("rec.log 仿真回放"), Data.RecorderInfo); return FReply::Handled(); })
												[ SNew(STextBlock).Text(FText::FromString(TEXT("▶ rec.log 仿真回放"))).Font(EvalFont(EEvalFontRole::Mono, 9.f, true)).ColorAndOpacity(FLinearColor::White) ]
											]
										]
									]
								]
							]
						]
					]
				]
		]
		// Inline artifact preview modal (matches PostSimReportB #previewModal)
		+ SOverlay::Slot()
		[
			SAssignNew(PreviewModal, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(FCoreStyle::Get().GetBrush("WhiteBrush"))
			.BorderBackgroundColor(EvalHex(3, 9, 20, 0.65f))
			.HAlign(HAlign_Center)
			.VAlign(VAlign_Center)
			[
				SNew(SBox)
				.WidthOverride(760.f)
				[
					SNew(SHoloEvalPanel)
					.Padding(FMargin(20.f, 16.f))
					[
						SNew(SVerticalBox)
						+ SVerticalBox::Slot().AutoHeight().Padding(FMargin(0.f, 0.f, 0.f, 10.f))
						[
							SNew(SHorizontalBox)
							+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
							[
								SAssignNew(PreviewTitleText, STextBlock)
								.Font(EvalFont(EEvalFontRole::Mono, 13.f, true))
								.ColorAndOpacity(EvalHex(103, 232, 249, 1.f))
							]
							+ SHorizontalBox::Slot().AutoWidth().Padding(FMargin(0.f, 0.f, 8.f, 0.f))
							[
								SNew(SButton).ButtonStyle(&EvalPrimaryBtnStyle()).ContentPadding(FMargin(10.f, 4.f)).Cursor(EMouseCursor::Hand).IsFocusable(false)
								.OnClicked_Lambda([this]() { OnExportReport.ExecuteIfBound(); return FReply::Handled(); })
								[ SNew(STextBlock).Text(FText::FromString(TEXT("打开目录"))).Font(EvalFont(EEvalFontRole::Sans, 9.5f, true)).ColorAndOpacity(FLinearColor::White) ]
							]
							+ SHorizontalBox::Slot().AutoWidth()
							[
								SNew(SButton).ButtonStyle(&EvalGhostBtnStyle()).ContentPadding(FMargin(10.f, 4.f)).Cursor(EMouseCursor::Hand).IsFocusable(false)
								.OnClicked_Lambda([this]() { ClosePreview(); return FReply::Handled(); })
								[ SNew(STextBlock).Text(FText::FromString(TEXT("关闭 ESC"))).Font(EvalFont(EEvalFontRole::Mono, 9.5f)).ColorAndOpacity(EvalHex(207, 227, 242, 1.f)) ]
							]
						]
						+ SVerticalBox::Slot().AutoHeight()
						[
							SNew(SBox)
							.MaxDesiredHeight(380.f)
							[
								SNew(SBorder)
								.BorderImage(PreviewBoxBrush.Get())
								.Padding(FMargin(12.f))
								[
									SNew(SScrollBox)
									.ScrollBarStyle(&EvalScrollBarStyle())
									+ SScrollBox::Slot()
									[
										SAssignNew(PreviewBodyText, STextBlock)
										.Font(EvalFont(EEvalFontRole::Mono, 9.5f))
										.ColorAndOpacity(EvalHex(207, 227, 242, 1.f))
										.AutoWrapText(true)
									]
								]
							]
						]
					]
				]
			]
		]
		// Bottom center toast
		+ SOverlay::Slot()
		.HAlign(HAlign_Center)
		.VAlign(VAlign_Bottom)
		.Padding(FMargin(0.f, 0.f, 0.f, 24.f))
		[
			SAssignNew(ToastBorder, SBorder)
			.Visibility(EVisibility::Collapsed)
			.BorderImage(ToastBgBrush.Get())
			.Padding(FMargin(18.f, 8.f))
			[
				SAssignNew(ToastText, STextBlock)
				.Font(EvalFont(EEvalFontRole::Sans, 10.5f, true))
				.ColorAndOpacity(FLinearColor::White)
			]
		]
	];
}

void SEvaluationReportView::SetLoading(const FSessionStatus& Status, const FString& AlgoName)
{
	ClosePreview();
	FilterCategory = -1;
	SelectedEventIndex = INDEX_NONE;
	Data = FEvalReportData();
	Data.SessionId = Status.Id;
	Data.MapId = Status.MapId;
	Data.AlgoName = AlgoName;
	Data.State = Status.State;
	Data.DurationS = Status.SimTime;
	Data.OutputDir = Status.OutputDir;

	const FString ShortId = Status.Id.Len() > 14 ? Status.Id.Left(14) : Status.Id;
	if (RunBadgeText.IsValid()) RunBadgeText->SetText(FText::FromString(FString::Printf(TEXT("SIM-RUN #%s"), *ShortId)));
	if (StatusPillText.IsValid()) StatusPillText->SetText(FText::FromString(TEXT("评估生成中…")));
	if (MetaLineText.IsValid()) MetaLineText->SetText(FText::FromString(FString::Printf(TEXT("%s · %s · %s"), *Status.MapId, *AlgoName, *FormatClock(Status.SimTime))));
	if (TrajTitleText.IsValid()) TrajTitleText->SetText(FText::FromString(FString::Printf(TEXT("全息轨迹与事件点位复盘（%s）"), *Status.MapId)));
	if (KpiCompositeText.IsValid()) KpiCompositeText->SetText(FText::FromString(TEXT("-- / 100")));
	if (TrajectoryPlot.IsValid()) TrajectoryPlot->SetPlotData({}, {}, {}, INDEX_NONE);
	if (TelemetryPlot.IsValid()) TelemetryPlot->SetChartData({}, {}, FMath::Max(1.f, Status.SimTime), -1.f);
	if (ToastBorder.IsValid()) ToastBorder->SetVisibility(EVisibility::Collapsed);
	RebuildEventRows();
}

void SEvaluationReportView::SetData(const FEvalReportData& InData)
{
	Data = InData;
	FilterCategory = -1;

	// Header
	const FString ShortId = Data.SessionId.Len() > 14 ? Data.SessionId.Left(14) : Data.SessionId;
	if (RunBadgeText.IsValid()) RunBadgeText->SetText(FText::FromString(FString::Printf(TEXT("SIM-RUN #%s"), *ShortId)));
	if (StatusPillText.IsValid())
	{
		const bool bErr = (Data.State == TEXT("error"));
		const FString Pill = bErr ? TEXT("异常 ERROR") : (Data.StopReason == TEXT("arrived") ? TEXT("已完成 COMPLETED") : TEXT("已结束 STOPPED"));
		StatusPillText->SetText(FText::FromString(Pill));
		StatusPillText->SetColorAndOpacity(bErr ? EvalHex(248, 113, 113, 1.f) : EvalHex(45, 212, 191, 1.f));
	}
	if (MetaLineText.IsValid())
	{
		MetaLineText->SetText(FText::FromString(FString::Printf(TEXT("%s · %s · %s"),
			*Data.MapId, Data.AlgoName.IsEmpty() ? TEXT("默认策略") : *Data.AlgoName, *FormatClock(Data.DurationS))));
	}

	// KPI strip
	if (KpiCompositeText.IsValid()) KpiCompositeText->SetText(FText::FromString(FString::Printf(TEXT("%.1f / 100"), Data.ScoreComposite)));
	if (KpiVerdictText.IsValid())
	{
		KpiVerdictText->SetText(FText::FromString(Data.Verdict));
		KpiVerdictText->SetColorAndOpacity(Data.bPassed ? EvalHex(45, 212, 191, 1.f) : EvalHex(251, 191, 36, 1.f));
	}
	if (KpiVerdictBorder.IsValid())
	{
		static const FSlateRoundedBoxBrush PassBrush(EvalHex(8, 48, 46, 0.90f), 2.f, EvalHex(45, 212, 191, 0.78f), 1.f);
		static const FSlateRoundedBoxBrush ReviewBrush(EvalHex(48, 30, 8, 0.92f), 2.f, EvalHex(245, 158, 11, 0.80f), 1.f);
		KpiVerdictBorder->SetBorderImage(Data.bPassed ? &PassBrush : &ReviewBrush);
	}
	if (KpiCompletionText.IsValid()) KpiCompletionText->SetText(FText::FromString(Data.bHasCte ? FString::Printf(TEXT("%.1f%%"), Data.RouteCompletionPct) : TEXT("--%")));
	if (KpiPenaltyText.IsValid()) KpiPenaltyText->SetText(FText::FromString(FString::Printf(TEXT("%.2f"), Data.InfractionPenalty)));
	if (KpiSafetyText.IsValid()) KpiSafetyText->SetText(FText::FromString(FString::Printf(TEXT("%d"), Data.ScoreSafety)));
	if (KpiTtcSubText.IsValid()) KpiTtcSubText->SetText(FText::FromString(Data.bHasTtc ? FString::Printf(TEXT("%.1f s"), Data.MinTtcS) : TEXT("--")));
	if (KpiComplianceText.IsValid()) KpiComplianceText->SetText(FText::FromString(FString::Printf(TEXT("%d"), Data.ScoreCompliance)));
	if (KpiCteSubText.IsValid()) KpiCteSubText->SetText(FText::FromString(Data.bHasCte ? FString::Printf(TEXT("%.2f m"), Data.MaxCteM) : TEXT("--")));
	if (KpiComfortText.IsValid()) KpiComfortText->SetText(FText::FromString(FString::Printf(TEXT("%d"), Data.ScoreComfort)));
	if (KpiDecelSubText.IsValid()) KpiDecelSubText->SetText(FText::FromString(FString::Printf(TEXT("%.1f m/s²"), Data.MaxDecelMps2)));
	if (KpiEfficiencyText.IsValid()) KpiEfficiencyText->SetText(FText::FromString(FString::Printf(TEXT("%d"), Data.ScoreEfficiency)));
	if (KpiDistSpeedText.IsValid()) KpiDistSpeedText->SetText(FText::FromString(FString::Printf(TEXT("%.0f m · %.1f km/h"), Data.TotalDistanceM, Data.AvgSpeedKmh)));
	if (KpiDurationSubText.IsValid()) KpiDurationSubText->SetText(FText::FromString(FString::Printf(TEXT("时长 %s"), *FormatClock(Data.DurationS))));

	// Module 01 / 03 headers
	int32 WarnCnt = 0, ViolCnt = 0, SysCnt = 0;
	for (const FEvalEvent& Ev : Data.Events)
	{
		if (Ev.Category == 1) ++WarnCnt;
		else if (Ev.Category == 2) ++ViolCnt;
		else ++SysCnt;
	}
	if (TrajTitleText.IsValid()) TrajTitleText->SetText(FText::FromString(FString::Printf(TEXT("全息轨迹与事件点位复盘（%s）"), *Data.MapId)));
	if (TrajLegendWarnText.IsValid()) TrajLegendWarnText->SetText(FText::FromString(FString::Printf(TEXT("◆ 告警 (%d)"), WarnCnt)));
	if (TrajLegendViolText.IsValid()) TrajLegendViolText->SetText(FText::FromString(FString::Printf(TEXT("■ 违规 (%d)"), ViolCnt)));
	if (TelemetryTitleText.IsValid())
	{
		const FString DurLabel = (Data.DurationS < 15.f) ? FormatClock(Data.DurationS) : FormatClockShort(Data.DurationS);
		TelemetryTitleText->SetText(FText::FromString(FString::Printf(TEXT("时序遥测曲线（00:00–%s）"), *DurLabel)));
	}

	// Module 02 bars & limits
	if (BarSafetyVal.IsValid()) BarSafetyVal->SetText(FText::FromString(FString::Printf(TEXT("%d / 100"), Data.ScoreSafety)));
	if (BarComplianceVal.IsValid()) BarComplianceVal->SetText(FText::FromString(FString::Printf(TEXT("%d / 100"), Data.ScoreCompliance)));
	if (BarComfortVal.IsValid()) BarComfortVal->SetText(FText::FromString(FString::Printf(TEXT("%d / 100"), Data.ScoreComfort)));
	if (BarEfficiencyVal.IsValid()) BarEfficiencyVal->SetText(FText::FromString(FString::Printf(TEXT("%d / 100"), Data.ScoreEfficiency)));
	UpdateScoreBar(0, BarSafetyColor, Data.ScoreSafety, EvalHex(45, 212, 191, 1.f));
	UpdateScoreBar(1, BarComplianceColor, Data.ScoreCompliance, EvalHex(103, 232, 249, 1.f));
	UpdateScoreBar(2, BarComfortColor, Data.ScoreComfort, EvalHex(34, 211, 238, 1.f));
	UpdateScoreBar(3, BarEfficiencyColor, Data.ScoreEfficiency, EvalHex(180, 245, 255, 1.f));

	if (LimTtcText.IsValid()) LimTtcText->SetText(FText::FromString(Data.bHasTtc ? FString::Printf(TEXT("%.2f s"), Data.MinTtcS) : TEXT("-- (未采集)")));
	if (LimThwText.IsValid()) LimThwText->SetText(FText::FromString(Data.bHasThw ? FString::Printf(TEXT("%.2f s"), Data.MinThwS) : TEXT("-- (未采集)")));
	if (LimCteText.IsValid()) LimCteText->SetText(FText::FromString(Data.bHasCte ? FString::Printf(TEXT("%.2f m"), Data.MaxCteM) : TEXT("--")));
	if (LimDecelText.IsValid()) LimDecelText->SetText(FText::FromString(FString::Printf(TEXT("%.2f m/s²"), Data.MaxDecelMps2)));
	if (LimJerkText.IsValid()) LimJerkText->SetText(FText::FromString(FString::Printf(TEXT("%.2f m/s³"), Data.MaxJerkMps3)));

	// Filter pill counts
	if (FilterAllText.IsValid()) FilterAllText->SetText(FText::FromString(FString::Printf(TEXT("全部 (%d)"), Data.Events.Num())));
	if (FilterWarnText.IsValid()) FilterWarnText->SetText(FText::FromString(FString::Printf(TEXT("告警 (%d)"), WarnCnt)));
	if (FilterViolText.IsValid()) FilterViolText->SetText(FText::FromString(FString::Printf(TEXT("违规 (%d)"), ViolCnt)));
	if (FilterSysText.IsValid()) FilterSysText->SetText(FText::FromString(FString::Printf(TEXT("系统 (%d)"), SysCnt)));

	// Auto-select first warning/violation for immediate deep review context
	SelectedEventIndex = INDEX_NONE;
	for (int32 i = 0; i < Data.Events.Num(); ++i)
	{
		if (Data.Events[i].Category > 0) { SelectedEventIndex = i; break; }
	}
	if (SelectedEventIndex == INDEX_NONE && Data.Events.Num() > 0) SelectedEventIndex = 0;
	const float PlayheadT = (SelectedEventIndex != INDEX_NONE) ? Data.Events[SelectedEventIndex].SimTime : -1.f;

	if (TrajectoryPlot.IsValid()) TrajectoryPlot->SetPlotData(Data.PlanPointsM, Data.Samples, Data.Events, SelectedEventIndex);
	if (TelemetryPlot.IsValid()) TelemetryPlot->SetChartData(Data.Samples, Data.Events, Data.DurationS, PlayheadT);
	RefreshFilterButtons();
	RebuildEventRows();
}

void SEvaluationReportView::UpdateScoreBar(int32 SlotIdx, TSharedPtr<SBorder> FillBorder, int32 Score, const FLinearColor& Color)
{
	if (SlotIdx >= 0 && SlotIdx < 4)
	{
		ScoreBarPct[SlotIdx] = FMath::Clamp(Score / 100.f, 0.f, 1.f);
	}
	if (FillBorder.IsValid())
	{
		FillBorder->SetBorderBackgroundColor(Color);
	}
}

void SEvaluationReportView::SetFullscreenActive(bool bActive)
{
	bFullscreenActive = bActive;
	if (FullscreenBtnText.IsValid())
	{
		FullscreenBtnText->SetText(FText::FromString(bActive ? TEXT("退出全屏") : TEXT("全屏 16:9")));
	}
}

bool SEvaluationReportView::GetTrajectoryPlotNormRect(const FGeometry& ShellGeometry, FVector4& OutNormRect) const
{
	if (!TrajectoryPlot.IsValid())
	{
		return false;
	}
	const FVector2D ShellSize = ShellGeometry.GetLocalSize();
	if (ShellSize.X < 10.0 || ShellSize.Y < 10.0)
	{
		return false;
	}
	const FGeometry PlotGeo = TrajectoryPlot->GetCachedGeometry();
	const FVector2D PlotSize = PlotGeo.GetLocalSize();
	if (PlotSize.X < 10.0 || PlotSize.Y < 10.0)
	{
		return false;
	}
	const FVector2D TL = ShellGeometry.AbsoluteToLocal(PlotGeo.GetAbsolutePositionAtCoordinates(FVector2D(0.0, 0.0)));
	const FVector2D BR = ShellGeometry.AbsoluteToLocal(PlotGeo.GetAbsolutePositionAtCoordinates(FVector2D(1.0, 1.0)));
	const float X = static_cast<float>(FMath::Clamp(TL.X / ShellSize.X, 0.0, 0.95));
	const float Y = static_cast<float>(FMath::Clamp(TL.Y / ShellSize.Y, 0.0, 0.95));
	const float W = static_cast<float>(FMath::Clamp((BR.X - TL.X) / ShellSize.X, 0.05, 1.0 - X));
	const float H = static_cast<float>(FMath::Clamp((BR.Y - TL.Y) / ShellSize.Y, 0.05, 1.0 - Y));
	OutNormRect = FVector4(X, Y, W, H);
	return true;
}

void SEvaluationReportView::SetMapCameraProjection(const FEvalMapCameraProjection& Proj)
{
	if (TrajectoryPlot.IsValid())
	{
		TrajectoryPlot->SetMapCameraProjection(Proj);
	}
}

void SEvaluationReportView::SetTrajectory3DMode(bool bUse3D)
{
	bTraj3DMode = bUse3D;
	if (TrajectoryPlot.IsValid())
	{
		TrajectoryPlot->Set3DMapOverlay(bTraj3DMode);
	}
	if (TrajModeBtn.IsValid())
	{
		TrajModeBtn->SetButtonStyle(&EvalFilterBtnStyle(bTraj3DMode, -1));
	}
	if (TrajModeBtnText.IsValid())
	{
		TrajModeBtnText->SetText(FText::FromString(bTraj3DMode ? TEXT("3D 实景") : TEXT("2D 轨迹")));
		TrajModeBtnText->SetColorAndOpacity(bTraj3DMode ? FLinearColor::White : EvalHex(103, 232, 249, 1.f));
	}
}

void SEvaluationReportView::ShowToast(const FString& Message)
{
	if (ToastText.IsValid() && ToastBorder.IsValid())
	{
		ToastText->SetText(FText::FromString(Message));
		ToastBorder->SetVisibility(EVisibility::HitTestInvisible);
	}
}

bool SEvaluationReportView::HandleEscape()
{
	if (PreviewModal.IsValid() && PreviewModal->GetVisibility() == EVisibility::Visible)
	{
		ClosePreview();
		return true;
	}
	return false;
}

void SEvaluationReportView::SetFilterCategory(int32 Category)
{
	FilterCategory = Category;
	RefreshFilterButtons();
	RebuildEventRows();
}

void SEvaluationReportView::RefreshFilterButtons()
{
	if (FilterAllBtn.IsValid()) FilterAllBtn->SetButtonStyle(&EvalFilterBtnStyle(FilterCategory == -1, -1));
	if (FilterWarnBtn.IsValid()) FilterWarnBtn->SetButtonStyle(&EvalFilterBtnStyle(FilterCategory == 1, 1));
	if (FilterViolBtn.IsValid()) FilterViolBtn->SetButtonStyle(&EvalFilterBtnStyle(FilterCategory == 2, 2));
	if (FilterSysBtn.IsValid()) FilterSysBtn->SetButtonStyle(&EvalFilterBtnStyle(FilterCategory == 0, 0));
	if (FilterAllText.IsValid()) FilterAllText->SetColorAndOpacity(FilterCategory == -1 ? EvalHex(255, 255, 255, 1.f) : EvalHex(143, 178, 204, 1.f));
	if (FilterWarnText.IsValid()) FilterWarnText->SetColorAndOpacity(FilterCategory == 1 ? EvalHex(255, 255, 255, 1.f) : EvalHex(251, 191, 36, 1.f));
	if (FilterViolText.IsValid()) FilterViolText->SetColorAndOpacity(FilterCategory == 2 ? EvalHex(255, 255, 255, 1.f) : EvalHex(248, 113, 113, 1.f));
	if (FilterSysText.IsValid()) FilterSysText->SetColorAndOpacity(FilterCategory == 0 ? EvalHex(255, 255, 255, 1.f) : EvalHex(143, 178, 204, 1.f));
}

void SEvaluationReportView::SelectEvent(int32 EventIndex)
{
	SelectedEventIndex = EventIndex;
	const float PlayheadT = (EventIndex >= 0 && EventIndex < Data.Events.Num()) ? Data.Events[EventIndex].SimTime : -1.f;
	if (TrajectoryPlot.IsValid()) TrajectoryPlot->SetSelectedEvent(SelectedEventIndex);
	if (TelemetryPlot.IsValid()) TelemetryPlot->SetPlayhead(PlayheadT);
	RebuildEventRows();
}

void SEvaluationReportView::RebuildEventRows()
{
	if (!EventListBox.IsValid()) return;
	EventListBox->ClearChildren();
	DynamicBrushes.Reset();

	int32 Shown = 0;
	for (int32 i = 0; i < Data.Events.Num(); ++i)
	{
		const FEvalEvent& Ev = Data.Events[i];
		if (FilterCategory != -1 && Ev.Category != FilterCategory) continue;
		++Shown;

		const bool bSel = (i == SelectedEventIndex);
		const FString BadgeLabel = (Ev.Category == 2) ? TEXT("违规") : (Ev.Category == 1 ? TEXT("告警") : TEXT("系统"));
		const FLinearColor Accent = (Ev.Category == 2) ? EvalHex(248, 113, 113, 1.f) : (Ev.Category == 1 ? EvalHex(251, 191, 36, 1.f) : EvalHex(34, 211, 238, 1.f));
		const FLinearColor RowBg = bSel
			? (Ev.Category == 2 ? EvalHex(58, 18, 25, 0.72f) : EvalHex(48, 30, 8, 0.65f))
			: EvalHex(7, 20, 36, 0.86f);
		const FLinearColor RowRim = bSel ? Accent : EvalHex(34, 211, 238, 0.16f);
		TSharedPtr<FSlateBrush> RowBrush = MakeShared<FSlateRoundedBoxBrush>(RowBg, 2.f, RowRim, bSel ? 1.2f : 0.8f);
		TSharedPtr<FSlateBrush> BadgeBrush = MakeShared<FSlateRoundedBoxBrush>(EvalHex(4, 16, 30, 0.92f), 2.f, Accent, 0.8f);
		DynamicBrushes.Add(RowBrush);
		DynamicBrushes.Add(BadgeBrush);

		EventListBox->AddSlot()
			.AutoHeight()
			.Padding(FMargin(0.f, 0.f, 4.f, 5.f))
			[
				SNew(SButton)
				.ButtonStyle(&EvalGhostBtnStyle())
				.ContentPadding(0.f)
				.Cursor(EMouseCursor::Hand)
				.IsFocusable(false)
				.OnClicked_Lambda([this, i]() { SelectEvent(i); return FReply::Handled(); })
				[
					SNew(SBorder)
					.BorderImage(RowBrush.Get())
					.Padding(FMargin(10.f, 6.f))
					[
						SNew(SHorizontalBox)
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
						[
							SNew(SBox).WidthOverride(58.f)
							[
								SNew(STextBlock)
								.Text(FText::FromString(FormatClock(Ev.SimTime)))
								.Font(EvalFont(EEvalFontRole::Mono, 9.2f, true))
								.ColorAndOpacity(Accent)
							]
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(0.f, 0.f, 8.f, 0.f))
						[
							SNew(SBorder)
							.BorderImage(BadgeBrush.Get())
							.Padding(FMargin(5.f, 1.f))
							[
								SNew(STextBlock)
								.Text(FText::FromString(BadgeLabel))
								.Font(EvalFont(EEvalFontRole::Mono, 8.5f, true))
								.ColorAndOpacity(Accent)
							]
						]
						+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
						[
							SNew(STextBlock)
							.Text(FText::FromString(Ev.Detail.TrimStartAndEnd().IsEmpty()
								? PrettyEventKind(Ev.Kind)
								: FString::Printf(TEXT("%s · %s"), *PrettyEventKind(Ev.Kind), *Ev.Detail)))
							.Font(EvalFont(EEvalFontRole::Sans, 9.5f))
							.ColorAndOpacity(bSel ? FLinearColor::White : EvalHex(207, 227, 242, 1.f))
							.OverflowPolicy(ETextOverflowPolicy::Ellipsis)
						]
						+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(FMargin(8.f, 0.f, 0.f, 0.f))
						[
							SNew(STextBlock)
							.Text(FText::FromString(bSel ? TEXT("已定位 ●") : TEXT("定位")))
							.Font(EvalFont(EEvalFontRole::Mono, 8.8f, bSel))
							.ColorAndOpacity(bSel ? Accent : EvalHex(143, 178, 204, 1.f))
						]
					]
				]
			];
	}

	if (Shown == 0)
	{
		EventListBox->AddSlot()
			.AutoHeight()
			.Padding(FMargin(8.f, 18.f))
			[
				SNew(STextBlock)
				.Text(FText::FromString(TEXT("当前筛选分类暂无事件记录")))
				.Font(EvalFont(EEvalFontRole::Sans, 10.f))
				.ColorAndOpacity(EvalHex(143, 178, 204, 0.85f))
			];
	}
}

void SEvaluationReportView::OpenPreview(const FString& Title, const FString& Body)
{
	if (PreviewTitleText.IsValid()) PreviewTitleText->SetText(FText::FromString(Title));
	if (PreviewBodyText.IsValid())
	{
		PreviewBodyText->SetText(FText::FromString(Body.IsEmpty() ? TEXT("(暂无导出内容)") : Body));
	}
	if (PreviewModal.IsValid()) PreviewModal->SetVisibility(EVisibility::Visible);
}

void SEvaluationReportView::ClosePreview()
{
	if (PreviewModal.IsValid()) PreviewModal->SetVisibility(EVisibility::Collapsed);
}
