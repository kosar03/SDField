#pragma once

#include "CoreMinimal.h"
#include "SDFieldScene.h"

struct FSDFieldCollisionMesh
{
	TArray<FVector> 	Vertices;
	TArray<int32> 		Indices;
};

namespace SDFieldCollisionMesh
{
	bool Build(const FSDFieldScene& Scene, const FIntVector& Chunk, int32 CellsPerAxis, double CellSize,
		FSDFieldCollisionMesh& OutMesh, FString& OutError);
}
