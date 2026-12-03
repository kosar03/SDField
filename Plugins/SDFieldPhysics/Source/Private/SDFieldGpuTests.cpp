#if WITH_DEV_AUTOMATION_TESTS

#include "SDFieldDebugActor.h"
#include "SDFieldCollisionComponent.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "DynamicRHI.h"
#include "RenderTimer.h"
#include "UnrealClient.h"

namespace SDFieldGpuTests
{
	DEFINE_LOG_CATEGORY_STATIC(LogSDFieldBenchmark, Log, All);

	struct FViewportTestState
	{
		FAutomationTestBase* Test = nullptr;
		TWeakObjectPtr<APlayerController> Controller;
		TWeakObjectPtr<AActor> OldViewTarget;
		TWeakObjectPtr<ACameraActor> Camera;
		TWeakObjectPtr<ASDFieldDebugActor> Field;
		TWeakObjectPtr<AStaticMeshActor> Occluder;
		TArray<FColor> Baseline;
		TArray<FColor> Visible;
		TArray<FColor> Occluded;
		TArray<FColor> BehindBaseline;
		TArray<FColor> Capture;
		FIntPoint CaptureSize = FIntPoint::ZeroValue;
		FDelegateHandle ScreenshotHandle;
		int32 Frame = 0;
		int32 Phase = 0;
		bool bRequested = false;

		void Cleanup()
		{
			UGameViewportClient::OnScreenshotCaptured().Remove(ScreenshotHandle);
			if (Controller.IsValid() && OldViewTarget.IsValid())
			{
				Controller->SetViewTarget(OldViewTarget.Get());
			}
			if (Field.IsValid())
			{
				Field->Destroy();
			}
			if (Occluder.IsValid())
			{
				Occluder->Destroy();
			}
			if (Camera.IsValid())
			{
				Camera->Destroy();
			}
		}
	};

