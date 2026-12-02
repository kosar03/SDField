#include "SDFieldDebugActor.h"
#include "SDFieldCollisionComponent.h"
#include "SDFieldGpuScene.h"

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

	FTransform MakeBodyTransform(const FSDFieldEdit& Edit, const FVector& BakedScale, const FTransform& ActorTransform)
	{
		FTransform Local = Edit.Transform;
		Local.SetScale3D(Edit.Transform.GetScale3D().GetAbs() / BakedScale);
		return Local * ActorTransform;
	}
}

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
					if (Edits.ContainsByPredicate([](const FSDFieldEdit& Edit) { return Edit.Operation == ESDFieldOperation::Union; }))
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
	SynchronizeDynamicBodies();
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
	Super::EndPlay(EndPlayReason);
}

UPrimitiveComponent* ASDFieldDebugActor::GetDynamicBody(int32 EditIndex) const
{
	AActor* BodyActor = DynamicActors.IsValidIndex(EditIndex) ? DynamicActors[EditIndex].Get() : nullptr;
	return IsValid(BodyActor) ? Cast<UPrimitiveComponent>(BodyActor->GetRootComponent()) : nullptr;
}

void ASDFieldDebugActor::DestroyDynamicBody(int32 Index)
{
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
	const FVector ActorScale = GetActorScale3D();
	const bool bActorScaleValid = SDFieldPreview::IsPositiveUniformScale(ActorScale);
	bool bHasBodies = false;
	for (int32 Index = 0; Index < Edits.Num(); ++Index)
	{
		const FSDFieldEdit& Edit = Edits[Index];
		if (!Edit.bSimulatePhysics)
		{
			DestroyDynamicBody(Index);
			DynamicDefinitions[Index] = Edit;
			continue;
		}
		const FVector Scale = Edit.Transform.GetScale3D();
		const FVector AbsScale = Scale.GetAbs();
		const bool bScaleValid = AbsScale.X > UE_SMALL_NUMBER && AbsScale.Y > UE_SMALL_NUMBER && AbsScale.Z > UE_SMALL_NUMBER;
		const double MaxExtent = (Edit.Dimensions.GetAbs() * AbsScale * ActorScale.GetAbs()).GetMax();
		if (!bActorScaleValid || !bScaleValid || !FMath::IsFinite(MaxExtent) || MaxExtent > 1.0e8
			|| !FMath::IsFinite(Edit.MassInKg) || Edit.MassInKg <= 0.0f)
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Dynamic SDF edit %d requires positive mass, world extents <= 1e8, nonzero edit scale and positive uniform actor scale."), Index);
			DestroyDynamicBody(Index);
			DynamicDefinitions[Index] = Edit;
			continue;
		}
		UPrimitiveComponent* PreviousBody = GetDynamicBody(Index);
		const FSDFieldEdit& Previous = DynamicDefinitions[Index];
		const bool bRecreate = !PreviousBody || !Previous.bSimulatePhysics || Previous.Shape != Edit.Shape
			|| !Previous.Dimensions.Equals(Edit.Dimensions, 0.0) || Previous.MassInKg != Edit.MassInKg
			|| !Previous.Transform.GetScale3D().Equals(Scale, 0.0);
		if (bRecreate)
		{
			FVector LinearVelocity = FVector::ZeroVector;
			FVector AngularVelocity = FVector::ZeroVector;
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
			if (bUseConvex)
			{
				UProceduralMeshComponent* Convex = NewObject<UProceduralMeshComponent>(BodyActor, NAME_None, RF_Transient);
				Convex->bUseComplexAsSimpleCollision = false;
				Convex->bUseAsyncCooking = false;
				Convex->AddCollisionConvexMesh(SDFieldPreview::MakeScaledConvex(Edit));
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
			Body->SetCollisionProfileName(TEXT("PhysicsActor"));
			Body->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
			Body->SetGenerateOverlapEvents(false);
			Body->SetHiddenInGame(true);
			Body->RegisterComponent();
			DynamicBakedScale[Index] = bUseConvex ? AbsScale : FVector::OneVector;
			BodyActor->SetActorTransform(SDFieldPreview::MakeBodyTransform(Edit, DynamicBakedScale[Index], GetActorTransform()),
				false, nullptr, ETeleportType::TeleportPhysics);
			DynamicActors[Index] = BodyActor;
			DynamicAwaitingCollision[Index] = 1;
			DynamicLinearVelocity[Index] = LinearVelocity;
			DynamicAngularVelocity[Index] = AngularVelocity;
		}
		else if (!Previous.Transform.Equals(Edit.Transform, 1.e-5))
		{
			DynamicActors[Index]->SetActorTransform(SDFieldPreview::MakeBodyTransform(Edit, DynamicBakedScale[Index], GetActorTransform()),
				false, nullptr, ETeleportType::TeleportPhysics);
		}
		DynamicDefinitions[Index] = Edit;
		bHasBodies = true;
	}
	SetActorTickEnabled(bHasBodies);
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
		if (DynamicAwaitingCollision[Index]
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
	if (!Changed.IsEmpty())
	{
		Preview->UpdateGpuEdits(Edits, Changed);
		if (bShowDebugPoints)
		{
			Preview->BuildPreview(Edits, PreviewExtent, Resolution);
		}
		if (bShowBVH || bShowBVHRay)
		{
			FSDFieldScene Scene;
			if (Scene.SetEdits(Edits))
			{
				Preview->UpdateSpatialDebug(Scene, bShowBVH, bShowBVHRay, DebugRayOrigin, DebugRayDirection, DebugRayLength);
			}
			else
			{
				UE_LOG(LogSDFieldPreview, Error, TEXT("Failed to update dynamic SDF spatial debug data."));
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
		SynchronizeDynamicBodies();
	}
	Preview->UpdateSpatialDebug(Scene, bShowBVH, bShowBVHRay, DebugRayOrigin, DebugRayDirection, DebugRayLength);
	if (bGenerateCollision)
	{
		TArray<FSDFieldEdit> StaticEdits;
		for (const FSDFieldEdit& Edit : Edits)
		{
			if (!Edit.bSimulatePhysics)
			{
				StaticEdits.Add(Edit);
			}
		}
		FSDFieldScene StaticScene;
		if (!StaticScene.SetEdits(StaticEdits))
		{
			UE_LOG(LogSDFieldPreview, Error, TEXT("Invalid static SDF scene; collision disabled."));
			Collision->Disable();
			return;
		}
		FSDFieldCollisionSettings CollisionSettings;
		CollisionSettings.CellSize = CollisionCellSize;
		CollisionSettings.CellsPerChunk = CollisionCellsPerChunk;
		CollisionSettings.Radius = CollisionRadius;
		CollisionSettings.MaxChunks = MaxCollisionChunks;
		CollisionSettings.MaxConcurrentBuilds = MaxConcurrentCollisionBuilds;
		CollisionSettings.MaxBuildsPerFrame = MaxCollisionBuildsPerFrame;
		Collision->Configure(StaticScene, CollisionSettings);
	}
	else
	{
		Collision->Disable();
	}
	if (bShowDebugPoints)
	{
		Preview->BuildPreview(Edits, PreviewExtent, Resolution);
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
