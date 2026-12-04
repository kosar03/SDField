#include "SDFieldCollisionComponent.h"

#include "VoxelLayersBlueprintLibrary.h"
#include "SDFieldCollisionField.h"

DEFINE_LOG_CATEGORY_STATIC(LogSDFieldCollision, Log, All);

TSharedPtr<FSDFieldCollisionField, ESPMode::ThreadSafe> USDFieldCollisionComponent::GetField()
{
	check(IsInGameThread());
	if (!FMath::IsFinite(DistanceBand) || DistanceBand <= 0.f ||
		!FMath::IsFinite(IndexCellSize) || IndexCellSize < 1.0)
	{
		UE_LOG(LogSDFieldCollision, Error, TEXT("%s: invalid SDF distance band or spatial cell size."), *GetPathName());
		return nullptr;
	}
	if (Field && (Field->GetBand() != DistanceBand || Field->GetIndexCellSize() != IndexCellSize))
	{
		UE_LOG(LogSDFieldCollision, Error, TEXT("%s: SDF settings changed on a live field. Recreate it and register sources again."), *GetPathName());
		return nullptr;
	}
	if (!Field)
	{
		Field = MakeShared<FSDFieldCollisionField, ESPMode::ThreadSafe>(DistanceBand, IndexCellSize);
	}
	return Field;
}

bool USDFieldCollisionComponent::ComposeSamples(
	const TArray<FVector>& WorldPositions, const TArray<float>& BaseDistances, TArray<float>& OutDistances)
{
	const TSharedPtr<FSDFieldCollisionField, ESPMode::ThreadSafe> Current = GetField();
	if (!Current)
	{
		return false;
	}
	FString Error;
	if (!Current->Compose(WorldPositions, BaseDistances, OutDistances, Error))
	{
		UE_LOG(LogSDFieldCollision, Error, TEXT("%s: %s"), *GetPathName(), *Error);
		return false;
	}
	return true;
}

bool USDFieldCollisionComponent::SampleVoxelVolume(
	const FVoxelStackLayer& Layer, const TArray<FVector>& WorldPositions,
	TArray<float>& OutDistances, const int32 LOD)
{
	check(IsInGameThread());
	if (!GetWorld() || !Layer.IsValid() || Layer.GetType() != EVoxelLayerType::Volume || LOD < 0 || LOD > 30)
	{
		UE_LOG(LogSDFieldCollision, Error, TEXT("%s: a live world, valid volume stack layer, and LOD 0..30 are required."), *GetPathName());
		return false;
	}
	TArray<FVoxelQueryResult> Samples;
	if (!UVoxelLayersBlueprintLibrary::MultiQueryVoxelLayer(this, Layer, WorldPositions, false, {}, LOD, Samples) ||
		Samples.Num() != WorldPositions.Num())
	{
		UE_LOG(LogSDFieldCollision, Error, TEXT("%s: voxel layer query failed or returned an unexpected sample count."), *GetPathName());
		return false;
	}
	TArray<float> Distances;
	Distances.Reserve(Samples.Num());
	for (int32 Index = 0; Index < Samples.Num(); ++Index)
	{
		if (!FMath::IsFinite(Samples[Index].Value))
		{
			UE_LOG(LogSDFieldCollision, Error, TEXT("%s: Voxel layer returned nonfinite distance %g at sample %d (%s)."),
				*GetPathName(), Samples[Index].Value, Index, *WorldPositions[Index].ToString());
			return false;
		}
		Distances.Add(Samples[Index].Value);
	}
	return ComposeSamples(WorldPositions, Distances, OutDistances);
}

void USDFieldCollisionComponent::OnUnregister()
{
	Field.Reset();
	Super::OnUnregister();
}
