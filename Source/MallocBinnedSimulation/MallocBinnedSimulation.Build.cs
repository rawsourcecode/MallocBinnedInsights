using UnrealBuildTool;

public class MallocBinnedSimulation : ModuleRules
{
	public MallocBinnedSimulation(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = ModuleRules.PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicDependencyModuleNames.Add("Core");
	}
}
