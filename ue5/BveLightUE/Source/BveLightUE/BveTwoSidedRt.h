// Route objects for ray tracing as two-sided boards (docs/EXPOSURE.md, the leak of daylight underground).
//
// BVE builds tunnels and stations out of boards with one visible side. The game draws them one-sided,
// and so does the picture here; the shadow maps already take them as two-sided (bCastShadowAsTwoSided),
// so no sun falls into a tunnel on the screen. But the engine's bounced light (Lumen) works out the
// light at the points its rays hit with shadow rays of its own, and those see only the back faces of
// one-sided geometry (they skip front faces: closed meshes are expected). From a point on a tunnel's
// floor, the shadow ray towards the sun meets the ceiling's front face, skips it, finds no back face
// behind it - a single board has none - and reports the point as sunlit. The bounce of that "sun" was
// the main part of the daylight that got underground (with it removed, a tunnel stays about as
// bright with strong daylight as with weak).
//
// This component's scene proxy marks the ray tracing copies of its sections as two-sided, with the
// engine's own flags for that. Only ray tracing changes: the picture still draws one side (the game's
// look; seen from behind a board stays invisible), while shadow rays stop at a board from either side,
// and a bounce ray that meets the back of a board sees it lit like its front instead of black.
#pragma once

#include "CoreMinimal.h"
#include "Components/InstancedStaticMeshComponent.h"

#include "BveTwoSidedRt.generated.h"

UCLASS()
class UBveRtTwoSidedIsm : public UInstancedStaticMeshComponent
{
	GENERATED_BODY()

public:
	static bool IsEnabled();  // -BlRtTwoSided=0 switches it off (one-sided in ray tracing, as before)

protected:
	virtual FPrimitiveSceneProxy* CreateStaticMeshSceneProxy(Nanite::FMaterialAudit& NaniteMaterials, bool bCreateNanite) override;
};
