using UnrealBuildTool;

// The application's own global shaders (Shaders\, the engine's "/Project" shader folder). A module of
// its own because the engine wants shader types registered before it loads its shaders: this module
// loads at PostConfigInit (BveLightUE.uproject), the game module only later.
public class BveLightUEShaders : ModuleRules
{
	public BveLightUEShaders(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
		PublicIncludePaths.Add(ModuleDirectory);  // BveObjectMotion.h sits beside the sources (the game module includes it)
		PublicDependencyModuleNames.AddRange(new string[] { "Core", "RenderCore", "RHI" });
		PrivateDependencyModuleNames.AddRange(new string[] { "CoreUObject", "Engine", "Renderer", "Projects" });
	}
}
