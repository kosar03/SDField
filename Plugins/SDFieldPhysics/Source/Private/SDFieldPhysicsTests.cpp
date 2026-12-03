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
		TArray<TWeakObjectPtr<AActor>> ExtraActors;
		FVector Center = FVector::ZeroVector;
		double Deadline = 0.0;
		double StartTime = 0.0;
		double MinHitZ = TNumericLimits<double>::Max();
		double MaxHitZ = TNumericLimits<double>::Lowest();
		int32 Phase = 0;
		int32 Frames = 0;
		bool bObstacle = false;
		bool bOrderedCSG = false;

		void Cleanup()
		{
			for (const TWeakObjectPtr<AActor>& Actor : ExtraActors)
			{
				if (Actor.IsValid())
				{
					Actor->Destroy();
				}
			}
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
				FString BodyDetails;
				FHitResult Hit;
				FCollisionQueryParams Params;
				for (UPrimitiveComponent* Body : {Sphere, Box, Capsule, Ellipsoid, ScaledCapsule})
				{
					Params.AddIgnoredActor(Body->GetOwner());
					const FBodyInstance* Instance = Body->GetBodyInstance();
					const FVector PhysicsPosition = Instance && Instance->IsValidBodyInstance()
						? Instance->GetUnrealWorldTransform().GetLocation() - State->Center : FVector::ZeroVector;
					BodyDetails += FString::Printf(TEXT(" [%s pos=%s physics=%s rot=%s vel=%s sim=%d awake=%d]"), *Body->GetName(),
						*(Body->GetComponentLocation() - State->Center).ToString(), *PhysicsPosition.ToString(),
						*Body->GetComponentRotation().ToString(), *Body->GetPhysicsLinearVelocity().ToString(), Body->IsSimulatingPhysics(),
						Body->IsAnyRigidBodyAwake());
				}
				const FVector Start = ScaledCapsule->GetComponentLocation() + FVector(0, 0, 100);
				const bool bGroundHit = State->Field->GetWorld()->LineTraceSingleByChannel(Hit, Start, Start - FVector(0, 0, 250),
					ECC_Visibility, Params);
				State->Test->AddError(FString::Printf(TEXT("Dynamic SDF bodies failed to settle: phase=%d, Z=(%g,%g,%g,%g,%g), pending=%d, ground=%g.%s"),
					State->Phase, Sphere->GetComponentLocation().Z - State->Center.Z,
					Box->GetComponentLocation().Z - State->Center.Z,
					Capsule->GetComponentLocation().Z - State->Center.Z,
					Ellipsoid->GetComponentLocation().Z - State->Center.Z,
					ScaledCapsule->GetComponentLocation().Z - State->Center.Z, State->Collision->GetPendingChunkCount(),
					bGroundHit ? Hit.Location.Z - State->Center.Z : -1000.0, *BodyDetails));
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

	class FDigTestCommand : public IAutomationLatentCommand
	{
	public:
		explicit FDigTestCommand(TSharedRef<FCollisionTestState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid() || !State->Collision.IsValid())
			{
				State->Test->AddError(TEXT("Dig test actor became unavailable."));
				State->Cleanup();
				return true;
			}
			const double Now = FPlatformTime::Seconds();
			if (Now > State->Deadline)
			{
				State->Test->AddError(FString::Printf(TEXT("Dig phase %d timed out: %s."),
					State->Phase, *State->Collision->GetStatusDescription()));
				State->Cleanup();
				return true;
			}
			UWorld* World = State->Field->GetWorld();
			auto HasTerrainAt = [this, World](double X)
			{
				FCollisionQueryParams Params;
				if (UPrimitiveComponent* Body = State->Field->GetDynamicBody(1))
				{
					Params.AddIgnoredActor(Body->GetOwner());
				}
				FHitResult Hit;
				const FVector Offset(X, 0, 0);
				return World->LineTraceSingleByChannel(Hit, State->Center + Offset + FVector(0, 0, 120),
					State->Center + Offset - FVector(0, 0, 120), ECC_Visibility, Params)
					&& Hit.GetActor() == State->Field.Get();
			};
			++State->Frames;
			if (State->Phase < 4)
			{
				if (State->Frames < 10 || State->Collision->GetPendingChunkCount() != 0
					|| State->Collision->GetChunkCount() == 0)
				{
					return false;
				}
				const bool bOld = HasTerrainAt(0);
				const bool bNew = HasTerrainAt(80);
				const bool bExpected = (State->Phase == 0 || State->Phase == 2) ? !bOld && bNew
					: State->Phase == 1 ? bOld && !bNew : !bOld && !bNew && HasTerrainAt(160);
				if (!bExpected)
				{
					if (State->Frames < 120)
					{
						return false;
					}
					State->Test->AddError(FString::Printf(TEXT("Dig phase %d has incorrect collision: old=%d new=%d."),
						State->Phase, bOld ? 1 : 0, bNew ? 1 : 0));
					State->Cleanup();
					return true;
				}
				if (State->Phase == 0 && State->bOrderedCSG)
				{
					auto HasFieldAt = [this, World](const FVector& Offset)
					{
						FHitResult Hit;
						return World->LineTraceSingleByChannel(Hit, State->Center + Offset + FVector(0, 0, 120),
							State->Center + Offset - FVector(0, 0, 120), ECC_Visibility)
							&& Hit.GetActor() == State->Field.Get();
					};
					if (HasFieldAt(FVector(190, 0, 0)) || HasFieldAt(FVector(0, 120, 0))
						|| !HasFieldAt(FVector(100, 120, 0)))
					{
						State->Test->AddError(TEXT("Ordered Intersection/Difference collision was incorrect before Dig moved."));
					}
				}
				if (State->Phase == 3)
				{
					FSDFieldScene Scene;
					double Distance = 0.0;
					if (!State->Field->BuildScene(Scene)
						|| !(State->bObstacle ? Scene.EvaluateObstacle(0, FVector(0, 0, -20), Distance)
							: Scene.EvaluateTerrain(FVector(0, 0, -20), Distance))
						|| Distance <= 0.0)
					{
						State->Test->AddError(TEXT("Persistent Dig history was missing from the SDF scene."));
					}
				}
				if (State->Phase == 0)
				{
					State->Field->Edits[1].Transform.SetLocation(FVector(80, 0, 0));
				}
				else if (State->Phase == 1)
				{
					State->Field->Edits[1].bPersistentDig = true;
					State->Field->Edits[1].Transform.SetLocation(FVector::ZeroVector);
				}
				else if (State->Phase == 2)
				{
					State->Field->Edits[1].Transform.SetLocation(FVector(80, 0, 0));
				}
				else
				{
					State->Field->Edits[1].bPersistentDig = false;
					State->Field->Edits[1].Transform.SetLocation(FVector::ZeroVector);
					State->Field->Edits[1].bSimulatePhysics = true;
				}
				State->Field->RebuildPreview();
				++State->Phase;
				State->Frames = 0;
				State->Deadline = Now + 20.0;
				return false;
			}
			UPrimitiveComponent* Cutter = State->Field->GetDynamicBody(1);
			if (!Cutter)
			{
				State->Test->AddError(TEXT("Dynamic Dig body was not created."));
				State->Cleanup();
				return true;
			}
			if (State->Phase == 4 && Cutter->IsSimulatingPhysics())
			{
				if (State->Collision->GetSelfCollisionFilterCount() == 0)
				{
					State->Test->AddError(TEXT("Dynamic Dig did not install a self-collision filter."));
				}
				State->Phase = 5;
				State->Deadline = Now + 15.0;
			}
			if (State->Phase == 5 && Cutter->GetComponentLocation().Z < State->Center.Z - 100)
			{
				if (!HasTerrainAt(160))
				{
					State->Test->AddError(TEXT("Dynamic Dig removed unrelated terrain."));
				}
				State->Cleanup();
				return true;
			}
			return false;
		}

	private:
		TSharedRef<FCollisionTestState> State;
	};

	class FObstacleResponseTestCommand : public IAutomationLatentCommand
	{
	public:
		explicit FObstacleResponseTestCommand(TSharedRef<FCollisionTestState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid())
			{
				State->Test->AddError(TEXT("Obstacle response test actor became unavailable."));
				State->Cleanup();
				return true;
			}
			if (++State->Frames < 30 || (State->Collision.IsValid()
				&& (State->Collision->GetChunkCount() == 0 || State->Collision->GetPendingChunkCount() != 0)))
			{
				if (FPlatformTime::Seconds() > State->Deadline)
				{
					State->Test->AddError(TEXT("Obstacle response collision did not finish building."));
					State->Cleanup();
					return true;
				}
				return false;
			}
			UWorld* World = State->Field->GetWorld();
			for (int32 Index = 0; Index < 3; ++Index)
			{
				const FVector Point = State->Center + FVector(Index * 120, 20, 0);
				TArray<FHitResult> Hits;
				World->LineTraceMultiByChannel(Hits, Point + FVector(0, 0, 100),
					Point - FVector(0, 0, 100), ECC_Visibility);
				if (Index == 0 && (Hits.Num() != 1 || !Hits[0].bBlockingHit))
				{
					State->Test->AddError(TEXT("Block obstacle did not block the trace."));
				}
				else if (Index == 1 && (Hits.IsEmpty() || Hits.ContainsByPredicate([](const FHitResult& Hit)
					{ return Hit.bBlockingHit || !Hit.GetComponent() || !Hit.GetComponent()->GetGenerateOverlapEvents(); })))
				{
					State->Test->AddError(FString::Printf(TEXT("Overlap obstacle did not produce an overlap response: hits=%d first blocking=%d component=%s overlap events=%d."),
						Hits.Num(), Hits.Num() > 0 && Hits[0].bBlockingHit,
						Hits.Num() > 0 ? *GetNameSafe(Hits[0].GetComponent()) : TEXT("none"),
						Hits.Num() > 0 && Hits[0].GetComponent() && Hits[0].GetComponent()->GetGenerateOverlapEvents()));
				}
				else if (Index == 2 && !Hits.IsEmpty())
				{
					State->Test->AddError(TEXT("Ignore obstacle was reported by the trace."));
				}
				Hits.Reset();
				const FVector Hole = State->Center + FVector(Index * 120, 0, 0);
				World->LineTraceMultiByChannel(Hits, Hole + FVector(0, 0, 100),
					Hole - FVector(0, 0, 100), ECC_Visibility);
				if (!Hits.IsEmpty())
				{
					State->Test->AddError(FString::Printf(TEXT("Dig did not remove collision from obstacle %d."), Index));
				}
			}
			State->Cleanup();
			return true;
		}

	private:
		TSharedRef<FCollisionTestState> State;
	};

	class FObstaclePhysicsTestCommand : public IAutomationLatentCommand
	{
	public:
		explicit FObstaclePhysicsTestCommand(TSharedRef<FCollisionTestState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid())
			{
				State->Test->AddError(TEXT("Obstacle physics test actor became unavailable."));
				State->Cleanup();
				return true;
			}
			UPrimitiveComponent* BlockBody = State->Field->GetDynamicBody(3);
			UPrimitiveComponent* OverlapBody = State->Field->GetDynamicBody(4);
			UPrimitiveComponent* IgnoreBody = State->Field->GetDynamicBody(5);
			if (!BlockBody || !OverlapBody || !IgnoreBody)
			{
				State->Test->AddError(TEXT("Obstacle physics bodies were not created."));
				State->Cleanup();
				return true;
			}
			if (!OverlapGround.IsValid() || !IgnoreGround.IsValid())
			{
				FHitResult Hit;
				UWorld* World = State->Field->GetWorld();
				const FVector OverlapPoint = State->Center + FVector(0, 0, 5);
				if (World->LineTraceSingleByChannel(Hit, OverlapPoint, OverlapPoint - FVector(0, 0, 50), ECC_Visibility))
				{
					OverlapGround = Hit.GetComponent();
				}
				const FVector IgnorePoint = State->Center + FVector(120, 0, 5);
				if (World->LineTraceSingleByChannel(Hit, IgnorePoint, IgnorePoint - FVector(0, 0, 50), ECC_Visibility))
				{
					IgnoreGround = Hit.GetComponent();
				}
			}
			bOverlapSeen |= OverlapGround.IsValid() && OverlapBody->IsOverlappingComponent(OverlapGround.Get());
			bIgnoreSeen |= IgnoreGround.IsValid() && IgnoreBody->IsOverlappingComponent(IgnoreGround.Get());
			const double BlockZ = BlockBody->GetComponentLocation().Z - State->Center.Z;
			const double OverlapZ = OverlapBody->GetComponentLocation().Z - State->Center.Z;
			const double IgnoreZ = IgnoreBody->GetComponentLocation().Z - State->Center.Z;
			if (FMath::Abs(BlockZ - 15.0) < 6.0 && BlockBody->GetPhysicsLinearVelocity().Size() < 15.0
				&& OverlapZ < -100.0 && IgnoreZ < -100.0)
			{
				if (!bOverlapSeen || bIgnoreSeen)
				{
					State->Test->AddError(FString::Printf(TEXT("Unexpected overlap events: overlap=%d ignore=%d."),
						bOverlapSeen ? 1 : 0, bIgnoreSeen ? 1 : 0));
				}
				State->Cleanup();
				return true;
			}
			if (FPlatformTime::Seconds() > State->Deadline)
			{
				FHitResult Hit;
				FCollisionQueryParams Params;
				Params.AddIgnoredComponent(BlockBody);
				const FVector Point = State->Center + FVector(-120, 0, 100);
				const bool bHit = State->Field->GetWorld()->LineTraceSingleByChannel(Hit, Point, Point - FVector(0, 0, 200),
					ECC_Visibility, Params);
				State->Test->AddError(FString::Printf(TEXT("Obstacle bodies did not respond correctly: Z=(%g,%g,%g), block speed=%g sim=%d bounds=%s location=%s, ground hit=%d Z=%g, overlaps=(%d,%d)."),
					BlockZ, OverlapZ, IgnoreZ, BlockBody->GetPhysicsLinearVelocity().Size(), BlockBody->IsSimulatingPhysics(),
					*BlockBody->Bounds.BoxExtent.ToString(), *(BlockBody->GetComponentLocation() - State->Center).ToString(), bHit,
					bHit ? Hit.Location.Z - State->Center.Z : 0.0, bOverlapSeen, bIgnoreSeen));
				State->Cleanup();
				return true;
			}
			return false;
		}

	private:
		TSharedRef<FCollisionTestState> State;
		TWeakObjectPtr<UPrimitiveComponent> OverlapGround;
		TWeakObjectPtr<UPrimitiveComponent> IgnoreGround;
		bool bOverlapSeen = false;
		bool bIgnoreSeen = false;
	};

	class FDynamicObstacleDigTestCommand : public IAutomationLatentCommand
	{
	public:
		explicit FDynamicObstacleDigTestCommand(TSharedRef<FCollisionTestState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid())
			{
				State->Test->AddError(TEXT("Dynamic obstacle Dig test actor became unavailable."));
				State->Cleanup();
				return true;
			}
			ASDFieldDebugActor* Field = State->Field.Get();
			UPrimitiveComponent* Body = Field->GetDynamicBody(0);
			if (!Body)
			{
				State->Test->AddError(TEXT("Dynamic obstacle body was not created."));
				State->Cleanup();
				return true;
			}
			Body->SetEnableGravity(false);
			auto TraceObstacleAt = [Field, Body](double X)
			{
				const FVector Point = Body->GetComponentLocation() + FVector(X, 3, 100);
				int32 Hits = 0;
				for (int32 Complex = 0; Complex < 2; ++Complex)
				{
					FHitResult Hit;
					FCollisionQueryParams Params;
					Params.bTraceComplex = Complex != 0;
					if (Field->GetWorld()->LineTraceSingleByChannel(Hit, Point, Point - FVector(0, 0, 200), ECC_Visibility, Params)
						&& Hit.GetComponent() == Body)
					{
						Hits |= 1 << Complex;
					}
				}
				return Hits;
			};
			auto MoveDig = [Field](const FVector& Offset, double Radius, bool bPersistent)
			{
				Field->Edits[1].Dimensions = FVector(Radius);
				Field->Edits[1].bPersistentDig = bPersistent;
				Field->Edits[1].Transform.SetLocation(Field->Edits[0].Transform.GetLocation() + Offset);
				Field->RebuildPreview();
			};
			if (State->Phase == 0 && Body->IsSimulatingPhysics() && TraceObstacleAt(0) == 0 && TraceObstacleAt(75) == 3)
			{
				StartY = Body->GetComponentLocation().Y;
				Body->SetPhysicsLinearVelocity(FVector(0, 40, 0));
				State->Phase = 1;
			}
			else if (State->Phase == 1 && Body->IsSimulatingPhysics() && Body->GetComponentLocation().Y - StartY > 10.0)
			{
				if (Body->GetPhysicsLinearVelocity().Y < 30.0)
				{
					State->Test->AddError(TEXT("Dynamic obstacle lost its velocity while its collision was rebuilt."));
				}
				Body->SetPhysicsLinearVelocity(FVector::ZeroVector);
				MoveDig(FVector(60, 0, 0), 35, false);
				State->Phase = 2;
			}
			else if (State->Phase == 2 && Body->IsSimulatingPhysics() && TraceObstacleAt(0) == 3
				&& TraceObstacleAt(60) == 0 && TraceObstacleAt(-75) == 3)
			{
				if (!FMath::IsNearlyEqual(Body->GetMass(), Field->Edits[0].MassInKg, 0.1))
				{
					State->Test->AddError(TEXT("Dynamic obstacle lost its mass override after carving."));
				}
				if (Body->GetCollisionResponseToChannel(ECC_Camera) != ECR_Ignore)
				{
					State->Test->AddError(TEXT("Dynamic obstacle lost its collision responses after carving."));
				}
				FHitResult CameraHit;
				FCollisionQueryParams CameraParams;
				const FVector CameraStart = Body->GetComponentLocation() + FVector(-75, 3, 100);
				if (Field->GetWorld()->LineTraceSingleByChannel(CameraHit, CameraStart, CameraStart - FVector(0, 0, 200),
					ECC_Camera, CameraParams) && CameraHit.GetComponent() == Body)
				{
					State->Test->AddError(TEXT("Carved dynamic obstacle blocked an ignored channel."));
				}
				Body->SetPhysicsLinearVelocity(FVector(0, 20, 0));
				MoveDig(FVector::ZeroVector, 1000, false);
				State->Phase = 3;
			}
			else if (State->Phase == 3 && Body->GetCollisionEnabled() == ECollisionEnabled::NoCollision
				&& !Body->IsSimulatingPhysics())
			{
				MoveDig(FVector(500, 0, 0), 35, false);
				State->Phase = 4;
			}
			else if (State->Phase == 4 && Body->IsSimulatingPhysics() && TraceObstacleAt(0) == 3)
			{
				if (Body->GetPhysicsLinearVelocity().Y < 15.0)
				{
					State->Test->AddError(TEXT("Dynamic obstacle lost its velocity after being fully dug and restored."));
				}
				Body->SetPhysicsLinearVelocity(FVector::ZeroVector);
				MoveDig(FVector::ZeroVector, 35, true);
				State->Phase = 5;
			}
			else if (State->Phase == 5 && Body->IsSimulatingPhysics() && TraceObstacleAt(0) == 0 && TraceObstacleAt(75) == 3)
			{
				MoveDig(FVector(60, 0, 0), 35, true);
				State->Phase = 6;
			}
			else if (State->Phase == 6 && Body->IsSimulatingPhysics()
				&& TraceObstacleAt(0) == 0 && TraceObstacleAt(60) == 0 && TraceObstacleAt(-75) == 3)
			{
				State->Cleanup();
				return true;
			}
			if (FPlatformTime::Seconds() > State->Deadline)
			{
				State->Test->AddError(FString::Printf(TEXT("Dynamic obstacle Dig phase %d timed out: sim=%d collision=%d trace masks=(%d,%d,%d,%d), velocity=%s."),
					State->Phase, Body->IsSimulatingPhysics(), static_cast<int32>(Body->GetCollisionEnabled()),
					TraceObstacleAt(0), TraceObstacleAt(60), TraceObstacleAt(-75), TraceObstacleAt(75),
					*Body->GetPhysicsLinearVelocity().ToString()));
				State->Cleanup();
				return true;
			}
			return false;
		}

	private:
		TSharedRef<FCollisionTestState> State;
		double StartY = 0.0;
	};

	class FDynamicObstacleToolTestCommand : public IAutomationLatentCommand
	{
	public:
		explicit FDynamicObstacleToolTestCommand(TSharedRef<FCollisionTestState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid() || !State->Collision.IsValid())
			{
				State->Test->AddError(TEXT("Dynamic obstacle tool test actor became unavailable."));
				State->Cleanup();
				return true;
			}
			ASDFieldDebugActor* Field = State->Field.Get();
			UPrimitiveComponent* Obstacle = Field->GetDynamicBody(0);
			UPrimitiveComponent* Cutter = Field->GetDynamicBody(1);
			UPrimitiveComponent* OtherCutter = Field->Edits.Num() > 2 ? Field->GetDynamicBody(2) : nullptr;
			if (!Obstacle || !Cutter)
			{
				State->Test->AddError(TEXT("Dynamic obstacle or Dig body was not created."));
				State->Cleanup();
				return true;
			}
			Obstacle->SetEnableGravity(false);
			Cutter->SetEnableGravity(false);
			if (OtherCutter)
			{
				OtherCutter->SetEnableGravity(false);
			}
			if (State->Phase == 0 && Obstacle->IsSimulatingPhysics() && Cutter->IsSimulatingPhysics()
				&& (Field->Edits.Num() <= 2 || (OtherCutter && OtherCutter->IsSimulatingPhysics()
					&& State->Collision->AreSelfCollisionFiltersReady(2))))
			{
				if (State->Collision->GetSelfCollisionFilterCount() == 0)
				{
					State->Test->AddError(TEXT("Dynamic Dig and Obstacle lack a collision filter."));
				}
				Cutter->SetPhysicsLinearVelocity(FVector(120, 0, 0));
				State->Phase = 1;
			}
			if (State->Phase == 1 && Cutter->GetComponentLocation().X - Obstacle->GetComponentLocation().X > 130.0)
			{
				Cutter->SetPhysicsLinearVelocity(FVector::ZeroVector);
				State->Phase = 2;
			}
			if (State->Phase == 2)
			{
				FCollisionQueryParams Params;
				Params.AddIgnoredActor(Cutter->GetOwner());
				FHitResult Hit;
				const FVector Position = Obstacle->GetComponentLocation();
				const bool bTunnelBlocked = Field->GetWorld()->LineTraceSingleByChannel(Hit,
					Position + FVector(-150, 0, 0), Position + FVector(150, 0, 0), ECC_Visibility, Params)
					&& Hit.GetComponent() == Obstacle;
				const bool bSideBlocked = Field->GetWorld()->LineTraceSingleByChannel(Hit,
					Position + FVector(-150, 60, 0), Position + FVector(150, 60, 0), ECC_Visibility, Params)
					&& Hit.GetComponent() == Obstacle;
				if (!bTunnelBlocked && bSideBlocked && Obstacle->IsSimulatingPhysics())
				{
					State->Cleanup();
					return true;
				}
			}
			if (FPlatformTime::Seconds() > State->Deadline)
			{
				State->Test->AddError(FString::Printf(TEXT("Dynamic Dig tool phase %d timed out: obstacle sim=%d cutter sim=%d relative X=%g filters=%d."),
					State->Phase, Obstacle->IsSimulatingPhysics(), Cutter->IsSimulatingPhysics(),
					Cutter->GetComponentLocation().X - Obstacle->GetComponentLocation().X,
					State->Collision->GetSelfCollisionFilterCount()));
				State->Cleanup();
				return true;
			}
			return false;
		}

	private:
		TSharedRef<FCollisionTestState> State;
	};

	class FObstaclePassageTestCommand : public IAutomationLatentCommand
	{
	public:
		explicit FObstaclePassageTestCommand(TSharedRef<FCollisionTestState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid())
			{
				State->Test->AddError(TEXT("Dynamic obstacle passage test actor became unavailable."));
				State->Cleanup();
				return true;
			}
			ASDFieldDebugActor* Field = State->Field.Get();
			UPrimitiveComponent* Obstacle = Field->GetDynamicBody(0);
			if (!Obstacle)
			{
				State->Test->AddError(TEXT("Dynamic obstacle passage body was not created."));
				State->Cleanup();
				return true;
			}
			Obstacle->SetEnableGravity(false);
			if (State->Phase == 0 && Obstacle->IsSimulatingPhysics())
			{
				FCollisionQueryParams Params;
				FHitResult Hit;
				auto HasCollision = [Field, Obstacle, &Params, &Hit](double X)
				{
					const FVector Start = Obstacle->GetComponentLocation() + FVector(X, 3, 100);
					return Field->GetWorld()->LineTraceSingleByChannel(Hit, Start, Start - FVector(0, 0, 200), ECC_Visibility, Params)
						&& Hit.GetComponent() == Obstacle;
				};
				if (!HasCollision(0) && HasCollision(75))
				{
					for (int32 Index = 0; Index < 2; ++Index)
					{
						FActorSpawnParameters SpawnParameters;
						SpawnParameters.ObjectFlags |= RF_Transient;
						AActor* Actor = Field->GetWorld()->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, SpawnParameters);
						if (!Actor)
						{
							State->Test->AddError(TEXT("Could not spawn a collision passage probe."));
							State->Cleanup();
							return true;
						}
						State->ExtraActors.Add(Actor);
						USphereComponent* Sphere = NewObject<USphereComponent>(Actor, NAME_None, RF_Transient);
						Actor->AddInstanceComponent(Sphere);
						Actor->SetRootComponent(Sphere);
						Sphere->InitSphereRadius(8.0f);
						Sphere->SetMobility(EComponentMobility::Movable);
						Sphere->SetCollisionProfileName(TEXT("PhysicsActor"));
						Sphere->RegisterComponent();
						Actor->SetActorLocation(Obstacle->GetComponentLocation() + FVector(Index == 0 ? 0 : 75, 3, 100),
							false, nullptr, ETeleportType::TeleportPhysics);
						Sphere->SetSimulatePhysics(true);
						Sphere->SetMassOverrideInKg(NAME_None, 1.0f, true);
						Probes[Index] = Sphere;
					}
					State->Phase = 1;
				}
			}
			if (State->Phase == 1 && Probes[0].IsValid() && Probes[1].IsValid())
			{
				const double HoleZ = Probes[0]->GetComponentLocation().Z - Obstacle->GetComponentLocation().Z;
				const double SideZ = Probes[1]->GetComponentLocation().Z - Obstacle->GetComponentLocation().Z;
				if (HoleZ < -80.0 && SideZ > 20.0 && SideZ < 45.0
					&& Probes[1]->GetPhysicsLinearVelocity().Size() < 30.0)
				{
					State->Cleanup();
					return true;
				}
			}
			if (FPlatformTime::Seconds() > State->Deadline)
			{
				const double HoleZ = Probes[0].IsValid() ? Probes[0]->GetComponentLocation().Z - Obstacle->GetComponentLocation().Z : 0.0;
				const double SideZ = Probes[1].IsValid() ? Probes[1]->GetComponentLocation().Z - Obstacle->GetComponentLocation().Z : 0.0;
				State->Test->AddError(FString::Printf(TEXT("Dynamic obstacle passage phase %d timed out: probe Z=(%g,%g)."),
					State->Phase, HoleZ, SideZ));
				State->Cleanup();
				return true;
			}
			return false;
		}

	private:
		TSharedRef<FCollisionTestState> State;
		TWeakObjectPtr<USphereComponent> Probes[2];
	};

	class FPersistentDynamicDigTestCommand : public IAutomationLatentCommand
	{
	public:
		explicit FPersistentDynamicDigTestCommand(TSharedRef<FCollisionTestState> InState) : State(InState) {}

		virtual bool Update() override
		{
			if (!State->Field.IsValid() || !State->Collision.IsValid())
			{
				State->Test->AddError(TEXT("Persistent dynamic Dig test actor became unavailable."));
				State->Cleanup();
				return true;
			}
			UPrimitiveComponent* Cutter = State->Field->GetDynamicBody(1);
			if (!Cutter && State->Phase < 3)
			{
				State->Test->AddError(TEXT("Persistent dynamic Dig body was not created."));
				State->Cleanup();
				return true;
			}
			if (Cutter)
			{
				Cutter->SetEnableGravity(false);
			}
			if (State->Phase == 0 && Cutter->IsSimulatingPhysics())
			{
				Cutter->SetPhysicsLinearVelocity(FVector(50, 0, 0));
				State->Phase = 1;
				State->Deadline = FPlatformTime::Seconds() + 15.0;
			}
			if (State->Phase == 1 && Cutter->GetComponentLocation().X - State->Center.X >= 60.0)
			{
				Cutter->SetPhysicsLinearVelocity(FVector::ZeroVector);
				State->Phase = 2;
				State->Frames = 0;
				State->Deadline = FPlatformTime::Seconds() + 20.0;
			}
			if (State->Phase >= 2 && ++State->Frames > 30 && State->Collision->GetPendingChunkCount() == 0)
			{
				FSDFieldScene Scene;
				double Distance = 0.0;
				if (!State->Field->BuildScene(Scene)
					|| !Scene.EvaluateTerrain(FVector(-60, 0, -20), Distance) || Distance <= 0.0
					|| !Scene.EvaluateTerrain(FVector(0, 0, -20), Distance) || Distance <= 0.0
					|| !Scene.EvaluateTerrain(FVector(60, 0, -20), Distance) || Distance <= 0.0)
				{
					State->Test->AddError(TEXT("Persistent dynamic Dig did not retain the full SDF path."));
				}
				FCollisionQueryParams Params;
				if (Cutter)
				{
					Params.AddIgnoredActor(Cutter->GetOwner());
				}
				for (double X : {-60.0, 0.0, 60.0})
				{
					FHitResult Hit;
					const FVector Offset(X, 0, 0);
					if (State->Field->GetWorld()->LineTraceSingleByChannel(Hit,
						State->Center + Offset + FVector(0, 0, 100), State->Center + Offset - FVector(0, 0, 100),
						ECC_Visibility, Params) && Hit.GetActor() == State->Field.Get())
					{
						State->Test->AddError(TEXT("Persistent dynamic Dig path still has terrain collision."));
						break;
					}
				}
				if (State->Phase == 2)
				{
					State->Field->Edits.RemoveAt(1);
					State->Field->RebuildPreview();
					State->Phase = 3;
					State->Frames = 0;
					State->Deadline = FPlatformTime::Seconds() + 20.0;
					return false;
				}
				State->Cleanup();
				return true;
			}
			if (FPlatformTime::Seconds() > State->Deadline)
			{
				State->Test->AddError(FString::Printf(TEXT("Persistent dynamic Dig timed out: phase=%d X=%g %s."),
					State->Phase, Cutter ? Cutter->GetComponentLocation().X - State->Center.X : 0.0,
					*State->Collision->GetStatusDescription()));
				State->Cleanup();
				return true;
			}
			return false;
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
	Sphere.Operation = ESDFieldOperation::Union;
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
	Ground.Operation = ESDFieldOperation::Union;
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
	Sphere.Operation = ESDFieldOperation::Union;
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

static bool RunDigCollisionTest(FAutomationTestBase* Test, bool bObstacle, bool bOrderedCSG = false)
{
	UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
	APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
	if (!Controller)
	{
		Test->AddError(TEXT("A game world with a player controller is required for the Dig test."));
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
		Test->AddError(TEXT("Could not spawn Dig test actors."));
		return false;
	}
	Field->bRenderSDF = false;
	Field->CollisionCellSize = 10.0;
	Field->CollisionRadius = 1500.0;
	Field->MaxConcurrentCollisionBuilds = 4;
	Field->MaxCollisionBuildsPerFrame = 4;
	Field->Edits.Reset();
	FSDFieldEdit Ground;
	Ground.Operation = bObstacle ? ESDFieldOperation::Obstacle : ESDFieldOperation::Union;
	Ground.Shape = ESDFieldShape::Box;
	Ground.Dimensions = FVector(200, 200, 20);
	Ground.Transform.SetLocation(FVector(0, 0, -20));
	Field->Edits.Add(Ground);
	FSDFieldEdit Cutter;
	Cutter.Operation = ESDFieldOperation::Dig;
	Cutter.Dimensions = FVector(60);
	Field->Edits.Add(Cutter);
	if (bOrderedCSG)
	{
		FSDFieldEdit Clip;
		Clip.Shape = ESDFieldShape::Box;
		Clip.Operation = ESDFieldOperation::Intersection;
		Clip.Dimensions = FVector(180, 180, 30);
		Clip.Transform.SetLocation(FVector(0, 0, -20));
		Field->Edits.Add(Clip);
		FSDFieldEdit Difference;
		Difference.Shape = ESDFieldShape::Box;
		Difference.Operation = ESDFieldOperation::Difference;
		Difference.Dimensions = FVector(20, 20, 50);
		Difference.Transform.SetLocation(FVector(0, 120, -20));
		Field->Edits.Add(Difference);
	}
	Field->RebuildPreview();
	USDFieldCollisionComponent* Collision = Field->FindComponentByClass<USDFieldCollisionComponent>();
	if (!Collision)
	{
		Field->Destroy();
		Camera->Destroy();
		Test->AddError(TEXT("SDF collision component was not created."));
		return false;
	}
	TSharedRef<SDFieldPhysicsTests::FCollisionTestState> State = MakeShared<SDFieldPhysicsTests::FCollisionTestState>();
	State->Test = Test;
	State->Controller = Controller;
	State->OldViewTarget = Controller->GetViewTarget();
	State->Camera = Camera;
	State->Field = Field;
	State->Collision = Collision;
	State->Center = Center;
	State->bObstacle = bObstacle;
	State->bOrderedCSG = bOrderedCSG;
	State->Deadline = FPlatformTime::Seconds() + 20.0;
	Controller->SetViewTarget(Camera);
	ADD_LATENT_AUTOMATION_COMMAND(SDFieldPhysicsTests::FDigTestCommand(State));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDigCollisionTest, "SDFieldPhysics.Physics.Dig",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDigCollisionTest::RunTest(const FString& Parameters)
{
	return RunDigCollisionTest(this, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDigStaticObstacleTest, "SDFieldPhysics.Physics.DigStaticObstacle",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDigStaticObstacleTest::RunTest(const FString& Parameters)
{
	return RunDigCollisionTest(this, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDigOrderedCSGTest, "SDFieldPhysics.Physics.DigOrderedCSG",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDigOrderedCSGTest::RunTest(const FString& Parameters)
{
	return RunDigCollisionTest(this, false, true);
}

static bool RunDynamicObstacleDigTest(FAutomationTestBase* Test, bool bDynamicTool, bool bGenerateCollision,
	bool bPhysicalPassage = false)
{
	UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
	APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
	if (!Controller)
	{
		Test->AddError(TEXT("A game world with a player controller is required for the dynamic obstacle Dig test."));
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
		Test->AddError(TEXT("Could not spawn dynamic obstacle Dig test actors."));
		return false;
	}
	Field->bRenderSDF = false;
	Field->bGenerateCollision = bGenerateCollision;
	Field->bWaitForCollisionBeforeSimulating = false;
	Field->CollisionCellSize = 10.0;
	Field->CollisionRadius = 1500.0;
	Field->DigStampSpacing = 15.0;
	Field->MaxPersistentDigStamps = 128;
	Field->Edits.Reset();
	FSDFieldEdit Obstacle;
	Obstacle.Shape = ESDFieldShape::Box;
	Obstacle.Dimensions = FVector(100, 80, 20);
	Obstacle.bSimulatePhysics = true;
	Obstacle.MassInKg = bPhysicalPassage ? 10000.0f : 10.0f;
	Obstacle.CollisionResponses.SetResponse(ECC_Camera, ECR_Ignore);
	Field->Edits.Add(Obstacle);
	FSDFieldEdit Cutter;
	Cutter.Operation = ESDFieldOperation::Dig;
	Cutter.Dimensions = FVector(35);
	Cutter.bSimulatePhysics = bDynamicTool;
	Cutter.bPersistentDig = bDynamicTool;
	if (bDynamicTool)
	{
		Cutter.Transform.SetLocation(FVector(-160, 0, 0));
	}
	Field->Edits.Add(Cutter);
	if (bDynamicTool && !bGenerateCollision)
	{
		FSDFieldEdit OtherCutter = Cutter;
		OtherCutter.bPersistentDig = false;
		OtherCutter.Transform.SetLocation(FVector(-160, 300, 0));
		Field->Edits.Add(OtherCutter);
	}
	Field->RebuildPreview();
	TSharedRef<SDFieldPhysicsTests::FCollisionTestState> State = MakeShared<SDFieldPhysicsTests::FCollisionTestState>();
	State->Test = Test;
	State->Controller = Controller;
	State->OldViewTarget = Controller->GetViewTarget();
	State->Camera = Camera;
	State->Field = Field;
	State->Collision = Field->FindComponentByClass<USDFieldCollisionComponent>();
	State->Center = Center;
	State->Deadline = FPlatformTime::Seconds() + 20.0;
	Controller->SetViewTarget(Camera);
	if (bDynamicTool)
	{
		ADD_LATENT_AUTOMATION_COMMAND(SDFieldPhysicsTests::FDynamicObstacleToolTestCommand(State));
	}
	else if (bPhysicalPassage)
	{
		ADD_LATENT_AUTOMATION_COMMAND(SDFieldPhysicsTests::FObstaclePassageTestCommand(State));
	}
	else
	{
		ADD_LATENT_AUTOMATION_COMMAND(SDFieldPhysicsTests::FDynamicObstacleDigTestCommand(State));
	}
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDigDynamicObstacleTest, "SDFieldPhysics.Physics.DigDynamicObstacle",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDigDynamicObstacleTest::RunTest(const FString& Parameters)
{
	return RunDynamicObstacleDigTest(this, false, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDigDynamicObstacleToolTest, "SDFieldPhysics.Physics.DigDynamicObstacleTool",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDigDynamicObstacleToolTest::RunTest(const FString& Parameters)
{
	return RunDynamicObstacleDigTest(this, true, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDigDynamicObstacleToolWithoutChunksTest,
	"SDFieldPhysics.Physics.DigDynamicObstacleToolWithoutChunks",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDigDynamicObstacleToolWithoutChunksTest::RunTest(const FString& Parameters)
{
	return RunDynamicObstacleDigTest(this, true, false);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldDigDynamicObstaclePassageTest,
	"SDFieldPhysics.Physics.DigDynamicObstaclePassage",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldDigDynamicObstaclePassageTest::RunTest(const FString& Parameters)
{
	return RunDynamicObstacleDigTest(this, false, true, true);
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldObstacleResponseTest, "SDFieldPhysics.Physics.ObstacleResponses",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldObstacleResponseTest::RunTest(const FString& Parameters)
{
	UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
	APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
	if (!Controller)
	{
		AddError(TEXT("A game world with a player controller is required for the obstacle response test."));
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
		AddError(TEXT("Could not spawn obstacle test actors."));
		return false;
	}
	Field->bRenderSDF = false;
	Field->CollisionCellSize = 10.0;
	Field->CollisionRadius = 1500.0;
	Field->Edits.Reset();
	const ECollisionResponse Responses[] = { ECR_Block, ECR_Overlap, ECR_Ignore };
	for (int32 Index = 0; Index < UE_ARRAY_COUNT(Responses); ++Index)
	{
		FSDFieldEdit Obstacle;
		Obstacle.Dimensions = FVector(30);
		Obstacle.Transform.SetLocation(FVector(Index * 120, 0, 0));
		Obstacle.CollisionResponses.SetResponse(ECC_Visibility, Responses[Index]);
		Field->Edits.Add(Obstacle);
	}
	FSDFieldEdit Cutter;
	Cutter.Shape = ESDFieldShape::Box;
	Cutter.Operation = ESDFieldOperation::Dig;
	Cutter.Dimensions = FVector(160, 10, 50);
	Cutter.Transform.SetLocation(FVector(120, 0, 0));
	Field->Edits.Add(Cutter);
	Field->RebuildPreview();
	TSharedRef<SDFieldPhysicsTests::FCollisionTestState> State = MakeShared<SDFieldPhysicsTests::FCollisionTestState>();
	State->Test = this;
	State->Controller = Controller;
	State->OldViewTarget = Controller->GetViewTarget();
	State->Camera = Camera;
	State->Field = Field;
	State->Collision = Field->FindComponentByClass<USDFieldCollisionComponent>();
	State->Center = Center;
	State->Deadline = FPlatformTime::Seconds() + 20.0;
	Controller->SetViewTarget(Camera);
	ADD_LATENT_AUTOMATION_COMMAND(SDFieldPhysicsTests::FObstacleResponseTestCommand(State));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldObstaclePhysicsTest, "SDFieldPhysics.Physics.ObstacleBodies",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldObstaclePhysicsTest::RunTest(const FString& Parameters)
{
	UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
	APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
	if (!Controller)
	{
		AddError(TEXT("A game world with a player controller is required for the obstacle physics test."));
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
		AddError(TEXT("Could not spawn obstacle physics test actors."));
		return false;
	}
	Field->bRenderSDF = false;
	Field->CollisionCellSize = 10.0;
	Field->CollisionRadius = 1500.0;
	Field->Edits.Reset();
	const ECollisionResponse Responses[] = { ECR_Block, ECR_Overlap, ECR_Ignore };
	for (int32 Index = 0; Index < 3; ++Index)
	{
		FSDFieldEdit Ground;
		Ground.Shape = ESDFieldShape::Box;
		Ground.Dimensions = FVector(45, 45, 20);
		Ground.Transform.SetLocation(FVector((Index - 1) * 120, 0, -20));
		Ground.CollisionResponses.SetResponse(ECC_PhysicsBody, Responses[Index]);
		Field->Edits.Add(Ground);
	}
	for (int32 Index = 0; Index < 3; ++Index)
	{
		FSDFieldEdit Ball;
		Ball.Dimensions = FVector(15);
		Ball.Transform.SetLocation(FVector((Index - 1) * 120, 0, 150));
		Ball.bSimulatePhysics = true;
		Field->Edits.Add(Ball);
	}
	Field->RebuildPreview();
	TSharedRef<SDFieldPhysicsTests::FCollisionTestState> State = MakeShared<SDFieldPhysicsTests::FCollisionTestState>();
	State->Test = this;
	State->Controller = Controller;
	State->OldViewTarget = Controller->GetViewTarget();
	State->Camera = Camera;
	State->Field = Field;
	State->Collision = Field->FindComponentByClass<USDFieldCollisionComponent>();
	State->Center = Center;
	State->Deadline = FPlatformTime::Seconds() + 15.0;
	Controller->SetViewTarget(Camera);
	ADD_LATENT_AUTOMATION_COMMAND(SDFieldPhysicsTests::FObstaclePhysicsTestCommand(State));
	return true;
}

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSDFieldPersistentDynamicDigTest, "SDFieldPhysics.Physics.PersistentDynamicDig",
	EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

bool FSDFieldPersistentDynamicDigTest::RunTest(const FString& Parameters)
{
	UWorld* World = GEngine && GEngine->GameViewport ? GEngine->GameViewport->GetWorld() : nullptr;
	APlayerController* Controller = World ? World->GetFirstPlayerController() : nullptr;
	if (!Controller)
	{
		AddError(TEXT("A game world with a player controller is required for the persistent dynamic Dig test."));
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
		AddError(TEXT("Could not spawn persistent dynamic Dig test actors."));
		return false;
	}
	Field->bRenderSDF = false;
	Field->CollisionCellSize = 10.0;
	Field->CollisionRadius = 1500.0;
	Field->DigStampSpacing = 10.0;
	Field->MaxConcurrentCollisionBuilds = 4;
	Field->MaxCollisionBuildsPerFrame = 4;
	Field->Edits.Reset();
	FSDFieldEdit Ground;
	Ground.Operation = ESDFieldOperation::Union;
	Ground.Shape = ESDFieldShape::Box;
	Ground.Dimensions = FVector(200, 100, 20);
	Ground.Transform.SetLocation(FVector(0, 0, -20));
	Field->Edits.Add(Ground);
	FSDFieldEdit Cutter;
	Cutter.Operation = ESDFieldOperation::Dig;
	Cutter.Dimensions = FVector(50);
	Cutter.Transform.SetLocation(FVector(-60, 0, -20));
	Cutter.bPersistentDig = true;
	Cutter.bSimulatePhysics = true;
	Field->Edits.Add(Cutter);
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
	ADD_LATENT_AUTOMATION_COMMAND(SDFieldPhysicsTests::FPersistentDynamicDigTestCommand(State));
	return true;
}

#endif
