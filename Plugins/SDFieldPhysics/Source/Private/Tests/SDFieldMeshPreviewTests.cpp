#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR

#include "Editor/SDFieldMeshPreview.h"

#include "Components/StaticMeshComponent.h"
#include "EditorViewportClient.h"
#include "Engine/StaticMesh.h"
#include "Misc/AutomationTest.h"
#include "ProceduralMeshComponent.h"
#include "SDFieldCollisionField.h"
#include "SDFieldMeshAsset.h"
#include "SEditorViewport.h"
#include "StaticMeshResources.h"
#include "UObject/UObjectIterator.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FSDFieldPreviewSurfaceTest, "SDFieldPhysics.Preview.BakedZeroSurface",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldPreviewSurfaceTest::RunTest(const FString& Parameters)
{
	const FVector Center(37, -23, 91);
	constexpr double Radius = 4.3;
	TArray<float> Values;
	for (int32 Z = 0; Z < 13; ++Z)
	{
		for (int32 Y = 0; Y < 13; ++Y)
		{
			for (int32 X = 0; X < 13; ++X)
			{
				Values.Add(float(FVector(X * 2 - 12, Y * 2 - 12, Z * 2 - 12).Length() - Radius));
			}
		}
	}
	FString Error;
	const auto Grid = FSDFieldGrid::Create(Center - FVector(12), 2.0, FIntVector(13), MoveTemp(Values), Error);
	if (!TestTrue(TEXT("Offset analytic grid is valid"), Grid.IsValid()))
	{
		AddError(Error);
		return false;
	}
	FSDFieldPreviewMesh Mesh;
	if (!TestTrue(TEXT("Baked zero surface is extracted"), SDFieldPreview::BuildMesh(*Grid, Mesh, Error)))
	{
		AddError(Error);
		return false;
	}
	TestTrue(TEXT("Preview contains triangles"), Mesh.Triangles.Num() >= 3);
	TestTrue(TEXT("Preview preserves the mesh-local origin"), Mesh.Bounds.GetCenter().Equals(Center, 1.e-4));
	TestTrue(TEXT("Preview bounds follow the zero surface, not the padded grid"),
		Mesh.Bounds.GetExtent().Equals(FVector(Radius), 1.e-4));
	for (const FVector& Position : Mesh.Vertices)
	{
		float Distance;
		if (!Grid->Sample(Position, Distance) || FMath::Abs(Distance) > 1.e-4f)
		{
			AddError(TEXT("Preview vertex is not on the baked grid's zero isosurface."));
			return false;
		}
	}
	for (int32 Index = 0; Index < Mesh.Triangles.Num(); Index += 3)
	{
		const FVector A = Mesh.Vertices[Mesh.Triangles[Index]];
		const FVector B = Mesh.Vertices[Mesh.Triangles[Index + 1]];
		const FVector C = Mesh.Vertices[Mesh.Triangles[Index + 2]];
		if (FVector::DotProduct(FVector::CrossProduct(C - A, B - A), (A + B + C) / 3.0 - Center) <= 0.0)
		{
			AddError(TEXT("Preview triangle does not face outward using UE front-face winding."));
			return false;
		}
		for (const int32 Vertex : {Mesh.Triangles[Index], Mesh.Triangles[Index + 1], Mesh.Triangles[Index + 2]})
		{
			if (FVector::DotProduct(Mesh.Normals[Vertex], Mesh.Vertices[Vertex] - Center) <= 0.0)
			{
				AddError(TEXT("Preview lighting normal does not point out of the solid."));
				return false;
			}
		}
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FSDFieldPreviewViewportTest, "SDFieldPhysics.Preview.IsolatedViewport",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldPreviewViewportTest::RunTest(const FString& Parameters)
{
	USDFieldMeshAsset* Asset = NewObject<USDFieldMeshAsset>();
	Asset->SourceMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	Asset->VoxelSize = 25.f;
	Asset->Padding = 100.f;
	if (!TestTrue(TEXT("Real static mesh bakes for preview"), Asset->BakeMesh()))
	{
		return false;
	}
	const auto Grid = Asset->GetGrid();
	Asset->VoxelSize = 12.5f;
	FSDFieldPreviewMesh Mesh;
	FString Error;
	if (!TestTrue(TEXT("Preview uses the existing bake without rebaking changed settings"),
		SDFieldPreview::BuildMesh(*Grid, Mesh, Error)))
	{
		AddError(Error);
		return false;
	}
	TestTrue(TEXT("Cube preview has the baked mesh bounds"),
		Mesh.Bounds.Min.Equals(FVector(-50), 1.e-4) && Mesh.Bounds.Max.Equals(FVector(50), 1.e-4));

	const FStaticMeshRenderData* RenderData = Asset->SourceMesh->GetRenderData();
	if (!TestNotNull(TEXT("Source cube render data is available"), RenderData) ||
		!TestTrue(TEXT("Source cube has a rendered LOD"), RenderData->LODResources.Num() > 0))
	{
		return false;
	}
	const FStaticMeshLODResources& SourceLOD = RenderData->LODResources[0];
	const FIndexArrayView SourceIndices = SourceLOD.IndexBuffer.GetArrayView();
	double SourceOrientation = 0.0;
	for (int32 Index = 0; Index < SourceIndices.Num(); Index += 3)
	{
		const FVector A(SourceLOD.VertexBuffers.PositionVertexBuffer.VertexPosition(SourceIndices[Index]));
		const FVector B(SourceLOD.VertexBuffers.PositionVertexBuffer.VertexPosition(SourceIndices[Index + 1]));
		const FVector C(SourceLOD.VertexBuffers.PositionVertexBuffer.VertexPosition(SourceIndices[Index + 2]));
		const FVector4f Normal = SourceLOD.VertexBuffers.StaticMeshVertexBuffer.VertexTangentZ(SourceIndices[Index]);
		SourceOrientation += FVector::DotProduct(FVector::CrossProduct(B - A, C - A), FVector(Normal.X, Normal.Y, Normal.Z));
	}
	TestTrue(TEXT("Engine cube uses UE front-face winding opposite to the outward normal cross product"), SourceOrientation < 0.0);

	TSharedPtr<SEditorViewport> Viewport = SDFieldPreview::MakeViewport(Asset, Mesh);
	const UWorld* World = Viewport->GetViewportClient()->GetWorld();
	bool bFoundSurface = false, bFoundSource = false;
	for (TObjectIterator<UProceduralMeshComponent> It; It; ++It)
	{
		if (It->GetWorld() == World)
		{
			bFoundSurface = true;
			TestTrue(TEXT("Baked preview is visible by default"), It->IsVisible());
			TestEqual(TEXT("Baked preview cannot create physical collision"),
				It->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
			const FProcMeshSection* Section = It->GetProcMeshSection(0);
			TestTrue(TEXT("Rendered section uses the extracted SDF triangles"),
				Section && Section->ProcIndexBuffer.Num() == Mesh.Triangles.Num() && !Section->bEnableCollision);
			if (Section)
			{
				bool bMatchesSourceWinding = true;
				for (int32 Index = 0; Index < Section->ProcIndexBuffer.Num(); Index += 3)
				{
					const FProcMeshVertex& A = Section->ProcVertexBuffer[Section->ProcIndexBuffer[Index]];
					const FProcMeshVertex& B = Section->ProcVertexBuffer[Section->ProcIndexBuffer[Index + 1]];
					const FProcMeshVertex& C = Section->ProcVertexBuffer[Section->ProcIndexBuffer[Index + 2]];
					const FVector Cross = FVector::CrossProduct(B.Position - A.Position, C.Position - A.Position);
					if (FVector::DotProduct(Cross, A.Normal + B.Normal + C.Normal) * SourceOrientation <= 0.0)
					{
						bMatchesSourceWinding = false;
						break;
					}
				}
				TestTrue(TEXT("Procedural preview front-face winding matches the rendered source cube"), bMatchesSourceWinding);
			}
			TestTrue(TEXT("Preview component is transient and has no level actor"), It->HasAnyFlags(RF_Transient) && !It->GetOwner());
		}
	}
	for (TObjectIterator<UStaticMeshComponent> It; It; ++It)
	{
		if (It->GetWorld() == World && It->GetStaticMesh() == Asset->SourceMesh)
		{
			bFoundSource = true;
			TestFalse(TEXT("Original mesh is hidden until comparison is requested"), It->IsVisible());
			TestEqual(TEXT("Source comparison cannot create physical collision"),
				It->GetCollisionEnabled(), ECollisionEnabled::NoCollision);
		}
	}
	TestTrue(TEXT("Viewport contains baked geometry and a separate source comparison"), bFoundSurface && bFoundSource);
	TestTrue(TEXT("Preview leaves shared baked data unchanged"), Asset->GetGrid() == Grid);
	TestEqual(TEXT("Preview does not silently bake the edited resolution"), Grid->GetSpacing(), 25.0);
	Viewport.Reset();
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(
	FSDFieldPreviewCubeCornersTest, "SDFieldPhysics.Preview.GridAlignedCubeCorners",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldPreviewCubeCornersTest::RunTest(const FString& Parameters)
{
	USDFieldMeshAsset* Asset = NewObject<USDFieldMeshAsset>();
	Asset->SourceMesh = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	Asset->VoxelSize = 25.f;
	Asset->Padding = 1000.f;
	if (!TestTrue(TEXT("Grid-aligned cube bakes"), Asset->BakeMesh()))
	{
		return false;
	}
	FSDFieldPreviewMesh Mesh;
	FString Error;
	if (!TestTrue(TEXT("Cube zero surface extracts"), SDFieldPreview::BuildMesh(*Asset->GetGrid(), Mesh, Error)))
	{
		AddError(Error);
		return false;
	}
	double Volume = 0.0;
	float MaxSurfaceError = 0.f;
	for (int32 Index = 0; Index < Mesh.Triangles.Num(); Index += 3)
	{
		const FVector A = Mesh.Vertices[Mesh.Triangles[Index]];
		const FVector B = Mesh.Vertices[Mesh.Triangles[Index + 1]];
		const FVector C = Mesh.Vertices[Mesh.Triangles[Index + 2]];
		Volume += FVector::DotProduct(A, FVector::CrossProduct(C, B)) / 6.0;
		float Distance;
		if (!Asset->GetGrid()->Sample((A + B + C) / 3.0, Distance))
		{
			AddError(TEXT("Cube triangle lies outside the baked grid."));
			return false;
		}
		MaxSurfaceError = FMath::Max(MaxSurfaceError, FMath::Abs(Distance));
	}
	TestTrue(FString::Printf(TEXT("Cube triangles stay on the zero surface, not cut inward (error %.6f cm)"), MaxSurfaceError),
		MaxSurfaceError <= 1.e-4f);
	// MC nudges edge endpoints slightly to avoid nonmanifold vertices.
	TestTrue(FString::Printf(TEXT("Preview preserves the full cube volume and outward winding (volume %.3f cm^3)"), Volume),
		FMath::IsNearlyEqual(Volume, 1000000.0, 10.0));
	AddInfo(FString::Printf(TEXT("Cube preview: size %s; max surface error %.9f cm; volume %.6f cm^3"),
		*Mesh.Bounds.GetSize().ToString(), MaxSurfaceError, Volume));
	return true;
}

#endif
