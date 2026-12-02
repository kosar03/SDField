#if WITH_DEV_AUTOMATION_TESTS

#include "SDFieldDebugActor.h"

#include "Camera/CameraActor.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "UnrealClient.h"

namespace SDFieldGpuTests
{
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
			else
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

#endif
