#include "SDFieldDebugComponent.h"

#include "Components/LineBatchComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "SDFieldActorComponent.h"
#include "SDFieldCollisionComponent.h"
#include "SDFieldSurfaceMesh.h"

DEFINE_LOG_CATEGORY_STATIC(LogSDFieldDebug, Log, All);

USDFieldDebugComponent::USDFieldDebugComponent()
{
	// FVoxelStackLayer 的默认构造会选择默认层；调试必须由用户明确指定，不能误显示另一个星球/空层。
	VolumeLayer.Stack = nullptr;
	VolumeLayer.Layer = nullptr;
#if !UE_BUILD_SHIPPING && !UE_SERVER
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickInterval = 0.1f;
	PrimaryComponentTick.TickGroup = TG_PostUpdateWork;
#endif
}

void USDFieldDebugComponent::TickComponent(
	const float DeltaTime, const ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	if (GetWorld() && GetWorld()->GetNetMode() == NM_DedicatedServer)
	{
		DestroyVisualization();
		Status = TEXT("Visualization disabled on Dedicated Server.");
		SetComponentTickEnabled(false);
		return;
	}
	if (!bEnabled)
	{
		if (bWasEnabled)
		{
			DestroyVisualization();
			Status = TEXT("Automatic preview disabled.");
		}
		bWasEnabled = false;
		bInitialRefresh = true;
		return;
	}
	bWasEnabled = true;
	if (!FMath::IsFinite(RefreshInterval) || RefreshInterval < 0.1f)
	{
		Fail(TEXT("RefreshInterval must be finite and at least 0.1 seconds."));
		return;
	}
	TimeSinceRefresh += DeltaTime;
	if (bInitialRefresh || TimeSinceRefresh >= RefreshInterval)
	{
		RefreshDebugPreview();
	}
}

