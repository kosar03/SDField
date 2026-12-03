#include "SDFieldGpuScene.h"

#include "DataDrivenShaderPlatformInfo.h"
#include "FXRenderingUtils.h"
#include "GlobalShader.h"
#include "PixelShaderUtils.h"
#include "PostProcess/PostProcessInputs.h"
#include "RenderGraphBuilder.h"
#include "RenderGraphUtils.h"
#include "RenderTargetPool.h"
#include "RenderingThread.h"
#include "RHIGPUReadback.h"
#include "SceneView.h"
#include "ShaderParameterStruct.h"

#if WITH_DEV_AUTOMATION_TESTS
#include "Misc/AutomationTest.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogSDFieldGpu, Log, All);

namespace SDFieldGpu
{
	struct FEdit
	{
		FVector4f CenterAndScale;
		FVector4f InverseRotation;
		FVector4f InverseScaleAndShape;
		FVector4f DimensionsAndOperation;
	};

	struct FNode
	{
		FVector4f MinAndScale;
		FVector4f MaxAndFlags;
		FIntVector4 Indices;
	};

	struct FRequest
	{
		FVector4f MinAndCellSize;
		FIntVector4 SlotAndLevel;
	};

	static_assert(sizeof(FEdit) == 64 && sizeof(FNode) == 48 && sizeof(FRequest) == 32);

	bool SameLayout(const FSDFieldGpuSettings& A, const FSDFieldGpuSettings& B)
	{
		return A.Clipmap.CellSize == B.Clipmap.CellSize
			&& A.Clipmap.BricksPerAxis == B.Clipmap.BricksPerAxis
			&& A.Clipmap.Levels == B.Clipmap.Levels && A.MaxBricks == B.MaxBricks;
	}

	FRequest MakeRequest(const FSDFieldClipmapRequest& Request, const FSDFieldClipmap& Clipmap, const FVector& Anchor)
	{
		const double CellSize = Clipmap.GetCellSize(Request.Level);
		const FVector Min = FVector(Request.Brick) * (CellSize * 4.0) - Anchor;
		return { FVector4f(FVector3f(Min), static_cast<float>(CellSize)),
			FIntVector4(Request.Slot.X, Request.Slot.Y, Request.Slot.Z, Request.Level) };
	}

	bool BuildUpload(const FSDFieldScene& Scene, const FVector& Anchor, double ClipExtent,
		TArray<FEdit>& OutEdits, TArray<FNode>& OutNodes, FBox& OutBounds)
	{
		OutBounds = FBox(ForceInit);
		for (const FSDFieldEdit& Edit : Scene.GetEdits())
		{
			FBox Bounds;
			if (!FSDFieldScene::TryGetEditBounds(Edit, Bounds))
			{
				return false;
			}
			OutBounds += Bounds;
			const FVector Center = Edit.Transform.GetLocation() - Anchor;
			const FVector Scale = Edit.Transform.GetScale3D();
			const FVector AbsScale = Scale.GetAbs();
			const FVector InvScale(1.0 / Scale.X, 1.0 / Scale.Y, 1.0 / Scale.Z);
			const double MinScale = FMath::Min3(AbsScale.X, AbsScale.Y, AbsScale.Z);
			const double MaxLocal = (Center.GetAbs().GetMax() + ClipExtent) * 4.0 * InvScale.GetAbs().GetMax()
				+ Edit.Dimensions.GetAbs().GetMax();
			if (!FMath::IsFinite(MaxLocal) || MaxLocal > 1.0e18 || MaxLocal * MinScale > 1.0e37
				|| Center.GetAbs().GetMax() > 1.0e18 || AbsScale.GetMax() > 1.0e18
				|| Edit.Dimensions.GetAbs().GetMax() > 1.0e18)
			{
				return false;
			}
			const FQuat Q = Edit.Transform.GetRotation().Inverse();
			OutEdits.Add({
				FVector4f(FVector3f(Center), static_cast<float>(MinScale)),
				FVector4f(static_cast<float>(Q.X), static_cast<float>(Q.Y), static_cast<float>(Q.Z), static_cast<float>(Q.W)),
				FVector4f(FVector3f(InvScale), static_cast<float>(Edit.Shape)),
				FVector4f(FVector3f(Edit.Dimensions), static_cast<float>(Edit.Operation))
			});
		}
		for (const FSDFieldSpatialNode& Node : Scene.GetSpatialNodes())
		{
			FVector Min = Node.Bounds.Min - Anchor;
			FVector Max = Node.Bounds.Max - Anchor;
			const double Magnitude = FMath::Max(Min.GetAbs().GetMax(), Max.GetAbs().GetMax());
			const bool bUsable = Node.bBoundsUsable && FMath::IsFinite(Magnitude) && Magnitude < 1.0e18;
			if (bUsable)
			{
				const double Padding = Magnitude * 1.0e-5 + 0.01;
				Min -= FVector(Padding);
				Max += FVector(Padding);
			}
			else
			{
				Min = FVector::ZeroVector;
				Max = FVector::ZeroVector;
			}
			const int32 Flags = (bUsable ? 1 : 0) | (Node.bUnionOnly ? 2 : 0) | (Node.bDigOnly ? 4 : 0);
			OutNodes.Add({ FVector4f(FVector3f(Min), static_cast<float>(Node.MinDistanceScale * 0.99999)),
				FVector4f(FVector3f(Max), static_cast<float>(Flags)),
				FIntVector4(Node.Left, Node.Right, Node.EditIndex, Node.Escape) });
		}
		return OutBounds.IsValid != 0;
	}
}

