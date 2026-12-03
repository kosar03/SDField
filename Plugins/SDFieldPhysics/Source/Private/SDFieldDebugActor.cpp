#include "SDFieldDebugActor.h"
#include "SDFieldCollisionComponent.h"
#include "SDFieldCollisionMesh.h"
#include "SDFieldDigHistory.h"
#include "SDFieldGpuScene.h"

#include "Async/Async.h"
#include "Engine/World.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/ShapeComponent.h"
#include "Components/SphereComponent.h"
#include "MeshElementCollector.h"
#include "ProceduralMeshComponent.h"
#include "PrimitiveDrawingUtils.h"
#include "PrimitiveSceneProxy.h"
#include "PrimitiveViewRelevance.h"
#include "PhysicsEngine/BodySetup.h"
#include "SceneView.h"

DEFINE_LOG_CATEGORY_STATIC(LogSDFieldPreview, Log, All);

namespace SDFieldPreview
{
	bool IsPositiveUniformScale(const FVector& Scale)
	{
		return FMath::IsFinite(Scale.X) && FMath::IsFinite(Scale.Y) && FMath::IsFinite(Scale.Z)
			&& Scale.X > UE_SMALL_NUMBER && Scale.Y > UE_SMALL_NUMBER && Scale.Z > UE_SMALL_NUMBER
			&& FMath::IsNearlyEqual(Scale.X, Scale.Y, 1.e-5) && FMath::IsNearlyEqual(Scale.X, Scale.Z, 1.e-5);
	}

	TArray<FVector> MakeScaledConvex(const FSDFieldEdit& Edit)
	{
		constexpr int32 Sides = 16;
		constexpr int32 HemisphereSteps = 6;
		const double Radius = Edit.Dimensions.X;
		const double Segment = Edit.Shape == ESDFieldShape::Capsule ? Edit.Dimensions.Z - Radius : 0.0;
		const FVector Scale = Edit.Transform.GetScale3D().GetAbs();
		TArray<FVector> Points;
		Points.Reserve(Sides * HemisphereSteps * 2 + 2);
		for (int32 Sign : {-1, 1})
		{
			for (int32 Latitude = 0; Latitude < HemisphereSteps; ++Latitude)
			{
				if (Segment == 0.0 && Sign > 0 && Latitude == 0)
				{
					continue;
				}
				const double Angle = (PI * 0.5) * Latitude / HemisphereSteps;
				const double RingRadius = Radius * FMath::Cos(Angle);
				const double Z = Sign * (Segment + Radius * FMath::Sin(Angle));
				for (int32 Side = 0; Side < Sides; ++Side)
				{
					const double Azimuth = 2.0 * PI * Side / Sides;
					Points.Add(FVector(RingRadius * FMath::Cos(Azimuth), RingRadius * FMath::Sin(Azimuth), Z) * Scale);
				}
			}
			Points.Add(FVector(0, 0, Sign * (Segment + Radius)) * Scale);
		}
		return Points;
	}

	TArray<FVector> MakeObstacleConvex(const FSDFieldEdit& Edit)
	{
		if (Edit.Shape != ESDFieldShape::Box)
		{
			return MakeScaledConvex(Edit);
		}
		const FVector Extent = Edit.Dimensions * Edit.Transform.GetScale3D().GetAbs();
		TArray<FVector> Points;
		Points.Reserve(8);
		for (int32 Corner = 0; Corner < 8; ++Corner)
		{
			Points.Add(FVector((Corner & 1) ? Extent.X : -Extent.X,
				(Corner & 2) ? Extent.Y : -Extent.Y, (Corner & 4) ? Extent.Z : -Extent.Z));
		}
		return Points;
	}

	bool SameDynamicCollisionInputs(const TArray<FSDFieldEdit>& A, const TArray<FSDFieldEdit>& B, double Tolerance)
	{
		if (A.Num() != B.Num() || A.IsEmpty())
		{
			return false;
		}
		if (A.Num() == 1)
		{
			return true;
		}
		const FSDFieldEdit& ObstacleA = A[0];
		const FSDFieldEdit& ObstacleB = B[0];
		if (ObstacleA.Shape != ObstacleB.Shape || !ObstacleA.Dimensions.Equals(ObstacleB.Dimensions, 0.0)
			|| !ObstacleA.Transform.GetScale3D().Equals(ObstacleB.Transform.GetScale3D(), 0.0))
		{
			return false;
		}
		for (int32 Index = 1; Index < A.Num(); ++Index)
		{
			const FSDFieldEdit& DigA = A[Index];
			const FSDFieldEdit& DigB = B[Index];
			if (DigA.Shape != DigB.Shape || !DigA.Dimensions.Equals(DigB.Dimensions, 0.0)
				|| !DigA.Transform.GetScale3D().Equals(DigB.Transform.GetScale3D(), 0.0))
			{
				return false;
			}
			const FQuat ObstacleRotationA = ObstacleA.Transform.GetRotation();
			const FQuat ObstacleRotationB = ObstacleB.Transform.GetRotation();
			const FVector PositionA = ObstacleRotationA.UnrotateVector(DigA.Transform.GetLocation() - ObstacleA.Transform.GetLocation());
			const FVector PositionB = ObstacleRotationB.UnrotateVector(DigB.Transform.GetLocation() - ObstacleB.Transform.GetLocation());
			const FQuat RotationA = ObstacleRotationA.Inverse() * DigA.Transform.GetRotation();
			const FQuat RotationB = ObstacleRotationB.Inverse() * DigB.Transform.GetRotation();
			const double Radius = (DigA.Dimensions * DigA.Transform.GetScale3D().GetAbs()).Size();
			if (FVector::Distance(PositionA, PositionB) > Tolerance
				|| RotationA.AngularDistance(RotationB) * Radius > Tolerance)
			{
				return false;
			}
		}
		return true;
	}

	FTransform MakeBodyTransform(const FSDFieldEdit& Edit, const FVector& BakedScale, const FTransform& ActorTransform)
	{
		FTransform Local = Edit.Transform;
		Local.SetScale3D(Edit.Transform.GetScale3D().GetAbs() / BakedScale);
		return Local * ActorTransform;
	}
}

struct ASDFieldDebugActor::FDynamicCollisionState
{
	TWeakObjectPtr<UProceduralMeshComponent> Body;
	TArray<FSDFieldEdit> Inputs;
	uint64 Generation = 0;
	double CellSize = 0.0;
	bool bInFlight = false;
	bool bReady = false;
	bool bEmpty = false;
	bool bPendingEmpty = false;
	bool bPendingCarved = false;
	bool bWarnedResolution = false;
	bool bRefresh = false;
};

namespace
{
	class FSDFieldPreviewSceneProxy final : public FPrimitiveSceneProxy
	{
	public:
		FSDFieldPreviewSceneProxy(const USDFieldDebugComponent* Component, const FVector& InExtent)
			: FPrimitiveSceneProxy(Component), Points(Component->GetSurfacePoints()), Boxes(Component->GetDebugBoxes()),
			Extent(InExtent), RayStart(Component->GetDebugRayStart()), RayEnd(Component->GetDebugRayEnd()),
			bDrawRay(Component->HasDebugRay())
		{
			bWillEverBeLit = false;
		}

