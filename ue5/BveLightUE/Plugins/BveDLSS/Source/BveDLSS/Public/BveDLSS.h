// BveDLSS: NVIDIA DLSS super resolution from DLLs the user installed, through NVIDIA Streamline
// (docs/DLSS.md, "利用者が入れる DLSS"). The application ships without any NVIDIA file: the settings
// window's installer fetches them from NVIDIA's own release on GitHub into a folder next to BVE's
// d3d9.dll, and BVE passes that folder as -BlDlssDir="...". When the folder is not given, or its
// files are missing or not signed by NVIDIA, nothing is loaded and the engine's own TSR scales.
#pragma once

#include "CoreMinimal.h"

namespace BveDLSS
{
	// Streamline and its DLSS plug-in are loaded (the installed DLLs were found and signed)
	BVEDLSS_API bool IsLoaded();
	// DLSS super resolution works on this graphics card and driver (known after the engine's
	// Direct3D 12 device exists: false before)
	BVEDLSS_API bool IsSupported();
	// Upscale with DLSS from the next frame on (true) or leave it to the engine again (false). The
	// share of the window that is drawn stays r.ScreenPercentage's: the DLSS mode (DLAA, Quality, ...)
	// follows from it every frame.
	BVEDLSS_API void SetEnabled(bool bOn);
	BVEDLSS_API bool IsEnabled();
	// One line for the log: what was loaded, from where, and why not when it was not
	BVEDLSS_API FString Describe();
}
