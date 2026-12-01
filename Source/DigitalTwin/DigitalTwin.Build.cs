// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class DigitalTwin : ModuleRules
{
	public DigitalTwin(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] {
			"Core",
			"CoreUObject",
			"Engine",
			"PhysicsCore",
			"InputCore",
			"EnhancedInput",
			"AIModule",
			"NavigationSystem",
			"StateTreeModule",
			"GameplayStateTreeModule",
			"Niagara",
			"UMG",
			"Slate"
		});

		// FRenderCommandFence used by the RGB exposure sweep is implemented in
		// RenderCore; keeping this private avoids widening the gameplay API.
		PrivateDependencyModuleNames.AddRange(new string[] { "RenderCore", "HTTP", "Json" });
		if (Target.bBuildEditor) PrivateDependencyModuleNames.Add("UnrealEd");

		PublicIncludePaths.AddRange(new string[] {
			"DigitalTwin",
			"DigitalTwin/Variant_Strategy",
			"DigitalTwin/Variant_Strategy/UI",
			"DigitalTwin/Variant_TwinStick",
			"DigitalTwin/Variant_TwinStick/AI",
			"DigitalTwin/Variant_TwinStick/Gameplay",
			"DigitalTwin/Variant_TwinStick/UI"
		});

		// Uncomment if you are using Slate UI
		// PrivateDependencyModuleNames.AddRange(new string[] { "Slate", "SlateCore" });

		// Uncomment if you are using online features
		// PrivateDependencyModuleNames.Add("OnlineSubsystem");

		// To include OnlineSubsystemSteam, add it to the plugins section in your uproject file with the Enabled attribute set to true
	}
}