class FSDFieldClearBricksCS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FSDFieldClearBricksCS);
	SHADER_USE_PARAMETER_STRUCT(FSDFieldClearBricksCS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSDFieldGpuRequest>, Requests)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<uint>, Indirection)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, FreeWords)
		SHADER_PARAMETER(uint32, RequestCount)
		SHADER_PARAMETER(uint32, GridSize)
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSDFieldClearBricksCS, "/Plugin/SDFieldPhysics/Private/SDFieldBrickCache.usf", "ClearBricksCS", SF_Compute);

class FSDFieldBuildBricksCS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FSDFieldBuildBricksCS);
	SHADER_USE_PARAMETER_STRUCT(FSDFieldBuildBricksCS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSDFieldGpuEdit>, Edits)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSDFieldGpuNode>, Nodes)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSDFieldGpuRequest>, Requests)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<uint>, Indirection)
		SHADER_PARAMETER_RDG_TEXTURE_UAV(RWTexture3D<float>, BrickAtlas)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, FreeWords)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<uint>, Status)
		SHADER_PARAMETER(uint32, RequestCount)
		SHADER_PARAMETER(uint32, NodeCount)
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(uint32, MaxBricks)
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSDFieldBuildBricksCS, "/Plugin/SDFieldPhysics/Private/SDFieldBrickCache.usf", "BuildBricksCS", SF_Compute);

#if WITH_DEV_AUTOMATION_TESTS
class FSDFieldEvaluateTestCS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FSDFieldEvaluateTestCS);
	SHADER_USE_PARAMETER_STRUCT(FSDFieldEvaluateTestCS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSDFieldGpuEdit>, Edits)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<FSDFieldGpuNode>, Nodes)
		SHADER_PARAMETER_RDG_BUFFER_SRV(StructuredBuffer<float4>, TestPoints)
		SHADER_PARAMETER_RDG_BUFFER_UAV(RWStructuredBuffer<float>, TestDistances)
		SHADER_PARAMETER(uint32, NodeCount)
		SHADER_PARAMETER(uint32, TestPointCount)
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSDFieldEvaluateTestCS, "/Plugin/SDFieldPhysics/Private/SDFieldBrickCache.usf", "EvaluateTestPointsCS", SF_Compute);
#endif