		virtual SIZE_T GetTypeHash() const override
		{
			static size_t Unique;
			return reinterpret_cast<SIZE_T>(&Unique);
		}

		virtual void GetDynamicMeshElements(const TArray<const FSceneView*>& Views, const FSceneViewFamily& ViewFamily,
			uint32 VisibilityMap, FMeshElementCollector& Collector) const override
		{
			for (int32 ViewIndex = 0; ViewIndex < Views.Num(); ++ViewIndex)
			{
				if ((VisibilityMap & (1u << ViewIndex)) == 0)
				{
					continue;
				}
				FPrimitiveDrawInterface* PDI = Collector.GetPDI(ViewIndex);
				const FMatrix& Transform = GetLocalToWorld();
				DrawOrientedWireBox(PDI, Transform.GetOrigin(), Transform.GetScaledAxis(EAxis::X),
					Transform.GetScaledAxis(EAxis::Y), Transform.GetScaledAxis(EAxis::Z),
					Extent, FLinearColor(0.3f, 0.3f, 0.3f), SDPG_World);
				for (const FVector& Point : Points)
				{
					PDI->DrawPoint(Transform.TransformPosition(Point), FLinearColor(0.0f, 0.8f, 1.0f), 5.0f, SDPG_World);
				}
				for (const FSDFieldDebugBox& Box : Boxes)
				{
					DrawOrientedWireBox(PDI, Transform.TransformPosition(Box.Bounds.GetCenter()),
						Transform.GetScaledAxis(EAxis::X), Transform.GetScaledAxis(EAxis::Y),
						Transform.GetScaledAxis(EAxis::Z), Box.Bounds.GetExtent(), FLinearColor(Box.Color), SDPG_World);
				}
				if (bDrawRay)
				{
					PDI->DrawLine(Transform.TransformPosition(RayStart), Transform.TransformPosition(RayEnd),
						FLinearColor::Red, SDPG_World, 2.0f);
				}
			}
		}

		virtual FPrimitiveViewRelevance GetViewRelevance(const FSceneView* View) const override
		{
			FPrimitiveViewRelevance Result;
			Result.bDrawRelevance = IsShown(View);
			Result.bDynamicRelevance = true;
			Result.bEditorPrimitiveRelevance = UseEditorCompositing(View);
			return Result;
		}

		virtual uint32 GetMemoryFootprint() const override
		{
			return sizeof(*this) + FPrimitiveSceneProxy::GetAllocatedSize() + Points.GetAllocatedSize() + Boxes.GetAllocatedSize();
		}

	private:
		TArray<FVector> Points;
		TArray<FSDFieldDebugBox> Boxes;
		FVector Extent;
		FVector RayStart;
		FVector RayEnd;
		bool bDrawRay;
	};
}

USDFieldDebugComponent::USDFieldDebugComponent()
{
	SetCollisionEnabled(ECollisionEnabled::NoCollision);
	SetGenerateOverlapEvents(false);
	CastShadow = false;
}

USDFieldDebugComponent::~USDFieldDebugComponent() = default;

void USDFieldDebugComponent::OnRegister()
{
	Super::OnRegister();
	if (!IsTemplate() && GetWorld() && !IsRunningDedicatedServer())
	{
		GpuScene = FSceneViewExtensions::NewExtension<FSDFieldGpuScene>(GetWorld());
		if (GpuSettings)
		{
			GpuScene->Update(GpuSceneData, GetComponentTransform(), *GpuSettings);
		}
	}
}

void USDFieldDebugComponent::OnUnregister()
{
	if (GpuScene)
	{
		GpuScene->Disable();
		GpuScene.Reset();
	}
	Super::OnUnregister();
}

void USDFieldDebugComponent::OnUpdateTransform(EUpdateTransformFlags UpdateTransformFlags, ETeleportType Teleport)
{
	Super::OnUpdateTransform(UpdateTransformFlags, Teleport);
	if (GpuScene && GpuSettings)
	{
		GpuScene->Update(GpuSceneData, GetComponentTransform(), *GpuSettings);
	}
}

void USDFieldDebugComponent::SetGpuScene(const FSDFieldScene& Scene, const FSDFieldGpuSettings& Settings)
{
	GpuSceneData = Scene;
	GpuSettings = MakeShared<FSDFieldGpuSettings>(Settings);
	if (GpuScene)
	{
		GpuScene->Update(GpuSceneData, GetComponentTransform(), *GpuSettings);
	}
}

void USDFieldDebugComponent::UpdateGpuScene(const FSDFieldScene& Scene)
{
	if (!GpuSettings)
	{
		return;
	}
	GpuSceneData = Scene;
	if (GpuScene)
	{
		GpuScene->Update(GpuSceneData, GetComponentTransform(), *GpuSettings);
	}
}

void USDFieldDebugComponent::UpdateGpuEdits(const TArray<FSDFieldEdit>& Edits, const TArray<int32>& ChangedIndices)
{
	if (!GpuSettings)
	{
		return;
	}
	for (int32 Index : ChangedIndices)
	{
		if (!Edits.IsValidIndex(Index) || !GpuSceneData.UpdateEdit(Index, Edits[Index]))
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to update dynamic SDF edit %d; GPU preview disabled."), Index);
			DisableGpuScene();
			return;
		}
	}
	if (GpuScene)
	{
		GpuScene->Update(GpuSceneData, GetComponentTransform(), *GpuSettings);
	}
}

void USDFieldDebugComponent::DisableGpuScene()
{
	GpuSettings.Reset();
	if (GpuScene)
	{
		GpuScene->Disable();
	}
}

void USDFieldDebugComponent::UpdateSpatialDebug(const FSDFieldScene& Scene, bool bShowNodes, bool bShowRay,
	const FVector& RayOrigin, const FVector& RayDirection, double RayLength)
{
	if (!bShowNodes && !bShowRay && DebugBoxes.IsEmpty() && !bHasDebugRay)
	{
		return;
	}
	DebugBoxes.Reset();
	bHasDebugRay = false;
	TArray<int32> VisitedNodes;
	TArray<int32> HitEdits;
	if (bShowRay)
	{
		if (!Scene.TraceSpatialRay(RayOrigin, RayDirection, RayLength, VisitedNodes, HitEdits))
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Invalid SDF BVH debug ray or unsupported numeric range."));
		}
		else
		{
			bHasDebugRay = true;
			DebugRayStart = RayOrigin;
			DebugRayEnd = RayOrigin + RayDirection.GetSafeNormal() * RayLength;
		}
	}
	const TSet<int32> Visited(VisitedNodes);
	const TSet<int32> Hits(HitEdits);
	const TArray<FSDFieldSpatialNode>& Nodes = Scene.GetSpatialNodes();
	for (int32 Index = 0; Index < Nodes.Num(); ++Index)
	{
		const FSDFieldSpatialNode& Node = Nodes[Index];
		if (!Node.bBoundsUsable || (!bShowNodes && !Visited.Contains(Index)))
		{
			continue;
		}
		const FColor Color = Hits.Contains(Node.EditIndex) ? FColor::Yellow
			: Visited.Contains(Index) ? FColor::Cyan : FColor(100, 100, 100);
		DebugBoxes.Add({ Node.Bounds, Color });
	}
	UpdateBounds();
	MarkRenderStateDirty();
}

