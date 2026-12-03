#include "SDFieldDigHistory.h"

#include "Components/PrimitiveComponent.h"

namespace SDFieldDigHistory
{
	FVector HalfExtent(const FSDFieldEdit& Edit)
	{
		if (Edit.Shape == ESDFieldShape::Sphere)
		{
			return FVector(Edit.Dimensions.X);
		}
		if (Edit.Shape == ESDFieldShape::Capsule)
		{
			return FVector(Edit.Dimensions.X, Edit.Dimensions.X, Edit.Dimensions.Z);
		}
		return Edit.Dimensions;
	}
}

bool FSDFieldDigHistory::Update(const TArray<FSDFieldEdit>& Edits, TFunctionRef<UPrimitiveComponent*(int32)> GetBody,
	double Spacing, int32 MaxStamps, bool& bOutChanged, FString& OutError)
{
	bOutChanged = false;
	OutError.Reset();
	const bool bHasPersistentDig = Edits.ContainsByPredicate([](const FSDFieldEdit& Edit)
		{ return Edit.Operation == ESDFieldOperation::Dig && Edit.bPersistentDig; });
	if (bHasPersistentDig && (!FMath::IsFinite(Spacing) || Spacing < 0.01 || MaxStamps < 1 || MaxStamps > 32768))
	{
		OutError = TEXT("Persistent Dig requires spacing >= 0.01 and a stamp limit between 1 and 32768.");
		return false;
	}

	TArray<FTracker> NewTrackers = Trackers;
	if (NewTrackers.Num() != Edits.Num())
	{
		NewTrackers.Reset();
		NewTrackers.SetNum(Edits.Num());
	}
	TArray<FSDFieldEdit> NewStamps;
	for (int32 Index = 0; Index < Edits.Num(); ++Index)
	{
		const FSDFieldEdit& Edit = Edits[Index];
		FTracker& Tracker = NewTrackers[Index];
		if (Edit.Operation != ESDFieldOperation::Dig || !Edit.bPersistentDig)
		{
			Tracker.bValid = false;
			continue;
		}
		UPrimitiveComponent* Body = Edit.bSimulatePhysics ? GetBody(Index) : nullptr;
		const FVector Extent = SDFieldDigHistory::HalfExtent(Edit) * Edit.Transform.GetScale3D().GetAbs();
		const double EffectiveSpacing = FMath::Min(Spacing, FMath::Max(0.01, Extent.GetMin() * 0.5));
		const bool bRestart = !Tracker.bValid || Tracker.Body.Get() != Body
			|| Tracker.LastEdit.Shape != Edit.Shape || !Tracker.LastEdit.Dimensions.Equals(Edit.Dimensions, 0.0)
			|| !Tracker.LastEdit.Transform.GetScale3D().Equals(Edit.Transform.GetScale3D(), 0.0);
		int32 Steps = 1;
		if (!bRestart)
		{
			const double Translation = FVector::Distance(Tracker.LastEdit.Transform.GetLocation(), Edit.Transform.GetLocation());
			const double Rotation = Tracker.LastEdit.Transform.GetRotation().AngularDistance(Edit.Transform.GetRotation());
			const double Travel = Translation + Rotation * Extent.Size();
			if (!FMath::IsFinite(Travel))
			{
				OutError = TEXT("Persistent Dig movement exceeds the supported numeric range.");
				return false;
			}
			if (Travel < EffectiveSpacing)
			{
				continue;
			}
			const double RequiredSteps = FMath::CeilToDouble(Travel / EffectiveSpacing);
			const int32 Remaining = MaxStamps - Stamps.Num() - NewStamps.Num();
			if (!FMath::IsFinite(RequiredSteps) || RequiredSteps > Remaining)
			{
				OutError = TEXT("Persistent Dig stamp limit reached; increase the limit or spacing.");
				return false;
			}
			Steps = static_cast<int32>(RequiredSteps);
		}
		if (Stamps.Num() + NewStamps.Num() + Steps > MaxStamps)
		{
			OutError = TEXT("Persistent Dig stamp limit reached; increase the limit or spacing.");
			return false;
		}
		for (int32 Step = 1; Step <= Steps; ++Step)
		{
			FSDFieldEdit& Stamp = NewStamps.AddDefaulted_GetRef();
			Stamp = Edit;
			Stamp.bPersistentDig = false;
			Stamp.bSimulatePhysics = false;
			if (!bRestart)
			{
				Stamp.Transform.Blend(Tracker.LastEdit.Transform, Edit.Transform, static_cast<double>(Step) / Steps);
			}
		}
		Tracker.LastEdit = Edit;
		Tracker.Body = Body;
		Tracker.bValid = true;
	}
	bOutChanged = !NewStamps.IsEmpty();
	Stamps.Append(MoveTemp(NewStamps));
	Trackers = MoveTemp(NewTrackers);
	return true;
}

void FSDFieldDigHistory::ReleaseBody(UPrimitiveComponent* Body)
{
	if (!Body)
	{
		return;
	}
	for (FTracker& Tracker : Trackers)
	{
		if (Tracker.Body.Get() == Body)
		{
			Tracker.bValid = false;
			Tracker.Body.Reset();
		}
	}
}

void FSDFieldDigHistory::AppendEdits(TArray<FSDFieldEdit>& OutEdits) const
{
	OutEdits.Append(Stamps);
}

void FSDFieldDigHistory::Reset()
{
	Stamps.Reset();
	Trackers.Reset();
}