class FSDFieldRaymarchPS : public FGlobalShader
{
	DECLARE_GLOBAL_SHADER(FSDFieldRaymarchPS);
	SHADER_USE_PARAMETER_STRUCT(FSDFieldRaymarchPS, FGlobalShader);
	BEGIN_SHADER_PARAMETER_STRUCT(FParameters, )
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D<uint>, FieldIndirection)
		SHADER_PARAMETER_RDG_TEXTURE(Texture3D<float>, FieldAtlas)
		SHADER_PARAMETER_SAMPLER(SamplerState, FieldSampler)
		SHADER_PARAMETER_ARRAY(FVector4f, ClipOrigins, [6])
		SHADER_PARAMETER_ARRAY(FIntVector4, ClipSlots, [6])
		SHADER_PARAMETER(uint32, ClipLevels)
		SHADER_PARAMETER(uint32, GridSize)
		SHADER_PARAMETER(uint32, MaxRaySteps)
		SHADER_PARAMETER(FVector3f, AtlasDimensions)
		SHADER_PARAMETER(FVector3f, SceneMin)
		SHADER_PARAMETER(FVector3f, SceneMax)
		SHADER_PARAMETER(FVector4f, SurfaceColor)
		SHADER_PARAMETER(FMatrix44f, ClipToTranslatedWorld)
		SHADER_PARAMETER(FMatrix44f, TranslatedWorldToClip)
		SHADER_PARAMETER(FMatrix44f, TranslatedToField)
		SHADER_PARAMETER(FMatrix44f, FieldToTranslated)
		SHADER_PARAMETER(FVector3f, CameraTranslated)
		SHADER_PARAMETER(FVector2f, ViewMin)
		SHADER_PARAMETER(FVector2f, ViewSize)
		SHADER_PARAMETER(uint32, IsPerspective)
		RENDER_TARGET_BINDING_SLOTS()
	END_SHADER_PARAMETER_STRUCT()
	static bool ShouldCompilePermutation(const FGlobalShaderPermutationParameters& Parameters)
	{
		return IsFeatureLevelSupported(Parameters.Platform, ERHIFeatureLevel::SM5);
	}
};
IMPLEMENT_GLOBAL_SHADER(FSDFieldRaymarchPS, "/Plugin/SDFieldPhysics/Private/SDFieldRaymarch.usf", "MainPS", SF_Pixel);

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldGpuEvaluationTest, "SDFieldPhysics.GPU.Evaluation",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldGpuEvaluationTest::RunTest(const FString& Parameters)
{
	if (GUsingNullRHI || GMaxRHIFeatureLevel < ERHIFeatureLevel::SM5)
	{
		AddError(TEXT("A GPU with SM5 support is required for SDF shader evaluation."));
		return false;
	}
	const FVector Anchor(1000, -500, 300);
	FSDFieldScene TestScene;
	for (int32 Index = 0; Index < 24; ++Index)
	{
		FSDFieldEdit Edit;
		Edit.Shape = static_cast<ESDFieldShape>(Index % 3);
		Edit.Operation = Index == 1 ? ESDFieldOperation::Difference
			: Index == 2 ? ESDFieldOperation::Intersection : Index == 3 ? ESDFieldOperation::Obstacle
			: Index == 4 ? ESDFieldOperation::Dig : ESDFieldOperation::Union;
		Edit.Dimensions = FVector(20, 15, 35);
		const FVector Offset = Index < 5 ? FVector(Index * 15 - 15, 0, 0)
			: FVector(Index * 35 + 400, (Index % 4) * 55 - 80, (Index % 3) * 40 - 40);
		Edit.Transform = FTransform(FRotator(Index * 11.0, Index * 17.0, Index * 5.0), Anchor + Offset,
			FVector(1.0, 0.6 + (Index % 3) * 0.4, Index % 2 == 0 ? -1.5 : 1.5));
		if (Index == 0) Edit.Dimensions = FVector(150);
		if (Index == 1) Edit.Dimensions = FVector(35, 40, 45);
		if (Index == 2) Edit.Dimensions = FVector(120, 0, 180);
		if (!TestScene.AddEdit(Edit))
		{
			AddError(TEXT("Could not construct GPU reference scene."));
			return false;
		}
	}
	for (int32 Index = 0; Index < 32; ++Index)
	{
		FSDFieldEdit Dig;
		Dig.Operation = ESDFieldOperation::Dig;
		Dig.Dimensions = FVector(20);
		Dig.Transform.SetLocation(Anchor + FVector(Index * 30 - 480, 150, (Index % 3 - 1) * 50));
		if (!TestScene.AddEdit(Dig))
		{
			AddError(TEXT("Could not add GPU Dig reference edits."));
			return false;
		}
	}
	TArray<SDFieldGpu::FEdit> Edits;
	TArray<SDFieldGpu::FNode> Nodes;
	FBox Bounds;
	if (!SDFieldGpu::BuildUpload(TestScene, Anchor, 2000.0, Edits, Nodes, Bounds))
	{
		AddError(TEXT("Could not upload GPU reference scene."));
		return false;
	}
	FRandomStream Random(715);
	TArray<FVector4f> Points;
	TArray<double> Expected;
	constexpr float Band = 80.0f;
	int32 NegativeSamples = 0;
	int32 PositiveSamples = 0;
	for (int32 Index = 0; Index < 256; ++Index)
	{
		const FVector Point = Anchor + FVector(Random.FRandRange(-180, 180), Random.FRandRange(-180, 180),
			Random.FRandRange(-180, 180));
		double Distance = 0.0;
		if (!TestScene.Evaluate(Point, Distance))
		{
			AddError(TEXT("Could not evaluate GPU reference point."));
			return false;
		}
		Points.Add(FVector4f(FVector3f(Point - Anchor), Band));
		Expected.Add(FMath::Clamp(Distance, -static_cast<double>(Band), static_cast<double>(Band)));
		NegativeSamples += Distance < 0.0 && Distance > -Band ? 1 : 0;
		PositiveSamples += Distance > 0.0 && Distance < Band ? 1 : 0;
	}
	if (NegativeSamples < 5 || PositiveSamples < 5)
	{
		AddError(TEXT("GPU comparison scene did not exercise both sides of the surface."));
		return false;
	}
	struct FReadbackResult
	{
		TArray<float> Distances;
		bool bSuccess = false;
	};
	TSharedRef<FReadbackResult, ESPMode::ThreadSafe> Result = MakeShared<FReadbackResult, ESPMode::ThreadSafe>();
	ENQUEUE_RENDER_COMMAND(TestSDFieldGpuEvaluation)(
		[Result, Edits = MoveTemp(Edits), Nodes = MoveTemp(Nodes), Points = MoveTemp(Points)]
		(FRHICommandListImmediate& RHICmdList) mutable
		{
			FRDGBuilder GraphBuilder(RHICmdList);
			const int32 Count = Points.Num();
			const int32 NodeCount = Nodes.Num();
			FRDGBufferRef EditBuffer = CreateStructuredBuffer(GraphBuilder, TEXT("SDField.TestEdits"), MoveTemp(Edits));
			FRDGBufferRef NodeBuffer = CreateStructuredBuffer(GraphBuilder, TEXT("SDField.TestNodes"), MoveTemp(Nodes));
			FRDGBufferRef PointBuffer = CreateStructuredBuffer(GraphBuilder, TEXT("SDField.TestPoints"), MoveTemp(Points));
			FRDGBufferRef Distances = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(float), Count),
				TEXT("SDField.TestDistances"));
			FSDFieldEvaluateTestCS::FParameters* ShaderParameters = GraphBuilder.AllocParameters<FSDFieldEvaluateTestCS::FParameters>();
			ShaderParameters->Edits = GraphBuilder.CreateSRV(EditBuffer);
			ShaderParameters->Nodes = GraphBuilder.CreateSRV(NodeBuffer);
			ShaderParameters->TestPoints = GraphBuilder.CreateSRV(PointBuffer);
			ShaderParameters->TestDistances = GraphBuilder.CreateUAV(Distances);
			ShaderParameters->NodeCount = NodeCount;
			ShaderParameters->TestPointCount = Count;
			TShaderMapRef<FSDFieldEvaluateTestCS> Shader(GetGlobalShaderMap(GMaxRHIFeatureLevel));
			FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("SDField.TestEvaluate"), Shader, ShaderParameters,
				FIntVector(FMath::DivideAndRoundUp(Count, 64), 1, 1));
			FRHIGPUBufferReadback Readback(TEXT("SDField.TestReadback"));
			AddEnqueueCopyPass(GraphBuilder, &Readback, Distances, Count * sizeof(float));
			GraphBuilder.Execute();
			RHICmdList.BlockUntilGPUIdle();
			if (Readback.IsReady())
			{
				const float* Values = static_cast<const float*>(Readback.Lock(Count * sizeof(float)));
				if (Values)
				{
					Result->Distances.Append(Values, Count);
					Readback.Unlock();
					Result->bSuccess = true;
				}
			}
		});
	FlushRenderingCommands();
	if (!Result->bSuccess || Result->Distances.Num() != Expected.Num())
	{
		AddError(TEXT("GPU SDF readback failed."));
		return false;
	}
	for (int32 Index = 0; Index < Expected.Num(); ++Index)
	{
		if (!FMath::IsNearlyEqual(static_cast<double>(Result->Distances[Index]), Expected[Index], 0.01))
		{
			AddError(FString::Printf(TEXT("GPU SDF sample %d differs: %g vs %g."),
				Index, Result->Distances[Index], Expected[Index]));
			break;
		}
	}
	return true;
}
#endif

