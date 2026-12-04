#include "Gameplay/Presentation/SHIceProjectile.h"

#include "Engine/World.h"
#include "GameFramework/ProjectileMovementComponent.h"
#include "GeometryCollection/GeometryCollectionComponent.h"
#include "Gameplay/Player/SHPlayerRepresentation.h"
#include "Gameplay/SHHand.h"

ASHIceProjectile::ASHIceProjectile()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;
	SetActorEnableCollision(false);
}

void ASHIceProjectile::Launch(ASHPlayerRepresentation* InTarget, ASHHand* InTargetHand, float FlightTime)
{
	if (UProjectileMovementComponent* Movement = FindComponentByClass<UProjectileMovementComponent>())
	{
		Movement->Deactivate();
	}

	TInlineComponentArray<UGeometryCollectionComponent*> Collections(this);
	for (UGeometryCollectionComponent* Collection : Collections)
	{
		if (!Collection->GetPhysicsProxy()) { continue; }

		// Disabling simulation alone leaves an existing Chaos proxy active.
		Collection->SetSimulatePhysics(false);
		Collection->RecreatePhysicsState();
		SuspendedCollections.Add(Collection);
	}

	Target = InTarget;
	TargetHand = InTargetHand;
	FrozenEffectGeneration = InTargetHand->FrozenEffectGeneration;
	RemainingFlightTime = FMath::Max(FlightTime, 0.0f);
	SetActorTickEnabled(true);
	SetLifeSpan(RemainingFlightTime + 1.0f);
}

void ASHIceProjectile::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	ASHPlayerRepresentation* HitPlayer = Target.Get();
	if (!IsValid(HitPlayer))
	{
		Destroy();
		return;
	}

	const FVector Destination = HitPlayer->GetActorLocation();
	const FVector Offset = Destination - GetActorLocation();
	if (RemainingFlightTime <= DeltaSeconds)
	{
		SetActorLocation(Destination);
		SetActorTickEnabled(false);
		SetLifeSpan(SuspendedCollections.IsEmpty() ? 0.1f : FMath::Max(FractureLifetime, 0.1f));

		for (const TWeakObjectPtr<UGeometryCollectionComponent>& Collection : SuspendedCollections)
		{
			if (UGeometryCollectionComponent* Component = Collection.Get())
			{
				Component->SetSimulatePhysics(true);
			}
		}
		SuspendedCollections.Reset();

		ASHHand* Hand = TargetHand.Get();
		if (Hand && Hand->FrozenEffectGeneration == FrozenEffectGeneration)
		{
			static const TSoftClassPtr<AActor> FrozenEffectAsset(FSoftObjectPath(
				TEXT("/Game/SeaHorse/VFX/FrozenEffect/BP_FrozenEffect.BP_FrozenEffect_C")));
			if (UClass* FrozenEffectClass = FrozenEffectAsset.LoadSynchronous())
			{
				FActorSpawnParameters SpawnParams;
				SpawnParams.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				const FVector EffectLocation = Destination + FVector(0.0, 0.0, FrozenEffectZOffset);
				if (AActor* Effect = GetWorld()->SpawnActor<AActor>(
					FrozenEffectClass, EffectLocation, HitPlayer->GetActorRotation(), SpawnParams))
				{
					Hand->ActiveFrozenEffects.Add(Effect);
				}
			}
		}

		OnVisualHit(HitPlayer, Destination);
		return;
	}

	const float StepFraction = DeltaSeconds / RemainingFlightTime;
	RemainingFlightTime -= DeltaSeconds;
	SetActorLocationAndRotation(GetActorLocation() + Offset * StepFraction, Offset.Rotation());
}
