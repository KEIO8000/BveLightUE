// Route objects for ray tracing as two-sided boards: see BveTwoSidedRt.h.
#include "BveTwoSidedRt.h"

#include "Engine/InstancedStaticMesh.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "PSOPrecacheComponent.h"
#include "RayTracingInstance.h"

namespace
{
	class FBveRtTwoSidedIsmProxy final : public FInstancedStaticMeshSceneProxy
	{
	public:
		FBveRtTwoSidedIsmProxy(UInstancedStaticMeshComponent* InComponent, ERHIFeatureLevel::Type InFeatureLevel)
			: FInstancedStaticMeshSceneProxy(InComponent, InFeatureLevel)
		{
		}

		virtual SIZE_T GetTypeHash() const override
		{
			static size_t UniquePointer;
			return reinterpret_cast<size_t>(&UniquePointer);
		}

#if RHI_RAYTRACING
		// The ray tracing representation of a static primitive is made once, from these mesh batches. Two
		// flags, for the engine's two ways of making instances from them: bForceTwoSidedInRayTracing goes
		// into the cached commands (instances gathered every frame: TriangleCullDisable), and
		// bDisableBackfaceCulling into cached instances. (bDisableBackfaceCulling alone was tried first and
		// changed nothing: our instance groups take the first way.)
		virtual void GetStaticRayTracingInstances(FStaticRayTracingInstances& OutRayTracingInstances) override
		{
			FInstancedStaticMeshSceneProxy::GetStaticRayTracingInstances(OutRayTracingInstances);
			for (FStaticRayTracingInstancesLOD& LOD : OutRayTracingInstances.LODs)
			{
				for (FRayTracingInstance& Instance : LOD.Instances)
				{
					for (FMeshBatch& Batch : Instance.Materials)
					{
						Batch.bForceTwoSidedInRayTracing = true;
						Batch.bDisableBackfaceCulling = true;
					}
				}
			}
		}
#endif
	};
}

bool UBveRtTwoSidedIsm::IsEnabled()
{
	static const bool bOn = []()
	{
		int32 On = 1;
		FParse::Value(FCommandLine::Get(), TEXT("-BlRtTwoSided="), On);
		return On != 0;
	}();
	return bOn;
}

// As UInstancedStaticMeshComponent's own, with the proxy above.
FPrimitiveSceneProxy* UBveRtTwoSidedIsm::CreateStaticMeshSceneProxy(Nanite::FMaterialAudit& NaniteMaterials, bool bCreateNanite)
{
	if (bCreateNanite || !IsEnabled())
	{
		return Super::CreateStaticMeshSceneProxy(NaniteMaterials, bCreateNanite);
	}
	if (CheckPSOPrecachingAndBoostPriority() && GetPSOPrecacheProxyCreationStrategy() == EPSOPrecacheProxyCreationStrategy::DelayUntilPSOPrecached)
	{
		return nullptr;
	}
	GetOrCreateInstanceDataSceneProxy();
	return ::new FBveRtTwoSidedIsmProxy(this, GetWorld()->GetFeatureLevel());
}
