#pragma once

#include "CoreMinimal.h"
#include "Blueprint/UserWidget.h"
#include "Components/Button.h"
#include "Components/Slider.h"
#include "TestPlatformApi.h"
#include "ConfigPageWidget.generated.h"

class UHorizontalBox;
class USizeBox;
class UTextBlock;
class UVerticalBox;
class UWrapBox;

/**
 * A weather preset chip: a UButton that knows which catalog id it selects.
 *
 * UButton::OnClicked is a parameterless dynamic delegate, so a screen with one
 * handler and many chips cannot tell them apart. The id rides on the widget
 * instead and the click is forwarded as a native delegate.
 */
UCLASS()
class TESTPLATFORM_API UWeatherChipButton : public UButton
{
	GENERATED_BODY()

public:
	/** The catalog id this chip selects ("custom" for the synthetic 7th chip). */
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|Weather")
	FString WeatherId;

	DECLARE_DELEGATE_OneParam(FOnChipClicked, UWeatherChipButton*);
	/** Native: the panel owns the selection, the chip only reports the id. */
	FOnChipClicked OnChipClicked;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;

private:
	UFUNCTION()
	void HandleClicked();
};

/**
 * One custom-weather knob's slider.
 *
 * Same reason as the chip: the value-changed and capture-end events of
 * USlider carry no widget identity, and the block has one handler for nine
 * sliders. The key rides on the widget.
 */
UCLASS()
class TESTPLATFORM_API UWeatherParamSlider : public USlider
{
	GENERATED_BODY()

public:
	/** The catalog key this slider edits. */
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|Weather")
	FString ParamKey;

	DECLARE_DELEGATE_TwoParams(FOnSliderValueChanged, UWeatherParamSlider*, float);
	/** Every drag step: local only, the readout follows the thumb. */
	FOnSliderValueChanged OnSliderValueChanged;

	DECLARE_DELEGATE_OneParam(FOnSliderCommitted, UWeatherParamSlider*);
	/** Mouse / controller capture ended: the drag is over, post once. */
	FOnSliderCommitted OnSliderCommitted;

protected:
	virtual TSharedRef<SWidget> RebuildWidget() override;

private:
	UFUNCTION()
	void HandleValueChanged(float NewValue);

	UFUNCTION()
	void HandleMouseCaptureEnd();

	UFUNCTION()
	void HandleControllerCaptureEnd();
};

/**
 * C++ base of the weather cards in Content/TestPlatform/UI (phase B of
 * Docs/UI-MIGRATION-BRIEF.md).
 *
 * The split is deliberate: the Widget Blueprint owns the static skeleton
 * (card borders, title rows, containers, sizes, paddings, colours, fixed
 * copy) and is edited in the designer without a build; this class owns
 * everything that moves -- the preset chips, the schema-driven slider rows,
 * and the events back to the panel. No state lives in the blueprint: the
 * panel pushes the catalog and the selection in and gets clicks back out, so
 * the Slate panel and the UMG cards can never disagree about what is selected.
 *
 * Both cards (WBP_WeatherPresets and WBP_WeatherCustom) derive from this one
 * class; every bound widget is optional, so a tree that only has the preset
 * wrap box simply never builds sliders. The names below are the contract with
 * the blueprint: renaming a widget there breaks the binding silently, and
 * RebuildPresets / RebuildParams skip a container that is not there.
 */
UCLASS(Blueprintable)
class TESTPLATFORM_API UConfigPageWidget : public UUserWidget
{
	GENERATED_BODY()

public:
	// ---- designer-placed widgets (names are the contract) ---------------- //

	/**
	 * Root of both cards. Its Width override is the "change a width without a
	 * build" knob -- but only a host that asks for the card's desired width can
	 * honour it: a SizeBox changes the desired width, never the arranged one,
	 * so in a slot that fills its parent the override would do nothing. See
	 * CardWidthOverride() and the two hosts in STestPlatformUI.
	 */
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|Weather", meta = (BindWidgetOptional))
	TObjectPtr<USizeBox> CardSizeBox;

