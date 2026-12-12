// BveDLSS: DLSS super resolution through NVIDIA Streamline, from DLLs the user installed (docs/DLSS.md).
// Only the Streamline headers (MIT licence, Source/ThirdParty/Streamline) are built in; the DLLs are
// loaded at run time from the folder given by -BlDlssDir= and checked for NVIDIA's signature first.
using System.IO;
using UnrealBuildTool;

public class BveDLSS : ModuleRules
{
	public BveDLSS(ReadOnlyTargetRules Target) : base(Target)
	{
		PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;

		PublicDependencyModuleNames.AddRange(new string[] { "Core" });
		PrivateDependencyModuleNames.AddRange(new string[]
		{
			"CoreUObject", "Engine", "Projects", "RenderCore", "Renderer", "RHI", "D3D12RHI",
		});
		AddEngineThirdPartyPrivateStaticDependencies(Target, "DX12");

		PrivateIncludePaths.Add(Path.Combine(ModuleDirectory, "..", "ThirdParty", "Streamline", "include"));
		// sl_security.h (NVIDIA's signature check of sl.interposer.dll) uses WinTrust and CryptoAPI
		PublicSystemLibraries.AddRange(new string[] { "wintrust.lib", "crypt32.lib" });
	}
}
