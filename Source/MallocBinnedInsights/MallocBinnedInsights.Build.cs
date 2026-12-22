// Copyright Epic Games, Inc. All Rights Reserved.

using UnrealBuildTool;

public class MallocBinnedInsights : ModuleRules
{
	public MallocBinnedInsights(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		
		PublicDependencyModuleNames.AddRange(
			new string[]
			{
				"Core",
			});
		
		PrivateDependencyModuleNames.AddRange(
			new string[]
			{
				"InputCore",
				"Slate",
				"SlateCore",
				"TraceInsights",
				"TraceServices",
				"MallocBinnedSimulation",
			});

		// PrivateDefinitions.Add("WITH_EDITOR=0");

		if (Target.Type == TargetType.Editor)
		{
			PrivateDependencyModuleNames.AddRange(
				new string[]
				{
					"Engine",
					"UnrealEd",
				});
		}
	}
}
