#include "SDFieldScene.h"

#include <limits>

namespace
{
	bool IsFiniteVector(const FVector& Value)
	{
		return FMath::IsFinite(Value.X) && FMath::IsFinite(Value.Y) && FMath::IsFinite(Value.Z);
	}

	bool CanSkipDistanceNode(const FSDFieldSpatialNode& Node, const FVector& Position, double BestDistance)
	{
		if (!Node.bBoundsUsable || Position.GetAbs().GetMax() > 1.0e70)
		{
			return false;
		}
		const double DistanceSquared = Node.Bounds.ComputeSquaredDistanceToPoint(Position);
		const double Magnitude = FMath::Max3(Position.GetAbs().GetMax(),
			Node.Bounds.Min.GetAbs().GetMax(), Node.Bounds.Max.GetAbs().GetMax());
		const double Margin = Magnitude * std::numeric_limits<double>::epsilon() * 128.0 + UE_KINDA_SMALL_NUMBER;
		const double LowerBound = FMath::Max(0.0, FMath::Sqrt(DistanceSquared) - Margin) * Node.MinDistanceScale;
		return FMath::IsFinite(LowerBound) && LowerBound > 0.0 && LowerBound > BestDistance + Margin;
	}

	int32 SampleIndex(int32 X, int32 Y, int32 Z)
	{
		return X + 5 * (Y + 5 * Z);
	}

	bool RayIntersectsBox(const FBox& Box, const FVector& Origin, const FVector& Direction, double MaxDistance)
	{
		double Near = 0.0;
		double Far = MaxDistance;
		for (int32 Axis = 0; Axis < 3; ++Axis)
		{
			if (Direction[Axis] == 0.0)
			{
				if (Origin[Axis] < Box.Min[Axis] || Origin[Axis] > Box.Max[Axis])
				{
					return false;
				}
				continue;
			}
			double A = (Box.Min[Axis] - Origin[Axis]) / Direction[Axis];
			double B = (Box.Max[Axis] - Origin[Axis]) / Direction[Axis];
			if (A > B) Swap(A, B);
			Near = FMath::Max(Near, A);
			Far = FMath::Min(Far, B);
			if (Near > Far)
			{
				return false;
			}
		}
		return true;
	}

	bool RayIntersectsPrimitive(const FSDFieldEdit& Edit, const FVector& Origin, const FVector& Direction,
		double MaxDistance, bool& bHit)
	{
		const FVector O = Edit.Transform.InverseTransformPosition(Origin);
		const FVector D = Edit.Transform.InverseTransformVector(Direction);
		if (!IsFiniteVector(O) || !IsFiniteVector(D) || O.GetAbs().GetMax() > 1.e70
			|| D.GetAbs().GetMax() > 1.e70 || Edit.Dimensions.GetAbs().GetMax() > 1.e70
			|| D.SizeSquared() < std::numeric_limits<double>::min())
		{
			return false;
		}
		if (Edit.Shape == ESDFieldShape::Box)
		{
			bHit = RayIntersectsBox(FBox(-Edit.Dimensions, Edit.Dimensions), O, D, MaxDistance);
			return true;
		}
		const double Radius = Edit.Dimensions.X;
		const double HalfSegment = Edit.Shape == ESDFieldShape::Capsule ? Edit.Dimensions.Z - Radius : 0.0;
		const FVector Closest(0, 0, FMath::Clamp(O.Z, -HalfSegment, HalfSegment));
		if ((O - Closest).SizeSquared() <= Radius * Radius)
		{
			bHit = true;
			return true;
		}
		bHit = false;
		auto CheckSphere = [&O, &D, Radius, HalfSegment, MaxDistance, &bHit](double CenterZ, bool bCheckCap)
		{
			const FVector Offset = O - FVector(0, 0, CenterZ);
			const double A = D.SizeSquared();
			const double B = FVector::DotProduct(Offset, D);
			const double C = Offset.SizeSquared() - Radius * Radius;
			const double Discriminant = B * B - A * C;
			if (Discriminant < 0.0)
			{
				return;
			}
			const double Root = FMath::Sqrt(Discriminant);
			const double Times[2] = {(-B - Root) / A, (-B + Root) / A};
			for (double Time : Times)
			{
				const double Z = O.Z + D.Z * Time;
				if (Time >= 0.0 && Time <= MaxDistance
					&& (!bCheckCap || (CenterZ > 0.0 ? Z >= HalfSegment : Z <= -HalfSegment)))
				{
					bHit = true;
				}
			}
		};
		if (Edit.Shape == ESDFieldShape::Sphere || HalfSegment == 0.0)
		{
			CheckSphere(0.0, false);
			return true;
		}
		const double A = D.X * D.X + D.Y * D.Y;
		if (A > std::numeric_limits<double>::min())
		{
			const double B = O.X * D.X + O.Y * D.Y;
			const double C = O.X * O.X + O.Y * O.Y - Radius * Radius;
			const double Discriminant = B * B - A * C;
			if (Discriminant >= 0.0)
			{
				const double Root = FMath::Sqrt(Discriminant);
				const double Times[2] = {(-B - Root) / A, (-B + Root) / A};
				for (double Time : Times)
				{
					if (Time >= 0.0 && Time <= MaxDistance && FMath::Abs(O.Z + D.Z * Time) <= HalfSegment)
					{
						bHit = true;
					}
				}
			}
		}
		CheckSphere(HalfSegment, true);
		CheckSphere(-HalfSegment, true);
		return true;
	}
}

