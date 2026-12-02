#if WITH_DEV_AUTOMATION_TESTS

#include "SDFieldCollisionComponent.h"
#include "SDFieldDebugActor.h"

#include "Camera/CameraActor.h"
#include "Components/BoxComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/SphereComponent.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Misc/AutomationTest.h"
#include "ProceduralMeshComponent.h"

namespace SDFieldPhysicsTests
{
	struct FCollisionTestState
	{
		FAutomationTestBase* Test = nullptr;
		TWeakObjectPtr<APlayerController> Controller;
		TWeakObjectPtr<AActor> OldViewTarget;
		TWeakObjectPtr<ACameraActor> Camera;
		TWeakObjectPtr<ASDFieldDebugActor> Field;
		TWeakObjectPtr<USDFieldCollisionComponent> Collision;
		FVector Center = FVector::ZeroVector;
		double Deadline = 0.0;
		double StartTime = 0.0;
		double MinHitZ = TNumericLimits<double>::Max();
		double MaxHitZ = TNumericLimits<double>::Lowest();
		int32 Phase = 0;
		int32 Frames = 0;

		void Cleanup()
		{
			if (Controller.IsValid() && OldViewTarget.IsValid())
			{
				Controller->SetViewTarget(OldViewTarget.Get());
			}
			if (Field.IsValid())
			{
				Field->Destroy();
			}
			if (Camera.IsValid())
			{
				Camera->Destroy();
			}
		}
	};

	class FCollisionTestCommand : public IAutomationLatentCommand
	{
	public:
		explicit FCollisionTestCommand(TSharedRef<FCollisionTestState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid() || !State->Collision.IsValid())
			{
				State->Test->AddError(TEXT("Collision test actor became unavailable."));
				State->Cleanup();
				return true;
			}
			++State->Frames;
			FHitResult Hit;
			UWorld* World = State->Field->GetWorld();
			const bool bHit = World->LineTraceSingleByChannel(Hit, State->Center + FVector(0, 0, 400),
				State->Center - FVector(0, 0, 400), ECC_Visibility);
			const double ExpectedZ = State->Center.Z + (State->Phase == 0 ? 100.0 : -100.0);
			const bool bExpected = State->Phase < 2
				? bHit && Hit.GetActor() == State->Field.Get() && FMath::Abs(Hit.ImpactPoint.Z - ExpectedZ) < 3.0
				: !bHit || Hit.GetActor() != State->Field.Get();
			if (State->Frames > 10 && State->Collision->GetPendingChunkCount() == 0 && bExpected)
			{
				if (State->Phase == 0)
				{
					State->Field->Edits[0].Transform.SetLocation(FVector(0, 0, -200));
					State->Field->RebuildPreview();
				}
				else if (State->Phase == 1)
				{
					State->Field->Edits.Reset();
					State->Field->RebuildPreview();
				}
				else
				{
					State->Cleanup();
					return true;
				}
				++State->Phase;
				State->Frames = 0;
				State->Deadline = FPlatformTime::Seconds() + 20.0;
				return false;
			}
			if (FPlatformTime::Seconds() > State->Deadline)
			{
				State->Test->AddError(FString::Printf(TEXT("Collision phase %d timed out: hit=%d, Z=%g, %s."),
					State->Phase, bHit ? 1 : 0, bHit ? Hit.ImpactPoint.Z : 0.0,
					*State->Collision->GetStatusDescription()));
				State->Cleanup();
				return true;
			}
			return false;
		}