bool USDFieldDebugComponent::BuildPreview(const TArray<FSDFieldEdit>& Edits, const FVector& Extent, int32 Resolution)
{
	const bool bReuseEmpty = Edits.IsEmpty() && SurfacePoints.IsEmpty() && PreviewExtent.Equals(Extent, 0.0);
	SurfacePoints.Reset();
	if (!FMath::IsFinite(Extent.X) || !FMath::IsFinite(Extent.Y) || !FMath::IsFinite(Extent.Z)
		|| Extent.X <= 0.0 || Extent.Y <= 0.0 || Extent.Z <= 0.0 || Resolution < 2 || Resolution > 64)
	{
		UE_LOG(LogSDFieldPreview, Error, TEXT("Preview extent must be finite and positive, and resolution must be between 2 and 64."));
		MarkRenderStateDirty();
		return false;
	}
	if (bReuseEmpty)
	{
		return true;
	}
	PreviewExtent = Extent;
	FSDFieldScene Scene;
	for (int32 Index = 0; Index < Edits.Num(); ++Index)
	{
		if (!Scene.AddEdit(Edits[Index]))
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Invalid SDF edit at index %d; preview cleared."), Index);
			UpdateBounds();
			MarkRenderStateDirty();
			return false;
		}
	}

	const int32 Side = Resolution + 1;
	const FVector Step = Extent * 2.0 / Resolution;
	auto IndexOf = [Side](int32 X, int32 Y, int32 Z) { return X + Side * (Y + Side * Z); };
	TArray<double> Values;
	Values.SetNumUninitialized(Side * Side * Side);
	for (int32 Z = 0; Z < Side; ++Z)
	{
		for (int32 Y = 0; Y < Side; ++Y)
		{
			for (int32 X = 0; X < Side; ++X)
			{
				const FVector Position = -Extent + FVector(X * Step.X, Y * Step.Y, Z * Step.Z);
				if (!Scene.Evaluate(Position, Values[IndexOf(X, Y, Z)]))
				{
					if (Edits.ContainsByPredicate([](const FSDFieldEdit& Edit)
						{ return Edit.Operation == ESDFieldOperation::Union || Edit.Operation == ESDFieldOperation::Obstacle; }))
					{
						UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to evaluate SDF preview at %s."), *Position.ToString());
						UpdateBounds();
						MarkRenderStateDirty();
						return false;
					}
					UpdateBounds();
					MarkRenderStateDirty();
					return true;
				}
			}
		}
	}

	const FIntVector Corners[8] = {
		{0, 0, 0}, {1, 0, 0}, {0, 1, 0}, {1, 1, 0},
		{0, 0, 1}, {1, 0, 1}, {0, 1, 1}, {1, 1, 1}
	};
	const int32 Edges[12][2] = {
		{0, 1}, {2, 3}, {4, 5}, {6, 7}, {0, 2}, {1, 3},
		{4, 6}, {5, 7}, {0, 4}, {1, 5}, {2, 6}, {3, 7}
	};
	for (int32 Z = 0; Z < Resolution; ++Z)
	{
		for (int32 Y = 0; Y < Resolution; ++Y)
		{
			for (int32 X = 0; X < Resolution; ++X)
			{
				FVector Sum = FVector::ZeroVector;
				int32 Crossings = 0;
				for (const auto& Edge : Edges)
				{
					const FIntVector A = FIntVector(X, Y, Z) + Corners[Edge[0]];
					const FIntVector B = FIntVector(X, Y, Z) + Corners[Edge[1]];
					const double DA = Values[IndexOf(A.X, A.Y, A.Z)];
					const double DB = Values[IndexOf(B.X, B.Y, B.Z)];
					if ((DA < 0.0) == (DB < 0.0))
					{
						continue;
					}
					const FVector PA = -Extent + FVector(A.X * Step.X, A.Y * Step.Y, A.Z * Step.Z);
					const FVector PB = -Extent + FVector(B.X * Step.X, B.Y * Step.Y, B.Z * Step.Z);
					Sum += FMath::Lerp(PA, PB, DA / (DA - DB));
					++Crossings;
				}
				if (Crossings > 0)
				{
					SurfacePoints.Add(Sum / Crossings);
				}
			}
		}
	}
	UpdateBounds();
	MarkRenderStateDirty();
	return true;
}

FPrimitiveSceneProxy* USDFieldDebugComponent::CreateSceneProxy()
{
	return new FSDFieldPreviewSceneProxy(this, PreviewExtent);
}

FBoxSphereBounds USDFieldDebugComponent::CalcBounds(const FTransform& LocalToWorld) const
{
	FBox LocalBounds(-PreviewExtent, PreviewExtent);
	for (const FSDFieldDebugBox& Box : DebugBoxes)
	{
		LocalBounds += Box.Bounds;
	}
	if (bHasDebugRay)
	{
		LocalBounds += DebugRayStart;
		LocalBounds += DebugRayEnd;
	}
	return FBoxSphereBounds(LocalBounds).TransformBy(LocalToWorld);
}

ASDFieldDebugActor::ASDFieldDebugActor()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	PrimaryActorTick.TickGroup = TG_PostPhysics;
	DigHistory = MakeShared<FSDFieldDigHistory>();
	Preview = CreateDefaultSubobject<USDFieldDebugComponent>(TEXT("Preview"));
	RootComponent = Preview;
	Collision = CreateDefaultSubobject<USDFieldCollisionComponent>(TEXT("SDFCollision"));
	Collision->SetupAttachment(Preview);
	FSDFieldEdit Capsule;
	Capsule.Shape = ESDFieldShape::Capsule;
	Capsule.Dimensions = FVector(50.0, 50.0, 100.0);
	Edits.Add(Capsule);
}

void ASDFieldDebugActor::BeginPlay()
{
	Super::BeginPlay();
	RebuildPreview();
}

void ASDFieldDebugActor::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	for (int32 Index = 0; Index < DynamicActors.Num(); ++Index)
	{
		DestroyDynamicBody(Index);
	}
	DynamicActors.Reset();
	DynamicDefinitions.Reset();
	DynamicAwaitingCollision.Reset();
	DynamicLinearVelocity.Reset();
	DynamicAngularVelocity.Reset();
	DynamicBakedScale.Reset();
	DynamicCarvableCollision.Reset();
	DynamicCollisionStates.Reset();
	DynamicPendingBodySetups.Reset();
	for (int32 Index = 0; Index < MappedSceneEditCount; ++Index)
	{
		Collision->SetDynamicBody(Index, nullptr);
	}
	DigHistory->Reset();
	MappedSceneEditCount = 0;
	LastSceneBaseEditCount = INDEX_NONE;
	Super::EndPlay(EndPlayReason);
}

