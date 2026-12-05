#pragma once

#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "SHFrozenEffect.generated.h"

UCLASS(Blueprintable, Abstract)
class SEAHORSE_API ASHFrozenEffect : public AActor
{
	GENERATED_BODY()

public:
	// A separate trace keeps cosmetic ice clicks out of card and player selection.
	static constexpr ECollisionChannel ClickTraceChannel = ECC_GameTraceChannel1;

	virtual void BeginPlay() override;

	UFUNCTION(BlueprintImplementableEvent, BlueprintCosmetic, Category = "Frozen Effect")
	void OnVisualClick(FVector WorldLocation);
};