	class FViewportTestCommand : public IAutomationLatentCommand
	{
	public:
		explicit FViewportTestCommand(TSharedRef<FViewportTestState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid() || !GEngine || !GEngine->GameViewport || !GEngine->GameViewport->Viewport)
			{
				State->Test->AddError(TEXT("GPU test viewport or test actor became unavailable."));
				State->Cleanup();
				return true;
			}
			if (!State->bRequested && ++State->Frame < 120)
			{
				return false;
			}
			if (!State->bRequested)
			{
				State->bRequested = true;
				State->Frame = 0;
				FScreenshotRequest::RequestScreenshot(false);
				return false;
			}
			if (State->Capture.IsEmpty())
			{
				if (++State->Frame < 600)
				{
					return false;
				}
				State->Test->AddError(TEXT("Timed out waiting for the GPU test screenshot."));
				State->Cleanup();
				return true;
			}
			const FIntPoint Size = State->CaptureSize;
			if (State->Phase == 0)
			{
				State->Baseline = MoveTemp(State->Capture);
				State->Field->bRenderSDF = true;
				State->Field->RebuildPreview();
				State->Phase = 1;
				State->Frame = 0;
				State->bRequested = false;
				return false;
			}
			if (State->Capture.Num() != State->Baseline.Num())
			{
				State->Test->AddError(TEXT("GPU test viewport size changed during the test."));
				State->Cleanup();
				return true;
			}
			if (State->Phase == 1)
			{
				int32 ChangedCyanPixels = 0;
				for (int32 Y = Size.Y / 3; Y < Size.Y * 2 / 3; ++Y)
				{
					for (int32 X = Size.X / 3; X < Size.X * 2 / 3; ++X)
					{
						const int32 Index = X + Y * Size.X;
						const FColor Color = State->Capture[Index];
						const FColor Before = State->Baseline[Index];
						const int32 Difference = FMath::Abs(int32(Color.R) - int32(Before.R))
							+ FMath::Abs(int32(Color.G) - int32(Before.G)) + FMath::Abs(int32(Color.B) - int32(Before.B));
						if (Color.G > Color.R + 20 && Color.B > Color.R + 20 && Difference > 30)
						{
							++ChangedCyanPixels;
						}
					}
				}
				if (ChangedCyanPixels < 20)
				{
					State->Test->AddError(FString::Printf(TEXT("GPU SDF surface did not appear; changed cyan pixels: %d."),
						ChangedCyanPixels));
					State->Cleanup();
					return true;
				}
				State->Visible = MoveTemp(State->Capture);
				UWorld* World = State->Field->GetWorld();
				UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
				FActorSpawnParameters SpawnParameters;
				SpawnParameters.ObjectFlags |= RF_Transient;
				AStaticMeshActor* Occluder = World->SpawnActor<AStaticMeshActor>(
					State->Field->GetActorLocation() + FVector(-200, 0, 0), FRotator::ZeroRotator, SpawnParameters);
				if (!Cube || !Occluder)
				{
					State->Test->AddError(TEXT("Could not create the GPU depth-test occluder."));
					if (Occluder) Occluder->Destroy();
					State->Cleanup();
					return true;
				}
				Occluder->GetStaticMeshComponent()->SetMobility(EComponentMobility::Movable);
				Occluder->GetStaticMeshComponent()->SetStaticMesh(Cube);
				Occluder->SetActorScale3D(FVector(0.25, 4, 4));
				State->Occluder = Occluder;
				State->Phase = 2;
			}
			else if (State->Phase == 2)
			{
				State->Occluded = MoveTemp(State->Capture);
				State->Field->bRenderSDF = false;
				State->Field->RebuildPreview();
				State->Phase = 3;
			}
			else if (State->Phase == 3)
			{
				int32 ChangedAfterOcclusion = 0;
				int32 ChangedByOccluder = 0;
				for (int32 Y = Size.Y / 2 - 10; Y < Size.Y / 2 + 10; ++Y)
				{
					for (int32 X = Size.X / 2 - 10; X < Size.X / 2 + 10; ++X)
					{
						const int32 Index = X + Y * Size.X;
						const FColor WithField = State->Occluded[Index];
						const FColor WithoutField = State->Capture[Index];
						const FColor BeforeOccluder = State->Visible[Index];
						const int32 Difference = FMath::Abs(int32(WithField.R) - int32(WithoutField.R))
							+ FMath::Abs(int32(WithField.G) - int32(WithoutField.G))
							+ FMath::Abs(int32(WithField.B) - int32(WithoutField.B));
						const int32 OccluderDifference = FMath::Abs(int32(WithField.R) - int32(BeforeOccluder.R))
							+ FMath::Abs(int32(WithField.G) - int32(BeforeOccluder.G))
							+ FMath::Abs(int32(WithField.B) - int32(BeforeOccluder.B));
						ChangedAfterOcclusion += Difference > 15 ? 1 : 0;
						ChangedByOccluder += OccluderDifference > 30 ? 1 : 0;
					}
				}
				if (ChangedByOccluder < 300 || ChangedAfterOcclusion > 20)
				{
					State->Test->AddError(FString::Printf(TEXT("SDF depth occlusion failed: occluder=%d, visible behind it=%d."),
						ChangedByOccluder, ChangedAfterOcclusion));
				}
				State->Occluder->SetActorLocation(State->Field->GetActorLocation() + FVector(200, 0, 0));
				State->Phase = 4;
			}
			else if (State->Phase == 4)
			{
				State->BehindBaseline = MoveTemp(State->Capture);
				State->Field->bRenderSDF = true;
				State->Field->RebuildPreview();
				State->Phase = 5;
			}
			else if (State->Phase == 5)
			{
				int32 VisibleInFront = 0;
				for (int32 Y = Size.Y / 2 - 10; Y < Size.Y / 2 + 10; ++Y)
				{
					for (int32 X = Size.X / 2 - 10; X < Size.X / 2 + 10; ++X)
					{
						const int32 Index = X + Y * Size.X;
						const FColor Color = State->Capture[Index];
						const FColor Before = State->BehindBaseline[Index];
						const int32 Difference = FMath::Abs(int32(Color.R) - int32(Before.R))
							+ FMath::Abs(int32(Color.G) - int32(Before.G)) + FMath::Abs(int32(Color.B) - int32(Before.B));
						VisibleInFront += Color.G > Color.R + 20 && Color.B > Color.R + 20 && Difference > 30 ? 1 : 0;
					}
				}
				if (VisibleInFront < 300)
				{
					State->Test->AddError(FString::Printf(TEXT("SDF failed to occlude the object behind it: %d pixels."), VisibleInFront));
				}
				State->Field->Edits[0].Transform.SetLocation(FVector(0, 200, 0));
				State->Field->RebuildPreview();
				State->Phase = 6;
			}
			else if (State->Phase == 6)
			{
				int32 StalePixels = 0;
				for (int32 Y = Size.Y / 2 - 10; Y < Size.Y / 2 + 10; ++Y)
				{
					for (int32 X = Size.X / 2 - 10; X < Size.X / 2 + 10; ++X)
					{
						const int32 Index = X + Y * Size.X;
						const FColor Color = State->Capture[Index];
						const FColor Before = State->BehindBaseline[Index];
						const int32 Difference = FMath::Abs(int32(Color.R) - int32(Before.R))
							+ FMath::Abs(int32(Color.G) - int32(Before.G)) + FMath::Abs(int32(Color.B) - int32(Before.B));
						StalePixels += Difference > 15 ? 1 : 0;
					}
				}
				if (StalePixels > 20)
				{
					State->Test->AddError(FString::Printf(TEXT("Stale SDF pixels remained after moving the edit: %d."), StalePixels));
				}
				State->Field->Edits[0].Transform.SetLocation(FVector::ZeroVector);
				State->Field->RebuildPreview();
				State->Camera->SetActorLocation(State->Field->GetActorLocation() + FVector(-1000, 0, 0));
				State->Phase = 7;
			}
			else if (State->Phase == 7)
			{
				int32 VisibleAfterScroll = 0;
				for (int32 Y = Size.Y / 2 - 5; Y < Size.Y / 2 + 5; ++Y)
				{
					for (int32 X = Size.X / 2 - 5; X < Size.X / 2 + 5; ++X)
					{
						const FColor Color = State->Capture[X + Y * Size.X];
						VisibleAfterScroll += Color.G > Color.R + 20 && Color.B > Color.R + 20 ? 1 : 0;
					}
				}
				if (VisibleAfterScroll < 80)
				{
					State->Test->AddError(FString::Printf(TEXT("SDF disappeared after clipmap scrolling: %d pixels."), VisibleAfterScroll));
				}
				State->Camera->GetCameraComponent()->ProjectionMode = ECameraProjectionMode::Orthographic;
				State->Camera->GetCameraComponent()->OrthoWidth = 1000.0f;
				State->Phase = 8;
			}
			else if (State->Phase == 8)
			{
				int32 VisibleOrthographic = 0;
				for (int32 Y = Size.Y / 2 - 5; Y < Size.Y / 2 + 5; ++Y)
				{
					for (int32 X = Size.X / 2 - 5; X < Size.X / 2 + 5; ++X)
					{
						const FColor Color = State->Capture[X + Y * Size.X];
						VisibleOrthographic += Color.G > Color.R + 20 && Color.B > Color.R + 20 ? 1 : 0;
					}
				}
				if (VisibleOrthographic < 80)
				{
					State->Test->AddError(FString::Printf(TEXT("SDF did not render in orthographic projection: %d pixels."), VisibleOrthographic));
				}
				State->Camera->GetCameraComponent()->ProjectionMode = ECameraProjectionMode::Perspective;
				State->Camera->SetActorLocation(State->Field->GetActorLocation() + FVector(-400, 0, 0));
				State->Field->bGenerateCollision = false;
				State->Field->Edits.Reset();
				FSDFieldEdit Ground;
				Ground.Shape = ESDFieldShape::Box;
				Ground.Operation = ESDFieldOperation::Union;
				Ground.Dimensions = FVector(100);
				State->Field->Edits.Add(Ground);
				FSDFieldEdit Clip;
				Clip.Operation = ESDFieldOperation::Intersection;
				Clip.Dimensions = FVector(50);
				Clip.Transform.SetLocation(FVector(0, 300, 0));
				State->Field->Edits.Add(Clip);
				State->Field->RebuildPreview();
				State->Phase = 9;
			}
			else if (State->Phase <= 13)
			{
				int32 ChangedPixels = 0;
				int32 CyanPixels = 0;
				for (int32 Y = Size.Y / 2 - 10; Y < Size.Y / 2 + 10; ++Y)
				{
					for (int32 X = Size.X / 2 - 10; X < Size.X / 2 + 10; ++X)
					{
						const int32 Index = X + Y * Size.X;
						const FColor Color = State->Capture[Index];
						const FColor Before = State->BehindBaseline[Index];
						const int32 Difference = FMath::Abs(int32(Color.R) - int32(Before.R))
							+ FMath::Abs(int32(Color.G) - int32(Before.G)) + FMath::Abs(int32(Color.B) - int32(Before.B));
						ChangedPixels += Difference > 15 ? 1 : 0;
						CyanPixels += Color.G > Color.R + 20 && Color.B > Color.R + 20 ? 1 : 0;
					}
				}
				if ((State->Phase <= 12 && ChangedPixels > 20) || (State->Phase == 13 && CyanPixels < 300))
				{
					State->Test->AddError(FString::Printf(TEXT("GPU CSG mode phase %d produced incorrect pixels: changed=%d cyan=%d."),
						State->Phase, ChangedPixels, CyanPixels));
				}
				if (State->Phase == 9)
				{
					State->Field->Edits[1].Operation = ESDFieldOperation::Difference;
					State->Field->Edits[1].Transform.SetLocation(FVector::ZeroVector);
					State->Field->Edits[1].Dimensions = FVector(200);
				}
				else if (State->Phase == 10)
				{
					State->Field->Edits[1].Operation = ESDFieldOperation::Dig;
				}
				else if (State->Phase == 11)
				{
					FSDFieldEdit Obstacle;
					Obstacle.Dimensions = FVector(40);
					State->Field->Edits.Add(Obstacle);
				}
				else if (State->Phase == 12)
				{
					State->Field->Edits.RemoveAt(2);
					State->Field->Edits[1].Operation = ESDFieldOperation::Intersection;
					State->Field->Edits[1].Dimensions = FVector(50);
				}
				else
				{
					State->Cleanup();
					return true;
				}
				State->Field->RebuildPreview();
				++State->Phase;
			}
			else
			{
				State->Cleanup();
				return true;
			}
			State->Capture.Reset();
			State->Frame = 0;
			State->bRequested = false;
			return false;
		}