bool ASDFieldDebugActor::BuildScene(FSDFieldScene& OutScene) const
{
	TArray<FSDFieldEdit> Combined = Edits;
	if (DigHistory)
	{
		DigHistory->AppendEdits(Combined);
	}
	FSDFieldScene Scene;
	if (!Scene.SetEdits(Combined))
	{
		return false;
	}
	OutScene = MoveTemp(Scene);
	return true;
}

bool ASDFieldDebugActor::RecordDigHistory()
{
	if (!HasActorBegunPlay() || !GetWorld() || !GetWorld()->IsGameWorld())
	{
		return false;
	}
	bool bChanged = false;
	FString Error;
	if (!DigHistory->Update(Edits, [this](int32 Index) { return GetDynamicBody(Index); },
		DigStampSpacing, MaxPersistentDigStamps, bChanged, Error))
	{
		if (LastDigHistoryError != Error)
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("%s"), *Error);
			LastDigHistoryError = Error;
		}
		return false;
	}
	LastDigHistoryError.Reset();
	return bChanged;
}

void ASDFieldDebugActor::SyncDigBodies()
{
	for (int32 Index = 0; Index < FMath::Max(Edits.Num(), MappedSceneEditCount); ++Index)
	{
		UPrimitiveComponent* Body = nullptr;
		if (Edits.IsValidIndex(Index))
		{
			if (Edits[Index].Operation == ESDFieldOperation::Dig && Edits[Index].bSimulatePhysics)
			{
				Body = GetDynamicBody(Index);
			}
		}
		Collision->SetDynamicBody(Index, Body);
	}
	MappedSceneEditCount = Edits.Num();
	LastSceneBaseEditCount = Edits.Num();
}

UPrimitiveComponent* ASDFieldDebugActor::GetDynamicBody(int32 EditIndex) const
{
	return Edits.IsValidIndex(EditIndex) && Edits[EditIndex].bSimulatePhysics ? GetEditBody(EditIndex) : nullptr;
}

UPrimitiveComponent* ASDFieldDebugActor::GetEditBody(int32 EditIndex) const
{
	AActor* BodyActor = DynamicActors.IsValidIndex(EditIndex) ? DynamicActors[EditIndex].Get() : nullptr;
	return IsValid(BodyActor) ? Cast<UPrimitiveComponent>(BodyActor->GetRootComponent()) : nullptr;
}

void ASDFieldDebugActor::DestroyDynamicBody(int32 Index)
{
	if (DynamicPendingBodySetups.IsValidIndex(Index) && DynamicPendingBodySetups[Index])
	{
		DynamicPendingBodySetups[Index]->AbortPhysicsMeshAsyncCreation();
		DynamicPendingBodySetups[Index] = nullptr;
	}
	if (DynamicCollisionStates.IsValidIndex(Index))
	{
		DynamicCollisionStates[Index].Reset();
	}
	if (DynamicCarvableCollision.IsValidIndex(Index))
	{
		DynamicCarvableCollision[Index] = 0;
	}
	UPrimitiveComponent* OldBody = GetEditBody(Index);
	if (OldBody && DigHistory)
	{
		DigHistory->ReleaseBody(OldBody);
	}
	if (Collision)
	{
		Collision->SetDynamicBody(Index, nullptr);
		Collision->SetObstacleBody(Index, nullptr);
	}
	if (DynamicActors.IsValidIndex(Index) && IsValid(DynamicActors[Index]))
	{
		DynamicActors[Index]->Destroy();
		DynamicActors[Index] = nullptr;
	}
}

