// Fill out your copyright notice in the Description page of Project Settings.


#include "SeaHorse/Gameplay/Cards/SHCard.h"
#include "SeaHorse/Gameplay/SHHand.h"
#include "SeaHorse/Gameplay/Cards/CardDefinition.h"
#include "SeaHorse/Gameplay/Core/SHPlayerController.h"
#include "SeaHorse/Gameplay/Core/SHPlayerState.h"
#include "Blueprint/UserWidget.h"
#include "Net/UnrealNetwork.h"
#include "Components/MeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Engine/TextureRenderTarget2D.h"

ASHCard::ASHCard()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.bStartWithTickEnabled = false;

	bReplicates = true;
	SetReplicateMovement(false);
}

void ASHCard::PostInitializeComponents()
{
	Super::PostInitializeComponents();

	// BP_Card uses its actor tick only for dragging. Override the tick default
	// serialized in existing Blueprints; the local controller wakes the dragged card.
	PrimaryActorTick.bStartWithTickEnabled = false;
	SetActorTickEnabled(false);

	// The thin card meshes trigger singular-matrix errors in UE 5.7's distance
	// field uploads while moving. Keep them out of that lighting representation;
	// their visible geometry, materials and regular shadow settings are unchanged.
	TInlineComponentArray<UStaticMeshComponent*> Meshes(this);
	for (UStaticMeshComponent* Mesh : Meshes)
	{
		Mesh->SetAffectDistanceFieldLighting(false);
	}
}

void ASHCard::Initialize_Implementation()
{
	if (!WidgetRenderer)
	{
		WidgetRenderer = MakeUnique<FWidgetRenderer>(true, true);
	}

    if (!IsValid(CardFaceWidget))
    {
        checkf(CardFaceWidgetClass, TEXT("CardFaceWidgetClass is not set"));
        CardFaceWidget = CreateWidget<UUserWidget>(GetWorld(), CardFaceWidgetClass);
    }

	checkf(IsValid(CardFaceWidget), TEXT("Failed to create CardFaceWidget"));

	RefreshCardFace();
}

void ASHCard::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME_CONDITION(ASHCard, CardDefinition, COND_OwnerOnly);
	DOREPLIFETIME(ASHCard, RevealedCardDefinition);
	DOREPLIFETIME(ASHCard, CardZone);
}

TSubclassOf<UCardDefinition> ASHCard::GetCardDefinition()
{
	return CardDefinition;
}

TSubclassOf<UCardDefinition> ASHCard::GetKnownCardDefinition() const
{
	return RevealedCardDefinition ? RevealedCardDefinition : CardDefinition;
}

TSubclassOf<UCardDefinition> ASHCard::GetInspectableDefinition(const ASHPlayerController* Viewer) const
{
	if (!IsValid(Viewer) || !Viewer->IsLocalController() || Viewer->GetWorld() != GetWorld() ||
		IsActorBeingDestroyed() || IsHidden() || CardZone == ECardZone::None || CardZone == ECardZone::Deck)
	{
		return nullptr;
	}
	// Public disclosure is replicated to everybody. Never substitute the private
	// CardDefinition here: the listen host knows every card, including opponents'.
	if (RevealedCardDefinition) { return RevealedCardDefinition; }
	const ASHPlayerState* Player = Viewer->GetPlayerState<ASHPlayerState>();
	const ASHHand* Hand = GetOwningHand();
	if (CardZone == ECardZone::Hand && IsValid(Player) && IsValid(Hand) &&
		!Hand->IsLogicalNPC() && Player->GetHand() == Hand && Hand->GetOwner() == Viewer)
	{
		return CardDefinition;
	}
	return nullptr;
}

void ASHCard::SetCardDefinition(TSubclassOf<UCardDefinition> NewCardDefinition)
{
	CardDefinition = NewCardDefinition;
}

ASHHand* ASHCard::GetOwningHand() const
{
	return Cast<ASHHand>(GetOwner());
}

void ASHCard::SetFaceUp(bool bNewFaceUp)
{
	bFaceUp = bNewFaceUp;

	const bool bShouldActuallyBeFaceUp = IsValid(RevealedCardDefinition) || bFaceUp;

	UE_LOG(LogTemp, Warning,
		TEXT("[SET FACE] World=%s Card=%s Requested=%d Revealed=%s Final=%d"),
		*GetWorld()->GetName(),
		*GetNameSafe(this),
		bNewFaceUp,
		*GetNameSafe(RevealedCardDefinition.Get()),
		bShouldActuallyBeFaceUp);

	UpdateCardVisual(bShouldActuallyBeFaceUp);
}

void ASHCard::Reveal()
{
	checkf(HasAuthority(), TEXT("Reveal can only be called on server"));

	RevealedCardDefinition = CardDefinition;

	UE_LOG(LogTemp, Warning,
		TEXT("[REVEAL SERVER] World=%s Card=%s Revealed=%s"),
		*GetWorld()->GetName(),
		*GetNameSafe(this),
		*GetNameSafe(RevealedCardDefinition.Get()));


	OnRep_RevealedCardDefinition();
}