struct FSDFieldGpuScene::FViewCache
{
	struct FPendingReadback
	{
		TUniquePtr<FRHIGPUBufferReadback> Readback;
		TArray<FSDFieldClipmapRequest> Requests;
	};

	FSDFieldClipmap Clipmap;
	TRefCountPtr<IPooledRenderTarget> Indirection;
	TRefCountPtr<IPooledRenderTarget> Atlas;
	TRefCountPtr<FRDGPooledBuffer> FreeWords;
	TArray<FPendingReadback> Readbacks;
	uint64 LastSeenFrame = 0;
	bool bReportedOverflow = false;
	bool bReportedInvalidCamera = false;
	bool bReportedInvalidScene = false;
};

FSDFieldGpuScene::FSDFieldGpuScene(const FAutoRegister& AutoRegister, UWorld* World)
	: FWorldSceneViewExtension(AutoRegister, World)
{
}

FSDFieldGpuScene::~FSDFieldGpuScene() = default;

void FSDFieldGpuScene::Update(const FSDFieldScene& NewScene, const FTransform& Transform, const FSDFieldGpuSettings& NewSettings)
{
	check(IsInGameThread());
	const FVector Scale = Transform.GetScale3D().GetAbs();
	if (!Transform.IsValid() || Scale.GetMin() <= UE_SMALL_NUMBER)
	{
		UE_LOG(LogSDFieldGpu, Error, TEXT("SDF actor transform is invalid or has zero scale; rendering disabled."));
		Disable();
		return;
	}
	TSharedRef<FSDFieldGpuScene, ESPMode::ThreadSafe> Self = StaticCastSharedRef<FSDFieldGpuScene>(AsShared());
	ENQUEUE_RENDER_COMMAND(UpdateSDFieldScene)(
		[Self, SceneCopy = NewScene, Transform, NewSettings](FRHICommandListImmediate&) mutable
		{
			Self->SetState_RenderThread(MoveTemp(SceneCopy), Transform, NewSettings);
		});
}

