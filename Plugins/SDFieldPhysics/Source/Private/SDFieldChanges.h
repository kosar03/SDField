#pragma once

#include "CoreMinimal.h"
#include "SDFieldScene.h"

namespace SDFieldChanges
{
	// Returns false when all regions must be invalidated.
	bool FindDirtyBounds(const TArray<FSDFieldEdit>& OldEdits, const TArray<FSDFieldEdit>& NewEdits,
		double DistanceBand, TArray<FBox>& OutBounds);
}