bool USDFieldDebugComponent::RefreshDebugPreview()
{
	check(IsInGameThread());
	bInitialRefresh = false;
	bWasEnabled = bEnabled;
	TimeSinceRefresh = 0.f;
#if UE_BUILD_SHIPPING || UE_SERVER
	return Fail(TEXT("Combined SDF visualization is disabled in Shipping and Server builds."));
#else
	UWorld* World = GetWorld();
	if (!IsRegistered() || !World || !World->IsGameWorld() || World->GetNetMode() == NM_DedicatedServer)
	{
		return Fail(TEXT("Run this debug preview in PIE or a non-dedicated game world."));
	}
	if (!IsValid(TargetBuilding) || TargetBuilding->GetWorld() != World)
	{
		return Fail(TEXT("Select a live TargetBuilding in this world."));
	}
	TInlineComponentArray<USDFieldCollisionComponent*> Fields;
	GetOwner()->GetComponents(Fields);
	if (Fields.Num() != 1 || !Fields[0]->IsRegistered())
	{
		return Fail(TEXT("The debug component owner must have exactly one registered SDFieldCollisionComponent."));
	}
	USDFieldCollisionComponent* Field = Fields[0];
	TInlineComponentArray<USDFieldActorComponent*> Sources;
	TargetBuilding->GetComponents(Sources);
	if (Sources.Num() != 1 || !Sources[0]->IsRegisteredWithField(Field))
	{
		return Fail(TEXT("TargetBuilding must have exactly one SDFieldActorComponent successfully registered with this field."));
	}
	if (!VolumeLayer.IsValid() || VolumeLayer.GetType() != EVoxelLayerType::Volume || VoxelLOD < 0 || VoxelLOD > 30)
	{
		return Fail(TEXT("Select the planet's valid final VolumeLayer and a VoxelLOD in 0..30."));
	}
	if (!FMath::IsFinite(RegionMargin) || RegionMargin < 0.f ||
		!FMath::IsFinite(RefreshInterval) || RefreshInterval < 0.1f)
	{
		return Fail(TEXT("RegionMargin must be finite and nonnegative; RefreshInterval must be at least 0.1 seconds."));
	}

	FBox Bounds(ForceInit);
	TInlineComponentArray<UStaticMeshComponent*> Meshes;
	TargetBuilding->GetComponents(Meshes);
	for (const UStaticMeshComponent* Mesh : Meshes)
	{
		if (Mesh->GetStaticMesh())
		{
			Bounds += Mesh->CalcBounds(Mesh->GetComponentTransform()).GetBox();
		}
	}
	if (!Bounds.IsValid)
	{
		return Fail(TEXT("TargetBuilding has no static mesh bounds to preview."));
	}
	Bounds = Bounds.ExpandBy(double(RegionMargin));

	FSDFieldSurfaceMesh Surface;
	FIntVector Size;
	FString Error;
	if (!SDFieldSurface::SampleRegion(
		Bounds, SampleSpacing, MaxSamples,
		[&](const TArray<FVector>& Positions, TArray<float>& Values, FString& SampleError)
		{
			if (!Field->SampleVoxelVolume(VolumeLayer, Positions, Values, VoxelLOD))
			{
				SampleError = TEXT("Planet/building SDF sampling failed; see LogSDFieldCollision for details.");
				return false;
			}
			return true;
		}, Surface, Size, Error))
	{
		return Fail(Error);
	}
	const int32 TriangleCount = Surface.Triangles.Num() / 3;
	if (TriangleCount > 100000)
	{
		return Fail(TEXT("Preview exceeds 100000 triangles. Increase SampleSpacing or reduce RegionMargin."));
	}

	if (!Visualization)
	{
		Visualization = NewObject<ULineBatchComponent>(GetOwner(), NAME_None, RF_Transient | RF_DuplicateTransient);
		Visualization->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Visualization->SetGenerateOverlapEvents(false);
		Visualization->SetCastShadow(false);
		Visualization->SetVisibleInRayTracing(false);
		Visualization->SetAffectDistanceFieldLighting(false);
		Visualization->bCalculateAccurateBounds = true;
		Visualization->RegisterComponent();
		Visualization->SetComponentTickEnabled(false);
	}
	Visualization->Flush();
	const uint8 Depth = bDrawOnTop ? SDPG_Foreground : SDPG_World;
	TSet<FIntPoint> Edges;
	TArray<FBatchedLine> Lines;
	Edges.Reserve(Surface.Triangles.Num());
	Lines.Reserve(Surface.Triangles.Num());
	for (int32 Index = 0; Index < Surface.Triangles.Num(); Index += 3)
	{
		for (int32 Edge = 0; Edge < 3; ++Edge)
		{
			const int32 A = Surface.Triangles[Index + Edge];
			const int32 B = Surface.Triangles[Index + (Edge + 1) % 3];
			const FIntPoint Key(FMath::Min(A, B), FMath::Max(A, B));
			if (!Edges.Contains(Key))
			{
				Edges.Add(Key);
				Lines.Emplace(Surface.Vertices[A], Surface.Vertices[B], FLinearColor(SurfaceColor), 0.f, 1.f, Depth);
			}
		}
	}
	Visualization->DrawLines(Lines);
	const FBox SampleBounds(Bounds.Min, Bounds.Min + FVector(Size - FIntVector(1)) * double(SampleSpacing));
	Visualization->DrawBox(SampleBounds.GetCenter(), SampleBounds.GetExtent(), FLinearColor::Yellow, 0.f, Depth, 1.f);
	Status = FString::Printf(TEXT("%s: %d x %d x %d samples, %d triangles%s"),
		*TargetBuilding->GetName(), Size.X, Size.Y, Size.Z, TriangleCount,
		TriangleCount == 0 ? TEXT(" (no zero surface in this region)") : TEXT(""));
	LastError.Reset();
	return true;
#endif
}

bool USDFieldDebugComponent::Fail(const FString& Error)
{
	DestroyVisualization();
	Status = Error;
	if (LastError != Error)
	{
		UE_LOG(LogSDFieldDebug, Error, TEXT("%s: %s"), *GetPathName(), *Error);
		LastError = Error;
	}
	return false;
}

void USDFieldDebugComponent::DestroyVisualization()
{
	if (Visualization)
	{
		Visualization->DestroyComponent();
		Visualization = nullptr;
	}
}

void USDFieldDebugComponent::ClearDebugPreview()
{
	check(IsInGameThread());
	bEnabled = false;
	bWasEnabled = false;
	DestroyVisualization();
	Status = TEXT("Preview cleared; automatic refresh disabled.");
	LastError.Reset();
	bInitialRefresh = true;
	TimeSinceRefresh = 0.f;
}

void USDFieldDebugComponent::OnUnregister()
{
	DestroyVisualization();
	bInitialRefresh = true;
	TimeSinceRefresh = 0.f;
	Super::OnUnregister();
}