void ASDFieldDebugActor::SynchronizeDynamicBodies()
{
	if (!GetWorld() || !GetWorld()->IsGameWorld())
	{
		return;
	}
	for (int32 Index = Edits.Num(); Index < DynamicActors.Num(); ++Index)
	{
		DestroyDynamicBody(Index);
	}
	DynamicActors.SetNum(Edits.Num());
	DynamicDefinitions.SetNum(Edits.Num());
	DynamicAwaitingCollision.SetNumZeroed(Edits.Num());
	DynamicLinearVelocity.SetNum(Edits.Num());
	DynamicAngularVelocity.SetNum(Edits.Num());
	DynamicBakedScale.SetNum(Edits.Num());
	DynamicCarvableCollision.SetNumZeroed(Edits.Num());
	DynamicCollisionStates.SetNum(Edits.Num());
	DynamicPendingBodySetups.SetNum(Edits.Num());
	const FVector ActorScale = GetActorScale3D();
	const bool bActorScaleValid = SDFieldPreview::IsPositiveUniformScale(ActorScale);
	const bool bHasDig = DigHistory->Num() > 0 || Edits.ContainsByPredicate([](const FSDFieldEdit& Edit)
		{ return Edit.Operation == ESDFieldOperation::Dig; });
	bool bHasBodies = false;
	for (int32 Index = 0; Index < Edits.Num(); ++Index)
	{
		const FSDFieldEdit& Edit = Edits[Index];
		const bool bObstacle = Edit.Operation == ESDFieldOperation::Obstacle && Edit.bSimulatePhysics;
		const bool bDynamicDig = Edit.Operation == ESDFieldOperation::Dig && Edit.bSimulatePhysics;
		const bool bCarvable = bObstacle && bHasDig;
		if (!bObstacle && !bDynamicDig)
		{
			if (Edit.bSimulatePhysics)
			{
				UE_LOG(LogSDFieldPreview, Warning, TEXT("SDF edit %d uses a fused CSG mode; only Obstacle and Dig create dynamic bodies."), Index);
			}
			DestroyDynamicBody(Index);
			DynamicDefinitions[Index] = Edit;
			continue;
		}
		const FVector Scale = Edit.Transform.GetScale3D();
		const FVector AbsScale = Scale.GetAbs();
		const bool bScaleValid = AbsScale.X > UE_SMALL_NUMBER && AbsScale.Y > UE_SMALL_NUMBER && AbsScale.Z > UE_SMALL_NUMBER;
		const double MaxExtent = (Edit.Dimensions.GetAbs() * AbsScale * ActorScale.GetAbs()).GetMax();
		if (!bActorScaleValid || !bScaleValid || !FMath::IsFinite(MaxExtent) || MaxExtent > 1.0e8
			|| (Edit.bSimulatePhysics && (!FMath::IsFinite(Edit.MassInKg) || Edit.MassInKg <= 0.0f)))
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Dynamic SDF edit %d requires positive mass, world extents <= 1e8, nonzero edit scale and positive uniform actor scale."), Index);
			DestroyDynamicBody(Index);
			DynamicDefinitions[Index] = Edit;
			continue;
		}
		UPrimitiveComponent* PreviousBody = GetEditBody(Index);
		const FSDFieldEdit& Previous = DynamicDefinitions[Index];
		const bool bRecreate = !PreviousBody || Previous.Operation != Edit.Operation
			|| Previous.bSimulatePhysics != Edit.bSimulatePhysics || Previous.Shape != Edit.Shape
			|| !Previous.Dimensions.Equals(Edit.Dimensions, 0.0) || Previous.MassInKg != Edit.MassInKg
			|| !Previous.Transform.GetScale3D().Equals(Scale, 0.0)
			|| (DynamicCarvableCollision[Index] != 0) != bCarvable;
		if (bRecreate)
		{
			FVector LinearVelocity = DynamicAwaitingCollision[Index] ? DynamicLinearVelocity[Index] : FVector::ZeroVector;
			FVector AngularVelocity = DynamicAwaitingCollision[Index] ? DynamicAngularVelocity[Index] : FVector::ZeroVector;
			if (PreviousBody && PreviousBody->IsSimulatingPhysics())
			{
				LinearVelocity = PreviousBody->GetPhysicsLinearVelocity();
				AngularVelocity = PreviousBody->GetPhysicsAngularVelocityInRadians();
			}
			DestroyDynamicBody(Index);
			FActorSpawnParameters SpawnParameters;
			SpawnParameters.ObjectFlags |= RF_Transient;
			SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
			AActor* BodyActor = GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SpawnParameters);
			if (!BodyActor)
			{
				UE_LOG(LogSDFieldPreview, Error, TEXT("Could not spawn dynamic SDF body %d."), Index);
				DynamicDefinitions[Index] = Edit;
				continue;
			}
			const bool bUseConvex = Edit.Shape != ESDFieldShape::Box
				&& (!FMath::IsNearlyEqual(AbsScale.X, AbsScale.Y, 1.e-5) || !FMath::IsNearlyEqual(AbsScale.X, AbsScale.Z, 1.e-5));
			UPrimitiveComponent* Body = nullptr;
			if (bCarvable)
			{
				UProceduralMeshComponent* Convex = NewObject<UProceduralMeshComponent>(BodyActor, NAME_None, RF_Transient);
				Convex->bUseComplexAsSimpleCollision = false;
				Convex->bUseAsyncCooking = false;
				const TArray<FVector> Vertices = SDFieldPreview::MakeObstacleConvex(Edit);
				// A section without triangles supplies bounds without rendering a mesh.
				Convex->CreateMeshSection(0, Vertices, {}, {}, {}, {}, {}, false);
				Convex->SetMeshSectionVisible(0, false);
				Convex->AddCollisionConvexMesh(Vertices);
				Convex->GetBodySetup()->CollisionTraceFlag = CTF_UseSimpleAsComplex;
				Body = Convex;
			}
			else if (bUseConvex)
			{
				UProceduralMeshComponent* Convex = NewObject<UProceduralMeshComponent>(BodyActor, NAME_None, RF_Transient);
				Convex->bUseComplexAsSimpleCollision = false;
				Convex->bUseAsyncCooking = false;
				Convex->AddCollisionConvexMesh(SDFieldPreview::MakeScaledConvex(Edit));
				Convex->GetBodySetup()->CollisionTraceFlag = CTF_UseSimpleAsComplex;
				Body = Convex;
			}
			else if (Edit.Shape == ESDFieldShape::Sphere)
			{
				USphereComponent* Sphere = NewObject<USphereComponent>(BodyActor, NAME_None, RF_Transient);
				Sphere->InitSphereRadius(static_cast<float>(Edit.Dimensions.X));
				Body = Sphere;
			}
			else if (Edit.Shape == ESDFieldShape::Box)
			{
				UBoxComponent* Box = NewObject<UBoxComponent>(BodyActor, NAME_None, RF_Transient);
				Box->InitBoxExtent(Edit.Dimensions);
				Body = Box;
			}
			else
			{
				UCapsuleComponent* Capsule = NewObject<UCapsuleComponent>(BodyActor, NAME_None, RF_Transient);
				Capsule->InitCapsuleSize(static_cast<float>(Edit.Dimensions.X), static_cast<float>(Edit.Dimensions.Z));
				Body = Capsule;
			}
			BodyActor->AddInstanceComponent(Body);
			BodyActor->SetRootComponent(Body);
			Body->SetMobility(EComponentMobility::Movable);
			Body->SetCollisionProfileName(Edit.bSimulatePhysics ? TEXT("PhysicsActor") : TEXT("BlockAll"));
			Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Body->SetCollisionResponseToChannels(Edit.CollisionResponses);
			Body->SetGenerateOverlapEvents(true);
			Body->SetHiddenInGame(true);
			Body->RegisterComponent();
			DynamicBakedScale[Index] = bUseConvex || bCarvable ? AbsScale : FVector::OneVector;
			BodyActor->SetActorTransform(SDFieldPreview::MakeBodyTransform(Edit, DynamicBakedScale[Index], GetActorTransform()),
				false, nullptr, ETeleportType::TeleportPhysics);
			if (!Edit.bSimulatePhysics)
			{
				BodyActor->AttachToActor(this, FAttachmentTransformRules::KeepWorldTransform);
			}
			DynamicActors[Index] = BodyActor;
			DynamicAwaitingCollision[Index] = Edit.bSimulatePhysics ? 1 : 0;
			DynamicLinearVelocity[Index] = LinearVelocity;
			DynamicAngularVelocity[Index] = AngularVelocity;
			DynamicCarvableCollision[Index] = bCarvable ? 1 : 0;
			if (bCarvable)
			{
				TSharedPtr<FDynamicCollisionState>& DynamicState = DynamicCollisionStates[Index];
				DynamicState = MakeShared<FDynamicCollisionState>();
				DynamicState->Body = CastChecked<UProceduralMeshComponent>(Body);
				DynamicState->Generation = ++NextDynamicCollisionGeneration;
				DynamicState->Inputs.Add(Edit);
				DynamicState->CellSize = CollisionCellSize;
			}
		}
		else if (!Previous.Transform.Equals(Edit.Transform, 1.e-5))
		{
			DynamicActors[Index]->SetActorTransform(SDFieldPreview::MakeBodyTransform(Edit, DynamicBakedScale[Index], GetActorTransform()),
				false, nullptr, ETeleportType::TeleportPhysics);
		}
		if (!bRecreate && !(Previous.CollisionResponses == Edit.CollisionResponses))
		{
			PreviousBody->SetCollisionResponseToChannels(Edit.CollisionResponses);
		}
		DynamicDefinitions[Index] = Edit;
		Collision->SetDynamicBody(Index, bDynamicDig ? GetDynamicBody(Index) : nullptr);
		Collision->SetObstacleBody(Index, bObstacle ? GetDynamicBody(Index) : nullptr);
		bHasBodies |= Edit.bSimulatePhysics;
	}
	SetActorTickEnabled(bHasBodies);
}