bool FSDFieldScene::IsValidEdit(const FSDFieldEdit& Edit)
{
	const FVector Scale = Edit.Transform.GetScale3D();
	const FQuat Rotation = Edit.Transform.GetRotation();
	return (Edit.Shape == ESDFieldShape::Sphere || Edit.Shape == ESDFieldShape::Box
			|| Edit.Shape == ESDFieldShape::Capsule)
		&& (Edit.Operation == ESDFieldOperation::Union || Edit.Operation == ESDFieldOperation::Intersection
			|| Edit.Operation == ESDFieldOperation::Difference || Edit.Operation == ESDFieldOperation::Obstacle
			|| Edit.Operation == ESDFieldOperation::Dig)
		&& IsFiniteVector(Edit.Transform.GetLocation()) && IsFiniteVector(Scale)
		&& !Rotation.ContainsNaN() && Rotation.IsNormalized()
		&& FMath::Abs(Scale.X) > UE_SMALL_NUMBER && FMath::Abs(Scale.Y) > UE_SMALL_NUMBER
		&& FMath::Abs(Scale.Z) > UE_SMALL_NUMBER
		&& IsFiniteVector(Edit.Dimensions) && Edit.Dimensions.X > 0.0
		&& (Edit.Shape != ESDFieldShape::Box || (Edit.Dimensions.Y > 0.0 && Edit.Dimensions.Z > 0.0))
		&& (Edit.Shape != ESDFieldShape::Capsule || Edit.Dimensions.Z >= Edit.Dimensions.X);
}

bool FSDFieldScene::AddEdit(const FSDFieldEdit& Edit)
{
	if (!IsValidEdit(Edit))
	{
		return false;
	}
	if (Edit.Operation == ESDFieldOperation::Union)
	{
		InvalidateCacheForLastUnion(nullptr, &Edit);
	}
	else
	{
		InvalidateCache();
	}
	Edits.Add(Edit);
	RebuildSpatialIndex();
	return true;
}

bool FSDFieldScene::UpdateEdit(int32 Index, const FSDFieldEdit& Edit)
{
	if (!Edits.IsValidIndex(Index) || !IsValidEdit(Edit))
	{
		return false;
	}
	if (Index == Edits.Num() - 1 && Edits[Index].Operation == ESDFieldOperation::Union
		&& Edit.Operation == ESDFieldOperation::Union)
	{
		InvalidateCacheForLastUnion(&Edits[Index], &Edit);
	}
	else
	{
		InvalidateCache();
	}
	Edits[Index] = Edit;
	int32 NodeIndex = EditLeafNodes[Index];
	while (NodeIndex != INDEX_NONE)
	{
		RefitSpatialNode(NodeIndex);
		NodeIndex = SpatialNodes[NodeIndex].Parent;
	}
	return true;
}

