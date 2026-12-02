#include "SDFieldChanges.h"

namespace SDFieldChanges
{
	bool FindDirtyBounds(const TArray<FSDFieldEdit>& OldEdits, const TArray<FSDFieldEdit>& NewEdits,
		double DistanceBand, TArray<FBox>& OutBounds)
	{
		OutBounds.Reset();
		if (!FMath::IsFinite(DistanceBand) || DistanceBand <= 0.0)
		{
			return false;
		}
		auto AddBounds = [&OutBounds, DistanceBand](const FSDFieldEdit& Edit)
		{
			FBox Bounds;
			if (!FSDFieldScene::TryGetEditBounds(Edit, Bounds))
			{
				return false;
			}
			const FVector Scale = Edit.Transform.GetScale3D().GetAbs();
			const double Ratio = Scale.GetMax() / FMath::Min3(Scale.X, Scale.Y, Scale.Z);
			const double Magnitude = FMath::Max(Bounds.Min.GetAbs().GetMax(), Bounds.Max.GetAbs().GetMax());
			const double Padding = DistanceBand * Ratio + Magnitude * 1.0e-12 + UE_KINDA_SMALL_NUMBER;
			if (!FMath::IsFinite(Padding))
			{
				return false;
			}
			Bounds = Bounds.ExpandBy(Padding);
			if (!FMath::IsFinite(Bounds.Min.X) || !FMath::IsFinite(Bounds.Min.Y) || !FMath::IsFinite(Bounds.Min.Z)
				|| !FMath::IsFinite(Bounds.Max.X) || !FMath::IsFinite(Bounds.Max.Y) || !FMath::IsFinite(Bounds.Max.Z))
			{
				return false;
			}
			OutBounds.Add(Bounds);
			return true;
		};
		const int32 CommonCount = FMath::Min(OldEdits.Num(), NewEdits.Num());
		for (int32 Index = 0; Index < CommonCount; ++Index)
		{
			const FSDFieldEdit& Old = OldEdits[Index];
			const FSDFieldEdit& New = NewEdits[Index];
			if (Old.Shape == New.Shape && Old.Operation == New.Operation
				&& Old.Dimensions.Equals(New.Dimensions, 0.0) && Old.Transform.Equals(New.Transform, 0.0))
			{
				continue;
			}
			if (Old.Operation != New.Operation || !AddBounds(Old) || !AddBounds(New))
			{
				OutBounds.Reset();
				return false;
			}
		}
		for (int32 Index = CommonCount; Index < OldEdits.Num(); ++Index)
		{
			if (OldEdits[Index].Operation == ESDFieldOperation::Intersection || !AddBounds(OldEdits[Index]))
			{
				OutBounds.Reset();
				return false;
			}
		}
		for (int32 Index = CommonCount; Index < NewEdits.Num(); ++Index)
		{
			if (NewEdits[Index].Operation == ESDFieldOperation::Intersection || !AddBounds(NewEdits[Index]))
			{
				OutBounds.Reset();
				return false;
			}
		}
		return true;
	}
}