void ASDFieldDebugActor::UpdateDynamicObstacleCollisions(const FSDFieldScene& Scene)
{
	bDynamicCollisionNeedsRefresh = false;
	if (MaxConcurrentCollisionBuilds < 1 || MaxConcurrentCollisionBuilds > 32
		|| MaxCollisionBuildsPerFrame < 1 || MaxCollisionBuildsPerFrame > 32)
	{
		if (!bReportedDynamicCollisionBudget)
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Dynamic obstacle collision build budgets must be between 1 and 32."));
			bReportedDynamicCollisionBudget = true;
		}
		return;
	}
	bReportedDynamicCollisionBudget = false;
	int32 InFlight = 0;
	for (const TSharedPtr<FDynamicCollisionState>& DynamicState : DynamicCollisionStates)
	{
		InFlight += DynamicState && DynamicState->bInFlight ? 1 : 0;
	}
	int32 Started = 0;
	for (int32 Index = 0; Index < DynamicCollisionStates.Num(); ++Index)
	{
		const TSharedPtr<FDynamicCollisionState>& DynamicState = DynamicCollisionStates[Index];
		if (!DynamicState || !DynamicState->Body.IsValid() || !Scene.GetEdits().IsValidIndex(Index))
		{
			continue;
		}
		const FSDFieldEdit& Obstacle = Scene.GetEdits()[Index];
		FBox Bounds;
		TArray<int32> Candidates;
		if (!FSDFieldScene::TryGetEditBounds(Obstacle, Bounds) || !Scene.FindOverlappingEdits(Bounds, Candidates))
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to find Dig edits affecting dynamic obstacle %d."), Index);
			continue;
		}
		TArray<FSDFieldEdit> Inputs;
		Inputs.Add(Obstacle);
		for (int32 Candidate : Candidates)
		{
			if (Scene.GetEdits()[Candidate].Operation == ESDFieldOperation::Dig)
			{
				Inputs.Add(Scene.GetEdits()[Candidate]);
			}
		}
		const double Tolerance = FMath::Max(0.001, CollisionCellSize * 0.1);
		if (DynamicState->CellSize == CollisionCellSize
			&& SDFieldPreview::SameDynamicCollisionInputs(DynamicState->Inputs, Inputs, Tolerance))
		{
			continue;
		}
		if (DynamicState->bInFlight)
		{
			DynamicState->bRefresh = true;
			continue;
		}
		if (InFlight >= MaxConcurrentCollisionBuilds || Started >= MaxCollisionBuildsPerFrame)
		{
			bDynamicCollisionNeedsRefresh = true;
			continue;
		}
		FSDFieldScene Snapshot;
		if (!Snapshot.SetEdits(Inputs))
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Invalid Dig input for dynamic obstacle %d."), Index);
			continue;
		}
		DynamicState->Inputs = MoveTemp(Inputs);
		DynamicState->CellSize = CollisionCellSize;
		DynamicState->bInFlight = true;
		++InFlight;
		++Started;
		DynamicState->bPendingCarved = Snapshot.GetEdits().Num() > 1;
		const uint64 Generation = DynamicState->Generation;
		if (!DynamicState->bPendingCarved)
		{
			FSDFieldDynamicCollision Result;
			Result.Convexes.Add(SDFieldPreview::MakeObstacleConvex(Obstacle));
			CompleteDynamicObstacleBuild(Index, Generation, true, MoveTemp(Result), FString());
			continue;
		}
		const double BuildCellSize = CollisionCellSize;
		const TWeakObjectPtr<ASDFieldDebugActor> WeakThis(this);
		Async(EAsyncExecution::ThreadPool, [WeakThis, Index, Generation, BuildCellSize, Snapshot = MoveTemp(Snapshot)]() mutable
		{
			FSDFieldDynamicCollision Result;
			FString Error;
			const bool bSuccess = SDFieldCollisionMesh::BuildDynamicObstacle(Snapshot, 0, BuildCellSize, Result, Error);
			AsyncTask(ENamedThreads::GameThread, [WeakThis, Index, Generation, bSuccess,
				Result = MoveTemp(Result), Error = MoveTemp(Error)]() mutable
			{
				if (ASDFieldDebugActor* Actor = WeakThis.Get())
				{
					Actor->CompleteDynamicObstacleBuild(Index, Generation, bSuccess, MoveTemp(Result), MoveTemp(Error));
				}
			});
		});
	}
}

void ASDFieldDebugActor::CompleteDynamicObstacleBuild(int32 Index, uint64 Generation, bool bSuccess,
	FSDFieldDynamicCollision&& Result, FString&& Error)
{
	if (!DynamicCollisionStates.IsValidIndex(Index) || !DynamicCollisionStates[Index]
		|| DynamicCollisionStates[Index]->Generation != Generation)
	{
		return;
	}
	FDynamicCollisionState& DynamicState = *DynamicCollisionStates[Index];
	UProceduralMeshComponent* Body = DynamicState.Body.Get();
	if (!Body)
	{
		DynamicState.bInFlight = false;
		return;
	}
	if (!bSuccess)
	{
		DynamicState.bInFlight = false;
		bDynamicCollisionNeedsRefresh |= DynamicState.bRefresh;
		DynamicState.bRefresh = false;
		UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to build dynamic obstacle %d collision: %s"), Index, *Error);
		return;
	}
	if (Result.bResolutionClamped && !DynamicState.bWarnedResolution)
	{
		UE_LOG(LogSDFieldPreview, Warning, TEXT("Dynamic obstacle %d collision is limited to 32 cells per axis."), Index);
		DynamicState.bWarnedResolution = true;
	}
	DynamicState.bPendingEmpty = Result.Convexes.IsEmpty();
	if (DynamicState.bPendingEmpty)
	{
		DynamicState.bReady = true;
		return;
	}
	UBodySetup* Setup = NewObject<UBodySetup>(Body, NAME_None, RF_Transient);
	if (!Setup)
	{
		DynamicState.bInFlight = false;
		UE_LOG(LogSDFieldPreview, Error, TEXT("Could not allocate dynamic obstacle %d collision setup."), Index);
		return;
	}
	Setup->bGenerateMirroredCollision = false;
	Setup->bDoubleSidedGeometry = true;
	Setup->CollisionTraceFlag = CTF_UseSimpleAsComplex;
	Setup->AggGeom.ConvexElems.Reserve(Result.Convexes.Num());
	for (TArray<FVector>& Vertices : Result.Convexes)
	{
		FKConvexElem& Convex = Setup->AggGeom.ConvexElems.AddDefaulted_GetRef();
		Convex.VertexData = MoveTemp(Vertices);
		Convex.ElemBox = FBox(Convex.VertexData);
	}
	DynamicPendingBodySetups[Index] = Setup;
	const TWeakObjectPtr<UBodySetup> WeakSetup(Setup);
	Setup->CreatePhysicsMeshesAsync(FOnAsyncPhysicsCookFinished::CreateWeakLambda(this,
		[this, Index, Generation, WeakSetup](bool bCooked)
		{
			if (!DynamicCollisionStates.IsValidIndex(Index) || !DynamicCollisionStates[Index]
				|| DynamicCollisionStates[Index]->Generation != Generation
				|| !DynamicPendingBodySetups.IsValidIndex(Index) || DynamicPendingBodySetups[Index] != WeakSetup.Get())
			{
				return;
			}
			FDynamicCollisionState& State = *DynamicCollisionStates[Index];
			if (!bCooked)
			{
				DynamicPendingBodySetups[Index] = nullptr;
				State.bInFlight = false;
				bDynamicCollisionNeedsRefresh |= State.bRefresh;
				State.bRefresh = false;
				UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to cook dynamic obstacle %d collision."), Index);
				return;
			}
			State.bReady = true;
		}));
}