bool FSDFieldScene::RemoveEdit(int32 Index)
{
	if (!Edits.IsValidIndex(Index))
	{
		return false;
	}
	if (Index == Edits.Num() - 1 && Edits[Index].Operation == ESDFieldOperation::Union)
	{
		InvalidateCacheForLastUnion(&Edits[Index], nullptr);
	}
	else
	{
		InvalidateCache();
	}
	Edits.RemoveAt(Index);
	RebuildSpatialIndex();
	return true;
}

bool FSDFieldScene::SetEdits(const TArray<FSDFieldEdit>& InEdits)
{
	for (const FSDFieldEdit& Edit : InEdits)
	{
		if (!IsValidEdit(Edit))
		{
			return false;
		}
	}
	Edits = InEdits;
	RebuildSpatialIndex();
	InvalidateCache();
	return true;
}

void FSDFieldScene::Clear()
{
	Edits.Reset();
	SpatialNodes.Reset();
	EditLeafNodes.Reset();
	InvalidateCache();
}

FVector FSDFieldScene::GetLocalHalfExtent(const FSDFieldEdit& Edit)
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

bool FSDFieldScene::TryGetEditBounds(const FSDFieldEdit& Edit, FBox& OutBounds)
{
	if (!IsValidEdit(Edit))
	{
		return false;
	}
	const FVector Extent = GetLocalHalfExtent(Edit);
	const FBox Bounds = FBox(-Extent, Extent).TransformBy(Edit.Transform);
	if (!IsFiniteVector(Bounds.Min) || !IsFiniteVector(Bounds.Max))
	{
		return false;
	}
	OutBounds = Bounds;
	return true;
}

void FSDFieldScene::RebuildSpatialIndex()
{
	SpatialNodes.Reset();
	EditLeafNodes.SetNumUninitialized(Edits.Num());
	if (!Edits.IsEmpty())
	{
		SpatialNodes.Reserve(Edits.Num() * 2 - 1);
		BuildSpatialNode(0, Edits.Num(), INDEX_NONE);
	}
}

int32 FSDFieldScene::BuildSpatialNode(int32 First, int32 Count, int32 Parent)
{
	const int32 NodeIndex = SpatialNodes.AddDefaulted();
	SpatialNodes[NodeIndex].Parent = Parent;
	SpatialNodes[NodeIndex].Escape = NodeIndex + Count * 2 - 1;
	if (Count == 1)
	{
		SpatialNodes[NodeIndex].EditIndex = First;
		EditLeafNodes[First] = NodeIndex;
	}
	else
	{
		const int32 LeftCount = Count / 2;
		const int32 Left = BuildSpatialNode(First, LeftCount, NodeIndex);
		const int32 Right = BuildSpatialNode(First + LeftCount, Count - LeftCount, NodeIndex);
		SpatialNodes[NodeIndex].Left = Left;
		SpatialNodes[NodeIndex].Right = Right;
	}
	RefitSpatialNode(NodeIndex);
	return NodeIndex;
}

void FSDFieldScene::RefitSpatialNode(int32 NodeIndex)
{
	FSDFieldSpatialNode& Node = SpatialNodes[NodeIndex];
	if (Node.EditIndex != INDEX_NONE)
	{
		const FSDFieldEdit& Edit = Edits[Node.EditIndex];
		const FVector Extent = GetLocalHalfExtent(Edit);
		const FVector Scale = Edit.Transform.GetScale3D().GetAbs();
		Node.Bounds = FBox(-Extent, Extent).TransformBy(Edit.Transform);
		Node.bBoundsUsable = IsFiniteVector(Node.Bounds.Min) && IsFiniteVector(Node.Bounds.Max)
			&& Edit.Transform.GetLocation().GetAbs().GetMax() <= 1.0e70
			&& Scale.GetMax() <= 1.0e70 && Extent.GetMax() <= 1.0e70;
		Node.MinDistanceScale = FMath::Min3(Scale.X, Scale.Y, Scale.Z) / Scale.GetMax();
		Node.bUnionOnly = Edit.Operation == ESDFieldOperation::Union;
		Node.bDigOnly = Edit.Operation == ESDFieldOperation::Dig;
		Node.bContainsDig = Node.bDigOnly;
	}
	else
	{
		const FSDFieldSpatialNode& Left = SpatialNodes[Node.Left];
		const FSDFieldSpatialNode& Right = SpatialNodes[Node.Right];
		Node.bBoundsUsable = Left.bBoundsUsable && Right.bBoundsUsable;
		Node.Bounds = Left.Bounds + Right.Bounds;
		Node.MinDistanceScale = FMath::Min(Left.MinDistanceScale, Right.MinDistanceScale);
		Node.bUnionOnly = Left.bUnionOnly && Right.bUnionOnly;
		Node.bDigOnly = Left.bDigOnly && Right.bDigOnly;
		Node.bContainsDig = Left.bContainsDig || Right.bContainsDig;
	}
}

