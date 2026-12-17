using UnrealBuildTool;

public class TestPlatform : ModuleRules
{
	public TestPlatform(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		// Runtime module: ships in packaged builds. The panel lives on the game
		// viewport and drives the camera through the player controller, so no
		// editor-only dependency is allowed here.
		PublicDependencyModuleNames.AddRange(new string[]
		{
			"Core",
			"CoreUObject",
			"Engine",
			"InputCore",
			"Slate",
			"SlateCore",
			"ApplicationCore",
			"HTTP",
			"Json",
			"JsonUtilities",
			"Projects",
			// UTestPlatformSettings: the entry-map whitelist in Project Settings
			// (DefaultGame.ini). Runtime module, safe for packaged builds.
			"DeveloperSettings",
			// ARouteHintActor: the route hint is one procedural ribbon, so it needs
			// the procedural mesh component (a runtime plugin already built into
			// this project's engine, used by Carla and StreetMapRuntime).
			"ProceduralMeshComponent",
			// UConfigPageWidget (phase B of Docs/UI-MIGRATION-BRIEF.md): the C++
			// base of the weather cards. UMG is a runtime module, so the cards
			// work in packaged builds exactly as the Slate panel does.
			"UMG",
			// IGameMoviePlayer: renders a lightweight holographic loading overlay
			// on the dedicated Slate loading thread while OpenLevel swaps worlds.
			"MoviePlayer"
		});

		if (Target.bBuildEditor)
		{
			// Only for a friendly "not in editor" hint; no editor UI is used.
			PrivateDependencyModuleNames.AddRange(new string[] { "UnrealEd" });
			// UTestPlatformWidgetBuilder: authoring the weather cards' Widget
			// Blueprints. Editor-only by construction (the whole implementation is
			// inside #if WITH_EDITOR), because a WBP tree cannot be built without
			// the UMG editor module.
			PrivateDependencyModuleNames.AddRange(new string[]
			{
				"UMGEditor",
				"AssetRegistry",
				"Kismet",
				"KismetCompiler"
			});
		}
	}
}
