#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SHIceProjectile.generated.h"

class ASHPlayerRepresentation;
class ASHHand;
class UGeometryCollectionComponent;

/** Cosmetic projectile simulated locally against the displayed board. */
UCLASS(Blueprintable, Abstract)
class SEAHORSE_API ASHIceProjectile : public AActor
{
	GENERATED_BODY()

public:
	ASHIceProjectile();
	void Launch(ASHPlayerRepresentation* InTarget, ASHHand* InTargetHand, float FlightTime);
	float GetFlightSpeed() const { return FMath::Max(FlightSpeed, 1.0f); }
	virtual void Tick(float DeltaSeconds) override;

protected:
	UPROPERTY(EditDefaultsOnly, Category = "Ice Projectile", meta = (ClampMin = "1.0", Units = "cm/s"))
	float FlightSpeed = 1400.0f;

	/** Time for the fractured Geometry Collection to remain visible after impact. */
	UPROPERTY(EditDefaultsOnly, Category = "Ice Projectile", meta = (ClampMin = "0.1", Units = "s"))
	float FractureLifetime = 1.5f;

	/** Vertical offset in world space for the frozen effect spawned on impact. */
	UPROPERTY(EditDefaultsOnly, Category = "Ice Projectile", meta = (Units = "cm"))
	float FrozenEffectZOffset = 5.0f;

	/** Called locally when the projectile reaches the target. Spawn any lasting impact effects here. */
	UFUNCTION(BlueprintImplementableEvent, BlueprintCosmetic, Category = "Ice Projectile")
	void OnVisualHit(ASHPlayerRepresentation* HitPlayer, FVector ImpactLocation);

private:
	TWeakObjectPtr<ASHPlayerRepresentation> Target;
	TWeakObjectPtr<ASHHand> TargetHand;
	uint32 FrozenEffectGeneration = 0;
	TArray<TWeakObjectPtr<UGeometryCollectionComponent>> SuspendedCollections;
	float RemainingFlightTime = 0.0f;
};
