#include "BveObjectMotion.h"

#include "DataDrivenShaderPlatformInfo.h"
#include "GlobalShader.h"
#include "Modules/ModuleManager.h"
#include "PixelShaderUtils.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "SceneView.h"
#include "ShaderParameterStruct.h"

namespace
{
	class FBveObjectMotionPS : public FGlobalShader
	{
	public:
		DECLARE_GLOBAL_SHADER(FBveObjectMotionPS);
		SHADER_USE_PARAMETER_STRUCT(FBveObjectMotionPS, FGlobalShader);

		BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
			SHADER_PARAMETER_STRUCT_REF(FViewUniformShaderParameters, View)
			SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneDepthTexture)
			SHADER_PARAMETER_RDG_TEXTURE(Texture2D, SceneVelocityTexture)
			SHADER_PARAMETER(FIntPoint, SourceMin)
			SHADER_PARAMETER(FIntPoint, SourceSize)
			SHADER_PARAMETER(FVector2f, OutputInvSize)
			RENDER_TARGET_BINDING_SLOTS()
		END_SHADER_PARAMETER_STRUCT()

		static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
		{
			return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5) && IsPCPlatform(Parameters.Platform);
		}
	};
	IMPLEMENT_GLOBAL_SHADER(FBveObjectMotionPS, "/Project/Private/BveObjectMotion.usf", "MainPS", SF_Pixel);
}

void BveShaders::AddObjectMotionPass(FRDGBuilder& GraphBuilder, const FSceneView& View, FRDGTextureRef SceneDepth,
	FRDGTextureRef SceneVelocity, const FIntRect& SourceRect, FRDGTextureRef Output, FIntPoint OutputSize)
{
	FBveObjectMotionPS::FParameters* P = GraphBuilder.AllocParameters<FBveObjectMotionPS::FParameters>();
	P->View = View.ViewUniformBuffer;
	P->SceneDepthTexture = SceneDepth;
	P->SceneVelocityTexture = SceneVelocity;
	P->SourceMin = SourceRect.Min;
	P->SourceSize = SourceRect.Size();
	P->OutputInvSize = FVector2f(1.f / OutputSize.X, 1.f / OutputSize.Y);
	P->RenderTargets[0] = FRenderTargetBinding(Output, ERenderTargetLoadAction::ENoAction);
	const FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(View.GetFeatureLevel());
	TShaderMapRef<FBveObjectMotionPS> Shader(ShaderMap);
	FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("BveObjectMotion %dx%d", OutputSize.X, OutputSize.Y),
		Shader, P, FIntRect(FIntPoint::ZeroValue, OutputSize));
}

IMPLEMENT_MODULE(FDefaultModuleImpl, BveLightUEShaders);
