#pragma once

#include "CoreMinimal.h"
#include "SDFieldScene.h"

struct FSDFieldClipmapSettings
{
	double 		CellSize = 10.0;
	int32 		BricksPerAxis = 16;
	int32 		Levels = 4;
};

struct FSDFieldClipmapRequest
{
	FIntVector 	Brick;
	FIntVector 	Slot;
	int32 		Level = 0;
	uint64 		Version = 0;
};

// CPU-side clipmap addressing and dirty scheduling. Coordinates are scene-local.
class FSDFieldClipmap
{
public:
	bool Initialize(const FSDFieldClipmapSettings& Settings);
	bool MoveCenter(const FVector& Center);
	void MarkSceneChanges(const TArray<FSDFieldEdit>& OldEdits, const TArray<FSDFieldEdit>& NewEdits);
	bool TakeUpdates(const FSDFieldScene& Scene, int32 MaxBuilds, TArray<FSDFieldClipmapRequest>& OutClears,
		TArray<FSDFieldClipmapRequest>& OutBuilds);
	void Retry(const FSDFieldClipmapRequest& Request);
	int32 GetPendingBuildCount() const;
	double GetCellSize(int32 Level) const;
	FIntVector GetOrigin(int32 Level) const;
	const FSDFieldClipmapSettings& GetSettings() const { return Config; }

private:
	struct FSlot
	{
		FIntVector 	Brick = FIntVector::ZeroValue;
		bool 		bAssigned = false;
		bool 		bNeedsClear = false;
		bool 		bNeedsBuild = false;
		uint64 		Version = 0;
	};

	int32 GetSlotIndex(const FIntVector& Brick) const;
	FIntVector GetSlotCoordinates(int32 Index) const;
	void MarkAllDirty();
	FBox GetBrickBounds(const FIntVector& Brick, int32 Level) const;

	FSDFieldClipmapSettings 		Config;
	TArray<TArray<FSlot>> 			Slots;
	TArray<FIntVector> 				Origins;
	TArray<bool> 					bHasOrigin;
};
