#pragma once

#include "CoreMinimal.h"
#include "SDFieldScene.h"

class UPrimitiveComponent;

class FSDFieldDigHistory
{
public:
	bool Update(const TArray<FSDFieldEdit>& Edits, TFunctionRef<UPrimitiveComponent*(int32)> GetBody,
		double Spacing, int32 MaxStamps, bool& bOutChanged, FString& OutError);
	void ReleaseBody(UPrimitiveComponent* Body);
	void AppendEdits(TArray<FSDFieldEdit>& OutEdits) const;
	int32 Num() const { return Stamps.Num(); }
	void Reset();

private:
	struct FTracker
	{
		FSDFieldEdit LastEdit;
		TWeakObjectPtr<UPrimitiveComponent> Body;
		bool bValid = false;
	};
	TArray<FSDFieldEdit> Stamps;
	TArray<FTracker> Trackers;
};
