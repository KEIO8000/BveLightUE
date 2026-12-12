using UnrealBuildTool;
using System.Collections.Generic;

public class BveLightUEEditorTarget : TargetRules
{
	public BveLightUEEditorTarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Editor;
		DefaultBuildSettings = BuildSettingsVersion.V7;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
		ExtraModuleNames.Add("BveLightUE");
		ExtraModuleNames.Add("BveLightUEShaders");  // the application's own global shaders (loads at PostConfigInit)
	}
}