void ASDFieldDebugActor::CommitDynamicObstacleCollisions()
{
	for (int32 Index = 0; Index < DynamicCollisionStates.Num(); ++Index)
	{
		const TSharedPtr<FDynamicCollisionState>& DynamicState = DynamicCollisionStates[Index];
		if (!DynamicState || !DynamicState->bReady)
		{
			continue;
		}
		UProceduralMeshComponent* Body = DynamicState->Body.Get();
		UBodySetup* Setup = DynamicPendingBodySetups.IsValidIndex(Index) ? DynamicPendingBodySetups[Index].Get() : nullptr;
		if (!Body || (!DynamicState->bPendingEmpty && !Setup))
		{
			DynamicState->bReady = false;
			DynamicState->bInFlight = false;
			UE_LOG(LogSDFieldPreview, Error, TEXT("Dynamic obstacle %d collision disappeared before activation."), Index);
			continue;
		}
		if (Body->IsSimulatingPhysics())
		{
			DynamicLinearVelocity[Index] = Body->GetPhysicsLinearVelocity();
			DynamicAngularVelocity[Index] = Body->GetPhysicsAngularVelocityInRadians();
		}
		// Recreating the Chaos actor invalidates its pair filters; reinstall them before simulation resumes.
		Collision->SetObstacleBody(Index, nullptr);
		Body->SetSimulatePhysics(false);
		Body->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		DynamicState->bEmpty = DynamicState->bPendingEmpty;
		if (!DynamicState->bEmpty)
		{
			Body->ProcMeshBodySetup = Setup;
			Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Body->RecreatePhysicsState();
			Collision->SetObstacleBody(Index, Body);
		}
		DynamicPendingBodySetups[Index] = nullptr;
		DynamicAwaitingCollision[Index] = 1;
		DynamicState->bReady = false;
		DynamicState->bInFlight = false;
		bDynamicCollisionNeedsRefresh |= DynamicState->bRefresh;
		DynamicState->bRefresh = false;
	}
}

void ASDFieldDebugActor::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	if (!SDFieldPreview::IsPositiveUniformScale(GetActorScale3D()))
	{
		if (!bDynamicScaleSuspended)
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Dynamic SDF bodies require positive uniform actor scale; simulation and rendering are suspended."));
			for (int32 Index = 0; Index < DynamicActors.Num(); ++Index)
			{
				if (UPrimitiveComponent* Body = GetDynamicBody(Index))
				{
					DynamicLinearVelocity[Index] = Body->GetPhysicsLinearVelocity();
					DynamicAngularVelocity[Index] = Body->GetPhysicsAngularVelocityInRadians();
					Body->SetSimulatePhysics(false);
					DynamicAwaitingCollision[Index] = 1;
				}
			}
			Preview->DisableGpuScene();
			bDynamicScaleSuspended = true;
		}
		return;
	}
	if (bDynamicScaleSuspended)
	{
		bDynamicScaleSuspended = false;
		RebuildPreview();
	}
	CommitDynamicObstacleCollisions();
	const bool bHasDynamicDig = Edits.ContainsByPredicate([](const FSDFieldEdit& Edit)
		{ return Edit.Operation == ESDFieldOperation::Dig && Edit.bSimulatePhysics; });
	TArray<int32> Changed;
	for (int32 Index = 0; Index < DynamicActors.Num(); ++Index)
	{
		UPrimitiveComponent* Body = GetDynamicBody(Index);
		if (!Body || !Edits.IsValidIndex(Index))
		{
			continue;
		}
		const double ReadinessRadius = FMath::Min(1000.0, CollisionRadius * 0.25);
		if (!DynamicAwaitingCollision[Index] && bGenerateCollision && bWaitForCollisionBeforeSimulating
			&& !Collision->IsWithinCoverage(Body->GetComponentLocation(), ReadinessRadius))
		{
			DynamicLinearVelocity[Index] = Body->GetPhysicsLinearVelocity();
			DynamicAngularVelocity[Index] = Body->GetPhysicsAngularVelocityInRadians();
			Body->SetSimulatePhysics(false);
			DynamicAwaitingCollision[Index] = 1;
		}
		const bool bEmptyObstacle = DynamicCollisionStates.IsValidIndex(Index) && DynamicCollisionStates[Index]
			&& DynamicCollisionStates[Index]->bEmpty;
		const bool bFiltersReady = Edits[Index].Operation == ESDFieldOperation::Dig
			? Collision->AreSelfCollisionFiltersReady(Index)
			: !bHasDynamicDig || Collision->AreObstacleCollisionFiltersReady(Index);
		if (DynamicAwaitingCollision[Index] && !bEmptyObstacle && bFiltersReady
			&& (!bGenerateCollision || !bWaitForCollisionBeforeSimulating
				|| Collision->IsReadyAround(Body->GetComponentLocation(), ReadinessRadius)))
		{
			UE_LOG(LogSDFieldPreview, Verbose, TEXT("Starting dynamic SDF edit %d after collision streaming."), Index);
			Body->SetSimulatePhysics(true);
			Body->SetMassOverrideInKg(NAME_None, Edits[Index].MassInKg, true);
			Body->SetPhysicsLinearVelocity(DynamicLinearVelocity[Index]);
			Body->SetPhysicsAngularVelocityInRadians(DynamicAngularVelocity[Index]);
			DynamicAwaitingCollision[Index] = 0;
		}
		FTransform Local = Body->GetComponentTransform().GetRelativeTransform(GetActorTransform());
		const FVector PreviousScale = DynamicDefinitions[Index].Transform.GetScale3D();
		const FVector Sign(PreviousScale.X < 0.0 ? -1.0 : 1.0, PreviousScale.Y < 0.0 ? -1.0 : 1.0,
			PreviousScale.Z < 0.0 ? -1.0 : 1.0);
		Local.SetScale3D(Local.GetScale3D() * DynamicBakedScale[Index] * Sign);
		if (!Edits[Index].Transform.Equals(Local, 1.e-5))
		{
			Edits[Index].Transform = Local;
			DynamicDefinitions[Index].Transform = Local;
			Changed.Add(Index);
		}
	}
	const bool bHistoryChanged = RecordDigHistory();
	if (bHistoryChanged)
	{
		SyncDigBodies();
		FSDFieldScene Scene;
		if (!BuildScene(Scene))
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to build the persistent Dig scene."));
			return;
		}
		UpdateDynamicObstacleCollisions(Scene);
		Preview->UpdateGpuScene(Scene);
		if (bGenerateCollision && !Collision->UpdateScene(Scene))
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to update persistent Dig collision."));
		}
		if (bShowDebugPoints)
		{
			Preview->BuildPreview(Scene.GetEdits(), PreviewExtent, Resolution);
		}
		if (bShowBVH || bShowBVHRay)
		{
			Preview->UpdateSpatialDebug(Scene, bShowBVH, bShowBVHRay, DebugRayOrigin, DebugRayDirection, DebugRayLength);
		}
	}
	else if (!Changed.IsEmpty())
	{
		if (DynamicCollisionStates.ContainsByPredicate([](const TSharedPtr<FDynamicCollisionState>& State) { return State.IsValid(); }))
		{
			FSDFieldScene Scene;
			if (BuildScene(Scene))
			{
				UpdateDynamicObstacleCollisions(Scene);
			}
			else
			{
				UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to build dynamic obstacle collision scene."));
			}
		}
		Preview->UpdateGpuEdits(Edits, Changed);
		if (bGenerateCollision && !Collision->UpdateEdits(Edits, Changed))
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to update dynamic SDF collision edits."));
		}
		if (bShowDebugPoints)
		{
			Preview->BuildPreview(Edits, PreviewExtent, Resolution);
		}
		if (bShowBVH || bShowBVHRay)
		{
			FSDFieldScene Scene;
			if (BuildScene(Scene))
			{
				Preview->UpdateSpatialDebug(Scene, bShowBVH, bShowBVHRay, DebugRayOrigin, DebugRayDirection, DebugRayLength);
			}
			else
			{
				UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to update dynamic SDF spatial debug data."));
			}
		}
		else if (bDynamicCollisionNeedsRefresh)
		{
			FSDFieldScene Scene;
			if (BuildScene(Scene))
			{
				UpdateDynamicObstacleCollisions(Scene);
			}
			else
			{
				UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to refresh dynamic obstacle collision scene."));
			}
		}
	}
}