	/** Presets card: the wrap box the six preset chips and the 自定义 chip go into. */
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|Weather", meta = (BindWidgetOptional))
	TObjectPtr<UWrapBox> PresetWrap;

	/** Presets card: the title row, whose tooltip lists every custom-weather field. */
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|Weather", meta = (BindWidgetOptional))
	TObjectPtr<USizeBox> TitleSizeBox;

	/** Custom card: the three columns of slider rows. */
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|Weather", meta = (BindWidgetOptional))
	TObjectPtr<UHorizontalBox> ParamGrid;

	/** Custom card: "<n> 项参数 · 松开鼠标后下发", rewritten from the schema. */
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|Weather", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> AsideText;

	/** Custom card: shown instead of the sliders when /weather declared no custom block. */
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|Weather", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> UnavailableText;

	/** Custom card: the "拖动时只改数值显示；松手才下发一次" hint. */
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|Weather", meta = (BindWidgetOptional))
	TObjectPtr<UTextBlock> HintText;

	/** Custom card: 恢复默认. */
	UPROPERTY(BlueprintReadOnly, Category = "TestPlatform|Weather", meta = (BindWidgetOptional))
	TObjectPtr<UButton> ResetButton;

	// ---- data in (the panel owns all of it) ------------------------------ //

	/**
	 * The catalog as the panel has it: the named presets plus the synthetic
	 * custom entry and its knobs. CustomChipTooltip is the 7th chip's hover
	 * text, which the panel owns because it describes the backend's schema.
	 */
	void SetWeatherCatalog(const TArray<FWeatherInfo>& InPresets, const FWeatherCustomInfo& InCustom,
		const FString& InCustomChipTooltip);

	/** Which preset is selected and what the sliders currently hold. */
	void SetSelection(const FString& InWeatherId, const TMap<FString, float>& InCustomValues);

	/** The presets card's title tooltip (the unit / range summary). */
	void SetTitleTooltip(const FString& InTooltip);

	/**
	 * The designer's Width override on the card root, or 0 when the blueprint
	 * sets none (the builder leaves it unset so the card keeps its automatic
	 * width). A host that needs to pin the card's width reads it from here.
	 */
	float CardWidthOverride() const;

	// ---- events out ------------------------------------------------------ //

	DECLARE_DELEGATE_OneParam(FOnWeatherIdChanged, const FString& /*WeatherId*/);
	/** A preset chip (or the 自定义 chip) was clicked. */
	FOnWeatherIdChanged OnWeatherChanged;

	DECLARE_DELEGATE_TwoParams(FOnCustomValueChanged, const FString& /*Key*/, float /*Value*/);
	/** A slider moved one step: store it, post nothing yet. */
	FOnCustomValueChanged OnCustomValueChanged;

	DECLARE_DELEGATE(FOnCustomCommitted);
	/** A drag ended: post the whole block once. */
	FOnCustomCommitted OnCustomCommitted;

	DECLARE_DELEGATE(FOnResetClicked);
	/** 恢复默认 was pressed. */
	FOnResetClicked OnResetClicked;

protected:
	virtual void NativeConstruct() override;

private:
	void RebuildPresets();
	void RebuildParams();
	/** One chip in PresetWrap: a UButton in the chip skin plus its label. */
	void AddChip(const FString& Id, const FString& Name, const FString& Tooltip, bool bSelected);
	/** One schema knob: label + readout row, then the slider. */
	class UWidget* BuildParamRow(const FWeatherParam& Param, UTextBlock*& OutValueText);
	float ValueFor(const FWeatherParam& Param) const;

	void HandleChipClicked(UWeatherChipButton* Chip);

	UFUNCTION()
	void HandleResetClicked();

	/** The panel's copy of the catalog. Never the authority, only what to draw. */
	TArray<FWeatherInfo> Presets;
	FWeatherCustomInfo Custom;
	FString CustomChipTooltip;
	FString TitleTooltip;
	FString SelectedId;
	TMap<FString, float> CustomValues;
};