bool FSDFieldScene::FindOverlappingEdits(const FBox& Bounds, TArray<int32>& OutIndices) const
{
	if (!Bounds.IsValid || !IsFiniteVector(Bounds.Min) || !IsFiniteVector(Bounds.Max)
		|| Bounds.Min.X > Bounds.Max.X || Bounds.Min.Y > Bounds.Max.Y || Bounds.Min.Z > Bounds.Max.Z)
	{
		return false;
	}
	OutIndices.Reset();
	if (SpatialNodes.IsEmpty())
	{
		return true;
	}
	TArray<int32, TInlineAllocator<64>> Stack;
	Stack.Add(0);
	while (!Stack.IsEmpty())
	{
		const FSDFieldSpatialNode& Node = SpatialNodes[Stack.Pop(EAllowShrinking::No)];
		if (Node.bBoundsUsable && !Node.Bounds.Intersect(Bounds))
		{
			continue;
		}
		if (Node.EditIndex != INDEX_NONE)
		{
			OutIndices.Add(Node.EditIndex);
		}
		else
		{
			Stack.Add(Node.Right);
			Stack.Add(Node.Left);
		}
	}
	return true;
}

bool FSDFieldScene::TraceSpatialRay(const FVector& Origin, const FVector& Direction, double MaxDistance,
	TArray<int32>& OutNodes, TArray<int32>& OutEditHits) const
{
	const double DirectionLength = Direction.Size();
	if (!IsFiniteVector(Origin) || !IsFiniteVector(Direction) || !FMath::IsFinite(DirectionLength)
		|| DirectionLength <= UE_SMALL_NUMBER || !FMath::IsFinite(MaxDistance) || MaxDistance < 0.0)
	{
		return false;
	}
	const FVector UnitDirection = Direction / DirectionLength;
	if (!IsFiniteVector(Origin + UnitDirection * MaxDistance))
	{
		return false;
	}
	TArray<int32> Nodes;
	TArray<int32> Hits;
	TArray<int32, TInlineAllocator<64>> Stack;
	if (!SpatialNodes.IsEmpty())
	{
		Stack.Add(0);
	}
	while (!Stack.IsEmpty())
	{
		const int32 NodeIndex = Stack.Pop(EAllowShrinking::No);
		const FSDFieldSpatialNode& Node = SpatialNodes[NodeIndex];
		if (Node.bBoundsUsable && !RayIntersectsBox(Node.Bounds, Origin, UnitDirection, MaxDistance))
		{
			continue;
		}
		Nodes.Add(NodeIndex);
		if (Node.EditIndex != INDEX_NONE)
		{
			bool bHit = false;
			if (!RayIntersectsPrimitive(Edits[Node.EditIndex], Origin, UnitDirection, MaxDistance, bHit))
			{
				return false;
			}
			if (bHit)
			{
				Hits.Add(Node.EditIndex);
			}
		}
		else
		{
			Stack.Add(Node.Right);
			Stack.Add(Node.Left);
		}
	}
	OutNodes = MoveTemp(Nodes);
	OutEditHits = MoveTemp(Hits);
	return true;
}

