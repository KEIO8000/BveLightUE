// Object motion for frame generation on the BVE side (Shaders/Private/BveObjectMotion.usf).
#pragma once

#include "CoreMinimal.h"
#include "RenderGraphFwd.h"

class FSceneView;

namespace BveShaders
{
	// Render thread. Writes into Output (a render target of OutputSize, two float channels) what every
	// pixel's screen motion since the view's previous frame has beyond the camera's; 0 where nothing drew
	// a velocity. SceneDepth and SceneVelocity are the engine's scene textures, SourceRect the view's
	// rectangle in them.
	BVELIGHTUESHADERS_API void AddObjectMotionPass(FRDGBuilder& GraphBuilder, const FSceneView& View, FRDGTextureRef SceneDepth,
		FRDGTextureRef SceneVelocity, const FIntRect& SourceRect, FRDGTextureRef Output, FIntPoint OutputSize);
}
