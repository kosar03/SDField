#if WITH_DEV_AUTOMATION_TESTS

#include "SDFieldCollisionField.h"
#include "Misc/AutomationTest.h"

#if WITH_EDITOR
#include "Components/StaticMeshComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Misc/ScopeExit.h"
#include "Serialization/ObjectReader.h"
#include "Serialization/ObjectWriter.h"
#include "SDFieldActorComponent.h"
#include "SDFieldMeshAsset.h"
#include "SDFieldCollisionComponent.h"
#endif

#include <limits>

namespace
{
	TSharedPtr<FSDFieldGrid, ESPMode::ThreadSafe> MakeSphereGrid(FString& Error)
	{
		TArray<float> Values;
		for (int32 Z = 0; Z < 9; ++Z)
		{
			for (int32 Y = 0; Y < 9; ++Y)
			{
				for (int32 X = 0; X < 9; ++X)
				{
					Values.Add(float(FVector(X - 4, Y - 4, Z - 4).Length() - 1.0));
				}
			}
		}
		return FSDFieldGrid::Create(FVector(-4.0), 1.0, FIntVector(9), MoveTemp(Values), Error);
	}
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FSDFieldGridTest, "SDFieldPhysics.CollisionSDF.Grid",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FSDFieldGridTest::RunTest(const FString& Parameters)
{
	FString Error;
	const auto Grid = MakeSphereGrid(Error);
	if (!TestTrue(TEXT("Analytic mesh-local grid is valid"), Grid.IsValid()))
	{
		AddError(Error);
		return false;
	}
	float Value = 0.f;
	TestTrue(TEXT("Interior can be sampled"), Grid->Sample(FVector::ZeroVector, Value));
	TestEqual(TEXT("Interior is negative"), Value, -1.f);
	TestTrue(TEXT("Subvoxel sample succeeds"), Grid->Sample(FVector(1.25, 0, 0), Value));
	TestEqual(TEXT("Trilinear sampling uses X-fastest layout"), Value, 0.25f);
	TestTrue(TEXT("Upper boundary can be sampled"), Grid->Sample(FVector(4, 0, 0), Value));
	TestEqual(TEXT("Upper boundary is not indexed past the grid"), Value, 3.f);
	TestFalse(TEXT("Outside samples are not clamped into a building"), Grid->Sample(FVector(4.01, 0, 0), Value));
	TestEqual(TEXT("Outside sampling leaves the value untouched"), Value, 3.f);

	TArray<float> Invalid;
	Invalid.Init(-1.f, 8);
	TestFalse(TEXT("Nonempty boundary cannot be used as a bounded collision field"),
		FSDFieldGrid::Create(FVector::ZeroVector, 1.0, FIntVector(2), MoveTemp(Invalid), Error).IsValid());
	TestFalse(TEXT("Validation reports the error"), Error.IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FSDFieldUnionTest, "SDFieldPhysics.CollisionSDF.UnionAndLifecycle",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FSDFieldUnionTest::RunTest(const FString& Parameters)
{
	FString Error;
	const auto Grid = MakeSphereGrid(Error);
	if (!Grid)
	{
		AddError(Error);
		return false;
	}
	FSDFieldCollisionField Field(2.0, 4.0);
	const FGuid First = FGuid::NewGuid(), Second = FGuid::NewGuid();
	FSDFieldInstance Instance;
	Instance.Grid = Grid;
	const FVector Center(100000000.0, -100000000.0, 500.0);
	Instance.LocalToWorld = FTransform(FQuat(FVector::UpVector, UE_PI / 4.0), Center, FVector(-2, 3, 4));
	TestTrue(TEXT("Rotated, mirrored, nonuniformly scaled source registers"), Field.SetSource(First, {Instance}, Error));
	TestTrue(TEXT("Overlapping source registers independently"), Field.SetSource(Second, {Instance}, Error));

	const TArray<FVector> Positions{
		Center, Instance.LocalToWorld.TransformPosition(FVector(1.5, 0, 0)),
		Instance.LocalToWorld.TransformPosition(FVector(0, 2, 0)), Center + FVector(100, 0, 0)};
	TArray<float> Values;
	TestTrue(TEXT("Union samples share base positions/order"), Field.Compose(Positions, TArray<float>{1.f, 2.f, -1.5f, 20.f}, Values, Error));
	if (Values.Num() != 4)
	{
		AddError(Error);
		return false;
	}
	TestEqual(TEXT("Building interior wins over empty terrain"), Values[0], -2.f);
	TestTrue(TEXT("World transform and minimum absolute scale are applied"), FMath::IsNearlyEqual(Values[1], 1.f, 1.e-5f));
	TestEqual(TEXT("Deeper terrain wins union"), Values[2], -1.5f);
	TestEqual(TEXT("Outside source bounds uses saturated base"), Values[3], 2.f);

	Field.RemoveSource(First);
	TestTrue(TEXT("Other overlapping source is retained"), Field.Compose({&Center, 1}, {}, Values, Error));
	TestEqual(TEXT("Removal does not erase another building"), Values[0], -2.f);
	FSDFieldInstance Moved = Instance;
	Moved.LocalToWorld.SetTranslation(Center + FVector(100, 0, 0));
	TestTrue(TEXT("Source moves across hash cells"), Field.SetSource(Second, {Moved}, Error));
	TestTrue(TEXT("Old location can be queried"), Field.Compose({&Center, 1}, {}, Values, Error));
	TestEqual(TEXT("Old cells were removed"), Values[0], 2.f);

	FSDFieldInstance Invalid = Moved;
	Invalid.LocalToWorld.SetScale3D(FVector(0.1));
	TestFalse(TEXT("Insufficient padded band rejects replacement"), Field.SetSource(Second, {Invalid}, Error));
	const FVector NewCenter = Moved.LocalToWorld.GetTranslation();
	TestTrue(TEXT("Failed update preserves prior source"), Field.Compose({&NewCenter, 1}, {}, Values, Error));
	TestEqual(TEXT("Old valid contribution remains after failed replacement"), Values[0], -2.f);
	Field.RemoveSource(Second);
	TestTrue(TEXT("Removed source's location can be sampled"), Field.Compose({&NewCenter, 1}, {}, Values, Error));
	TestEqual(TEXT("Removal leaves empty space"), Values[0], 2.f);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FSDFieldInputTest, "SDFieldPhysics.CollisionSDF.InputValidation",
	EAutomationTestFlags_ApplicationContextMask | EAutomationTestFlags::EngineFilter)

bool FSDFieldInputTest::RunTest(const FString& Parameters)
{
	FSDFieldCollisionField Field(10.0, 100.0);
	FString Error;
	TArray<float> Output{42.f};
	const TArray<FVector> Positions{FVector::ZeroVector};
	TestFalse(TEXT("Mismatched base sample count is rejected"),
		Field.Compose(Positions, TArray<float>{1.f, 2.f}, Output, Error));
	TestEqual(TEXT("Failed query does not publish partial output"), Output[0], 42.f);
	TestFalse(TEXT("Nonfinite base distance is rejected"),
		Field.Compose(Positions, TArray<float>{std::numeric_limits<float>::quiet_NaN()}, Output, Error));
	const TArray<FVector> InvalidPositions{FVector(std::numeric_limits<double>::infinity(), 0, 0)};
	TestFalse(TEXT("Nonfinite position is rejected"), Field.Compose(InvalidPositions, {}, Output, Error));
	TestTrue(TEXT("Base-only union supports an aliased output buffer"),
		Field.Compose(Positions, Output, Output, Error));
	TestEqual(TEXT("Base-only union is saturated"), Output[0], 10.f);
	return true;
}

#if WITH_EDITOR
IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FSDFieldBakeAndActorTest, "SDFieldPhysics.CollisionSDF.BakeSerializationAndActor",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldBakeAndActorTest::RunTest(const FString& Parameters)
{
	UStaticMesh* Mesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	if (!TestNotNull(TEXT("Engine cube is available for a real mesh bake"), Mesh))
	{
		return false;
	}
	USDFieldMeshAsset* Asset = NewObject<USDFieldMeshAsset>();
	Asset->SourceMesh = Mesh;
	Asset->VoxelSize = 25.f;
	Asset->Padding = 100.f;
	if (!TestTrue(TEXT("MeshDescription bakes into a CPU SDF"), Asset->BakeMesh()))
	{
		return false;
	}
	float Value;
	TestTrue(TEXT("Baked mesh center is sampled"), Asset->GetGrid()->Sample(FVector::ZeroVector, Value));
	TestTrue(TEXT("Actual mesh bake has negative-inside centimeter distances"), FMath::IsNearlyEqual(Value, -50.f, 0.1f));

	TArray<uint8> Bytes;
	FObjectWriter Writer(Asset, Bytes);
	USDFieldMeshAsset* Reloaded = NewObject<USDFieldMeshAsset>();
	FObjectReader Reader(Reloaded, Bytes);
	if (!TestFalse(TEXT("CPU grid serialization succeeds"), Reader.IsError()) ||
		!TestTrue(TEXT("Reloaded asset retains a current bake"), Reloaded->IsBakeCurrent()))
	{
		return false;
	}
	TestTrue(TEXT("Reloaded CPU grid remains readable without render SDF data"),
		Reloaded->GetGrid()->Sample(FVector(62.5, 0, 0), Value));
	TestTrue(TEXT("Serialized distances preserve subvoxel sampling"), FMath::IsNearlyEqual(Value, 12.5f, 0.1f));

	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	if (!TestNotNull(TEXT("Test world can be created"), World))
	{
		return false;
	}
	ON_SCOPE_EXIT { World->DestroyWorld(false); };
	AActor* Building = World->SpawnActor<AActor>();
	AActor* Planet = World->SpawnActor<AActor>();
	UStaticMeshComponent* Root = NewObject<UStaticMeshComponent>(Building);
	Building->AddInstanceComponent(Root);
	Building->SetRootComponent(Root);
	Root->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Root->SetStaticMesh(Mesh);
	Root->RegisterComponent();
	Root->SetWorldLocation(FVector(1000, -2000, 3000));

	USDFieldActorComponent* Source = NewObject<USDFieldActorComponent>(Building);
	Building->AddInstanceComponent(Source);
	Source->MeshSDFAssets.Add(Reloaded);
	Source->RegisterComponent();
	USDFieldCollisionComponent* Target = NewObject<USDFieldCollisionComponent>(Planet);
	Planet->AddInstanceComponent(Target);
	Target->DistanceBand = 50.f;
	Target->RegisterComponent();

	if (!TestTrue(TEXT("Actor publishes its mesh to an independent field"), Source->RegisterWithField(Target)))
	{
		return false;
	}
	TArray<FSDFieldInstance> Instances;
	FString Error;
	TestTrue(TEXT("Actor meshes can also be extracted without publishing"), Source->CaptureInstances(Instances, Error));
	TestTrue(TEXT("Instances share the asset grid instead of copying voxels"),
		Instances.Num() == 1 && Instances[0].Grid == Reloaded->GetGrid());
	TArray<float> Distances;
	TestTrue(TEXT("Actor world-space center can be sampled"), Target->ComposeSamples({Root->GetComponentLocation()}, {}, Distances));
	TestTrue(TEXT("Component transform is honored"), Distances.Num() == 1 && Distances[0] < -49.f);
	Root->SetWorldLocation(FVector(11000, -2000, 3000));
	TestTrue(TEXT("Placed building can refresh its field location"), Source->RefreshField());
	TestTrue(TEXT("Old building location can be sampled"), Target->ComposeSamples({FVector(1000, -2000, 3000)}, {}, Distances));
	TestEqual(TEXT("Refresh removes the old spatial contribution"), Distances[0], 50.f);
	Source->UnregisterComponent();
	TestTrue(TEXT("Field survives source destruction"), Target->ComposeSamples({Root->GetComponentLocation()}, {}, Distances));
	TestEqual(TEXT("Component unregistration removes source data"), Distances[0], 50.f);
	return true;
}
#endif

#endif