void ASDFieldDebugActor::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	RebuildPreview();
}

void ASDFieldDebugActor::RebuildPreview()
{
	FSDFieldScene Scene;
	if (!Scene.SetEdits(Edits))
	{
		UE_LOG(LogSDFieldPreview, Error, TEXT("Invalid SDF edit; GPU preview disabled."));
		Preview->DisableGpuScene();
		Collision->Disable();
		for (int32 Index = 0; Index < DynamicActors.Num(); ++Index)
		{
			DestroyDynamicBody(Index);
		}
		SetActorTickEnabled(false);
		Preview->UpdateSpatialDebug(FSDFieldScene(), false, false, FVector::ZeroVector, FVector::ForwardVector, 0.0);
		Preview->BuildPreview({}, PreviewExtent, Resolution);
		return;
	}
	if (HasActorBegunPlay())
	{
		if (bGenerateCollision && LastSceneBaseEditCount != INDEX_NONE && LastSceneBaseEditCount != Edits.Num())
		{
			for (int32 Index = 0; Index < DynamicActors.Num(); ++Index)
			{
				UPrimitiveComponent* Body = GetEditBody(Index);
				if (Body && Body->IsSimulatingPhysics() && DynamicAwaitingCollision.IsValidIndex(Index))
				{
					DynamicLinearVelocity[Index] = Body->GetPhysicsLinearVelocity();
					DynamicAngularVelocity[Index] = Body->GetPhysicsAngularVelocityInRadians();
					Body->SetSimulatePhysics(false);
					DynamicAwaitingCollision[Index] = 1;
				}
			}
			Collision->Disable();
		}
		SynchronizeDynamicBodies();
		SyncDigBodies();
		RecordDigHistory();
	}
	else
	{
		SyncDigBodies();
	}
	if (!BuildScene(Scene))
	{
		UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to build the SDF scene with persistent Dig stamps."));
		Preview->DisableGpuScene();
		Collision->Disable();
		return;
	}
	Preview->UpdateSpatialDebug(Scene, bShowBVH, bShowBVHRay, DebugRayOrigin, DebugRayDirection, DebugRayLength);
	const bool bHasDynamicDig = Edits.ContainsByPredicate([](const FSDFieldEdit& Edit)
		{ return Edit.Operation == ESDFieldOperation::Dig && Edit.bSimulatePhysics; });
	if (bGenerateCollision || (HasActorBegunPlay() && bHasDynamicDig))
	{
		FSDFieldCollisionSettings CollisionSettings;
		CollisionSettings.CellSize = CollisionCellSize;
		CollisionSettings.CellsPerChunk = CollisionCellsPerChunk;
		CollisionSettings.Radius = CollisionRadius;
		CollisionSettings.MaxChunks = MaxCollisionChunks;
		CollisionSettings.MaxConcurrentBuilds = MaxConcurrentCollisionBuilds;
		CollisionSettings.MaxBuildsPerFrame = MaxCollisionBuildsPerFrame;
		CollisionSettings.bGenerateChunks = bGenerateCollision;
		Collision->Configure(Scene, CollisionSettings);
	}
	else
	{
		Collision->Disable();
	}
	if (HasActorBegunPlay())
	{
		UpdateDynamicObstacleCollisions(Scene);
	}
	if (bShowDebugPoints)
	{
		Preview->BuildPreview(Scene.GetEdits(), PreviewExtent, Resolution);
	}
	else
	{
		Preview->BuildPreview({}, PreviewExtent, Resolution);
	}
	if (!bRenderSDF)
	{
		Preview->DisableGpuScene();
		return;
	}

	FSDFieldGpuSettings Settings;
	Settings.Clipmap.CellSize = CellSize;
	Settings.Clipmap.BricksPerAxis = BricksPerAxis;
	Settings.Clipmap.Levels = ClipmapLevels;
	Settings.MaxBricks = MaxResidentBricks;
	Settings.MaxUpdatesPerFrame = MaxBrickUpdatesPerFrame;
	Settings.MaxRaySteps = MaxRaySteps;
	Settings.Color = SurfaceColor;
	FSDFieldClipmap Validation;
	const FVector Scale = GetActorScale3D().GetAbs();
	if (!Validation.Initialize(Settings.Clipmap) || CellSize < 0.01 || CellSize > 1.0e12
		|| MaxResidentBricks < 1 || MaxResidentBricks > 4096
		|| MaxBrickUpdatesPerFrame < 1 || MaxBrickUpdatesPerFrame > 4096 || MaxRaySteps < 8 || MaxRaySteps > 2048
		|| !FMath::IsFinite(Scale.X) || !FMath::IsFinite(Scale.Y) || !FMath::IsFinite(Scale.Z)
		|| Scale.GetMin() <= UE_SMALL_NUMBER || !FMath::IsFinite(SurfaceColor.R) || !FMath::IsFinite(SurfaceColor.G)
		|| !FMath::IsFinite(SurfaceColor.B) || !FMath::IsFinite(SurfaceColor.A))
	{
		UE_LOG(LogSDFieldPreview, Error, TEXT("Invalid SDF GPU rendering settings or actor scale; preview disabled."));
		Preview->DisableGpuScene();
		return;
	}
	Preview->SetGpuScene(Scene, Settings);
}