	private:
		TSharedRef<FCollisionTestState> State;
	};

	class FDynamicTestCommand : public IAutomationLatentCommand
	{
	public:
		explicit FDynamicTestCommand(TSharedRef<FCollisionTestState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid() || !State->Collision.IsValid())
			{
				State->Test->AddError(TEXT("Dynamic SDF test actor became unavailable."));
				State->Cleanup();
				return true;
			}
			UPrimitiveComponent* Sphere = State->Field->GetDynamicBody(1);
			UPrimitiveComponent* Box = State->Field->GetDynamicBody(2);
			UPrimitiveComponent* Capsule = State->Field->GetDynamicBody(3);
			UPrimitiveComponent* Ellipsoid = State->Field->GetDynamicBody(4);
			UPrimitiveComponent* ScaledCapsule = State->Field->GetDynamicBody(5);
			if (!Cast<USphereComponent>(Sphere) || !Cast<UBoxComponent>(Box) || !Cast<UCapsuleComponent>(Capsule)
				|| !Cast<UProceduralMeshComponent>(Ellipsoid) || !Cast<UProceduralMeshComponent>(ScaledCapsule))
			{
				State->Test->AddError(TEXT("Dynamic SDF primitive bodies were not created with the expected shapes."));
				State->Cleanup();
				return true;
			}
			if (State->Phase == 0 && Sphere->IsSimulatingPhysics() && Box->IsSimulatingPhysics() && Capsule->IsSimulatingPhysics()
				&& Ellipsoid->IsSimulatingPhysics() && ScaledCapsule->IsSimulatingPhysics())
			{
				FCollisionQueryParams QueryParams;
				QueryParams.AddIgnoredActor(Sphere->GetOwner());
				QueryParams.AddIgnoredActor(Box->GetOwner());
				QueryParams.AddIgnoredActor(Capsule->GetOwner());
				QueryParams.AddIgnoredActor(Ellipsoid->GetOwner());
				QueryParams.AddIgnoredActor(ScaledCapsule->GetOwner());
				FHitResult Hit;
				const bool bHitGround = State->Field->GetWorld()->LineTraceSingleByChannel(Hit,
					State->Center + FVector(0, 0, 300), State->Center - FVector(0, 0, 100),
					ECC_Visibility, QueryParams);
				if (!bHitGround || Hit.GetActor() != State->Field.Get() || FMath::Abs(Hit.ImpactPoint.Z - State->Center.Z) > 2.0)
				{
					State->Test->AddError(FString::Printf(TEXT("Ground trace failed before body simulation: hit=%d, Z=%g."),
						bHitGround ? 1 : 0, bHitGround ? Hit.ImpactPoint.Z - State->Center.Z : 0.0));
				}
				State->Phase = 1;
				State->Deadline = FPlatformTime::Seconds() + 15.0;
			}
			if (State->Phase == 1)
			{
				const double SphereZ = Sphere->GetComponentLocation().Z - State->Center.Z;
				const double BoxZ = Box->GetComponentLocation().Z - State->Center.Z;
				const double CapsuleZ = Capsule->GetComponentLocation().Z - State->Center.Z;
				const double EllipsoidZ = Ellipsoid->GetComponentLocation().Z - State->Center.Z;
				const double ScaledCapsuleZ = ScaledCapsule->GetComponentLocation().Z - State->Center.Z;
				const bool bSettled = FMath::Abs(SphereZ - 25.0) < 6.0 && FMath::Abs(BoxZ - 20.0) < 6.0
					&& CapsuleZ > 10.0 && CapsuleZ < 41.0 && FMath::Abs(EllipsoidZ - 25.0) < 6.0
					&& ScaledCapsuleZ > 10.0 && ScaledCapsuleZ < 52.0
					&& Sphere->GetPhysicsLinearVelocity().Size() < 15.0
					&& Box->GetPhysicsLinearVelocity().Size() < 15.0
					&& Capsule->GetPhysicsLinearVelocity().Size() < 15.0
					&& Ellipsoid->GetPhysicsLinearVelocity().Size() < 15.0
					&& ScaledCapsule->GetPhysicsLinearVelocity().Size() < 15.0;
				if (bSettled)
				{
					const FVector VisualPosition = State->Field->GetActorTransform().TransformPosition(
						State->Field->Edits[1].Transform.GetLocation());
					if (FVector::Dist(VisualPosition, Sphere->GetComponentLocation()) > 1.0)
					{
						State->Test->AddError(TEXT("The simulated body and its SDF edit transform diverged."));
					}
					if (!State->Field->Edits[4].Transform.GetScale3D().Equals(FVector(-2, 1, 1), 0.001))
					{
						State->Test->AddError(TEXT("Non-uniform signed SDF scale changed during simulation."));
					}
					State->Cleanup();
					return true;
				}
			}
			if (FPlatformTime::Seconds() > State->Deadline)
			{
				State->Test->AddError(FString::Printf(TEXT("Dynamic SDF bodies failed to settle: phase=%d, Z=(%g,%g,%g,%g,%g), pending=%d."),
					State->Phase, Sphere->GetComponentLocation().Z - State->Center.Z,
					Box->GetComponentLocation().Z - State->Center.Z,
					Capsule->GetComponentLocation().Z - State->Center.Z,
					Ellipsoid->GetComponentLocation().Z - State->Center.Z,
					ScaledCapsule->GetComponentLocation().Z - State->Center.Z, State->Collision->GetPendingChunkCount()));
				State->Cleanup();
				return true;
			}
			return false;
		}

	private:
		TSharedRef<FCollisionTestState> State;
	};

	class FContinuousUpdateCommand : public IAutomationLatentCommand
	{
	public:
		explicit FContinuousUpdateCommand(TSharedRef<FCollisionTestState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid() || !State->Collision.IsValid())
			{
				State->Test->AddError(TEXT("Continuous collision test actor became unavailable."));
				State->Cleanup();
				return true;
			}
			const double Now = FPlatformTime::Seconds();
			if (State->Phase == 0)
			{
				if (State->Collision->GetChunkCount() > 0 && State->Collision->GetPendingChunkCount() == 0)
				{
					State->Phase = 1;
					State->StartTime = Now;
					State->Deadline = Now + 4.0;
				}
				else if (Now > State->Deadline)
				{
					State->Test->AddError(FString::Printf(TEXT("Continuous collision warmup timed out: %s."),
						*State->Collision->GetStatusDescription()));
					State->Cleanup();
					return true;
				}
				return false;
			}
			const double Offset = 40.0 * FMath::Sin((Now - State->StartTime) * 2.0);
			State->Field->Edits[0].Transform.SetLocation(FVector(0, 0, Offset));
			State->Field->RebuildPreview();
			FHitResult Hit;
			if (State->Field->GetWorld()->LineTraceSingleByChannel(Hit, State->Center + FVector(0, 0, 300),
				State->Center - FVector(0, 0, 300), ECC_Visibility) && Hit.GetActor() == State->Field.Get())
			{
				State->MinHitZ = FMath::Min(State->MinHitZ, Hit.ImpactPoint.Z);
				State->MaxHitZ = FMath::Max(State->MaxHitZ, Hit.ImpactPoint.Z);
			}
			if (Now < State->Deadline)
			{
				return false;
			}
			if (State->MaxHitZ - State->MinHitZ < 10.0)
			{
				State->Test->AddError(TEXT("Collision did not make progress while the SDF edit changed every frame."));
			}
			State->Cleanup();
			return true;
		}

	private:
		TSharedRef<FCollisionTestState> State;
	};
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldCollisionIntegrationTest, "SDFieldPhysics.Physics.StaticCollision",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldCollisionIntegrationTest::RunTest(const FString& Parameters)
{
	UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
	APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
	if (!Controller)
	{
		AddError(TEXT("A game world with a player controller is required for the collision test."));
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
		AddError(TEXT("Could not spawn collision test actors."));
		return false;
	}
	Field->bRenderSDF = false;
	Field->CollisionCellSize = 10.0;
	Field->CollisionRadius = 1500.0;
	Field->MaxConcurrentCollisionBuilds = 4;
	Field->MaxCollisionBuildsPerFrame = 4;
	Field->Edits.Reset();
	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(100);
	Field->Edits.Add(Sphere);
	Field->RebuildPreview();
	USDFieldCollisionComponent* Collision = Field->FindComponentByClass<USDFieldCollisionComponent>();
	if (!Collision)
	{
		Field->Destroy();
		Camera->Destroy();
		AddError(TEXT("SDF collision component was not created."));
		return false;
	}
	TSharedRef<SDFieldPhysicsTests::FCollisionTestState> State = MakeShared<SDFieldPhysicsTests::FCollisionTestState>();
	State->Test = this;
	State->Controller = Controller;
	State->OldViewTarget = Controller->GetViewTarget();
	State->Camera = Camera;
	State->Field = Field;
	State->Collision = Collision;
	State->Center = Center;
	State->Deadline = FPlatformTime::Seconds() + 20.0;
	Controller->SetViewTarget(Camera);
	ADD_LATENT_AUTOMATION_COMMAND(SDFieldPhysicsTests::FCollisionTestCommand(State));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDynamicIntegrationTest, "SDFieldPhysics.Physics.DynamicBodies",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDynamicIntegrationTest::RunTest(const FString& Parameters)
{
	UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
	APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
	if (!Controller)
	{
		AddError(TEXT("A game world with a player controller is required for the dynamic SDF test."));
		return false;
	}
	FActorSpawnParameters SpawnParameters;
	SpawnParameters.ObjectFlags |= RF_Transient;
	const FVector Center(0, 0, 1000000);
	ASDFieldDebugActor* Field = World->SpawnActor<ASDFieldDebugActor>(Center, FRotator::ZeroRotator, SpawnParameters);
	ACameraActor* Camera = World->SpawnActor<ACameraActor>(Center + FVector(-400, 0, 100), FRotator::ZeroRotator, SpawnParameters);
	if (!Field || !Camera)
	{
		if (Field) Field->Destroy();
		if (Camera) Camera->Destroy();
		AddError(TEXT("Could not spawn dynamic SDF test actors."));
		return false;
	}
	Field->bRenderSDF = false;
	Field->CollisionCellSize = 10.0;
	Field->CollisionRadius = 1500.0;
	Field->MaxConcurrentCollisionBuilds = 4;
	Field->MaxCollisionBuildsPerFrame = 4;
	Field->Edits.Reset();
	FSDFieldEdit Ground;
	Ground.Shape = ESDFieldShape::Box;
	Ground.Dimensions = FVector(250, 250, 30);
	Ground.Transform.SetLocation(FVector(0, 0, -30));
	Field->Edits.Add(Ground);
	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(25);
	Sphere.Transform.SetLocation(FVector(-100, -100, 150));
	Sphere.bSimulatePhysics = true;
	Field->Edits.Add(Sphere);
	FSDFieldEdit Box;
	Box.Shape = ESDFieldShape::Box;
	Box.Dimensions = FVector(20);
	Box.Transform.SetLocation(FVector(0, -100, 150));
	Box.bSimulatePhysics = true;
	Field->Edits.Add(Box);
	FSDFieldEdit Capsule;
	Capsule.Shape = ESDFieldShape::Capsule;
	Capsule.Dimensions = FVector(15, 15, 35);
	Capsule.Transform.SetLocation(FVector(100, -100, 150));
	Capsule.bSimulatePhysics = true;
	Field->Edits.Add(Capsule);
	FSDFieldEdit Ellipsoid = Sphere;
	Ellipsoid.Transform.SetLocation(FVector(-100, 100, 150));
	Ellipsoid.Transform.SetScale3D(FVector(-2, 1, 1));
	Field->Edits.Add(Ellipsoid);
	FSDFieldEdit ScaledCapsule = Capsule;
	ScaledCapsule.Transform.SetLocation(FVector(100, 100, 150));
	ScaledCapsule.Transform.SetScale3D(FVector(1.5, 0.8, 1.3));
	Field->Edits.Add(ScaledCapsule);
	Field->RebuildPreview();
	USDFieldCollisionComponent* Collision = Field->FindComponentByClass<USDFieldCollisionComponent>();
	if (!Collision)
	{
		Field->Destroy();
		Camera->Destroy();
		AddError(TEXT("SDF collision component was not created."));
		return false;
	}
	TSharedRef<SDFieldPhysicsTests::FCollisionTestState> State = MakeShared<SDFieldPhysicsTests::FCollisionTestState>();
	State->Test = this;
	State->Controller = Controller;
	State->OldViewTarget = Controller->GetViewTarget();
	State->Camera = Camera;
	State->Field = Field;
	State->Collision = Collision;
	State->Center = Center;
	State->Deadline = FPlatformTime::Seconds() + 25.0;
	Controller->SetViewTarget(Camera);
	ADD_LATENT_AUTOMATION_COMMAND(SDFieldPhysicsTests::FDynamicTestCommand(State));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldContinuousCollisionTest, "SDFieldPhysics.Physics.ContinuousUpdates",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldContinuousCollisionTest::RunTest(const FString& Parameters)
{
	UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
	APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
	if (!Controller)
	{
		AddError(TEXT("A game world with a player controller is required for continuous collision testing."));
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
		AddError(TEXT("Could not spawn continuous collision test actors."));
		return false;
	}
	Field->bRenderSDF = false;
	Field->CollisionCellSize = 10.0;
	Field->CollisionRadius = 1500.0;
	Field->MaxConcurrentCollisionBuilds = 4;
	Field->MaxCollisionBuildsPerFrame = 4;
	Field->Edits.Reset();
	FSDFieldEdit Sphere;
	Sphere.Dimensions = FVector(100);
	Field->Edits.Add(Sphere);
	Field->RebuildPreview();
	USDFieldCollisionComponent* Collision = Field->FindComponentByClass<USDFieldCollisionComponent>();
	if (!Collision)
	{
		Field->Destroy();
		Camera->Destroy();
		AddError(TEXT("SDF collision component was not created."));
		return false;
	}
	TSharedRef<SDFieldPhysicsTests::FCollisionTestState> State = MakeShared<SDFieldPhysicsTests::FCollisionTestState>();
	State->Test = this;
	State->Controller = Controller;
	State->OldViewTarget = Controller->GetViewTarget();
	State->Camera = Camera;
	State->Field = Field;
	State->Collision = Collision;
	State->Center = Center;
	State->Deadline = FPlatformTime::Seconds() + 20.0;
	Controller->SetViewTarget(Camera);
	ADD_LATENT_AUTOMATION_COMMAND(SDFieldPhysicsTests::FContinuousUpdateCommand(State));
	return true;
}

#endif
