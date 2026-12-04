// Copyright Epic Games, Inc. All Rights Reserved.

using System.IO;
using UnrealBuildTool;

public class SDFieldPhysics : ModuleRules
{
	public SDFieldPhysics(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		CppStandard = CppStandardVersion.Cpp20;
		PrivateIncludePaths.Add(Path.Combine(EngineDirectory, "Source", "Runtime", "Renderer", "Internal"));
		PublicDependencyModuleNames.AddRange(new[] { "Core", "CoreUObject", "Engine", "Voxel" });
		PrivateDependencyModuleNames.AddRange(new[]
		{
			"Projects",
			"GeometryCore",
			"ProceduralMeshComponent",
			"RenderCore",
			"Renderer",
			"RHI"
		});
		if (Target.bBuildEditor)
		{
			PrivateDependencyModuleNames.AddRange(new[]
			{
				"MeshConversion", "MeshDescription", "UnrealEd", "Slate", "SlateCore",
				"AdvancedPreviewScene", "InputCore", "VoxelCore"
			});
		}
	}
}