double FSDFieldScene::EvaluateEdit(const FSDFieldEdit& Edit, const FVector& Position)
{
	const FVector Local = Edit.Transform.InverseTransformPosition(Position);
	const FVector Scale = Edit.Transform.GetScale3D().GetAbs();
	const double MinScale = FMath::Min3(Scale.X, Scale.Y, Scale.Z);
	if (Edit.Shape == ESDFieldShape::Sphere)
	{
		return (Local.Size() - Edit.Dimensions.X) * MinScale;
	}
	if (Edit.Shape == ESDFieldShape::Capsule)
	{
		const double SegmentHalfLength = Edit.Dimensions.Z - Edit.Dimensions.X;
		const double ClosestZ = FMath::Clamp(Local.Z, -SegmentHalfLength, SegmentHalfLength);
		return (FVector(Local.X, Local.Y, Local.Z - ClosestZ).Size() - Edit.Dimensions.X) * MinScale;
	}
	const FVector Q = Local.GetAbs() - Edit.Dimensions;
	const FVector Outside(FMath::Max(Q.X, 0.0), FMath::Max(Q.Y, 0.0), FMath::Max(Q.Z, 0.0));
	return (Outside.Size() + FMath::Min(FMath::Max3(Q.X, Q.Y, Q.Z), 0.0)) * MinScale;
}

bool FSDFieldScene::Evaluate(const FVector& Position, double& OutDistance) const
{
	return EvaluateInternal(Position, OutDistance, nullptr, true);
}

bool FSDFieldScene::EvaluateWithSource(const FVector& Position, double& OutDistance, int32& OutEditIndex) const
{
	return EvaluateInternal(Position, OutDistance, &OutEditIndex, true);
}

bool FSDFieldScene::EvaluateTerrain(const FVector& Position, double& OutDistance) const
{
	return EvaluateInternal(Position, OutDistance, nullptr, false);
}

bool FSDFieldScene::EvaluateTerrainWithSource(const FVector& Position, double& OutDistance, int32& OutEditIndex) const
{
	return EvaluateInternal(Position, OutDistance, &OutEditIndex, false);
}

bool FSDFieldScene::EvaluateObstacle(int32 EditIndex, const FVector& Position, double& OutDistance) const
{
	if (!Edits.IsValidIndex(EditIndex) || Edits[EditIndex].Operation != ESDFieldOperation::Obstacle
		|| !IsFiniteVector(Position))
	{
		return false;
	}
	double Distance = EvaluateEdit(Edits[EditIndex], Position);
	if (!FMath::IsFinite(Distance))
	{
		return false;
	}
	bool bHasDig = false;
	double DigDistance = 0.0;
	TArray<int32, TInlineAllocator<64>> Stack;
	if (!SpatialNodes.IsEmpty())
	{
		Stack.Add(0);
	}
	while (!Stack.IsEmpty())
	{
		const FSDFieldSpatialNode& Node = SpatialNodes[Stack.Pop(EAllowShrinking::No)];
		if (!Node.bContainsDig || (bHasDig && CanSkipDistanceNode(Node, Position, DigDistance)))
		{
			continue;
		}
		if (Node.EditIndex == INDEX_NONE)
		{
			Stack.Add(Node.Right);
			Stack.Add(Node.Left);
			continue;
		}
		const double Value = EvaluateEdit(Edits[Node.EditIndex], Position);
		if (!FMath::IsFinite(Value))
		{
			return false;
		}
		DigDistance = bHasDig ? FMath::Min(DigDistance, Value) : Value;
		bHasDig = true;
	}
	OutDistance = bHasDig ? FMath::Max(Distance, -DigDistance) : Distance;
	return true;
}

