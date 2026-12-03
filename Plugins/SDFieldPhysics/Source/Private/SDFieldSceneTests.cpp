#if WITH_DEV_AUTOMATION_TESTS

#include "SDFieldScene.h"
#include "SDFieldDebugActor.h"
#include "SDFieldClipmap.h"
#include "SDFieldCollisionMesh.h"
#include "SDFieldChanges.h"
#include "SDFieldDigHistory.h"
#include "Misc/AutomationTest.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldSceneTest, "SDFieldPhysics.Scene.Queries",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldSceneTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	double Distance = 0.0;
	TestFalse(TEXT("Empty scene has no distance"), Scene.Evaluate(FVector::ZeroVector, Distance));

	FSDFieldEdit Sphere;
	Sphere.Operation = ESDFieldOperation::Union;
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
	SmallSphere.Operation = ESDFieldOperation::Union;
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
	TestTrue(TEXT("Ray hit position"), FMath::IsNearlyEqual(Hit.Location.X, 20.0, 0.01));
	TestTrue(TEXT("Ray hit normal"), Hit.Normal.X > 0.99);
	TestFalse(TEXT("Ray misses with short range"), Scene.Raycast(FVector(30, 0, 0), FVector(-1, 0, 0), 5, 0.001, 100, Hit));
	TestFalse(TEXT("Reject zero ray"), Scene.Raycast(FVector::ZeroVector, FVector::ZeroVector, 10, 0.01, 10, Hit));
	Sphere.Transform.SetScale3D(FVector::ZeroVector);
	TestFalse(TEXT("Reject singular transform"), Scene.UpdateEdit(0, Sphere));
	TestTrue(TEXT("Invalid update leaves scene intact"), Scene.Evaluate(FVector(30, 0, 0), Distance));
	TestTrue(TEXT("Previous edit retained"), FMath::IsNearlyEqual(Distance, 5.0));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldCollisionSourceTest, "SDFieldPhysics.Scene.CollisionSource",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldCollisionSourceTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	FSDFieldEdit Ground;
	Ground.Shape = ESDFieldShape::Box;
	Ground.Operation = ESDFieldOperation::Union;
	Ground.Dimensions = FVector(100, 100, 50);
	TestTrue(TEXT("Add ground"), Scene.AddEdit(Ground));
	FSDFieldEdit Cutter;
	Cutter.Operation = ESDFieldOperation::Dig;
	Cutter.Dimensions = FVector(30);
	Cutter.Transform.SetLocation(FVector(0, 0, 40));
	Cutter.bSimulatePhysics = true;
	TestTrue(TEXT("Add dynamic cutter"), Scene.AddEdit(Cutter));
	double Distance = 0.0;
	int32 Source = INDEX_NONE;
	TestTrue(TEXT("Evaluate cutter boundary"), Scene.EvaluateWithSource(FVector(0, 0, 20), Distance, Source));
	TestEqual(TEXT("Cutter determines boundary"), Source, 1);
	TestTrue(TEXT("Evaluate uncut boundary"), Scene.EvaluateWithSource(FVector(80, 0, 49), Distance, Source));
	TestEqual(TEXT("Ground determines uncut boundary"), Source, 0);

	FSDFieldCollisionMesh Mesh;
	FString Error;
	TestTrue(TEXT("Build combined collision"), SDFieldCollisionMesh::Build(
		Scene, FIntVector(0, 0, 0), 16, 10.0, Mesh, Error));
	TestEqual(TEXT("Every triangle has provenance"), Mesh.SurfaceEditIndices.Num(), Mesh.Indices.Num() / 3);
	TestFalse(TEXT("Dug terrain produces collision geometry"), Mesh.Indices.IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDynamicCollisionTest, "SDFieldPhysics.Scene.DynamicObstacleCollision",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDynamicCollisionTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	FSDFieldEdit Obstacle;
	Obstacle.Shape = ESDFieldShape::Box;
	Obstacle.Dimensions = FVector(50, 40, 30);
	Obstacle.Transform = FTransform(FRotator(0, 45, 0), FVector(100, 20, 0), FVector(-2, 1, 1));
	Obstacle.bSimulatePhysics = true;
	TestTrue(TEXT("Add dynamic obstacle"), Scene.AddEdit(Obstacle));
	FSDFieldEdit Dig;
	Dig.Operation = ESDFieldOperation::Dig;
	Dig.Dimensions = FVector(20);
	Dig.Transform.SetLocation(Obstacle.Transform.GetLocation());
	TestTrue(TEXT("Add cutter"), Scene.AddEdit(Dig));
	FSDFieldDynamicCollision Collision;
	FString Error;
	TestTrue(TEXT("Build carved dynamic collision"), SDFieldCollisionMesh::BuildDynamicObstacle(Scene, 0, 10.0, Collision, Error));
	auto Contains = [&Collision](const FVector& Point)
	{
		return Collision.Convexes.ContainsByPredicate([&Point](const TArray<FVector>& Vertices)
			{ return FBox(Vertices).IsInsideOrOn(Point); });
	};
	TestFalse(TEXT("Dig removes the center from collision"), Contains(FVector::ZeroVector));
	TestTrue(TEXT("Uncut part remains solid"), Contains(FVector(70, 0, 0)));
	for (ESDFieldShape Shape : { ESDFieldShape::Sphere, ESDFieldShape::Capsule })
	{
		Obstacle.Shape = Shape;
		Obstacle.Dimensions = FVector(50, 40, 80);
		TestTrue(TEXT("Update dynamic obstacle shape"), Scene.UpdateEdit(0, Obstacle));
		TestTrue(TEXT("Build carved scaled obstacle"), SDFieldCollisionMesh::BuildDynamicObstacle(Scene, 0, 10.0, Collision, Error));
		TestFalse(TEXT("Dig removes the center of the scaled shape"), Contains(FVector::ZeroVector));
		TestTrue(TEXT("The scaled shape retains an uncut region"), Contains(FVector(70, 0, 0)));
	}
	Dig.Dimensions = FVector(1000);
	TestTrue(TEXT("Update cutter"), Scene.UpdateEdit(1, Dig));
	TestTrue(TEXT("Build completely dug obstacle"), SDFieldCollisionMesh::BuildDynamicObstacle(Scene, 0, 10.0, Collision, Error));
	TestTrue(TEXT("Fully dug obstacle has no convex collision"), Collision.Convexes.IsEmpty());
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDigSpatialPruningTest, "SDFieldPhysics.Scene.DigSpatialPruning",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDigSpatialPruningTest::RunTest(const FString& Parameters)
{
	FSDFieldEdit Obstacle;
	Obstacle.Shape = ESDFieldShape::Box;
	Obstacle.Dimensions = FVector(250);
	FSDFieldScene Scene;
	TestTrue(TEXT("Add obstacle"), Scene.AddEdit(Obstacle));
	TArray<FSDFieldScene> Individual;
	FRandomStream Random(497);
	for (int32 Index = 0; Index < 48; ++Index)
	{
		FSDFieldEdit Dig;
		Dig.Operation = ESDFieldOperation::Dig;
		Dig.Shape = static_cast<ESDFieldShape>(Index % 3);
		Dig.Dimensions = FVector(15, 20, 35);
		Dig.Transform = FTransform(FRotator(Index * 7.0, Index * 11.0, Index * 5.0),
			FVector(Random.FRandRange(-400, 400), Random.FRandRange(-400, 400), Random.FRandRange(-400, 400)),
			FVector(Index % 2 ? -2.0 : 1.0, 0.75, 1.5));
		TestTrue(TEXT("Add Dig"), Scene.AddEdit(Dig));
		FSDFieldScene& One = Individual.AddDefaulted_GetRef();
		TestTrue(TEXT("Add individual obstacle"), One.AddEdit(Obstacle));
		TestTrue(TEXT("Add individual Dig"), One.AddEdit(Dig));
	}
	for (int32 Index = 0; Index < 100; ++Index)
	{
		const FVector Point(Random.FRandRange(-450, 450), Random.FRandRange(-450, 450), Random.FRandRange(-450, 450));
		double Expected = TNumericLimits<double>::Lowest();
		for (const FSDFieldScene& One : Individual)
		{
			double Distance = 0.0;
			if (!One.EvaluateObstacle(0, Point, Distance))
			{
				AddError(TEXT("Individual Dig evaluation failed."));
				return false;
			}
			Expected = FMath::Max(Expected, Distance);
		}
		double ObstacleDistance = 0.0;
		double SceneDistance = 0.0;
		if (!Scene.EvaluateObstacle(0, Point, ObstacleDistance) || !Scene.Evaluate(Point, SceneDistance)
			|| !FMath::IsNearlyEqual(ObstacleDistance, Expected, 1.e-8)
			|| !FMath::IsNearlyEqual(SceneDistance, Expected, 1.e-8))
		{
			AddError(FString::Printf(TEXT("Dig pruning changed the distance at sample %d."), Index));
			return false;
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldInteractionModesTest, "SDFieldPhysics.Scene.InteractionModes",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldInteractionModesTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	FSDFieldEdit Ground;
	Ground.Operation = ESDFieldOperation::Union;
	Ground.Shape = ESDFieldShape::Box;
	Ground.Dimensions = FVector(100);
	TestTrue(TEXT("Add fused ground"), Scene.AddEdit(Ground));
	FSDFieldEdit Obstacle;
	Obstacle.Dimensions = FVector(20);
	TestTrue(TEXT("Obstacle is default and can be added"), Scene.AddEdit(Obstacle));
	FSDFieldEdit Dig;
	Dig.Operation = ESDFieldOperation::Dig;
	Dig.Dimensions = FVector(50);
	TestTrue(TEXT("Add dig edit"), Scene.AddEdit(Dig));
	double Distance = 0.0;
	int32 Source = INDEX_NONE;
	TestTrue(TEXT("Evaluate dug terrain"), Scene.EvaluateTerrainWithSource(FVector::ZeroVector, Distance, Source));
	TestTrue(TEXT("Dig removes terrain inside its shape"), Distance > 0.0 && Source == 2);
	TestTrue(TEXT("Evaluate dug obstacle"), Scene.EvaluateWithSource(FVector::ZeroVector, Distance, Source));
	TestTrue(TEXT("Dig cuts obstacles as well"), Distance > 0.0 && Source == 2);
	TestTrue(TEXT("Evaluate excavated area outside obstacle"), Scene.Evaluate(FVector(40, 0, 0), Distance));
	TestTrue(TEXT("Excavated area remains empty"), Distance > 0.0);
	FSDFieldScene ObstacleScene;
	TestTrue(TEXT("Add Dig before obstacle"), ObstacleScene.AddEdit(Dig));
	Obstacle.Dimensions = FVector(100);
	TestTrue(TEXT("Add obstacle after Dig"), ObstacleScene.AddEdit(Obstacle));
	TestTrue(TEXT("Dig affects obstacles regardless of order"),
		ObstacleScene.Evaluate(FVector::ZeroVector, Distance) && Distance > 0.0);
	TestTrue(TEXT("Uncut obstacle remains solid"),
		ObstacleScene.Evaluate(FVector(80, 0, 0), Distance) && Distance < 0.0);

	FSDFieldScene IntersectionScene;
	TestTrue(TEXT("Add intersection ground"), IntersectionScene.AddEdit(Ground));
	FSDFieldEdit Clip;
	Clip.Operation = ESDFieldOperation::Intersection;
	Clip.Dimensions = FVector(60);
	TestTrue(TEXT("Add intersection"), IntersectionScene.AddEdit(Clip));
	TestTrue(TEXT("Evaluate inside intersection"), IntersectionScene.Evaluate(FVector::ZeroVector, Distance));
	TestTrue(TEXT("Intersection retains overlap"), Distance < 0.0);
	TestTrue(TEXT("Evaluate outside intersection"), IntersectionScene.Evaluate(FVector(80, 0, 0), Distance));
	TestTrue(TEXT("Intersection removes non-overlap"), Distance > 0.0);
	Clip.Operation = ESDFieldOperation::Difference;
	TestTrue(TEXT("Replace intersection with difference"), IntersectionScene.UpdateEdit(1, Clip));
	TestTrue(TEXT("Evaluate difference center"), IntersectionScene.Evaluate(FVector::ZeroVector, Distance));
	TestTrue(TEXT("Difference removes center"), Distance > 0.0);
	TestTrue(TEXT("Evaluate difference exterior"), IntersectionScene.Evaluate(FVector(80, 0, 0), Distance));
	TestTrue(TEXT("Difference preserves ground outside cutter"), Distance < 0.0);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDigHistoryTest, "SDFieldPhysics.Scene.DigHistory",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDigHistoryTest::RunTest(const FString& Parameters)
{
	FSDFieldDigHistory History;
	TArray<FSDFieldEdit> Edits;
	FSDFieldEdit Ground;
	Ground.Operation = ESDFieldOperation::Union;
	Ground.Shape = ESDFieldShape::Box;
	Ground.Dimensions = FVector(100);
	Edits.Add(Ground);
	FSDFieldEdit Dig;
	Dig.Operation = ESDFieldOperation::Dig;
	Dig.Dimensions = FVector(20);
	Dig.bPersistentDig = true;
	Edits.Add(Dig);
	auto NoBody = [](int32) -> UPrimitiveComponent* { return nullptr; };
	bool bChanged = false;
	FString Error;
	TestTrue(TEXT("Record initial dig"), History.Update(Edits, NoBody, 10.0, 20, bChanged, Error));
	TestTrue(TEXT("Initial stamp added"), bChanged && History.Num() == 1);
	Edits[1].Transform.SetLocation(FVector(80, 0, 0));
	TestTrue(TEXT("Record moved dig"), History.Update(Edits, NoBody, 10.0, 20, bChanged, Error));
	TestTrue(TEXT("Movement creates intermediate stamps"), bChanged && History.Num() == 9);
	TArray<FSDFieldEdit> Combined = Edits;
	History.AppendEdits(Combined);
	FSDFieldScene Scene;
	TestTrue(TEXT("Build persistent scene"), Scene.SetEdits(Combined));
	double Distance = 0.0;
	TestTrue(TEXT("Evaluate old hole"), Scene.EvaluateTerrain(FVector::ZeroVector, Distance) && Distance > 0.0);
	TestTrue(TEXT("Evaluate path midpoint"), Scene.EvaluateTerrain(FVector(40, 0, 0), Distance) && Distance > 0.0);
	TestTrue(TEXT("Evaluate current hole"), Scene.EvaluateTerrain(FVector(80, 0, 0), Distance) && Distance > 0.0);
	Edits[1].bPersistentDig = false;
	Edits[1].Transform.SetLocation(FVector(0, 60, 0));
	TestTrue(TEXT("Switch back to following"), History.Update(Edits, NoBody, 10.0, 20, bChanged, Error));
	Combined = Edits;
	History.AppendEdits(Combined);
	TestTrue(TEXT("Build scene after switching modes"), Scene.SetEdits(Combined));
	TestTrue(TEXT("Previously dug path remains"), Scene.EvaluateTerrain(FVector(40, 0, 0), Distance) && Distance > 0.0);
	History.Reset();
	TestTrue(TEXT("Build reset scene"), Scene.SetEdits(Edits));
	TestTrue(TEXT("Reset removes the old path"), Scene.EvaluateTerrain(FVector(40, 0, 0), Distance) && Distance < 0.0);

	Edits[1].bPersistentDig = true;
	TestTrue(TEXT("Record with limited budget"), History.Update(Edits, NoBody, 10.0, 1, bChanged, Error));
	Edits[1].Transform.SetLocation(FVector(80, 60, 0));
	TestFalse(TEXT("Report exhausted stamp budget"), History.Update(Edits, NoBody, 10.0, 1, bChanged, Error));
	TestTrue(TEXT("Failed update preserves existing stamps"), !Error.IsEmpty() && History.Num() == 1);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldRayHitTest, "SDFieldPhysics.Scene.RayHit",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldRayHitTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(10);
	TestTrue(TEXT("Add raycast sphere"), Scene.AddEdit(Sphere));
	FSDFieldRayHit Hit;
	Hit.bStartPenetrating = true;
	Hit.PenetrationDepth = 42.0f;
	Hit.FaceIndex = 42;
	Hit.Item = 42;
	const FVector Start(15, 0, 0);
	TestTrue(TEXT("Raycast hits sphere"), Scene.Raycast(Start, FVector(-2, 0, 0), 30, 0.001, 100, Hit));
	const FHitResult& StandardHit = Hit;
	TestTrue(TEXT("Hit is blocking, not penetrating"), StandardHit.bBlockingHit && !StandardHit.bStartPenetrating);
	TestTrue(TEXT("Location and impact point match ray hit"), Hit.Location.Equals(FVector(10, 0, 0), 0.01)
		&& Hit.ImpactPoint.Equals(Hit.Location, 0.001));
	TestTrue(TEXT("Normals match the outward surface normal"), Hit.Normal.Equals(FVector(1, 0, 0), 0.001)
		&& Hit.ImpactNormal.Equals(Hit.Normal, 0.001));
	TestTrue(TEXT("Distance and time describe the full ray"), FMath::IsNearlyEqual(Hit.Distance, 5.0f, 0.01f)
		&& FMath::IsNearlyEqual(Hit.Time, 1.0f / 6.0f, 0.001f));
	TestTrue(TEXT("Trace endpoints use the normalized direction"), Hit.TraceStart.Equals(Start)
		&& Hit.TraceEnd.Equals(FVector(-15, 0, 0)));
	TestTrue(TEXT("Unavailable object and face metadata is reset"), Hit.GetActor() == nullptr
		&& Hit.GetComponent() == nullptr && !Hit.PhysMaterial.IsValid()
		&& Hit.FaceIndex == INDEX_NONE && Hit.Item == INDEX_NONE && Hit.PenetrationDepth == 0.0f);

	const FHitResult Previous = Hit;
	TestFalse(TEXT("Ray misses with insufficient range"), Scene.Raycast(Start, FVector(-1, 0, 0), 4, 0.001, 100, Hit));
	TestTrue(TEXT("Miss preserves the previous result"), Hit.Location.Equals(Previous.Location)
		&& Hit.TraceEnd.Equals(Previous.TraceEnd) && Hit.Time == Previous.Time && Hit.bBlockingHit == Previous.bBlockingHit);
	TestFalse(TEXT("Undefined inside normal fails"), Scene.Raycast(FVector::ZeroVector, FVector(1, 0, 0), 0, 0.001, 10, Hit));
	TestTrue(TEXT("Failed normal preserves the previous result"), Hit.Location.Equals(Previous.Location)
		&& Hit.FaceIndex == Previous.FaceIndex);

	TestTrue(TEXT("Ray starts inside"), Scene.Raycast(FVector(1, 0, 0), FVector(1, 0, 0), 0, 0.001, 10, Hit));
	TestTrue(TEXT("Inside hit reports initial penetration"), Hit.bBlockingHit && Hit.bStartPenetrating
		&& Hit.Time == 0.0f && Hit.Distance == 0.0f && Hit.PenetrationDepth == 0.0f);
	TestTrue(TEXT("Zero-length trace ends at start"), Hit.TraceStart.Equals(FVector(1, 0, 0))
		&& Hit.TraceEnd.Equals(Hit.TraceStart) && Hit.ImpactPoint.Equals(Hit.Location));
	TestTrue(TEXT("Tolerance hit outside sphere"), Scene.Raycast(FVector(10.0005, 0, 0), FVector(1, 0, 0), 1, 0.001, 10, Hit));
	TestFalse(TEXT("Tolerance hit is not initial penetration"), Hit.bStartPenetrating);

	FSDFieldScene HugeScene;
	Sphere.Dimensions = FVector(1.e36);
	Sphere.Transform.SetLocation(FVector(4.e38, 0, 0));
	TestTrue(TEXT("Add distant sphere"), HugeScene.AddEdit(Sphere));
	const FVector FarSurface(4.e38 - 1.e36, 0, 0);
	double FarDistance = 0.0;
	FVector FarNormal;
	TestTrue(TEXT("Distant surface distance is evaluable"), HugeScene.Evaluate(FarSurface, FarDistance)
		&& FMath::Abs(FarDistance) <= 1.e32);
	TestTrue(TEXT("Distant surface normal is evaluable"), HugeScene.EvaluateNormal(FarSurface, 1.e32, FarNormal));
	const FHitResult BeforeOverflow = Hit;
	TestFalse(TEXT("Reject distance that cannot fit in FHitResult"), HugeScene.Raycast(
		FVector::ZeroVector, FVector(1, 0, 0), 5.e38, 1.e32, 10, Hit));
	TestTrue(TEXT("Unrepresentable hit preserves output"), Hit.Location.Equals(BeforeOverflow.Location)
		&& Hit.Distance == BeforeOverflow.Distance);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldCapsuleTest, "SDFieldPhysics.Scene.Capsule",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldCapsuleTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	FSDFieldEdit Capsule;
	Capsule.Shape = ESDFieldShape::Capsule;
	Capsule.Operation = ESDFieldOperation::Union;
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
	TestTrue(TEXT("Capsule cap hit"), FMath::IsNearlyEqual(Hit.Location.Z, 5.0, 0.01));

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
	Sphere.Operation = ESDFieldOperation::Union;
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
	Sphere.Operation = ESDFieldOperation::Union;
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
	Nearby.Operation = ESDFieldOperation::Union;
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
	const TArray<FSDFieldSpatialNode>& Nodes = Scene.GetSpatialNodes();
	for (int32 Index = 0; Index < Nodes.Num(); ++Index)
	{
		const FSDFieldSpatialNode& Node = Nodes[Index];
		const bool bValidEscape = Node.Escape > Index && Node.Escape <= Nodes.Num();
		const bool bValidChildren = Node.EditIndex != INDEX_NONE ? Node.Escape == Index + 1
			: Nodes.IsValidIndex(Node.Left) && Nodes.IsValidIndex(Node.Right) && Node.Left == Index + 1
				&& Node.Right == Nodes[Node.Left].Escape && Node.Escape == Nodes[Node.Right].Escape;
		if (!bValidEscape || !bValidChildren)
		{
			AddError(TEXT("Flattened BVH traversal links are invalid."));
			break;
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDirtyBoundsTest, "SDFieldPhysics.Scene.DirtyBounds",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDirtyBoundsTest::RunTest(const FString& Parameters)
{
	TArray<FSDFieldEdit> OldEdits;
	FSDFieldEdit Sphere;
	Sphere.Operation = ESDFieldOperation::Union;
	Sphere.Dimensions = FVector(100);
	OldEdits.Add(Sphere);
	FSDFieldEdit Cut;
	Cut.Shape = ESDFieldShape::Box;
	Cut.Operation = ESDFieldOperation::Difference;
	Cut.Dimensions = FVector(20, 15, 30);
	Cut.Transform = FTransform(FRotator(20, 35, 10), FVector(30, 0, 0), FVector(0.5, 2, 1));
	OldEdits.Add(Cut);
	FSDFieldEdit Intersection;
	Intersection.Shape = ESDFieldShape::Capsule;
	Intersection.Operation = ESDFieldOperation::Intersection;
	Intersection.Dimensions = FVector(80, 0, 120);
	OldEdits.Add(Intersection);
	TArray<FSDFieldEdit> NewEdits = OldEdits;
	NewEdits[1].Transform.SetLocation(FVector(40, 20, -10));
	FSDFieldScene OldScene;
	FSDFieldScene NewScene;
	TestTrue(TEXT("Create old scene"), OldScene.SetEdits(OldEdits));
	TestTrue(TEXT("Create changed scene"), NewScene.SetEdits(NewEdits));
	constexpr double Band = 20.0;
	TArray<FBox> Dirty;
	TestTrue(TEXT("Same-operation change has bounded influence"), SDFieldChanges::FindDirtyBounds(OldEdits, NewEdits, Band, Dirty));
	FRandomStream Random(318);
	int32 CheckedPoints = 0;
	for (int32 Index = 0; Index < 2000; ++Index)
	{
		const FVector Point(Random.FRandRange(-400, 400), Random.FRandRange(-400, 400), Random.FRandRange(-400, 400));
		if (Dirty.ContainsByPredicate([&Point](const FBox& Box) { return Box.IsInsideOrOn(Point); }))
		{
			continue;
		}
		double OldDistance = 0.0, NewDistance = 0.0;
		if (!OldScene.Evaluate(Point, OldDistance) || !NewScene.Evaluate(Point, NewDistance)
			|| !FMath::IsNearlyEqual(FMath::Clamp(OldDistance, -Band, Band), FMath::Clamp(NewDistance, -Band, Band), 1.e-7))
		{
			AddError(TEXT("An unmarked point changed its saturated distance."));
			break;
		}
		++CheckedPoints;
	}
	TestTrue(TEXT("Test sampled unmarked points"), CheckedPoints > 100);
	NewEdits[1].Operation = ESDFieldOperation::Intersection;
	TestFalse(TEXT("Changing the operation requires global invalidation"),
		SDFieldChanges::FindDirtyBounds(OldEdits, NewEdits, Band, Dirty));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldSpatialRayTest, "SDFieldPhysics.Scene.SpatialRay",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldSpatialRayTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(10);
	TestTrue(TEXT("Add ray sphere"), Scene.AddEdit(Sphere));
	FSDFieldEdit Box;
	Box.Shape = ESDFieldShape::Box;
	Box.Dimensions = FVector(2, 3, 4);
	Box.Transform = FTransform(FRotator(0, 45, 0), FVector(60, 0, 0));
	TestTrue(TEXT("Add ray box"), Scene.AddEdit(Box));
	FSDFieldEdit Capsule;
	Capsule.Shape = ESDFieldShape::Capsule;
	Capsule.Dimensions = FVector(2, 0, 5);
	Capsule.Transform = FTransform(FRotator(90, 0, 0), FVector(30, 0, 0), FVector(1.5, 1, 1));
	TestTrue(TEXT("Add ray capsule"), Scene.AddEdit(Capsule));
	TArray<int32> Nodes;
	TArray<int32> Hits;
	TestTrue(TEXT("Trace BVH"), Scene.TraceSpatialRay(FVector(-20, 0, 0), FVector(2, 0, 0), 60, Nodes, Hits));
	TestTrue(TEXT("Sphere and transformed capsule hit in edit order"), Hits.Num() == 2 && Hits[0] == 0 && Hits[1] == 2);
	TestTrue(TEXT("Visited BVH nodes reported"), Nodes.Num() >= 3);
	TestTrue(TEXT("Trace bounding-box false positive"), Scene.TraceSpatialRay(FVector(-20, 9, 9), FVector(1, 0, 0), 40, Nodes, Hits));
	TestTrue(TEXT("Bounding box visited"), !Nodes.IsEmpty());
	TestTrue(TEXT("Exact sphere test rejects corner miss"), Hits.IsEmpty());
	TestTrue(TEXT("Trace from inside sphere"), Scene.TraceSpatialRay(FVector::ZeroVector, FVector(1, 0, 0), 0, Nodes, Hits));
	TestTrue(TEXT("Inside origin hits sphere"), Hits.Num() == 1 && Hits[0] == 0);
	TestFalse(TEXT("Reject zero direction"), Scene.TraceSpatialRay(FVector::ZeroVector, FVector::ZeroVector, 10, Nodes, Hits));
	USDFieldDebugComponent* Preview = NewObject<USDFieldDebugComponent>();
	Preview->UpdateSpatialDebug(Scene, false, true, FVector(-20, 0, 0), FVector(1, 0, 0), 60);
	TestTrue(TEXT("Ray debug displays a ray"), Preview->HasDebugRay());
	TestTrue(TEXT("Ray debug highlights exact shape hits"), Preview->GetDebugBoxes().ContainsByPredicate(
		[](const FSDFieldDebugBox& Item) { return Item.Color == FColor::Yellow; }));
	Preview->UpdateSpatialDebug(Scene, false, false, FVector::ZeroVector, FVector(1, 0, 0), 0);
	TestTrue(TEXT("Ray debug can be cleared"), !Preview->HasDebugRay() && Preview->GetDebugBoxes().IsEmpty());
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
	TestTrue(TEXT("Schedule initial updates"), Clipmap.TakeUpdates(Scene, 2, Clears, Builds));
	TestEqual(TEXT("Initially invalidate every slot"), Clears.Num(), 128);
	TestEqual(TEXT("Build budget is enforced"), Builds.Num(), 2);
	TestTrue(TEXT("Work remains after budget"), Clipmap.GetPendingBuildCount() > 0);
	TestTrue(TEXT("Drain initial updates"), Clipmap.TakeUpdates(Scene, 128, Clears, Builds));
	TestEqual(TEXT("Already invalidated slots are not cleared again"), Clears.Num(), 0);
	TestEqual(TEXT("Initial candidate work drained"), Clipmap.GetPendingBuildCount(), 0);

	TestTrue(TEXT("Move one fine brick"), Clipmap.MoveCenter(FVector(4, 0, 0)));
	TestTrue(TEXT("Schedule scrolled updates"), Clipmap.TakeUpdates(Scene, 128, Clears, Builds));
	TestEqual(TEXT("Only one fine-level slab is invalidated"), Clears.Num(), 16);
	TestEqual(TEXT("Empty incoming slab needs no build"), Builds.Num(), 0);
	TestTrue(TEXT("Sub-brick movement"), Clipmap.MoveCenter(FVector(4.5, 0, 0)));
	TestTrue(TEXT("Schedule sub-brick movement"), Clipmap.TakeUpdates(Scene, 128, Clears, Builds));
	TestEqual(TEXT("Sub-brick movement reuses slots"), Clears.Num(), 0);

	TArray<FSDFieldEdit> OldEdits = Scene.GetEdits();
	Sphere.Transform.SetLocation(FVector(1, 0, 0));
	TestTrue(TEXT("Move clipmap edit"), Scene.UpdateEdit(0, Sphere));
	Clipmap.MarkSceneChanges(OldEdits, Scene.GetEdits());
	TestTrue(TEXT("Schedule local edit updates"), Clipmap.TakeUpdates(Scene, 128, Clears, Builds));
	TestTrue(TEXT("Local edit invalidates some but not all slots"), Clears.Num() > 0 && Clears.Num() < 128);
	TestTrue(TEXT("Changed surface rebuilt"), Builds.Num() > 0);
	OldEdits = Scene.GetEdits();
	Sphere.Operation = ESDFieldOperation::Intersection;
	TestTrue(TEXT("Change clipmap operation"), Scene.UpdateEdit(0, Sphere));
	Clipmap.MarkSceneChanges(OldEdits, Scene.GetEdits());
	TestTrue(TEXT("Schedule operation updates"), Clipmap.TakeUpdates(Scene, 128, Clears, Builds));
	TestEqual(TEXT("Changing operation invalidates the entire clipmap"), Clears.Num(), 128);
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldCollisionMeshTest, "SDFieldPhysics.Scene.CollisionMesh",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldCollisionMeshTest::RunTest(const FString& Parameters)
{
	FSDFieldScene Scene;
	FSDFieldEdit Sphere;
	Sphere.Operation = ESDFieldOperation::Union;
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
	Ground.Operation = ESDFieldOperation::Union;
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
