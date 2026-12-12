using UnrealBuildTool;
using System.Collections.Generic;

public class BveLightUETarget : TargetRules
{
	public BveLightUETarget(TargetInfo Target) : base(Target)
	{
		Type = TargetType.Game;
		DefaultBuildSettings = BuildSettingsVersion.V7;
		IncludeOrderVersion = EngineIncludeOrderVersion.Unreal5_8;
		ExtraModuleNames.Add("BveLightUE");
		ExtraModuleNames.Add("BveLightUEShaders");  // the application's own global shaders (loads at PostConfigInit)

		// No folder of the PC that built it in the application (it is published): the engine leaves the full
		// path of the .pdb in Development builds, and __FILE__ (the file names of check() and ensure() in this
		// module and in the engine's headers it compiles) holds the full paths of the engine and of the project.
		// The .pdb by its name only, and both folders cut off the front of __FILE__ (/d1trimfile of MSVC):
		// what remains is e.g. \Engine\Source\Runtime\Core\Public\Containers\Array.h, \Source\BveLightUE\BveLink.cpp.
		// The compiler arguments apply to the code compiled here only (the engine's own code comes precompiled),
		// so the engine's shared build environment stays usable (bOverrideBuildEnvironment).
		WindowsPlatform.PdbAlternatePath = "%_PDB%";
		var Trim = new List<string> { UnrealBuildBase.Unreal.RootDirectory.FullName };
		if (ProjectFile != null) { Trim.Add(ProjectFile.Directory.FullName); }
		var Args = new List<string>();
		foreach (string Dir in Trim)
		{
			string D = Dir.TrimEnd('\\', '/');
			Args.Add(D.Contains(" ") ? "\"/d1trimfile:" + D + "\"" : "/d1trimfile:" + D);
		}
		AdditionalCompilerArguments = string.Join(" ", Args);
		bOverrideBuildEnvironment = true;
	}
}