bool FSDFieldScene::EvaluateInternal(const FVector& Position, double& OutDistance, int32* OutEditIndex,
	bool bIncludeObstacles) const
{
	if (!IsFiniteVector(Position))
	{
		return false;
	}
	bool bHasField = false;
	double Distance = 0.0;
	int32 SourceIndex = INDEX_NONE;
	bool bHasObstacle = false;
	double ObstacleDistance = 0.0;
	int32 ObstacleSource = INDEX_NONE;
	bool bHasDig = false;
	double DigDistance = 0.0;
	int32 DigSource = INDEX_NONE;
	TArray<int32, TInlineAllocator<64>> Stack;
	if (!SpatialNodes.IsEmpty())
	{
		Stack.Add(0);
	}
	while (!Stack.IsEmpty())
	{
		const FSDFieldSpatialNode& Node = SpatialNodes[Stack.Pop(EAllowShrinking::No)];
		if ((bHasField && Node.bUnionOnly && CanSkipDistanceNode(Node, Position, Distance))
			|| (bHasDig && Node.bDigOnly && CanSkipDistanceNode(Node, Position, DigDistance)))
		{
			continue;
		}
		if (Node.EditIndex == INDEX_NONE)
		{
			Stack.Add(Node.Right);
			Stack.Add(Node.Left);
			continue;
		}
		const FSDFieldEdit& Edit = Edits[Node.EditIndex];
		if (Edit.Operation == ESDFieldOperation::Dig)
		{
			const double Value = EvaluateEdit(Edit, Position);
			if (!FMath::IsFinite(Value))
			{
				return false;
			}
			if (!bHasDig || Value < DigDistance)
			{
				DigDistance = Value;
				DigSource = Node.EditIndex;
				bHasDig = true;
			}
			continue;
		}
		if (Edit.Operation == ESDFieldOperation::Obstacle)
		{
			if (bIncludeObstacles)
			{
				const double Value = EvaluateEdit(Edit, Position);
				if (!FMath::IsFinite(Value))
				{
					return false;
				}
				if (!bHasObstacle || Value < ObstacleDistance)
				{
					ObstacleDistance = Value;
					ObstacleSource = Node.EditIndex;
					bHasObstacle = true;
				}
			}
			continue;
		}
		if (!bHasField && Edit.Operation != ESDFieldOperation::Union)
		{
			continue;
		}
		const double Value = EvaluateEdit(Edit, Position);
		if (!FMath::IsFinite(Value))
		{
			return false;
		}
		if (!bHasField)
		{
			Distance = Value;
			SourceIndex = Node.EditIndex;
			bHasField = true;
		}
		else if (Edit.Operation == ESDFieldOperation::Union)
		{
			if (Value < Distance)
			{
				SourceIndex = Node.EditIndex;
			}
			Distance = FMath::Min(Distance, Value);
		}
		else if (Edit.Operation == ESDFieldOperation::Intersection)
		{
			if (Value > Distance)
			{
				SourceIndex = Node.EditIndex;
			}
			Distance = FMath::Max(Distance, Value);
		}
		else
		{
			if (-Value > Distance)
			{
				SourceIndex = Node.EditIndex;
			}
			Distance = FMath::Max(Distance, -Value);
		}
	}
	if (bHasObstacle && (!bHasField || ObstacleDistance < Distance))
	{
		Distance = ObstacleDistance;
		SourceIndex = ObstacleSource;
		bHasField = true;
	}
	if (bHasField && bHasDig && -DigDistance > Distance)
	{
		Distance = -DigDistance;
		SourceIndex = DigSource;
	}
	if (bHasField)
	{
		OutDistance = Distance;
		if (OutEditIndex)
		{
			*OutEditIndex = SourceIndex;
		}
	}
	return bHasField;
}

bool FSDFieldScene::EvaluateNormal(const FVector& Position, double Step, FVector& OutNormal) const
{
	if (!IsFiniteVector(Position) || !FMath::IsFinite(Step) || Step <= 0.0)
	{
		return false;
	}
	double X1, X0, Y1, Y0, Z1, Z0;
	if (!Evaluate(Position + FVector(Step, 0, 0), X1) || !Evaluate(Position - FVector(Step, 0, 0), X0)
		|| !Evaluate(Position + FVector(0, Step, 0), Y1) || !Evaluate(Position - FVector(0, Step, 0), Y0)
		|| !Evaluate(Position + FVector(0, 0, Step), Z1) || !Evaluate(Position - FVector(0, 0, Step), Z0))
	{
		return false;
	}
	const FVector Gradient(X1 - X0, Y1 - Y0, Z1 - Z0);
	if (!IsFiniteVector(Gradient) || Gradient.IsNearlyZero())
	{
		return false;
	}
	OutNormal = Gradient.GetSafeNormal();
	return true;
}

