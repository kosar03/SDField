#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "SDFieldDebugComponent.h"

#include "Components/LineBatchComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/AutomationTest.h"
#include "Misc/ScopeExit.h"
#include "SDFieldActorComponent.h"
#include "SDFieldCollisionComponent.h"
#include "SDFieldCollisionField.h"
#include "SDFieldMeshAsset.h"
#include "SDFieldSurfaceMesh.h"
#include "Shape/VoxelShapeStamp.h"
#include "Shape/VoxelPlaneShape.h"
#include "VoxelLayer.h"
#include "VoxelLayerStack.h"
#include "VoxelStampActor.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FSDFieldDebugUnionTest, "SDFieldPhysics.Debug.LocalUnion",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDebugUnionTest::RunTest(const FString& Parameters)
{
	USDFieldMeshAsset* Asset = NewObject<USDFieldMeshAsset>();
	Asset->SourceMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	Asset->Padding = 100.f;
	if (!TestTrue(TEXT("Building mesh bakes"), Asset->BakeMesh()))
	{
		return false;
	}
	FSDFieldCollisionField Field(50.0, 1000.0);
	FSDFieldInstance Instance;
	Instance.Grid = Asset->GetGrid();
	Instance.LocalToWorld.SetTranslation(FVector(0, 0, 25));
	FString Error;
	if (!TestTrue(TEXT("Building registers above a plane"), Field.SetSource(FGuid::NewGuid(), {Instance}, Error)))
	{
		AddError(Error);
		return false;
	}
	int32 SampleCalls = 0;
	const auto Sample = [&](const TArray<FVector>& Positions, TArray<float>& Values, FString& SampleError)
	{
		++SampleCalls;
		TArray<float> Base;
		for (const FVector& Position : Positions)
		{
			Base.Add(float(Position.Z));
		}
		return Field.Compose(Positions, Base, Values, SampleError);
	};
	const FBox Bounds(FVector(-100, -100, -50), FVector(100, 100, 100));
	FSDFieldSurfaceMesh Surface;
	FIntVector Size;
	if (!TestTrue(TEXT("Open-boundary terrain/building union extracts"),
		SDFieldSurface::SampleRegion(Bounds, 25.0, 10000, Sample, Surface, Size, Error)))
	{
		AddError(Error);
		return false;
	}
	bool bHasGround = false, bHasRoof = false;
	TArray<float> SurfaceDistances;
	if (!TestTrue(TEXT("Surface vertices can be resampled against the actual union"), Sample(Surface.Vertices, SurfaceDistances, Error)))
	{
		return false;
	}
	for (int32 Index = 0; Index < Surface.Vertices.Num(); ++Index)
	{
		const FVector& P = Surface.Vertices[Index];
		if (FMath::Abs(SurfaceDistances[Index]) > 1.e-4f)
		{
			AddError(TEXT("Debug mesh does not follow the combined field zero surface."));
			return false;
		}
		bHasGround |= FMath::Abs(P.Z) < 1.e-4 && FMath::Abs(P.X) > 75.0;
		bHasRoof |= FMath::Abs(P.Z - 75.0) < 1.e-4;
		if (FMath::Abs(P.X) < 49.0 && FMath::Abs(P.Y) < 49.0 && P.Z < 74.99)
		{
			AddError(TEXT("Union preview exposes an internal terrain/building surface."));
			return false;
		}
	}
	TestTrue(TEXT("Both surrounding terrain and building roof appear"), bHasGround && bHasRoof);
	const int32 PreviousCalls = SampleCalls;
	TestFalse(TEXT("Budget is checked before invoking terrain sampling"),
		SDFieldSurface::SampleRegion(Bounds, 1.0, 8, Sample, Surface, Size, Error));
	TestEqual(TEXT("Rejected region performs no sampling"), SampleCalls, PreviousCalls);
	TestTrue(TEXT("Rejected region reports how to reduce the query"), Error.Contains(TEXT("budget")));

	const auto Empty = [](const TArray<FVector>& Positions, TArray<float>& Values, FString&)
	{
		Values.Init(100.f, Positions.Num());
		return true;
	};
	TestTrue(TEXT("An all-empty region is valid, not a sampling failure"),
		SDFieldSurface::SampleRegion(Bounds, 25.0, 10000, Empty, Surface, Size, Error));
	TestTrue(TEXT("Empty region replaces previous surface instead of retaining stale triangles"), Surface.Triangles.IsEmpty());
	const auto WrongCount = [](const TArray<FVector>&, TArray<float>&, FString&) { return true; };
	TestFalse(TEXT("Mismatched sampler output is rejected"),
		SDFieldSurface::SampleRegion(Bounds, 25.0, 10000, WrongCount, Surface, Size, Error));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FSDFieldDebugComponentTest, "SDFieldPhysics.Debug.PIEComponent",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDebugComponentTest::RunTest(const FString& Parameters)
{
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Debug game world exists"), World))
	{
		return false;
	}
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	ON_SCOPE_EXIT
	{
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	};

	UVoxelVolumeLayer* Layer = NewObject<UVoxelVolumeLayer>();
	UVoxelLayerStack* Stack = NewObject<UVoxelLayerStack>();
	Stack->VolumeLayers.Add(Layer);
	AVoxelStampActor* Planet = World->SpawnActor<AVoxelStampActor>();
	FVoxelPlaneShape Shape;
	Shape.Size = FVector2D(2000.0);
	FVoxelShapeStamp Stamp;
	Stamp.Shape = FVoxelInstancedStruct::Make(Shape);
	Stamp.Layer = Layer;
	Planet->SetStamp(Stamp);
	Planet->SetActorLocation(FVector(0, 0, 1000));

	USDFieldCollisionComponent* Field = NewObject<USDFieldCollisionComponent>(Planet);
	Planet->AddInstanceComponent(Field);
	Field->DistanceBand = 50.f;
	Field->RegisterComponent();
	AActor* Building = World->SpawnActor<AActor>();
	UStaticMeshComponent* Root = NewObject<UStaticMeshComponent>(Building);
	Building->AddInstanceComponent(Root);
	Building->SetRootComponent(Root);
	Root->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Root->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
	Root->RegisterComponent();
	Root->SetWorldLocation(FVector(0, 0, 1000));

	USDFieldMeshAsset* Asset = NewObject<USDFieldMeshAsset>();
	Asset->SourceMesh = Root->GetStaticMesh();
	Asset->Padding = 100.f;
	if (!TestTrue(TEXT("Target building bakes"), Asset->BakeMesh()))
	{
		return false;
	}
	USDFieldActorComponent* Source = NewObject<USDFieldActorComponent>(Building);
	Building->AddInstanceComponent(Source);
	Source->MeshSDFAssets.Add(Asset);
	Source->RegisterComponent();
	if (!TestTrue(TEXT("Target building registers"), Source->RegisterWithField(Field)))
	{
		return false;
	}
	USDFieldDebugComponent* Debug = NewObject<USDFieldDebugComponent>(Planet);
	Planet->AddInstanceComponent(Debug);
	Debug->TargetBuilding = Building;
	Debug->VolumeLayer = FVoxelStackLayer(Stack, Layer);
	Debug->RegisterComponent();

	TArray<float> Values;
	if (!TestTrue(TEXT("Real Voxel terrain and building can be queried"),
		Field->SampleVoxelVolume(Debug->VolumeLayer, {FVector(75, 0, 975), FVector(0, 0, 1025)}, Values)))
	{
		return false;
	}
	TestTrue(TEXT("Real terrain and building both contribute solid samples"), Values.Num() == 2 && Values[0] < 0.f && Values[1] < 0.f);
	if (!TestTrue(TEXT("Debug component samples the real Voxel layer and renders the union"), Debug->RefreshDebugPreview()))
	{
		AddError(Debug->Status);
		return false;
	}
	ULineBatchComponent* Visualization = Planet->FindComponentByClass<ULineBatchComponent>();
	if (!TestNotNull(TEXT("Dedicated debug line component exists"), Visualization))
	{
		return false;
	}
	TestTrue(TEXT("Surface and sampling box lines are present"), Visualization->BatchedLines.Num() > 12);
	TestEqual(TEXT("Debug visualization has no physics collision"), Visualization->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
	TestTrue(TEXT("Debug visualization is transient"), Visualization->HasAnyFlags(RF_Transient));
	const auto GetLineBounds = [](const ULineBatchComponent* Lines)
	{
		FBox Box(ForceInit);
		for (const FBatchedLine& Line : Lines->BatchedLines)
		{
			Box += Line.Start;
			Box += Line.End;
		}
		return Box;
	};
	const FBox BeforeMove = GetLineBounds(Visualization);
	Root->SetWorldLocation(FVector(200, 0, 1000));
	TestTrue(TEXT("Business code explicitly refreshes moved building"), Source->RefreshField());
	Debug->TickComponent(0.1f, LEVELTICK_All, nullptr);
	TestTrue(TEXT("No rebuild before refresh interval"), GetLineBounds(Visualization).Equals(BeforeMove, 1.e-3));
	Debug->TickComponent(1.f, LEVELTICK_All, nullptr);
	Visualization = Planet->FindComponentByClass<ULineBatchComponent>();
	if (!TestNotNull(TEXT("Timed refresh retains a valid debug visualization"), Visualization))
	{
		return false;
	}
	TestTrue(TEXT("Timed refresh follows the target building's current world bounds"),
		FMath::IsNearlyEqual(GetLineBounds(Visualization).GetCenter().X, 200.0, 1.e-3));
	Debug->bEnabled = false;
	Debug->TickComponent(0.1f, LEVELTICK_All, nullptr);
	TestNull(TEXT("Disabling automatic refresh clears its old lines"), Planet->FindComponentByClass<ULineBatchComponent>());
	Debug->bEnabled = true;
	Debug->TickComponent(0.1f, LEVELTICK_All, nullptr);
	TestNotNull(TEXT("Re-enabling automatic refresh draws again"), Planet->FindComponentByClass<ULineBatchComponent>());

	Debug->VolumeLayer.Stack = nullptr;
	Debug->VolumeLayer.Layer = nullptr;
	AddExpectedError(TEXT("Select the planet's valid final VolumeLayer"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("Invalid layer does not silently show buildings only"), Debug->RefreshDebugPreview());
	TestFalse(TEXT("Repeated failure is still reported to the caller"), Debug->RefreshDebugPreview());
	TestNull(TEXT("Failed update removes stale preview"), Planet->FindComponentByClass<ULineBatchComponent>());

	Debug->VolumeLayer = FVoxelStackLayer(Stack, Layer);
	Debug->bEnabled = false;
	TestTrue(TEXT("Manual preview works with automatic refresh disabled"), Debug->RefreshDebugPreview());
	Debug->TickComponent(0.2f, LEVELTICK_All, nullptr);
	TestNotNull(TEXT("Manual preview is not immediately cleared by disabled auto-refresh"), Planet->FindComponentByClass<ULineBatchComponent>());
	ULineBatchComponent* Other = NewObject<ULineBatchComponent>(Building);
	Other->RegisterComponent();
	Other->DrawLine(FVector::ZeroVector, FVector(1, 0, 0), FLinearColor::Red, SDPG_World);
	Debug->ClearDebugPreview();
	TestNull(TEXT("Clear removes only this debug component's visualization"), Planet->FindComponentByClass<ULineBatchComponent>());
	TestEqual(TEXT("Unrelated debug lines survive"), Other->BatchedLines.Num(), 1);
	TestTrue(TEXT("Clearing preview does not unregister building physics data"), Source->IsRegisteredWithField(Field));
	Source->RemoveFromField();
	AddExpectedError(TEXT("TargetBuilding must have exactly one SDFieldActorComponent successfully registered"), EAutomationExpectedErrorFlags::Contains, 1);
	TestFalse(TEXT("Debug tool does not silently register an unregistered target"), Debug->RefreshDebugPreview());
	TestFalse(TEXT("Target remains unregistered after debug query"), Source->IsRegisteredWithField(Field));
	TestTrue(TEXT("Business code can register the target again"), Source->RegisterWithField(Field));
	TestTrue(TEXT("Preview can be recreated"), Debug->RefreshDebugPreview());
	Debug->UnregisterComponent();
	TestNull(TEXT("Component unregistration destroys owned visualization"), Planet->FindComponentByClass<ULineBatchComponent>());
	return true;
}

#endif
