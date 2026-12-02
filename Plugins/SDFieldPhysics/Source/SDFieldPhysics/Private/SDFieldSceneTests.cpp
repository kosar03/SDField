#if WITH_DEV_AUTOMATION_TESTS

#include "SDFieldScene.h"
#include "SDFieldDebugActor.h"
#include "SDFieldClipmap.h"
#include "SDFieldCollisionMesh.h"
#include "Misc\AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldSceneTest, "SDFieldPhysics.Scene.Queries",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldSceneTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	double Distance = 0.0;
	TestFalse(TEXT("Empty scene has no distance"), Scene.Evaluate(FVector::ZeroVector, Distance));

	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(10.0);
	TestTrue(TEXT("Add sphere"), Scene.AddEdit(Sphere));
	TestTrue(TEXT("Evaluate sphere"), Scene.Evaluate(FVector(15, 0, 0), Distance));
	TestTrue(TEXT("Sphere distance"), FMath::IsNearlyEqual(Distance, 5.0));

	FSDFieldEdit Box;
	Box.Shape = ESDFieldShape::Box;
	Box.Operation = ESDFieldOperation::Difference;
	Box.Dimensions = FVector(2.0);
	TestTrue(TEXT("Add subtraction"), Scene.AddEdit(Box));
	TestTrue(TEXT("Evaluate subtraction"), Scene.Evaluate(FVector::ZeroVector, Distance));
	TestTrue(TEXT("Subtraction removes center"), FMath::IsNearlyEqual(Distance, 2.0));
	Box.Operation = ESDFieldOperation::Intersection;
	TestTrue(TEXT("Change operation"), Scene.UpdateEdit(1, Box));
	TestTrue(TEXT("Evaluate intersection"), Scene.Evaluate(FVector(3, 0, 0), Distance));
	TestTrue(TEXT("Intersection clips sphere"), FMath::IsNearlyEqual(Distance, 1.0));
	TestTrue(TEXT("Remove edit"), Scene.RemoveEdit(1));

	Box.Operation = ESDFieldOperation::Difference;
	TestTrue(TEXT("Restore subtraction"), Scene.AddEdit(Box));
	FSDFieldEdit SmallSphere;
	SmallSphere.Dimensions = FVector(1.0);
	TestTrue(TEXT("Add union after subtraction"), Scene.AddEdit(SmallSphere));
	TestTrue(TEXT("Evaluate ordered union"), Scene.Evaluate(FVector::ZeroVector, Distance));
	TestTrue(TEXT("Later union fills the hole"), FMath::IsNearlyEqual(Distance, -1.0));
	TestTrue(TEXT("Remove later union"), Scene.RemoveEdit(2));
	TestTrue(TEXT("Remove subtraction"), Scene.RemoveEdit(1));

	FSDFieldScene BoxScene;
	Box.Operation = ESDFieldOperation::Union;
	Box.Dimensions = FVector(4, 2, 1);
	Box.Transform = FTransform(FRotator(0, 90, 0), FVector(20, 0, 0));
	TestTrue(TEXT("Add transformed box"), BoxScene.AddEdit(Box));
	TestTrue(TEXT("Evaluate transformed box"), BoxScene.Evaluate(FVector(20, 5, 0), Distance));
	TestTrue(TEXT("Box rotation and translation applied"), FMath::IsNearlyEqual(Distance, 1.0, 0.001));

	Sphere.Transform.SetScale3D(FVector(2, 1, 1));
	TestTrue(TEXT("Apply non-uniform scale"), Scene.UpdateEdit(0, Sphere));
	TestTrue(TEXT("Evaluate scaled sphere"), Scene.Evaluate(FVector(30, 0, 0), Distance));
	TestTrue(TEXT("Non-uniform scale gives conservative bound"), FMath::IsNearlyEqual(Distance, 5.0));
	FSDFieldRayHit Hit;
	TestTrue(TEXT("Ray hits scaled sphere"), Scene.Raycast(FVector(30, 0, 0), FVector(-1, 0, 0), 30, 0.001, 100, Hit));
	TestTrue(TEXT("Ray hit position"), FMath::IsNearlyEqual(Hit.Position.X, 20.0, 0.01));
	TestTrue(TEXT("Ray hit normal"), Hit.Normal.X > 0.99);
	TestFalse(TEXT("Ray misses with short range"), Scene.Raycast(FVector(30, 0, 0), FVector(-1, 0, 0), 5, 0.001, 100, Hit));
	TestFalse(TEXT("Reject zero ray"), Scene.Raycast(FVector::ZeroVector, FVector::ZeroVector, 10, 0.01, 10, Hit));
	Sphere.Transform.SetScale3D(FVector::ZeroVector);
	TestFalse(TEXT("Reject singular transform"), Scene.UpdateEdit(0, Sphere));
	TestTrue(TEXT("Invalid update leaves scene intact"), Scene.Evaluate(FVector(30, 0, 0), Distance));
	TestTrue(TEXT("Previous edit retained"), FMath::IsNearlyEqual(Distance, 5.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldCapsuleTest, "SDFieldPhysics.Scene.Capsule",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldCapsuleTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	FSDFieldEdit Capsule;
	Capsule.Shape = ESDFieldShape::Capsule;
	Capsule.Dimensions = FVector(2, 0, 5);
	TestTrue(TEXT("Add capsule"), Scene.AddEdit(Capsule));
	double Distance = 0.0;
	TestTrue(TEXT("Evaluate capsule center"), Scene.Evaluate(FVector::ZeroVector, Distance));
	TestTrue(TEXT("Capsule center is inside"), FMath::IsNearlyEqual(Distance, -2.0));
	TestTrue(TEXT("Evaluate capsule side"), Scene.Evaluate(FVector(3, 0, 0), Distance));
	TestTrue(TEXT("Capsule side distance"), FMath::IsNearlyEqual(Distance, 1.0));
	TestTrue(TEXT("Evaluate capsule cap"), Scene.Evaluate(FVector(0, 0, 6), Distance));
	TestTrue(TEXT("Capsule cap distance"), FMath::IsNearlyEqual(Distance, 1.0));
	TestTrue(TEXT("Configure capsule cache"), Scene.ConfigureCache(1.0, 4));
	TestTrue(TEXT("Cache capsule surface"), Scene.EvaluateCached(FVector(1.5, 0, 0), Distance));
	TestTrue(TEXT("Capsule cached distance"), FMath::IsNearlyEqual(Distance, -0.5, 0.001));
	TestEqual(TEXT("Capsule surface brick allocated"), Scene.GetCachedBrickCount(), 1);

	FSDFieldRayHit Hit;
	TestTrue(TEXT("Ray hits capsule cap"), Scene.Raycast(FVector(0, 0, 10), FVector(0, 0, -1), 10, 0.001, 100, Hit));
	TestTrue(TEXT("Capsule cap hit"), FMath::IsNearlyEqual(Hit.Position.Z, 5.0, 0.01));

	Capsule.Transform = FTransform(FRotator(90, 0, 0), FVector(20, 0, 0), FVector(2, 1, 1));
	TestTrue(TEXT("Transform capsule"), Scene.UpdateEdit(0, Capsule));
	const FVector TransformedPoint = Capsule.Transform.TransformPosition(FVector(0, 0, 6));
	TestTrue(TEXT("Evaluate transformed capsule"), Scene.Evaluate(TransformedPoint, Distance));
	TestTrue(TEXT("Transformed capsule distance"), FMath::IsNearlyEqual(Distance, 1.0, 0.001));

	Capsule.Dimensions.Z = 1.0;
	TestFalse(TEXT("Reject half-height smaller than radius"), Scene.UpdateEdit(0, Capsule));
	Capsule.Transform = FTransform::Identity;
	Capsule.Dimensions.Z = 2.0;
	TestTrue(TEXT("Equal half-height and radius form a sphere"), Scene.UpdateEdit(0, Capsule));
	TestTrue(TEXT("Evaluate degenerate segment"), Scene.Evaluate(FVector(0, 0, 3), Distance));
	TestTrue(TEXT("Degenerate capsule distance"), FMath::IsNearlyEqual(Distance, 1.0));

	FSDFieldEdit Box;
	Box.Shape = ESDFieldShape::Box;
	Box.Dimensions = FVector(1);
	Box.Operation = ESDFieldOperation::Difference;
	TestTrue(TEXT("Subtract box from capsule"), Scene.AddEdit(Box));
	TestTrue(TEXT("Evaluate capsule difference"), Scene.Evaluate(FVector::ZeroVector, Distance));
	TestTrue(TEXT("Box removes capsule center"), FMath::IsNearlyEqual(Distance, 1.0));

	FSDFieldScene DifferenceScene;
	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(10);
	TestTrue(TEXT("Add sphere for capsule subtraction"), DifferenceScene.AddEdit(Sphere));
	Capsule.Operation = ESDFieldOperation::Difference;
	TestTrue(TEXT("Subtract capsule"), DifferenceScene.AddEdit(Capsule));
	TestTrue(TEXT("Evaluate capsule as subtraction operand"), DifferenceScene.Evaluate(FVector::ZeroVector, Distance));
	TestTrue(TEXT("Capsule removes sphere center"), FMath::IsNearlyEqual(Distance, 2.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldCacheTest, "SDFieldPhysics.Scene.Cache",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldCacheTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(10.0);
	TestTrue(TEXT("Add sphere"), Scene.AddEdit(Sphere));
	TestTrue(TEXT("Configure cache"), Scene.ConfigureCache(2.0, 2));
	TestFalse(TEXT("Reject invalid cache settings"), Scene.ConfigureCache(0.0, 2));
	double Cached = 0.0;
	TestTrue(TEXT("Sample surface cell"), Scene.EvaluateCached(FVector(9, 1, 1), Cached));
	TestEqual(TEXT("Surface brick allocated"), Scene.GetCachedBrickCount(), 1);
	double Exact = 0.0;
	TestTrue(TEXT("Evaluate exact field"), Scene.Evaluate(FVector(9, 1, 1), Exact));
	TestTrue(TEXT("Interpolated value is close"), FMath::Abs(Cached - Exact) < 0.3);
	TestTrue(TEXT("Sample negative coordinates"), Scene.EvaluateCached(FVector(-9, -1, -1), Cached));
	TestTrue(TEXT("Negative-coordinate value is close"), FMath::Abs(Cached - Exact) < 0.3);
	TestTrue(TEXT("Far query falls back"), Scene.EvaluateCached(FVector(100, 0, 0), Cached));
	TestTrue(TEXT("Far value is exact"), FMath::IsNearlyEqual(Cached, 90.0));
	Sphere.Transform.SetLocation(FVector(100, 0, 0));
	TestTrue(TEXT("Move sphere"), Scene.UpdateEdit(0, Sphere));
	TestEqual(TEXT("Edit invalidates cache"), Scene.GetCachedBrickCount(), 0);
	TestTrue(TEXT("Moved field evaluated"), Scene.EvaluateCached(FVector(9, 1, 1), Cached));
	TestTrue(TEXT("No stale cached value"), Cached > 80.0);
	Scene.Clear();
	TestFalse(TEXT("Cached query on empty scene"), Scene.EvaluateCached(FVector::ZeroVector, Cached));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldCacheInvalidationTest, "SDFieldPhysics.Scene.CacheInvalidation",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldCacheInvalidationTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(10);
	TestTrue(TEXT("Add first sphere"), Scene.AddEdit(Sphere));
	Sphere.Transform.SetLocation(FVector(100, 0, 0));
	TestTrue(TEXT("Add second sphere"), Scene.AddEdit(Sphere));
	TestTrue(TEXT("Configure cache"), Scene.ConfigureCache(2, 8));
	double Distance = 0.0;
	TestTrue(TEXT("Cache first sphere"), Scene.EvaluateCached(FVector(9, 1, 1), Distance));
	TestTrue(TEXT("Cache second sphere"), Scene.EvaluateCached(FVector(109, 1, 1), Distance));
	TestEqual(TEXT("Two surface bricks"), Scene.GetCachedBrickCount(), 2);
	Sphere.Transform.SetLocation(FVector(200, 0, 0));
	TestTrue(TEXT("Move last union"), Scene.UpdateEdit(1, Sphere));
	TestEqual(TEXT("Only distant unaffected brick retained"), Scene.GetCachedBrickCount(), 1);
	TestTrue(TEXT("Old location re-evaluated"), Scene.EvaluateCached(FVector(109, 1, 1), Distance));
	TestTrue(TEXT("Old sphere no longer contributes"), Distance > 80.0);
	FSDFieldEdit Nearby;
	Nearby.Dimensions = FVector(5);
	Nearby.Transform.SetLocation(FVector(10, 0, 0));
	TestTrue(TEXT("Append nearby union"), Scene.AddEdit(Nearby));
	TestEqual(TEXT("Nearby union invalidates affected brick"), Scene.GetCachedBrickCount(), 0);
	TestTrue(TEXT("Evaluate nearby union"), Scene.EvaluateCached(FVector(9, 1, 1), Distance));
	TestTrue(TEXT("Nearby union changes the distance"), Distance < -3.0);
	TestTrue(TEXT("Remove nearby union"), Scene.RemoveEdit(2));
	TestTrue(TEXT("Evaluate after removal"), Scene.EvaluateCached(FVector(9, 1, 1), Distance));
	TestTrue(TEXT("Removed union no longer contributes"), Distance > -2.0);
	Sphere.Operation = ESDFieldOperation::Intersection;
	TestTrue(TEXT("Change operation"), Scene.UpdateEdit(1, Sphere));
	TestEqual(TEXT("Non-union change invalidates all bricks"), Scene.GetCachedBrickCount(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldSpatialIndexTest, "SDFieldPhysics.Scene.SpatialIndex",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldSpatialIndexTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	TArray<FSDFieldScene> IndividualShapes;
	TArray<ESDFieldOperation> Operations;
	FRandomStream Random(287);
	for (int32 Index = 0; Index < 48; ++Index)
	{
		FSDFieldEdit Edit;
		Edit.Shape = static_cast<ESDFieldShape>(Index % 3);
		Edit.Operation = Index % 11 == 0 ? ESDFieldOperation::Intersection
			: Index % 7 == 0 ? ESDFieldOperation::Difference : ESDFieldOperation::Union;
		Edit.Dimensions = FVector(8, 5, 12);
		Edit.Transform = FTransform(FRotator(Index * 7.0, Index * 13.0, Index * 3.0),
			FVector(Random.FRandRange(-200, 200), Random.FRandRange(-200, 200), Random.FRandRange(-200, 200)),
			FVector(1.0, 0.6 + (Index % 4) * 0.4, 1.5));
		TestTrue(TEXT("Add indexed edit"), Scene.AddEdit(Edit));
		Operations.Add(Edit.Operation);
		Edit.Operation = ESDFieldOperation::Union;
		FSDFieldScene& Shape = IndividualShapes.AddDefaulted_GetRef();
		TestTrue(TEXT("Add reference shape"), Shape.AddEdit(Edit));
	}

	for (int32 Sample = 0; Sample < 256; ++Sample)
	{
		const FVector Point(Random.FRandRange(-300, 300), Random.FRandRange(-300, 300), Random.FRandRange(-300, 300));
		double Expected = 0.0;
		bool bHasField = false;
		for (int32 Index = 0; Index < IndividualShapes.Num(); ++Index)
		{
			if (!bHasField && Operations[Index] != ESDFieldOperation::Union)
			{
				continue;
			}
			double Value = 0.0;
			TestTrue(TEXT("Evaluate reference shape"), IndividualShapes[Index].Evaluate(Point, Value));
			if (!bHasField)
			{
				Expected = Value;
				bHasField = true;
			}
			else if (Operations[Index] == ESDFieldOperation::Union)
			{
				Expected = FMath::Min(Expected, Value);
			}
			else if (Operations[Index] == ESDFieldOperation::Intersection)
			{
				Expected = FMath::Max(Expected, Value);
			}
			else
			{
				Expected = FMath::Max(Expected, -Value);
			}
		}
		double Actual = 0.0;
		if (!Scene.Evaluate(Point, Actual) || !FMath::IsNearlyEqual(Actual, Expected, 1.e-8))
		{
			AddError(FString::Printf(TEXT("Indexed evaluation differs at %s: %g vs %g"), *Point.ToString(), Actual, Expected));
			break;
		}
	}

	FSDFieldScene OverlapScene;
	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(10);
	TestTrue(TEXT("Add first overlap edit"), OverlapScene.AddEdit(Sphere));
	Sphere.Transform.SetLocation(FVector(100, 0, 0));
	TestTrue(TEXT("Add second overlap edit"), OverlapScene.AddEdit(Sphere));
	TArray<int32> Indices;
	const FBox Query(FVector(-1), FVector(1));
	TestTrue(TEXT("Query edit bounds"), OverlapScene.FindOverlappingEdits(Query, Indices));
	TestEqual(TEXT("One overlap"), Indices.Num(), 1);
	if (Indices.Num() == 1)
	{
		TestEqual(TEXT("First edit overlaps"), Indices[0], 0);
	}
	Sphere.Transform.SetLocation(FVector(0, 0, 0));
	TestTrue(TEXT("Refit moved edit"), OverlapScene.UpdateEdit(1, Sphere));
	TestTrue(TEXT("Query after move"), OverlapScene.FindOverlappingEdits(Query, Indices));
	TestEqual(TEXT("Both edits overlap after refit"), Indices.Num(), 2);
	if (Indices.Num() == 2)
	{
		TestTrue(TEXT("Overlap indices preserve edit order"), Indices[0] == 0 && Indices[1] == 1);
	}
	TestTrue(TEXT("Remove indexed edit"), OverlapScene.RemoveEdit(0));
	TestTrue(TEXT("Query after removal"), OverlapScene.FindOverlappingEdits(Query, Indices));
	TestTrue(TEXT("Index rebuilt after removal"), Indices.Num() == 1 && Indices[0] == 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldPreviewTest, "SDFieldPhysics.Scene.Preview",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldPreviewTest::RunTest(const FString& Parameters)
{
	USDFieldDebugComponent* Preview = NewObject<USDFieldDebugComponent>();
	FSDFieldEdit Capsule;
	Capsule.Shape = ESDFieldShape::Capsule;
	Capsule.Dimensions = FVector(2, 0, 5);
	TArray<FSDFieldEdit> Edits;
	Edits.Add(Capsule);
	TestTrue(TEXT("Build capsule preview"), Preview->BuildPreview(Edits, FVector(6), 24));
	TestTrue(TEXT("Capsule produces surface points"), Preview->GetSurfacePoints().Num() > 0);
	FSDFieldScene Scene;
	TestTrue(TEXT("Add capsule to reference scene"), Scene.AddEdit(Capsule));
	for (const FVector& Point : Preview->GetSurfacePoints())
	{
		double Distance = 0.0;
		if (!Scene.Evaluate(Point, Distance) || FMath::Abs(Distance) > 0.1)
		{
			AddError(TEXT("Preview point is too far from the capsule surface"));
			break;
		}
	}
	Edits.Reset();
	TestTrue(TEXT("Empty preview is valid"), Preview->BuildPreview(Edits, FVector(6), 24));
	TestEqual(TEXT("Empty preview clears points"), Preview->GetSurfacePoints().Num(), 0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldClipmapTest, "SDFieldPhysics.Scene.Clipmap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldClipmapTest::RunTest(const FString& Parameters)
{
	FSDFieldClipmap Clipmap;
	FSDFieldClipmapSettings Settings;
	Settings.CellSize = 1.0;
	Settings.BricksPerAxis = 4;
	Settings.Levels = 2;
	TestTrue(TEXT("Initialize clipmap"), Clipmap.Initialize(Settings));
	TestTrue(TEXT("Position clipmap"), Clipmap.MoveCenter(FVector::ZeroVector));
	TestTrue(TEXT("Fine origin uses floor for negative coordinates"), Clipmap.GetOrigin(0) == FIntVector(-2));
	FSDFieldScene Scene;
	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(1);
	TestTrue(TEXT("Add clipmap sphere"), Scene.AddEdit(Sphere));
	TArray<FSDFieldClipmapRequest> Clears;
	TArray<FSDFieldClipmapRequest> Builds;
	Clipmap.TakeUpdates(Scene, 2, Clears, Builds);
	TestEqual(TEXT("Initially invalidate every slot"), Clears.Num(), 128);
	TestEqual(TEXT("Build budget is enforced"), Builds.Num(), 2);
	TestTrue(TEXT("Work remains after budget"), Clipmap.GetPendingBuildCount() > 0);
	Clipmap.TakeUpdates(Scene, 128, Clears, Builds);
	TestEqual(TEXT("Already invalidated slots are not cleared again"), Clears.Num(), 0);
	TestEqual(TEXT("Initial candidate work drained"), Clipmap.GetPendingBuildCount(), 0);

	TestTrue(TEXT("Move one fine brick"), Clipmap.MoveCenter(FVector(4, 0, 0)));
	Clipmap.TakeUpdates(Scene, 128, Clears, Builds);
	TestEqual(TEXT("Only one fine-level slab is invalidated"), Clears.Num(), 16);
	TestEqual(TEXT("Empty incoming slab needs no build"), Builds.Num(), 0);
	TestTrue(TEXT("Sub-brick movement"), Clipmap.MoveCenter(FVector(4.5, 0, 0)));
	Clipmap.TakeUpdates(Scene, 128, Clears, Builds);
	TestEqual(TEXT("Sub-brick movement reuses slots"), Clears.Num(), 0);

	TArray<FSDFieldEdit> OldEdits = Scene.GetEdits();
	Sphere.Transform.SetLocation(FVector(1, 0, 0));
	TestTrue(TEXT("Move clipmap edit"), Scene.UpdateEdit(0, Sphere));
	Clipmap.MarkSceneChanges(OldEdits, Scene.GetEdits());
	Clipmap.TakeUpdates(Scene, 128, Clears, Builds);
	TestTrue(TEXT("Local edit invalidates some but not all slots"), Clears.Num() > 0 && Clears.Num() < 128);
	TestTrue(TEXT("Changed surface rebuilt"), Builds.Num() > 0);
	OldEdits = Scene.GetEdits();
	Sphere.Operation = ESDFieldOperation::Intersection;
	TestTrue(TEXT("Change clipmap operation"), Scene.UpdateEdit(0, Sphere));
	Clipmap.MarkSceneChanges(OldEdits, Scene.GetEdits());
	Clipmap.TakeUpdates(Scene, 128, Clears, Builds);
	TestEqual(TEXT("Changing operation invalidates the entire clipmap"), Clears.Num(), 128);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldCollisionMeshTest, "SDFieldPhysics.Scene.CollisionMesh",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldCollisionMeshTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(5.7);
	Sphere.Transform.SetLocation(FVector(16.25, 8.25, 8.25));
	TestTrue(TEXT("Add collision sphere"), Scene.AddEdit(Sphere));
	FSDFieldCollisionMesh Left;
	FSDFieldCollisionMesh Right;
	FString Error;
	TestTrue(TEXT("Generate left chunk"), SDFieldCollisionMesh::Build(Scene, FIntVector(0, 0, 0), 16, 1, Left, Error));
	TestTrue(TEXT("Left chunk has triangles"), !Left.Indices.IsEmpty());
	TestTrue(TEXT("Generate right chunk"), SDFieldCollisionMesh::Build(Scene, FIntVector(1, 0, 0), 16, 1, Right, Error));
	TestTrue(TEXT("Right chunk has triangles"), !Right.Indices.IsEmpty());
	TSet<FIntPoint> LeftSeam;
	TSet<FIntPoint> RightSeam;
	auto CheckMesh = [this, &Scene](const FSDFieldCollisionMesh& Mesh, double MinX, double MaxX, TSet<FIntPoint>& Seam)
	{
		for (const FVector& Vertex : Mesh.Vertices)
		{
			if (Vertex.X < MinX - 0.001 || Vertex.X > MaxX + 0.001)
			{
				AddError(TEXT("Marching Cubes spilled across a chunk boundary."));
				break;
			}
			double Distance = 0.0;
			if (!Scene.Evaluate(Vertex, Distance) || FMath::Abs(Distance) > 0.1)
			{
				AddError(TEXT("Collision vertex is too far from the surface."));
				break;
			}
			if (FMath::IsNearlyEqual(Vertex.X, 16.0, 0.0001))
			{
				Seam.Add(FIntPoint(FMath::RoundToInt(Vertex.Y * 10000), FMath::RoundToInt(Vertex.Z * 10000)));
			}
		}
	};
	CheckMesh(Left, 0, 16, LeftSeam);
	CheckMesh(Right, 16, 32, RightSeam);
	TestTrue(TEXT("Adjacent chunk seams match"), !LeftSeam.IsEmpty() && LeftSeam.Difference(RightSeam).IsEmpty()
		&& RightSeam.Difference(LeftSeam).IsEmpty());
	int32 OutwardTriangles = 0;
	int32 InwardTriangles = 0;
	for (int32 Index = 0; Index < Left.Indices.Num(); Index += 3)
	{
		const FVector A = Left.Vertices[Left.Indices[Index]];
		const FVector B = Left.Vertices[Left.Indices[Index + 1]];
		const FVector C = Left.Vertices[Left.Indices[Index + 2]];
		const double Facing = FVector::DotProduct(FVector::CrossProduct(B - A, C - A),
			(A + B + C) / 3.0 - Sphere.Transform.GetLocation());
		OutwardTriangles += Facing > 0.0 ? 1 : 0;
		InwardTriangles += Facing < 0.0 ? 1 : 0;
	}
	TestTrue(TEXT("Collision triangle winding faces outwards"), OutwardTriangles > InwardTriangles);
	FSDFieldScene GroundScene;
	FSDFieldEdit Ground;
	Ground.Shape = ESDFieldShape::Box;
	Ground.Dimensions = FVector(250, 250, 30);
	Ground.Transform.SetLocation(FVector(0, 0, -30));
	TestTrue(TEXT("Add ground box"), GroundScene.AddEdit(Ground));
	FSDFieldCollisionMesh GroundMesh;
	TestTrue(TEXT("Generate ground chunk"), SDFieldCollisionMesh::Build(
		GroundScene, FIntVector(-1, -1, -1), 16, 10, GroundMesh, Error));
	int32 UpwardTriangles = 0;
	int32 DownwardTriangles = 0;
	for (int32 Index = 0; Index < GroundMesh.Indices.Num(); Index += 3)
	{
		const FVector A = GroundMesh.Vertices[GroundMesh.Indices[Index]];
		const FVector B = GroundMesh.Vertices[GroundMesh.Indices[Index + 1]];
		const FVector C = GroundMesh.Vertices[GroundMesh.Indices[Index + 2]];
		if (FMath::Abs(A.Z) < 0.01 && FMath::Abs(B.Z) < 0.01 && FMath::Abs(C.Z) < 0.01)
		{
			const double Facing = FVector::CrossProduct(B - A, C - A).Z;
			UpwardTriangles += Facing > 0.0 ? 1 : 0;
			DownwardTriangles += Facing < 0.0 ? 1 : 0;
		}
	}
	TestTrue(TEXT("Ground has upward-facing top triangles"), UpwardTriangles > 0 && DownwardTriangles == 0);
	TestFalse(TEXT("Reject invalid collision cell size"), SDFieldCollisionMesh::Build(Scene, FIntVector::ZeroValue, 16, 0, Left, Error));
	TestTrue(TEXT("Invalid collision reports error"), !Error.IsEmpty());
	return true;
}

#endif