bool FSDFieldScene::Raycast(const FVector& Origin, const FVector& Direction, double MaxDistance,
	double HitTolerance, int32 MaxSteps, FSDFieldRayHit& OutHit) const
{
	if (!IsFiniteVector(Origin) || !IsFiniteVector(Direction) || Direction.IsNearlyZero()
		|| !FMath::IsFinite(MaxDistance) || MaxDistance < 0.0
		|| !FMath::IsFinite(HitTolerance) || HitTolerance <= 0.0 || MaxSteps <= 0)
	{
		return false;
	}
	const FVector UnitDirection = Direction.GetSafeNormal();
	const FVector TraceEnd = Origin + UnitDirection * MaxDistance;
	if (UnitDirection.IsNearlyZero() || !IsFiniteVector(UnitDirection) || !IsFiniteVector(TraceEnd))
	{
		return false;
	}
	double Travel = 0.0;
	for (int32 Step = 0; Step < MaxSteps; ++Step)
	{
		const FVector Position = Origin + UnitDirection * Travel;
		double Distance;
		if (!Evaluate(Position, Distance))
		{
			return false;
		}
		if (Distance <= HitTolerance)
		{
			FVector Normal;
			if (!EvaluateNormal(Position, HitTolerance, Normal))
			{
				return false;
			}
			if (Travel > MAX_flt)
			{
				return false;
			}
			FSDFieldRayHit Hit;
			Hit.bBlockingHit = true;
			Hit.bStartPenetrating = Travel == 0.0 && Distance < 0.0;
			Hit.Time = MaxDistance > 0.0 ? static_cast<float>(FMath::Clamp(Travel / MaxDistance, 0.0, 1.0)) : 0.0f;
			Hit.Distance = static_cast<float>(Travel);
			Hit.Location = Position;
			Hit.ImpactPoint = Position;
			Hit.Normal = Normal;
			Hit.ImpactNormal = Normal;
			Hit.TraceStart = Origin;
			Hit.TraceEnd = TraceEnd;
			Hit.FaceIndex = INDEX_NONE;
			Hit.Item = INDEX_NONE;
			// A conservative SDF estimate cannot provide a reliable depenetration distance.
			OutHit = MoveTemp(Hit);
			return true;
		}
		if (Distance > MaxDistance - Travel)
		{
			return false;
		}
		Travel += Distance;
	}
	return false;
}

void FSDFieldScene::InvalidateCache()
{
	Bricks.Reset();
}

void FSDFieldScene::InvalidateCacheForLastUnion(const FSDFieldEdit* OldEdit, const FSDFieldEdit* NewEdit)
{
	for (auto It = Bricks.CreateIterator(); It; ++It)
	{
		const FBrick& Brick = It.Value();
		double MaxDistance = Brick.Samples[0];
		for (double Sample : Brick.Samples)
		{
			MaxDistance = FMath::Max(MaxDistance, Sample);
		}
		const FVector BrickMin = FVector(It.Key() * BrickCells) * CacheCellSize;
		const FVector BrickMax = BrickMin + FVector(BrickCells * CacheCellSize);
		const FBox BrickBounds(BrickMin, BrickMax);
		auto CannotAffect = [&BrickBounds, MaxDistance](const FSDFieldEdit* Edit)
		{
			if (!Edit)
			{
				return true;
			}
			const FVector HalfExtent = GetLocalHalfExtent(*Edit);
			const FBox LocalBrick = BrickBounds.InverseTransformBy(Edit->Transform);
			const double DistanceSquared = LocalBrick.ComputeSquaredDistanceToBox(FBox(-HalfExtent, HalfExtent));
			if (!FMath::IsFinite(DistanceSquared) || DistanceSquared <= 0.0)
			{
				return false;
			}
			const FVector Scale = Edit->Transform.GetScale3D().GetAbs();
			const double LowerBound = FMath::Sqrt(DistanceSquared) * FMath::Min3(Scale.X, Scale.Y, Scale.Z);
			return FMath::IsFinite(LowerBound) && LowerBound > MaxDistance + UE_KINDA_SMALL_NUMBER;
		};
		if (!CannotAffect(OldEdit) || !CannotAffect(NewEdit))
		{
			It.RemoveCurrent();
		}
	}
}