	private:
		TSharedRef<FViewportTestState> State;
	};

	struct FBenchmarkState
	{
		FAutomationTestBase* Test = nullptr;
		TWeakObjectPtr<APlayerController> Controller;
		TWeakObjectPtr<AActor> OldViewTarget;
		TWeakObjectPtr<ACameraActor> Camera;
		TWeakObjectPtr<ASDFieldDebugActor> Field;
		TWeakObjectPtr<USDFieldCollisionComponent> Collision;
		TArray<double> StaticFrames;
		TArray<double> MovingFrames;
		TArray<double> GpuFrames;
		TArray<FColor> Capture;
		FIntPoint CaptureSize = FIntPoint::ZeroValue;
		FDelegateHandle ScreenshotHandle;
		double Deadline = 0.0;
		double LastTime = 0.0;
		int32 WarmFrames = 0;
		int32 Phase = 0;
		bool bRequestedCapture = false;
		bool bPersistentDig = false;

		void Cleanup()
		{
			UGameViewportClient::OnScreenshotCaptured().Remove(ScreenshotHandle);
			if (Controller.IsValid() && OldViewTarget.IsValid()) Controller->SetViewTarget(OldViewTarget.Get());
			if (Field.IsValid()) Field->Destroy();
			if (Camera.IsValid()) Camera->Destroy();
		}
	};

	class FBenchmarkCommand : public IAutomationLatentCommand
	{
	public:
		explicit FBenchmarkCommand(TSharedRef<FBenchmarkState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid() || !State->Collision.IsValid())
			{
				State->Test->AddError(TEXT("SDF benchmark actors became unavailable."));
				State->Cleanup();
				return true;
			}
			const double Now = FPlatformTime::Seconds();
			if (State->Phase == 0)
			{
				const UPrimitiveComponent* Obstacle = State->bPersistentDig ? State->Field->GetDynamicBody(45) : nullptr;
				const UPrimitiveComponent* Cutter = State->bPersistentDig ? State->Field->GetDynamicBody(50) : nullptr;
				const bool bBodiesReady = !State->bPersistentDig || (Obstacle && Obstacle->IsSimulatingPhysics()
					&& Cutter && Cutter->IsSimulatingPhysics());
				if (bBodiesReady && State->Collision->GetChunkCount() > 0 && State->Collision->GetPendingChunkCount() == 0)
				{
					++State->WarmFrames;
				}
				if (State->WarmFrames >= 120)
				{
					if (!State->bRequestedCapture)
					{
						State->bRequestedCapture = true;
						FScreenshotRequest::RequestScreenshot(false);
					}
					if (!State->Capture.IsEmpty())
					{
						if (State->CaptureSize != FIntPoint(1920, 1080)
							|| State->Capture.Num() != State->CaptureSize.X * State->CaptureSize.Y)
						{
							State->Test->AddError(TEXT("Benchmark screenshot is not 1920x1080."));
							State->Cleanup();
							return true;
						}
						int32 VisibleEdits = 0;
						for (const FSDFieldEdit& Edit : State->Field->Edits)
						{
							if (Edit.Operation == ESDFieldOperation::Dig)
							{
								continue;
							}
							FVector2D Screen;
							const FVector WorldPosition = State->Field->GetActorTransform().TransformPosition(Edit.Transform.GetLocation());
							if (!State->Controller.IsValid()
								|| !State->Controller->ProjectWorldLocationToScreen(WorldPosition, Screen))
							{
								continue;
							}
							const int32 X = FMath::RoundToInt(Screen.X);
							const int32 Y = FMath::RoundToInt(Screen.Y);
							if (X >= 0 && X < State->CaptureSize.X && Y >= 0 && Y < State->CaptureSize.Y)
							{
								const FColor Color = State->Capture[X + Y * State->CaptureSize.X];
								VisibleEdits += Color.G > Color.R + 20 && Color.B > Color.R + 20 ? 1 : 0;
							}
						}
						if (VisibleEdits != 50)
						{
							State->Test->AddError(FString::Printf(TEXT("Benchmark requires 50 visible edits; only %d projected centers were visible."), VisibleEdits));
							State->Cleanup();
							return true;
						}
						State->Capture.Reset();
						State->Phase = 1;
						State->LastTime = Now;
					}
				}
				if (State->Phase == 0 && Now > State->Deadline)
				{
					State->Test->AddError(FString::Printf(TEXT("SDF benchmark warmup timed out: %s."),
						*State->Collision->GetStatusDescription()));
					State->Cleanup();
					return true;
				}
				return false;
			}
			const double FrameMs = (Now - State->LastTime) * 1000.0;
			State->LastTime = Now;
			if (State->Phase == 1)
			{
				State->StaticFrames.Add(FrameMs);
				if (State->StaticFrames.Num() >= 120)
				{
					State->Phase = 2;
				}
				return false;
			}
			State->MovingFrames.Add(FrameMs);
			const double GpuMs = FPlatformTime::ToMilliseconds(RHIGetGPUFrameCycles());
			if (GpuMs > 0.0)
			{
				State->GpuFrames.Add(GpuMs);
			}
			const int32 Frame = State->MovingFrames.Num();
			FSDFieldEdit& Edit = State->Field->Edits.Last();
			Edit.Transform.SetLocation(State->bPersistentDig
				? FVector(0, -630 + Frame * 4.0, 280)
				: FVector(0, 630 + 20 * FMath::Sin(Frame * 0.03), 280));
			State->Field->RebuildPreview();
			if (Frame < 300)
			{
				return false;
			}
			auto Average = [](const TArray<double>& Values)
			{
				double Sum = 0.0;
				for (double Value : Values) Sum += Value;
				return Values.IsEmpty() ? 0.0 : Sum / Values.Num();
			};
			const double StaticMs = Average(State->StaticFrames);
			const double MovingMs = Average(State->MovingFrames);
			const double AverageGpuMs = Average(State->GpuFrames);
			State->MovingFrames.Sort();
			const double P95 = State->MovingFrames[FMath::FloorToInt((State->MovingFrames.Num() - 1) * 0.95)];
			const double FPS = MovingMs > 0.0 ? 1000.0 / MovingMs : 0.0;
			FSDFieldScene Scene;
			const bool bSceneBuilt = State->Field->BuildScene(Scene);
			UE_LOG(LogSDFieldBenchmark, Display, TEXT("1080p 50 edits, %s, 50m collision: static %.2f ms; moving %.2f ms (%.2f FPS), p95 %.2f ms; GPU %.2f ms; scene edits %d; %s"),
				State->bPersistentDig ? TEXT("dynamic Obstacle and persistent Dig moving/frame") : TEXT("1 changed/frame"),
				StaticMs, MovingMs, FPS, P95, AverageGpuMs, bSceneBuilt ? Scene.GetEdits().Num() : -1,
				*State->Collision->GetStatusDescription());
			if (!bSceneBuilt)
			{
				State->Test->AddError(TEXT("Could not build the benchmark's final SDF scene."));
			}
			if (FPS < 60.0)
			{
				State->Test->AddError(FString::Printf(TEXT("60 FPS target not met: %.2f FPS (%.2f ms average)."), FPS, MovingMs));
			}
			State->Cleanup();
			return true;
		}

	private:
		TSharedRef<FBenchmarkState> State;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldGpuViewportTest, "SDFieldPhysics.GPU.Viewport",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldGpuViewportTest::RunTest(const FString& Parameters)
{
	if (!GEngine || !GEngine->GameViewport || !GEngine->GameViewport->Viewport)
	{
		AddError(TEXT("A rendered game viewport is required for the GPU SDF test."));
		return false;
	}
	UWorld* World = GEngine->GameViewport->GetWorld();
	APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
	if (!Controller)
	{
		AddError(TEXT("A game world with a player controller is required for the GPU SDF test."));
		return false;
	}
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.ObjectFlags |= RF_Transient;
	const FVector Center(0, 0, 1000000);
	ASDFieldDebugActor* Field = World->SpawnActor<ASDFieldDebugActor>(Center, FRotator::ZeroRotator, SpawnParameters);
	ACameraActor* Camera = World->SpawnActor<ACameraActor>(Center + FVector(-400, 0, 0), FRotator::ZeroRotator, SpawnParameters);
	if (!Field || !Camera)
	{
		if (Field) Field->Destroy();
		if (Camera) Camera->Destroy();
		AddError(TEXT("Could not spawn GPU SDF test actors."));
		return false;
	}
	Field->bRenderSDF = false;
	Field->RebuildPreview();
	TSharedRef<SDFieldGpuTests::FViewportTestState> State = MakeShared<SDFieldGpuTests::FViewportTestState>();
	State->Test = this;
	State->Controller = Controller;
	State->OldViewTarget = Controller->GetViewTarget();
	State->Camera = Camera;
	State->Field = Field;
	State->ScreenshotHandle = UGameViewportClient::OnScreenshotCaptured().AddLambda(
		[State](int32 Width, int32 Height, const TArray<FColor>& Pixels)
		{
			State->CaptureSize = FIntPoint(Width, Height);
			State->Capture = Pixels;
		});
	Controller->SetViewTarget(Camera);
	ADD_LATENT_AUTOMATION_COMMAND(SDFieldGpuTests::FViewportTestCommand(State));
	return true;
}

