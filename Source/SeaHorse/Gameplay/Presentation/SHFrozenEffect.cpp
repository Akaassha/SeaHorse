#include "Gameplay/Presentation/SHFrozenEffect.h"

#include "GeometryCollection/GeometryCollectionComponent.h"

void ASHFrozenEffect::BeginPlay()
{
	TInlineComponentArray<UGeometryCollectionComponent*> IceComponents(this);
	for (UGeometryCollectionComponent* Ice : IceComponents)
	{
		if (Ice->GetCollisionEnabled() == ECollisionEnabled::PhysicsOnly)
		{
			Ice->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		}
		else if (Ice->GetCollisionEnabled() == ECollisionEnabled::NoCollision)
		{
			Ice->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		}
		Ice->SetCollisionResponseToChannel(ClickTraceChannel, ECR_Block);
		Ice->OnActorEnableCollisionChanged();
	}

	Super::BeginPlay();
}