void FSDFieldGpuScene::Disable()
{
	check(IsInGameThread());
	TSharedRef<FSDFieldGpuScene, ESPMode::ThreadSafe> Self = StaticCastSharedRef<FSDFieldGpuScene>(AsShared());
	ENQUEUE_RENDER_COMMAND(DisableSDFieldScene)(
		[Self](FRHICommandListImmediate&)
		{
			Self->bEnabled = false;
			Self->Views.Reset();
		});
}

void FSDFieldGpuScene::SetState_RenderThread(FSDFieldScene&& NewScene, const FTransform& NewTransform,
	const FSDFieldGpuSettings& NewSettings)
{
	check(IsInRenderingThread());
	if (!bEnabled || !SDFieldGpu::SameLayout(Settings, NewSettings))
	{
		Views.Reset();
		bReportedUnsupported = false;
	}
	else
	{
		for (auto& Pair : Views)
		{
			Pair.Value->Clipmap.MarkSceneChanges(Scene.GetEdits(), NewScene.GetEdits());
		}
	}
	Scene = MoveTemp(NewScene);
	ActorTransform = NewTransform;
	Settings = NewSettings;
	bEnabled = true;
}

void FSDFieldGpuScene::PrePostProcessPass_RenderThread(FRDGBuilder& GraphBuilder, const FSceneView& View,
	const FPostProcessingInputs& Inputs)
{
	check(IsInRenderingThread());
	if (!bEnabled || Scene.GetEdits().IsEmpty() || View.bIsSceneCapture || View.bIsReflectionCapture)
	{
		return;
	}
	if (View.GetFeatureLevel() < ERHIFeatureLevel::SM5 || !Inputs.SceneTextures)
	{
		if (!bReportedUnsupported)
		{
			UE_LOG(LogSDFieldGpu, Warning, TEXT("SDF rendering requires SM5 and deferred scene textures."));
			bReportedUnsupported = true;
		}
		return;
	}
	FRDGTextureRef SceneColor = (*Inputs.SceneTextures)->SceneColorTexture;
	FRDGTextureRef SceneDepth = (*Inputs.SceneTextures)->SceneDepthTexture;
	if (!SceneColor || !SceneDepth || !EnumHasAnyFlags(SceneDepth->Desc.Flags, TexCreate_DepthStencilTargetable)
		|| SceneDepth->Desc.NumSamples != 1 || SceneColor->Desc.NumSamples != 1)
	{
		if (!bReportedUnsupported)
		{
			UE_LOG(LogSDFieldGpu, Warning, TEXT("SDF rendering requires single-sample, writable scene color and depth."));
			bReportedUnsupported = true;
		}
		return;
	}
	const uint32 ViewKey = View.GetViewKey();
	TSharedPtr<FViewCache, ESPMode::ThreadSafe>& CachePtr = Views.FindOrAdd(ViewKey);
	if (!CachePtr)
	{
		CachePtr = MakeShared<FViewCache, ESPMode::ThreadSafe>();
		if (!CachePtr->Clipmap.Initialize(Settings.Clipmap))
		{
			UE_LOG(LogSDFieldGpu, Error, TEXT("Invalid clipmap settings; SDF rendering disabled."));
			Views.Remove(ViewKey);
			return;
		}
	}
	FViewCache& Cache = *CachePtr;
	Cache.LastSeenFrame = GFrameNumberRenderThread;
	const FVector Anchor = ActorTransform.InverseTransformPosition(View.ViewLocation);
	if (!Cache.Clipmap.MoveCenter(Anchor))
	{
		if (!Cache.bReportedInvalidCamera)
		{
			UE_LOG(LogSDFieldGpu, Error, TEXT("Camera is outside the supported SDF clipmap coordinate range."));
			Cache.bReportedInvalidCamera = true;
		}
		return;
	}
	Cache.bReportedInvalidCamera = false;
	for (int32 Index = Cache.Readbacks.Num() - 1; Index >= 0; --Index)
	{
		FViewCache::FPendingReadback& Pending = Cache.Readbacks[Index];
		if (!Pending.Readback->IsReady())
		{
			continue;
		}
		const uint32 Bytes = Pending.Requests.Num() * sizeof(uint32);
		const uint32* Failures = static_cast<const uint32*>(Pending.Readback->Lock(Bytes));
		bool bAnyFailure = Failures == nullptr;
		for (int32 RequestIndex = 0; RequestIndex < Pending.Requests.Num(); ++RequestIndex)
		{
			if (!Failures || Failures[RequestIndex] != 0)
			{
				Cache.Clipmap.Retry(Pending.Requests[RequestIndex]);
				bAnyFailure = true;
			}
		}
		if (Failures)
		{
			Pending.Readback->Unlock();
		}
		if (bAnyFailure && !Cache.bReportedOverflow)
		{
			UE_LOG(LogSDFieldGpu, Warning, TEXT("SDF GPU brick allocation failed; increase the brick budget. Failed bricks will be retried."));
			Cache.bReportedOverflow = true;
		}
		Cache.Readbacks.RemoveAtSwap(Index);
	}

	const TArray<FSDFieldSpatialNode>& SpatialNodes = Scene.GetSpatialNodes();
	if (SpatialNodes.IsEmpty() || !SpatialNodes[0].bBoundsUsable)
	{
		if (!Cache.bReportedInvalidScene)
		{
			UE_LOG(LogSDFieldGpu, Error, TEXT("SDF scene bounds are outside the supported GPU numeric range."));
			Cache.bReportedInvalidScene = true;
		}
		return;
	}
	FBox SceneBounds = SpatialNodes[0].Bounds;
	TArray<SDFieldGpu::FEdit> Edits;
	TArray<SDFieldGpu::FNode> Nodes;
	if (Cache.Readbacks.Num() < 4 && Cache.Clipmap.GetPendingBuildCount() > 0)
	{
		const double ClipExtent = Settings.Clipmap.CellSize * 4.0 * Settings.Clipmap.BricksPerAxis
			* (1 << (Settings.Clipmap.Levels - 1));
		if (!SDFieldGpu::BuildUpload(Scene, Anchor, ClipExtent, Edits, Nodes, SceneBounds))
		{
			if (!Cache.bReportedInvalidScene)
			{
				UE_LOG(LogSDFieldGpu, Error, TEXT("SDF scene is outside the supported GPU numeric range."));
				Cache.bReportedInvalidScene = true;
			}
			return;
		}
	}
	Cache.bReportedInvalidScene = false;
	const int32 N = Settings.Clipmap.BricksPerAxis;
	const int32 AtlasDepth = FMath::DivideAndRoundUp(Settings.MaxBricks, 256) * 5;
	FRDGTextureRef Indirection;
	FRDGTextureRef Atlas;
	FRDGBufferRef FreeWords;
	if (!Cache.Indirection)
	{
		const ETextureCreateFlags Flags = TexCreate_ShaderResource | TexCreate_UAV;
		Indirection = GraphBuilder.CreateTexture(FRDGTextureDesc::Create3D(
			FIntVector(N, N, N * Settings.Clipmap.Levels), PF_R32_UINT, FClearValueBinding::None, Flags),
			TEXT("SDField.Indirection"));
		Atlas = GraphBuilder.CreateTexture(FRDGTextureDesc::Create3D(
			FIntVector(80, 80, AtlasDepth), PF_R32_FLOAT, FClearValueBinding::None, Flags),
			TEXT("SDField.BrickAtlas"));
		FreeWords = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32),
			FMath::DivideAndRoundUp(Settings.MaxBricks, 32)), TEXT("SDField.FreeWords"));
		Cache.Indirection = GraphBuilder.ConvertToExternalTexture(Indirection);
		Cache.Atlas = GraphBuilder.ConvertToExternalTexture(Atlas);
		Cache.FreeWords = GraphBuilder.ConvertToExternalBuffer(FreeWords);
		AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(Indirection), 0u);
		AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(Atlas), 0.0f);
		AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(FreeWords), MAX_uint32);
	}
	else
	{
		Indirection = GraphBuilder.RegisterExternalTexture(Cache.Indirection);
		Atlas = GraphBuilder.RegisterExternalTexture(Cache.Atlas);
		FreeWords = GraphBuilder.RegisterExternalBuffer(Cache.FreeWords);
	}

	TArray<FSDFieldClipmapRequest> Clears;
	TArray<FSDFieldClipmapRequest> Builds;
	if (!Cache.Clipmap.TakeUpdates(Scene, Cache.Readbacks.Num() < 4 ? Settings.MaxUpdatesPerFrame : 0, Clears, Builds))
	{
		UE_LOG(LogSDFieldGpu, Error, TEXT("Failed to schedule SDF clipmap updates."));
		return;
	}
	FGlobalShaderMap* ShaderMap = GetGlobalShaderMap(View.GetFeatureLevel());
	if (!Clears.IsEmpty())
	{
		TArray<SDFieldGpu::FRequest> Requests;
		Requests.Reserve(Clears.Num());
		for (const FSDFieldClipmapRequest& Request : Clears)
		{
			Requests.Add(SDFieldGpu::MakeRequest(Request, Cache.Clipmap, Anchor));
		}
		FRDGBufferRef RequestBuffer = CreateStructuredBuffer(GraphBuilder, TEXT("SDField.ClearRequests"), MoveTemp(Requests));
		FSDFieldClearBricksCS::FParameters* Parameters = GraphBuilder.AllocParameters<FSDFieldClearBricksCS::FParameters>();
		Parameters->Requests = GraphBuilder.CreateSRV(RequestBuffer);
		Parameters->Indirection = GraphBuilder.CreateUAV(Indirection);
		Parameters->FreeWords = GraphBuilder.CreateUAV(FreeWords);
		Parameters->RequestCount = Clears.Num();
		Parameters->GridSize = N;
		TShaderMapRef<FSDFieldClearBricksCS> Shader(ShaderMap);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("SDField.ClearBricks"), Shader, Parameters,
			FIntVector(FMath::DivideAndRoundUp(Clears.Num(), 64), 1, 1));
	}
	if (!Builds.IsEmpty())
	{
		TArray<SDFieldGpu::FRequest> Requests;
		Requests.Reserve(Builds.Num());
		for (const FSDFieldClipmapRequest& Request : Builds)
		{
			Requests.Add(SDFieldGpu::MakeRequest(Request, Cache.Clipmap, Anchor));
		}
		FRDGBufferRef RequestBuffer = CreateStructuredBuffer(GraphBuilder, TEXT("SDField.BuildRequests"), MoveTemp(Requests));
		FRDGBufferRef EditBuffer = CreateStructuredBuffer(GraphBuilder, TEXT("SDField.Edits"), MoveTemp(Edits));
		FRDGBufferRef NodeBuffer = CreateStructuredBuffer(GraphBuilder, TEXT("SDField.Nodes"), MoveTemp(Nodes));
		FRDGBufferRef Status = GraphBuilder.CreateBuffer(FRDGBufferDesc::CreateStructuredDesc(sizeof(uint32), Builds.Num()),
			TEXT("SDField.BuildStatus"));
		AddClearUAVPass(GraphBuilder, GraphBuilder.CreateUAV(Status), 0u);
		FSDFieldBuildBricksCS::FParameters* Parameters = GraphBuilder.AllocParameters<FSDFieldBuildBricksCS::FParameters>();
		Parameters->Edits = GraphBuilder.CreateSRV(EditBuffer);
		Parameters->Nodes = GraphBuilder.CreateSRV(NodeBuffer);
		Parameters->Requests = GraphBuilder.CreateSRV(RequestBuffer);
		Parameters->Indirection = GraphBuilder.CreateUAV(Indirection);
		Parameters->BrickAtlas = GraphBuilder.CreateUAV(Atlas);
		Parameters->FreeWords = GraphBuilder.CreateUAV(FreeWords);
		Parameters->Status = GraphBuilder.CreateUAV(Status);
		Parameters->RequestCount = Builds.Num();
		Parameters->NodeCount = Scene.GetSpatialNodes().Num();
		Parameters->GridSize = N;
		Parameters->MaxBricks = Settings.MaxBricks;
		TShaderMapRef<FSDFieldBuildBricksCS> Shader(ShaderMap);
		FComputeShaderUtils::AddPass(GraphBuilder, RDG_EVENT_NAME("SDField.BuildBricks"), Shader, Parameters,
			FIntVector(Builds.Num(), 1, 1));
		FViewCache::FPendingReadback& Pending = Cache.Readbacks.AddDefaulted_GetRef();
		Pending.Readback = MakeUnique<FRHIGPUBufferReadback>(TEXT("SDField.BrickStatus"));
		Pending.Requests = MoveTemp(Builds);
		AddEnqueueCopyPass(GraphBuilder, Pending.Readback.Get(), Status, Pending.Requests.Num() * sizeof(uint32));
	}

	const FIntRect ViewRect = UE::FXRenderingUtils::GetRawViewRectUnsafe(View);
	if (ViewRect.Width() <= 0 || ViewRect.Height() <= 0)
	{
		return;
	}
	FSDFieldRaymarchPS::FParameters* Parameters = GraphBuilder.AllocParameters<FSDFieldRaymarchPS::FParameters>();
	Parameters->FieldIndirection = Indirection;
	Parameters->FieldAtlas = Atlas;
	Parameters->FieldSampler = TStaticSamplerState<SF_Trilinear, AM_Clamp, AM_Clamp, AM_Clamp>::GetRHI();
	for (int32 Level = 0; Level < 6; ++Level)
	{
		Parameters->ClipOrigins[Level] = FVector4f(0, 0, 0, 0);
		Parameters->ClipSlots[Level] = FIntVector4(0, 0, 0, 0);
		if (Level < Settings.Clipmap.Levels)
		{
			const FIntVector Origin = Cache.Clipmap.GetOrigin(Level);
			const double Cell = Cache.Clipmap.GetCellSize(Level);
			const FVector RelativeOrigin = FVector(Origin) * (Cell * 4.0) - Anchor;
			Parameters->ClipOrigins[Level] = FVector4f(FVector3f(RelativeOrigin), static_cast<float>(Cell));
			auto Wrap = [N](int32 Value) { const int32 Result = Value % N; return Result < 0 ? Result + N : Result; };
			Parameters->ClipSlots[Level] = FIntVector4(Wrap(Origin.X), Wrap(Origin.Y), Wrap(Origin.Z), 0);
		}
	}
	Parameters->ClipLevels = Settings.Clipmap.Levels;
	Parameters->GridSize = N;
	Parameters->MaxRaySteps = Settings.MaxRaySteps;
	Parameters->AtlasDimensions = FVector3f(80, 80, AtlasDepth);
	Parameters->SceneMin = FVector3f(SceneBounds.Min - Anchor);
	Parameters->SceneMax = FVector3f(SceneBounds.Max - Anchor);
	Parameters->SurfaceColor = FVector4f(Settings.Color);
	const FMatrix FieldToTranslated = FTranslationMatrix(Anchor) * ActorTransform.ToMatrixWithScale()
		* FTranslationMatrix(View.ViewMatrices.GetPreViewTranslation());
	Parameters->ClipToTranslatedWorld = FMatrix44f(View.ViewMatrices.GetInvTranslatedViewProjectionMatrix());
	Parameters->TranslatedWorldToClip = FMatrix44f(View.ViewMatrices.GetTranslatedViewProjectionMatrix());
	Parameters->TranslatedToField = FMatrix44f(FieldToTranslated.InverseFast());
	Parameters->FieldToTranslated = FMatrix44f(FieldToTranslated);
	Parameters->CameraTranslated = FVector3f(View.ViewLocation + View.ViewMatrices.GetPreViewTranslation());
	Parameters->ViewMin = FVector2f(ViewRect.Min);
	Parameters->ViewSize = FVector2f(ViewRect.Size());
	Parameters->IsPerspective = View.ViewMatrices.IsPerspectiveProjection() ? 1u : 0u;
	Parameters->RenderTargets[0] = FRenderTargetBinding(SceneColor, ERenderTargetLoadAction::ELoad);
	Parameters->RenderTargets.DepthStencil = FDepthStencilBinding(SceneDepth, ERenderTargetLoadAction::ELoad,
		ERenderTargetLoadAction::ELoad, FExclusiveDepthStencil::DepthWrite_StencilNop);
	TShaderMapRef<FSDFieldRaymarchPS> Shader(ShaderMap);
	FPixelShaderUtils::AddFullscreenPass(GraphBuilder, ShaderMap, RDG_EVENT_NAME("SDField.Raymarch"), Shader,
		Parameters, ViewRect, nullptr, nullptr, TStaticDepthStencilState<true, CF_DepthNearOrEqual>::GetRHI());

	for (auto It = Views.CreateIterator(); It; ++It)
	{
		if (It.Value()->LastSeenFrame + 300 < GFrameNumberRenderThread)
		{
			It.RemoveCurrent();
		}
	}
}
