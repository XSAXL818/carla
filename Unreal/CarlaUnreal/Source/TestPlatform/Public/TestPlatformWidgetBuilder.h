#pragma once

#include "CoreMinimal.h"
#include "Kismet/BlueprintFunctionLibrary.h"
#include "TestPlatformWidgetBuilder.generated.h"

/**
 * Editor-only scaffolding for the weather cards of phase B
 * (Docs/UI-MIGRATION-BRIEF.md).
 *
 * A Widget Blueprint's widget tree cannot be authored from Python:
 * UWidgetTree::ConstructWidget is a C++ template and UWidgetTree::RootWidget is
 * not an editor-visible property, so nothing in `unreal` can add a widget to a
 * WBP. This library is the C++ side of that gap: it creates the two assets with
 * the right parent class, fills their trees with the same values the Slate card
 * uses, compiles and saves them. Run it from a headless editor:
 *
 *   UnrealEditor-Cmd.exe <project> -run=pythonscript \
 *     -script="import unreal; print(unreal.TestPlatformWidgetBuilder.build_weather_widgets('/Game/TestPlatform/UI'))"
 *
 * It is a scaffolder, not a sync tool: running it again rebuilds both trees from
 * scratch, so design-time edits made in the UMG designer are lost. After the
 * first run the assets are ordinary WBPs -- open them in the designer and tune
 * them there; only come back here to regenerate from the Slate values.
 */
UCLASS()
class TESTPLATFORM_API UTestPlatformWidgetBuilder : public UBlueprintFunctionLibrary
{
	GENERATED_BODY()

public:
	/**
	 * Create (or rebuild) WBP_WeatherPresets and WBP_WeatherCustom under
	 * PackagePath, both parented to UConfigPageWidget, compile them and save.
	 * Returns false and logs the reason when any of that cannot be done.
	 */
	UFUNCTION(BlueprintCallable, Category = "TestPlatform|UI")
	static bool BuildWeatherWidgets(const FString& PackagePath);

	/**
	 * Create (or rebuild) WBP_CarlaRuntimeHud under PackagePath (default
	 * /Game/TestPlatform/UI/Holo), parented to URuntimeHudWidget, compile it
	 * and save. Designers can then freely edit layout/colors/anchors in UMG.
	 */
	UFUNCTION(BlueprintCallable, Category = "TestPlatform|UI")
	static bool BuildRuntimeHudWidget(const FString& PackagePath);
};