void ASHCard::ConcealInNPCStack()
{
	checkf(HasAuthority() && IsValid(GetOwningHand()) && GetOwningHand()->IsLogicalNPC(),
		TEXT("Only the server can conceal a card that belongs to a BN stack"));
	RevealedCardDefinition = nullptr;
	SetFaceUp(false);
	ForceNetUpdate();
}

void ASHCard::OnRep_RevealedCardDefinition()
{
	UE_LOG(LogTemp, Warning,
		TEXT("[REVEAL ONREP] World=%s Card=%s Revealed=%s bFaceUp=%d"),
		*GetWorld()->GetName(),
		*GetNameSafe(this),
		*GetNameSafe(RevealedCardDefinition.Get()),
		bFaceUp);

	// Replicated reveals may arrive before the local widget has initialized.
	if (GetNetMode() != NM_DedicatedServer && IsValid(CardFaceWidget)) { RefreshCardFace(); }
	// Null is an explicit re-conceal after converting a disconnected seat to BN.
	SetFaceUp(IsValid(RevealedCardDefinition));
}

void ASHCard::ApplyOwnerCardDefinition(TSubclassOf<UCardDefinition> InCardDefinition)
{
	CardDefinition = InCardDefinition;

	RefreshCardFace();
	SetFaceUp(bFaceUp);
}

ECardZone ASHCard::GetCardZone() const
{
	return CardZone;
}

void ASHCard::RefreshCardFace()
{
	checkf(IsValid(CardFaceWidget), TEXT("CardFaceWidget is invalid"));

	if (!WidgetRenderer)
	{
		WidgetRenderer = MakeUnique<FWidgetRenderer>(true, true);
	}

	const FVector2D DrawSize(512.0f, 768.0f);

	if (!IsValid(CardFaceRenderTarget))
	{
		// Preserve the format, filtering and gamma of DrawWidget's allocating overload.
		CardFaceRenderTarget = FWidgetRenderer::CreateTargetFor(DrawSize, TF_Bilinear, true);
	}
	if (IsValid(CardFaceRenderTarget))
	{
		WidgetRenderer->DrawWidget(CardFaceRenderTarget, CardFaceWidget->TakeWidget(), DrawSize, 0.0f);
	}

	// Keep the callback on every explicit refresh: BP may have recreated its material.
	OnCardFaceRendered(CardFaceRenderTarget);
}

void ASHCard::SetCardZone(ECardZone NewZone)
{
	checkf(HasAuthority(), TEXT("CardZone can only be changed on server"));

	CardZone = NewZone;
	OnCardZoneChanged();
}

void ASHCard::OnRep_CardZone()
{
	OnCardZoneChanged();
}

void ASHCard::OnRep_CardDefinition()
{
	Initialize();
	UpdateCardVisual(bFaceUp);
}

void ASHCard::OnRep_Owner()
{
    Super::OnRep_Owner();

    ASHHand* LogicalHand = GetOwningHand();
    ASHPlayerController* LocalPC = Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController());

    if (IsValid(LogicalHand) && IsValid(LocalPC))
    {
        ASHHand* VisualHand = LocalPC->FindVisualHandForLogicalHand(LogicalHand);
        if (IsValid(VisualHand))
        {
            if (LogicalHand->IsLogicalNPC())
            {
                // Owner and hand-array replication can arrive in either order.
                // Never let the regular Blueprint fan layout overwrite an NPC
                // stack when the card's replicated owner arrives last.
                VisualHand->LayoutNPCStack(LogicalHand);
            }
            else
            {
                SetActorEnableCollision(true);
                VisualHand->RefreshCardsPresentation();
                VisualHand->UpdateCardPositions();
            }
        }
    }
}

void ASHCard::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

}

void ASHCard::NotifyActorOnClicked(FKey ButtonPressed)
{
    ASHPlayerController* LocalPC = Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController());
    if (IsValid(LocalPC) && LocalPC->IsLocalController() &&
        (LocalPC->TrySubmitParticipantSelectionForCard(this) ||
            (ButtonPressed == EKeys::LeftMouseButton && LocalPC->IsCardDragBlockedByProtection(this))))
    {
        return;
    }

    Super::NotifyActorOnClicked(ButtonPressed);
}

void ASHCard::OnCardZoneChanged()
{
	if (CardZone == ECardZone::Victory) { ClearInteractionHighlight(); }
}

void ASHCard::ClearInteractionHighlight()
{
	TInlineComponentArray<UMeshComponent*> Meshes(this);
	for (UMeshComponent* Mesh : Meshes)
	{
		Mesh->SetRenderCustomDepth(false);
		Mesh->SetCustomPrimitiveDataFloat(20, 0.0f);
		for (int32 Index = 0; Index < Mesh->GetNumMaterials(); ++Index)
		{
			if (UMaterialInstanceDynamic* Material = Cast<UMaterialInstanceDynamic>(Mesh->GetMaterial(Index)))
			{
				Material->SetScalarParameterValue(TEXT("Activatable"), 0.0f);
				Material->SetScalarParameterValue(TEXT("HooverIntensity"), 1.0f);
			}
		}
	}
}