bool FSDFieldScene::ConfigureCache(double CellSize, int32 MaxBricks)
{
	if (!FMath::IsFinite(CellSize) || CellSize <= 0.0 || MaxBricks <= 0)
	{
		return false;
	}
	CacheCellSize = CellSize;
	CacheMaxBricks = MaxBricks;
	InvalidateCache();
	return true;
}

bool FSDFieldScene::EvaluateCached(const FVector& Position, double& OutDistance) const
{
	if (!IsFiniteVector(Position))
	{
		return false;
	}
	const FVector Grid = Position / CacheCellSize;
	// Leave room for all sample coordinates in a brick.
	const double IndexLimit = static_cast<double>(MAX_int32 - BrickCells * 2);
	if (!IsFiniteVector(Grid) || Grid.GetAbs().GetMax() > IndexLimit)
	{
		return Evaluate(Position, OutDistance);
	}
	const FIntVector Cell(FMath::FloorToInt(Grid.X), FMath::FloorToInt(Grid.Y), FMath::FloorToInt(Grid.Z));
	const FIntVector Key(FMath::FloorToInt(static_cast<double>(Cell.X) / BrickCells),
		FMath::FloorToInt(static_cast<double>(Cell.Y) / BrickCells),
		FMath::FloorToInt(static_cast<double>(Cell.Z) / BrickCells));
	const FIntVector Local = Cell - Key * BrickCells;
	const FBrick* Brick = Bricks.Find(Key);
	if (!Brick)
	{
		FBrick NewBrick;
		bool bNegative = false;
		bool bNonNegative = false;
		for (int32 Z = 0; Z < BrickSamples; ++Z)
		{
			for (int32 Y = 0; Y < BrickSamples; ++Y)
			{
				for (int32 X = 0; X < BrickSamples; ++X)
				{
					const FVector SamplePosition = FVector(Key * BrickCells + FIntVector(X, Y, Z)) * CacheCellSize;
					double& Sample = NewBrick.Samples[SampleIndex(X, Y, Z)];
					if (!Evaluate(SamplePosition, Sample))
					{
						return false;
					}
					bNegative |= Sample < 0.0;
					bNonNegative |= Sample >= 0.0;
				}
			}
		}
		if (!bNegative || !bNonNegative)
		{
			return Evaluate(Position, OutDistance);
		}
		if (Bricks.Num() >= CacheMaxBricks)
		{
			Bricks.Reset();
		}
		Brick = &Bricks.Add(Key, MoveTemp(NewBrick));
	}

	double Values[2][2][2];
	bool bNegative = false;
	bool bNonNegative = false;
	for (int32 Z = 0; Z < 2; ++Z)
	{
		for (int32 Y = 0; Y < 2; ++Y)
		{
			for (int32 X = 0; X < 2; ++X)
			{
				double& Value = Values[Z][Y][X];
				Value = Brick->Samples[SampleIndex(Local.X + X, Local.Y + Y, Local.Z + Z)];
				bNegative |= Value < 0.0;
				bNonNegative |= Value >= 0.0;
			}
		}
	}
	if (!bNegative || !bNonNegative)
	{
		return Evaluate(Position, OutDistance);
	}
	const FVector Fraction = Grid - FVector(Cell);
	const double Z0 = FMath::Lerp(FMath::Lerp(Values[0][0][0], Values[0][0][1], Fraction.X),
		FMath::Lerp(Values[0][1][0], Values[0][1][1], Fraction.X), Fraction.Y);
	const double Z1 = FMath::Lerp(FMath::Lerp(Values[1][0][0], Values[1][0][1], Fraction.X),
		FMath::Lerp(Values[1][1][0], Values[1][1][1], Fraction.X), Fraction.Y);
	OutDistance = FMath::Lerp(Z0, Z1, Fraction.Z);
	return true;
}