static bool RunSDFieldBenchmark(FAutomationTestBase* Test, bool bPersistentDig)
{
	if (GUsingNullRHI || !GEngine || !GEngine->GameViewport || !GEngine->GameViewport->Viewport
		|| GEngine->GameViewport->Viewport->GetSizeXY() != FIntPoint(1920, 1080))
	{
		const FIntPoint Size = GEngine && GEngine->GameViewport && GEngine->GameViewport->Viewport
			? GEngine->GameViewport->Viewport->GetSizeXY() : FIntPoint::ZeroValue;
		Test->AddError(FString::Printf(TEXT("SDF benchmark requires a GPU-backed 1920x1080 game viewport; got %dx%d (NullRHI=%d)."),
			Size.X, Size.Y, GUsingNullRHI ? 1 : 0));
		return false;
	}
	UWorld* World = GEngine->GameViewport->GetWorld();
	APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
	if (!Controller)
	{
		Test->AddError(TEXT("SDF benchmark requires a player controller."));
		return false;
	}
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.ObjectFlags |= RF_Transient;
	const FVector Center(0, 0, 1000000);
	ASDFieldDebugActor* Field = World->SpawnActor<ASDFieldDebugActor>(Center, FRotator::ZeroRotator, SpawnParameters);
	ACameraActor* Camera = World->SpawnActor<ACameraActor>(Center + FVector(-1200, 0, 0), FRotator::ZeroRotator, SpawnParameters);
	if (!Field || !Camera)
	{
		if (Field) Field->Destroy();
		if (Camera) Camera->Destroy();
		Test->AddError(TEXT("Could not spawn SDF benchmark actors."));
		return false;
	}
	Field->Edits.Reset();
	for (int32 Row = 0; Row < 5; ++Row)
	{
		for (int32 Column = 0; Column < 10; ++Column)
		{
			FSDFieldEdit Edit;
			Edit.Operation = ESDFieldOperation::Union;
			if (bPersistentDig && Row == 4 && Column == 5)
			{
				Edit.Operation = ESDFieldOperation::Obstacle;
				Edit.bSimulatePhysics = true;
			}
			Edit.Dimensions = FVector(60);
			Edit.Transform.SetLocation(FVector(0, (Column - 4.5) * 140, (Row - 2) * 140));
			Field->Edits.Add(Edit);
		}
	}
	if (bPersistentDig)
	{
		FSDFieldEdit Dig;
		Dig.Operation = ESDFieldOperation::Dig;
		Dig.Dimensions = FVector(40);
		Dig.Transform.SetLocation(FVector(0, -630, 280));
		Dig.bPersistentDig = true;
		Dig.bSimulatePhysics = true;
		Field->Edits.Add(Dig);
		Field->DigStampSpacing = 15.0;
		Field->MaxPersistentDigStamps = 256;
	}
	Field->CollisionRadius = 5000.0;
	Field->MaxConcurrentCollisionBuilds = 4;
	Field->MaxCollisionBuildsPerFrame = 4;
	Field->RebuildPreview();
	if (bPersistentDig)
	{
		UPrimitiveComponent* Obstacle = Field->GetDynamicBody(45);
		UPrimitiveComponent* Cutter = Field->GetDynamicBody(50);
		if (!Obstacle || !Cutter)
		{
			Field->Destroy();
			Camera->Destroy();
			Test->AddError(TEXT("Could not create the benchmark's dynamic Obstacle and Dig bodies."));
			return false;
		}
		Obstacle->SetEnableGravity(false);
		Cutter->SetEnableGravity(false);
	}
	USDFieldCollisionComponent* Collision = Field->FindComponentByClass<USDFieldCollisionComponent>();
	if (!Collision)
	{
		Field->Destroy();
		Camera->Destroy();
		Test->AddError(TEXT("SDF benchmark collision component is missing."));
		return false;
	}
	TSharedRef<SDFieldGpuTests::FBenchmarkState> State = MakeShared<SDFieldGpuTests::FBenchmarkState>();
	State->Test = Test;
	State->Controller = Controller;
	State->OldViewTarget = Controller->GetViewTarget();
	State->Field = Field;
	State->Camera = Camera;
	State->Collision = Collision;
	State->Deadline = FPlatformTime::Seconds() + 60.0;
	State->bPersistentDig = bPersistentDig;
	State->ScreenshotHandle = UGameViewportClient::OnScreenshotCaptured().AddLambda(
		[State](int32 Width, int32 Height, const TArray<FColor>& Pixels)
		{
			State->CaptureSize = FIntPoint(Width, Height);
			State->Capture = Pixels;
		});
	Controller->SetViewTarget(Camera);
	ADD_LATENT_AUTOMATION_COMMAND(SDFieldGpuTests::FBenchmarkCommand(State));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldBenchmarkTest, "SDFieldPhysics.Performance.Dynamic50",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::PerfFilter)

bool FSDFieldBenchmarkTest::RunTest(const FString& Parameters)
{
	return RunSDFieldBenchmark(this, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDigBenchmarkTest, "SDFieldPhysics.Performance.DynamicDig",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::PerfFilter)

bool FSDFieldDigBenchmarkTest::RunTest(const FString& Parameters)
{
	return RunSDFieldBenchmark(this, true);
}

#endif
