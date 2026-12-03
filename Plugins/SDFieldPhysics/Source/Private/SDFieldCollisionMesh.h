#pragma once

#include "CoreMinimal.h"
#include "SDFieldScene.h"

struct FSDFieldCollisionMesh
{
	TArray<FVector> 	Vertices;
	TArray<int32> 		Indices;
	TArray<int32> 		SurfaceEditIndices;
};

struct FSDFieldDynamicCollision
{
	TArray<TArray<FVector>> Convexes;
	bool bResolutionClamped = false;
};

namespace SDFieldCollisionMesh
{
	bool Build(const FSDFieldScene& Scene, const FIntVector& Chunk, int32 CellsPerAxis, double CellSize,
		FSDFieldCollisionMesh& OutMesh, FString& OutError);
	bool BuildDynamicObstacle(const FSDFieldScene& Scene, int32 ObstacleIndex, double CellSize,
		FSDFieldDynamicCollision& OutCollision, FString& OutError);
}
