// Fill out your copyright notice in the Description page of Project Settings.


#include "SeaHorse/Gameplay/SHHand.h"
#include "Net/UnrealNetwork.h"
#include "SeaHorse/Gameplay/Cards/SHCard.h"
#include "SeaHorse/Gameplay/Cards/CardDefinition.h"
#include "SeaHorse/Gameplay/Cards/Fragments/CardEndGameRulesFragment.h"
#include "SeaHorse/Gameplay/Core/SHPlayerController.h"
#include "SeaHorse/Gameplay/Core/SHGameState.h"
#include "SeaHorse/Gameplay/Core/SHGameMode.h"
#include "SeaHorse/Gameplay/Components/TurnComponent.h"
#include "SeaHorse/Gameplay/Components/CardsLayoutComponent.h"
#include "Kismet/GameplayStatics.h"
#include "SeaHorse/Gameplay/Core/SHPlayerState.h"
#include "SeaHorse/Gameplay/Player/SHPlayerRepresentation.h"
#include "Gameplay/Presentation/SHIceProjectile.h"
#include "Animation/WidgetAnimation.h"
#include "Blueprint/UserWidget.h"
#include "Blueprint/WidgetBlueprintGeneratedClass.h"
#include "Blueprint/WidgetBlueprintLibrary.h"
#include "Engine/EngineBaseTypes.h"
#include "Algo/RandomShuffle.h"
#include "NiagaraFunctionLibrary.h"
#include "NiagaraComponent.h"
#include "NiagaraSystem.h"
#include "TimerManager.h"

// Sets default values
ASHHand::ASHHand()
{
 	// Set this actor to call Tick() every frame.  You can turn this off to improve performance if you don't need it.
	PrimaryActorTick.bCanEverTick = false;

	bReplicates = true;
    SetReplicateMovement(false);
	ProtectionBarrierClass = TSoftClassPtr<AActor>(FSoftObjectPath(
		TEXT("/Game/SeaHorse/VFX/MagicBarrier/BP_Barrier.BP_Barrier_C")));
}

void ASHHand::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
	Super::GetLifetimeReplicatedProps(OutLifetimeProps);

	DOREPLIFETIME(ASHHand, Cards);
    DOREPLIFETIME(ASHHand, ActivationPairs);
	DOREPLIFETIME(ASHHand, LayoutSeatIndex);
	DOREPLIFETIME(ASHHand, bIsNPC);
}

bool ASHHand::RemoveActivationPair(ASHCard* CardA, ASHCard* CardB)
{
    checkf(HasAuthority(), TEXT("RemoveActivationPair must be called on server"));

    if (!IsValid(CardA) || !IsValid(CardB))
    {
        return false;
    }

    const int32 PairIndex = ActivationPairs.IndexOfByPredicate(
        [CardA, CardB](const FActivatedPair& Pair)
        {
            return
                (Pair.CardA == CardA && Pair.CardB == CardB) ||
                (Pair.CardA == CardB && Pair.CardB == CardA);
        });

    if (PairIndex == INDEX_NONE)
    {
        return false;
    }

    ActivationPairs.RemoveAt(PairIndex);
    ForceNetUpdate();
    OnRep_ActivationPairs();

    return true;
}

// Called when the game starts or when spawned
void ASHHand::ReceiveTransferredPair(const FActivatedPair& Pair, int32 InsertIndex)
{
	check(HasAuthority());
	if (!IsValid(Pair.CardA) || !IsValid(Pair.CardB) || FindActivationPair(Pair.CardA)) { return; }
	FActivatedPair Received = Pair;
	Received.State = EActivationPairState::Ready;
	Received.bActivationQueued = false;
	Received.bTransferred = true;
	Received.CardA->SetOwner(this);
	Received.CardB->SetOwner(this);
	Received.CardA->SetCardZone(ECardZone::Activation);
	Received.CardB->SetCardZone(ECardZone::Activation);
	Received.CardA->ForceNetUpdate();
	Received.CardB->ForceNetUpdate();
	ActivationPairs.Insert(Received, InsertIndex == INDEX_NONE ? ActivationPairs.Num() : FMath::Clamp(InsertIndex, 0, ActivationPairs.Num()));
	ForceNetUpdate();
	OnRep_ActivationPairs();
	UpdateCardPositions();
}

void ASHHand::BeginPlay()
{
	Super::BeginPlay();
	
    LayoutTransform = GetActorTransform();
	RefreshPlayerPicker();
	RefreshProtectionBarrier();
}

void ASHHand::EndPlay(const EEndPlayReason::Type EndPlayReason)
{
	GetWorldTimerManager().ClearTimer(ProtectionBarrierReactionTimer);
	if (IsValid(ProtectionBarrierActor))
	{
		ProtectionBarrierActor->Destroy();
	}
	if (IsValid(RepresentedPlayerState))
	{
		RepresentedPlayerState->OnProtectionChanged.RemoveDynamic(this, &ASHHand::HandleProtectionChanged);
	}
	Super::EndPlay(EndPlayReason);
}

void ASHHand::SetRepresentedPlayerState(ASHPlayerState* InPlayerState)
{
	if (RepresentedPlayerState != InPlayerState || IsValid(RepresentedLogicalHand))
	{
		PresentedActivationPairs.Reset();
		SettledActivationPairs.Reset();
		PresentedEffectActivations.Reset();
		LocallyActivatablePairs.Reset();
	}
	if (IsValid(RepresentedPlayerState) && RepresentedPlayerState != InPlayerState)
	{
		RepresentedPlayerState->OnProtectionChanged.RemoveDynamic(this, &ASHHand::HandleProtectionChanged);
	}
	RepresentedPlayerState = InPlayerState;
	RepresentedLogicalHand = nullptr;
	if (IsValid(RepresentedPlayerState))
	{
		RepresentedPlayerState->OnProtectionChanged.AddUniqueDynamic(this, &ASHHand::HandleProtectionChanged);
	}
	RefreshPlayerPicker();
	// Protection may already have replicated before the local table mapping was ready.
	RefreshProtectionBarrier();
}

void ASHHand::SetRepresentedHand(ASHHand* InHand)
{
	if (RepresentedLogicalHand != InHand || IsValid(RepresentedPlayerState))
	{
		PresentedActivationPairs.Reset();
		SettledActivationPairs.Reset();
		PresentedEffectActivations.Reset();
		LocallyActivatablePairs.Reset();
	}
	if (IsValid(RepresentedPlayerState))
	{
		RepresentedPlayerState->OnProtectionChanged.RemoveDynamic(this, &ASHHand::HandleProtectionChanged);
	}
	RepresentedPlayerState = nullptr;
	RepresentedLogicalHand = InHand;
	RefreshPlayerPicker();
	RefreshProtectionBarrier();
}

void ASHHand::HandleProtectionChanged(bool bProtected)
{
	RefreshProtectionBarrier();
}

void ASHHand::RefreshProtectionBarrier()
{
	// This actor is a local visual slot; its logical owner can be a different player.
	const bool bShowBarrier = GetNetMode() != NM_DedicatedServer &&
		IsValid(RepresentedPlayerState) && RepresentedPlayerState->IsProtectedFromCardEffects();
	if (!bShowBarrier)
	{
		GetWorldTimerManager().ClearTimer(ProtectionBarrierReactionTimer);
		ProtectionBarrierEffect = nullptr;
		if (IsValid(ProtectionBarrierActor))
		{
			ProtectionBarrierActor->Destroy();
			ProtectionBarrierActor = nullptr;
		}
	}
	TInlineComponentArray<UNiagaraComponent*> NiagaraComponents(this);
	for (UNiagaraComponent* Component : NiagaraComponents)
	{
		if (Component->GetFName() != ProtectionBarrierComponentName)
		{
			continue;
		}
		if (bShowBarrier && !IsValid(ProtectionBarrierActor) && GetWorld()->HasBegunPlay())
		{
			if (UClass* BarrierClass = ProtectionBarrierClass.LoadSynchronous())
			{
				FActorSpawnParameters SpawnParameters;
				SpawnParameters.Owner = this;
				SpawnParameters.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
				ProtectionBarrierActor = GetWorld()->SpawnActor<AActor>(
					BarrierClass, Component->GetComponentTransform(), SpawnParameters);
				if (IsValid(ProtectionBarrierActor))
				{
					ProtectionBarrierEffect = ProtectionBarrierActor->FindComponentByClass<UNiagaraComponent>();
					if (IsValid(ProtectionBarrierEffect))
					{
						ProtectionBarrierActor->SetReplicates(false);
						ProtectionBarrierActor->SetActorEnableCollision(false);
						ProtectionBarrierActor->AttachToComponent(Component, FAttachmentTransformRules::KeepWorldTransform);
					}
					else
					{
						ProtectionBarrierActor->Destroy();
						ProtectionBarrierActor = nullptr;
					}
				}
			}
		}
		const bool bShowLegacyBarrier = bShowBarrier && !IsValid(ProtectionBarrierActor);
		Component->SetAutoDestroy(false);
		Component->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		Component->SetHiddenInGame(!bShowLegacyBarrier);
		Component->SetVisibility(bShowLegacyBarrier);
		if (bShowLegacyBarrier)
		{
			if (!Component->IsActive())
			{
				Component->Activate(true);
			}
		}
		else
		{
			Component->DeactivateImmediate();
		}
	}
}

bool ASHHand::TraceProtectionBarrier(const FVector& Origin, const FVector& Direction, double& Distance) const
{
	if (!IsValid(ProtectionBarrierEffect) || ProtectionBarrierRadius <= 0.0f)
	{
		return false;
	}

	// Intersect in Niagara local space so the query follows the authored transform.
	const FTransform Transform = ProtectionBarrierEffect->GetComponentTransform();
	const FVector LocalOrigin = Transform.InverseTransformPosition(Origin);
	const FVector LocalDirection = Transform.InverseTransformVector(Direction);
	const double A = LocalDirection.SizeSquared();
	const double B = FVector::DotProduct(LocalOrigin, LocalDirection);
	const double C = LocalOrigin.SizeSquared() - FMath::Square(ProtectionBarrierRadius);
	const double Discriminant = B * B - A * C;
	if (A <= UE_DOUBLE_SMALL_NUMBER || Discriminant < 0.0)
	{
		return false;
	}

	const double Root = FMath::Sqrt(Discriminant);
	Distance = (-B - Root) / A;
	if (Distance < 0.0)
	{
		Distance = (-B + Root) / A;
	}
	return Distance >= 0.0;
}

void ASHHand::PlayProtectionBarrierReaction(const FVector& ImpactPoint)
{
	if (!IsValid(ProtectionBarrierEffect))
	{
		return;
	}

	const FVector ImpactDirection = (ImpactPoint - ProtectionBarrierEffect->GetComponentLocation()).GetSafeNormal();
	ProtectionBarrierEffect->SetVariableVec3(TEXT("User.ImpactDirection"), ImpactDirection);
	ProtectionBarrierReactionStart = GetWorld()->GetTimeSeconds();
	UpdateProtectionBarrierReaction();
	GetWorldTimerManager().SetTimer(ProtectionBarrierReactionTimer, this,
		&ASHHand::UpdateProtectionBarrierReaction, 1.0f / 60.0f, true);
}

void ASHHand::UpdateProtectionBarrierReaction()
{
	constexpr float RippleDuration = 0.6f;
	constexpr float PulseAttack = 0.05f;
	constexpr float PulseDuration = 0.3f;
	constexpr float PulseIntensity = 20.0f;
	const float Elapsed = static_cast<float>(GetWorld()->GetTimeSeconds() - ProtectionBarrierReactionStart);
	if (IsValid(ProtectionBarrierEffect))
	{
		const float Pulse = Elapsed < PulseAttack ? Elapsed / PulseAttack
			: 1.0f - FMath::Clamp((Elapsed - PulseAttack) / (PulseDuration - PulseAttack), 0.0f, 1.0f);
		ProtectionBarrierEffect->SetVariableFloat(TEXT("User.RippleProgress"), FMath::Clamp(Elapsed / RippleDuration, 0.0f, 1.0f));
		ProtectionBarrierEffect->SetVariableFloat(TEXT("User.ClickPulse"), Pulse * PulseIntensity);
	}
	if (!IsValid(ProtectionBarrierEffect) || Elapsed >= RippleDuration)
	{
		GetWorldTimerManager().ClearTimer(ProtectionBarrierReactionTimer);
	}
}

void ASHHand::RefreshPlayerPicker()
{
	if (IsValid(PlayerPicker))
	{
		PlayerPicker->BindToHand(this);
	}
}

void ASHHand::SetShowCardFronts(bool bShow)
{
    bShowCardFronts = bShow;
    RefreshCardsPresentation();
}

void ASHHand::MulticastPairEffectActivated_Implementation(ASHCard* CardA, ASHCard* CardB)
{
	if (!IsValid(CardA) || !IsValid(CardB))
	{
		return;
	}

	ASHHand* PresentationHand = this;
	ASHPlayerController* LocalController = GetWorld()
		? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController())
		: nullptr;
	if (IsValid(LocalController) && LocalController->IsLocalController())
	{
		if (ASHHand* VisualHand = LocalController->FindVisualHandForLogicalHand(this))
		{
			PresentationHand = VisualHand;
		}
	}

	PresentationHand->PresentStoredPairActivated(CardA, CardB);
	if (HasAuthority())
	{
		SendPairPresentationToPlayerControllers(CardA, CardB, true);
	}
}

void ASHHand::MulticastPairCreated_Implementation(ASHCard* CardA, ASHCard* CardB)
{
	if (!IsValid(CardA) || !IsValid(CardB))
	{
		return;
	}

	ASHHand* PresentationHand = this;
	ASHPlayerController* LocalController = GetWorld()
		? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController())
		: nullptr;
	if (IsValid(LocalController) && LocalController->IsLocalController())
	{
		if (ASHHand* VisualHand = LocalController->FindVisualHandForLogicalHand(this))
		{
			PresentationHand = VisualHand;
		}
	}

	PresentationHand->PresentPairCreated(CardA, CardB);
	if (HasAuthority())
	{
		SendPairPresentationToPlayerControllers(CardA, CardB, false);
	}
}

void ASHHand::MulticastPairClicked_Implementation(ASHCard* CardA, ASHCard* CardB)
{
	if (!IsValid(CardA) || !IsValid(CardB))
	{
		return;
	}

	ASHHand* PresentationHand = this;
	ASHPlayerController* LocalController = GetWorld()
		? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	if (IsValid(LocalController) && LocalController->IsLocalController())
	{
		if (ASHHand* VisualHand = LocalController->FindVisualHandForLogicalHand(this))
		{
			PresentationHand = VisualHand;
		}
	}
	PresentationHand->OnPairClicked(CardA, CardB);
}

void ASHHand::MulticastPairReadyForVictory_Implementation(ASHCard* CardA, ASHCard* CardB)
{
	if (!IsValid(CardA) || !IsValid(CardB))
	{
		return;
	}

	ASHHand* PresentationHand = this;
	ASHPlayerController* LocalController = GetWorld()
		? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	if (IsValid(LocalController) && LocalController->IsLocalController())
	{
		if (ASHHand* VisualHand = LocalController->FindVisualHandForLogicalHand(this))
		{
			PresentationHand = VisualHand;
		}
	}
	PresentationHand->OnPairReadyForVictory(CardA, CardB);
}

void ASHHand::PresentPairCreated(ASHCard* CardA, ASHCard* CardB)
{
	const FActivatedPair Pair{CardA, CardB, false};
	if (!IsValid(CardA) || !IsValid(CardB) || PresentedActivationPairs.Contains(Pair))
	{
		return;
	}

	PresentedActivationPairs.Add(Pair);
	OnPairCreated(CardA, CardB);
	// Legacy hook retained for existing BP_Hand implementations.
	OnPairActivated(CardA, CardB);
}

void ASHHand::NotifyPairSettled(ASHCard* CardA, ASHCard* CardB)
{
	const FActivatedPair Pair{CardA, CardB, false};
	if (!IsValid(CardA) || !IsValid(CardB) || SettledActivationPairs.Contains(Pair))
	{
		return;
	}

	SettledActivationPairs.Add(Pair);
	OnPairSettled(CardA, CardB);
	if (HasAuthority())
	{
		ASHGameMode* GameMode = GetWorld()->GetAuthGameMode<ASHGameMode>();
		if (IsValid(GameMode) && IsValid(GameMode->GetTurnComponent()))
		{
			GameMode->GetTurnComponent()->NotifyPairSettled(CardA, CardB);
		}
	}
}

void ASHHand::BeginTurnBlockingEffect(FName EffectId)
{
	if (EffectId.IsNone())
	{
		return;
	}

	++LocalPresentationBlocks.FindOrAdd(EffectId);
	if (HasAuthority())
	{
		if (ASHGameMode* GameMode = GetWorld()->GetAuthGameMode<ASHGameMode>())
		{
			GameMode->GetTurnComponent()->BeginTurnTransitionBlock(EffectId);
		}
	}
}

void ASHHand::FinishTurnBlockingEffect(FName EffectId)
{
	if (int32* Count = LocalPresentationBlocks.Find(EffectId))
	{
		if (--(*Count) <= 0)
		{
			LocalPresentationBlocks.Remove(EffectId);
		}
	}

	if (HasAuthority())
	{
		if (ASHGameMode* GameMode = GetWorld()->GetAuthGameMode<ASHGameMode>())
		{
			GameMode->GetTurnComponent()->FinishTurnTransitionBlock(EffectId);
		}
	}

	// Ready can replicate while the pair-settled BP timeline is still playing.
	// Re-evaluate only after the local presentation lock has actually ended.
	RefreshPairActivationAvailability();
}

void ASHHand::PresentStoredPairActivated(ASHCard* CardA, ASHCard* CardB)
{
	const FActivatedPair Pair{CardA, CardB, true};
	if (!IsValid(CardA) || !IsValid(CardB) || PresentedEffectActivations.Contains(Pair))
	{
		return;
	}

	PresentedEffectActivations.Add(Pair);
	OnStoredPairActivated(CardA, CardB);
	// Legacy hook retained for existing BP_Hand implementations.
	OnPairEffectActivated(CardA, CardB);
}

void ASHHand::MulticastPairActivationCancelled_Implementation(ASHCard* CardA, ASHCard* CardB)
{
	ASHHand* VisualHand = this;
	if (ASHPlayerController* PC = Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController());
		IsValid(PC) && PC->IsLocalController())
	{
		if (ASHHand* Mapped = PC->FindVisualHandForLogicalHand(this)) { VisualHand = Mapped; }
	}
	const FActivatedPair Pair{CardA, CardB, true};
	VisualHand->PresentedEffectActivations.Remove(Pair);
	VisualHand->PresentedActivationVFX.Remove(Pair);
	VisualHand->OnPairActivationCancelled(CardA, CardB);
	VisualHand->UpdateCardPositions();
	VisualHand->RefreshPairActivationAvailability();
}

void ASHHand::MulticastBeginPairEffectExecution_Implementation(ASHCard* CardA, ASHCard* CardB)
{
	const FActivatedPair Pair{CardA, CardB, true};
	// VFX deduplication lives on the logical hand receiving the multicast, even
	// when the circle and movement lock are presented by a mapped visual hand.
	PresentedActivationVFX.Remove(Pair);
}

void ASHHand::MulticastPlayActivationVFX_Implementation(
	ASHCard* CardA, ASHCard* CardB, UNiagaraSystem* System, float Duration)
{
	if (!IsValid(CardA) || !IsValid(CardB) || !IsValid(System)) { return; }
	const FActivatedPair Pair{CardA, CardB, true};
	if (PresentedActivationVFX.Contains(Pair)) { return; }
	PresentedActivationVFX.Add(Pair);

	ASHHand* VisualHand = this;
	ASHPlayerController* LocalPC = Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController());
	if (IsValid(LocalPC) && LocalPC->IsLocalController())
	{
		if (ASHHand* MappedHand = LocalPC->FindVisualHandForLogicalHand(this)) { VisualHand = MappedHand; }
	}

	// Lock on the authoritative instance before a synchronous task can move its pair to the victory stack.
	// Completion uses a timer, so gameplay does not depend on GPU visibility or Niagara scalability.
	if (FMath::IsFinite(Duration) && Duration > 0.0f)
	{
		const FName BlockId(*FString::Printf(TEXT("ActivationVFX_%s_%s"), *CardA->GetName(), *CardB->GetName()));
		VisualHand->BeginTurnBlockingEffect(BlockId);
		FTimerHandle Timer;
		GetWorldTimerManager().SetTimer(Timer, FTimerDelegate::CreateWeakLambda(VisualHand, [VisualHand, BlockId]()
		{
			VisualHand->FinishTurnBlockingEffect(BlockId);
		}), Duration, false);
	}
	if (GetNetMode() != NM_DedicatedServer && FApp::CanEverRender())
	{
		// One circle per pair, above its first card; NS_MagicCircle already contains the vertical offset.
		UNiagaraFunctionLibrary::SpawnSystemAtLocation(this, System, CardA->GetActorLocation(),
			FRotator::ZeroRotator, FVector::OneVector, true, true, ENCPoolMethod::None, false);
	}
}

namespace
{
	const TSoftClassPtr<ASHIceProjectile> GloriaProjectileAsset(FSoftObjectPath(
		TEXT("/Game/SeaHorse/VFX/FrozenEffect/BP_IceProjectile.BP_IceProjectile_C")));
	const FVector GloriaProjectileOffset(0, 0, 12);
}

float ASHHand::PlayGloriaProjectile(ASHCard* SourceCard, ASHHand* TargetHand)
{
	const ASHGameState* State = GetWorld()->GetGameState<ASHGameState>();
	if (!HasAuthority() || !IsValid(State) || !IsValid(SourceCard) || !IsValid(TargetHand))
	{
		return 0.0f;
	}

	ASHPlayerRepresentation* Target = TargetHand->GetPlayerPicker();
	if (ASHPlayerController* LocalPC = Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController());
		IsValid(LocalPC) && LocalPC->IsLocalController())
	{
		if (ASHHand* VisualHand = LocalPC->FindVisualHandForLogicalHand(TargetHand); IsValid(VisualHand))
		{
			Target = VisualHand->GetPlayerPicker();
		}
	}
	if (!IsValid(Target)) { return 0.0f; }

	const UClass* ProjectileClass = GloriaProjectileAsset.LoadSynchronous();
	const ASHIceProjectile* Defaults = ProjectileClass ? ProjectileClass->GetDefaultObject<ASHIceProjectile>() : nullptr;
	if (!Defaults) { return 0.0f; }

	const FVector Start = SourceCard->GetActorLocation() + GloriaProjectileOffset;
	const float FlightTime = FVector::Distance(Start, Target->GetActorLocation()) / Defaults->GetFlightSpeed();
	TargetHand->MulticastPlayGloriaProjectile(SourceCard, State->GetServerWorldTimeSeconds() + FlightTime);
	return FlightTime + 0.5f;
}

void ASHHand::MulticastPlayGloriaProjectile_Implementation(
	ASHCard* SourceCard, float ServerImpactTime)
{
	if (GetNetMode() == NM_DedicatedServer || !FApp::CanEverRender() || !IsValid(SourceCard))
	{
		return;
	}

	ASHPlayerController* LocalPC = Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController());
	ASHHand* VisualHand = IsValid(LocalPC) && LocalPC->IsLocalController()
		? LocalPC->FindVisualHandForLogicalHand(this) : nullptr;
	if (!IsValid(VisualHand)) { VisualHand = this; }
	ASHPlayerRepresentation* Target = IsValid(VisualHand) ? VisualHand->GetPlayerPicker() : nullptr;
	if (!IsValid(Target)) { return; }

	const ASHGameState* State = GetWorld()->GetGameState<ASHGameState>();
	UClass* ProjectileClass = GloriaProjectileAsset.LoadSynchronous();
	if (!ProjectileClass || !IsValid(State)) { return; }

	const FVector Start = SourceCard->GetActorLocation() + GloriaProjectileOffset;
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	if (ASHIceProjectile* Projectile = GetWorld()->SpawnActor<ASHIceProjectile>(
		ProjectileClass, Start, (Target->GetActorLocation() - Start).Rotation(), Params))
	{
		Projectile->Launch(Target, this, ServerImpactTime - State->GetServerWorldTimeSeconds());
	}
}

void ASHHand::MulticastFinishFrozenEffects_Implementation()
{
	++FrozenEffectGeneration;
	ActiveFrozenEffects.RemoveAll([](const TWeakObjectPtr<AActor>& Effect) { return !Effect.IsValid(); });
	if (ActiveFrozenEffects.IsEmpty()) { return; }

	FinishFrozenEffectsAfterTurnBanner();
	FrozenEffectsWaitingForTurnBanner = MoveTemp(ActiveFrozenEffects);

	TArray<UUserWidget*> Widgets;
	UWidgetBlueprintLibrary::GetAllWidgetsOfClass(this, Widgets, UUserWidget::StaticClass(), false);
	for (UUserWidget* Widget : Widgets)
	{
		const UWidgetBlueprintGeneratedClass* WidgetClass = Cast<UWidgetBlueprintGeneratedClass>(Widget->GetClass());
		if (!WidgetClass || WidgetClass->GetFName() != TEXT("WBP_HUD_C") || !Widget->IsInViewport()) { continue; }

		for (UWidgetAnimation* Animation : WidgetClass->Animations)
		{
			if (!IsValid(Animation) || Animation->GetFName() != TEXT("YourTurn_INST")) { continue; }

			float Delay = Animation->GetEndTime() - Animation->GetStartTime();
			const ASHPlayerController* PC = Widget->GetOwningPlayer<ASHPlayerController>();
			const ASHPlayerState* Player = IsValid(PC) ? PC->GetPlayerState<ASHPlayerState>() : nullptr;
			if (IsValid(Player) && Player->GetHand() == this)
			{
				FrozenEffectTurnHUD = Widget;
				FrozenEffectTurnAnimation = Animation;
				FWidgetAnimationDynamicEvent OnFinished;
				OnFinished.BindDynamic(this, &ThisClass::FinishFrozenEffectsAfterTurnBanner);
				Widget->BindToAnimationFinished(Animation, OnFinished);
				// Allow for the turn notification arriving after this multicast.
				Delay += 1.0f;
			}
			GetWorldTimerManager().SetTimer(FrozenEffectTurnTimer, this,
				&ThisClass::FinishFrozenEffectsAfterTurnBanner, FMath::Max(Delay, KINDA_SMALL_NUMBER), false);
			return;
		}
	}

	FinishFrozenEffectsAfterTurnBanner();
}

void ASHHand::FinishFrozenEffectsAfterTurnBanner()
{
	GetWorldTimerManager().ClearTimer(FrozenEffectTurnTimer);
	if (UUserWidget* Widget = FrozenEffectTurnHUD.Get())
	{
		if (UWidgetAnimation* Animation = FrozenEffectTurnAnimation.Get())
		{
			FWidgetAnimationDynamicEvent OnFinished;
			OnFinished.BindDynamic(this, &ThisClass::FinishFrozenEffectsAfterTurnBanner);
			Widget->UnbindFromAnimationFinished(Animation, OnFinished);
		}
	}
	FrozenEffectTurnHUD.Reset();
	FrozenEffectTurnAnimation.Reset();

	const TArray<TWeakObjectPtr<AActor>> Effects = MoveTemp(FrozenEffectsWaitingForTurnBanner);
	// BP_FrozenEffect exposes this parameterless custom event.
	static const FName FinishEventName(TEXT("FinnishEffect"));
	for (const TWeakObjectPtr<AActor>& Effect : Effects)
	{
		if (AActor* Actor = Effect.Get())
		{
			if (UFunction* FinishEvent = Actor->FindFunction(FinishEventName); FinishEvent && FinishEvent->ParmsSize == 0)
			{
				Actor->ProcessEvent(FinishEvent, nullptr);
			}
		}
	}
}

void ASHHand::SendPairPresentationToPlayerControllers(
	ASHCard* CardA, ASHCard* CardB, bool bEffectActivation) const
{
	const ASHGameState* GameState = GetWorld() ? GetWorld()->GetGameState<ASHGameState>() : nullptr;
	if (!IsValid(GameState))
	{
		return;
	}

	for (APlayerState* State : GameState->PlayerArray)
	{
		const ASHPlayerState* PlayerState = Cast<ASHPlayerState>(State);
		ASHPlayerController* Controller = IsValid(PlayerState)
			? Cast<ASHPlayerController>(PlayerState->GetOwner())
			: nullptr;
		if (IsValid(Controller))
		{
			Controller->ClientNotifyPairPresentation(
				const_cast<ASHHand*>(this), CardA, CardB, bEffectActivation);
		}
	}
}

void ASHHand::AddActivationPair(ASHCard* CardA, ASHCard* CardB)
{
    if (!HasAuthority())
    {
        return;
    }

    ASHHand* RepresentedHand = GetRepresentedHand();
    ASHHand* LogicalHand = IsValid(RepresentedHand) ? RepresentedHand : this;
	if (LogicalHand->IsLogicalNPC())
	{
		return;
	}
    LogicalHand->AddActivationPairToLogicalHand(CardA, CardB);
}

void ASHHand::AddActivationPairToLogicalHand(ASHCard* CardA, ASHCard* CardB)
{
    checkf(HasAuthority(), TEXT("Activation pairs can only be added on the server"));

	if (bIsNPC)
	{
		return;
	}
    checkf(IsValid(CardA) && IsValid(CardB) && CardA != CardB, TEXT("Invalid activation pair"));

    const bool bPairAlreadyExists = ActivationPairs.ContainsByPredicate(
        [CardA, CardB](const FActivatedPair& ExistingPair)
        {
            return
                (ExistingPair.CardA == CardA && ExistingPair.CardB == CardB) ||
                (ExistingPair.CardA == CardB && ExistingPair.CardB == CardA);
        });

    if (bPairAlreadyExists)
    {
        return;
    }

    FActivatedPair Pair;

    CardA->SetCardZone(ECardZone::Activation);
    CardB->SetCardZone(ECardZone::Activation);

    Pair.CardA = CardA;
    Pair.CardB = CardB;
	if (ASHGameState* State = GetWorld()->GetGameState<ASHGameState>()) { Pair.CreationOrder = State->AllocatePairCreationOrder(); }
    ActivationPairs.Add(Pair);

    UE_LOG(
        LogTemp,
        Warning,
        TEXT("[SH_ACTIVATION][SERVER_ADD] LogicalHand=%s LayoutSeat=%d CardA=%s CardB=%s PairCount=%d"),
        *GetNameSafe(this),
        LayoutSeatIndex,
        *GetNameSafe(CardA),
        *GetNameSafe(CardB),
        ActivationPairs.Num());

    ForceNetUpdate();
    OnRep_ActivationPairs();
	MulticastPairCreated(CardA, CardB);
}

void ASHHand::RefreshActivationPairsPresentation()
{
    const ASHHand* RepresentedHand = GetRepresentedHand();
    const TArray<FActivatedPair>& PairsToPresent = IsValid(RepresentedHand)
        ? RepresentedHand->ActivationPairs
        : ActivationPairs;

    UE_LOG(
        LogTemp,
        Warning,
        TEXT("[SH_ACTIVATION][PRESENT] VisualHand=%s VisualLayoutSeat=%d RepresentedHand=%s RepresentedLayoutSeat=%d PairCount=%d"),
        *GetNameSafe(this),
        LayoutSeatIndex,
        *GetNameSafe(RepresentedHand),
        IsValid(RepresentedHand) ? RepresentedHand->GetLayoutSeatIndex() : INDEX_NONE,
        PairsToPresent.Num());

    for (const FActivatedPair& Pair : PairsToPresent)
    {
        if (IsValid(Pair.CardA) && IsValid(Pair.CardB) &&
			!PresentedActivationPairs.Contains(Pair))
        {
			if (!Pair.bTransferred) { PresentPairCreated(Pair.CardA, Pair.CardB); }
        }
    }

	PresentedActivationPairs.Reset(PairsToPresent.Num());
	for (const FActivatedPair& Pair : PairsToPresent)
	{
		if (IsValid(Pair.CardA) && IsValid(Pair.CardB))
		{
			PresentedActivationPairs.Add(Pair);
		}
	}

	RefreshPairActivationAvailability();
}

bool ASHHand::CanLocalPlayerActivatePair(ASHCard* Card) const
{
	const ASHPlayerController* LocalPC = GetWorld()
		? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	const ASHPlayerState* LocalPS = IsValid(LocalPC)
		? LocalPC->GetPlayerState<ASHPlayerState>() : nullptr;
	const ASHGameState* GameState = GetWorld() ? GetWorld()->GetGameState<ASHGameState>() : nullptr;
	const ASHHand* LogicalHand = GetRepresentedHand();
	if (!IsValid(LocalPC) || !LocalPC->IsLocalController() ||
		!IsValid(LocalPS) || !IsValid(GameState) ||
		RepresentedPlayerState != LocalPS || LogicalHand != LocalPS->GetHand() ||
		GameState->GetCurrentPlayer() != LocalPS || !LocalPresentationBlocks.IsEmpty())
	{
		return false;
	}

	const FActivatedPair* Pair = LogicalHand->ActivationPairs.FindByPredicate(
		[Card](const FActivatedPair& Candidate)
		{
			return Candidate.CardA == Card || Candidate.CardB == Card;
		});
	// CardDefinition is owner-only and may arrive after the pair/state update.
	// Never interpret missing client data as permission to show the indicator.
	if (!Pair || !IsValid(Pair->CardA) || !IsValid(Pair->CardB) ||
		!Pair->CardA->CardDefinition)
	{
		return false;
	}
	// Gameplay may accept an early click and queue it while the pair is still
	// being created. The activation indicator, however, must appear only after
	// the pair has settled on the table and the server has advanced it to Ready.
	return Pair->State == EActivationPairState::Ready &&
		UTurnComponent::CanActivatePairForState(GameState, LocalPS, *Pair);
}

void ASHHand::SetLocalActivatableCardHovered(ASHCard* Card, bool bHovered)
{
	const ASHHand* LogicalHand = GetRepresentedHand();
	const FActivatedPair* Pair = IsValid(LogicalHand)
		? LogicalHand->ActivationPairs.FindByPredicate(
			[Card](const FActivatedPair& Candidate)
			{
				return Candidate.CardA == Card || Candidate.CardB == Card;
			})
		: nullptr;

	if (bHovered)
	{
		if (!Pair || !CanLocalPlayerActivatePair(Card))
		{
			return;
		}
		if (bHasLocallyHoveredActivatablePair && LocallyHoveredActivatablePair == *Pair)
		{
			return;
		}
		if (bHasLocallyHoveredActivatablePair)
		{
			OnActivatablePairHoverChanged(LocallyHoveredActivatablePair.CardA,
				LocallyHoveredActivatablePair.CardB, false);
		}
		LocallyHoveredActivatablePair = *Pair;
		bHasLocallyHoveredActivatablePair = true;
		OnActivatablePairHoverChanged(Pair->CardA, Pair->CardB, true);
		return;
	}

	if (bHasLocallyHoveredActivatablePair &&
		(LocallyHoveredActivatablePair.CardA == Card || LocallyHoveredActivatablePair.CardB == Card))
	{
		OnActivatablePairHoverChanged(LocallyHoveredActivatablePair.CardA,
			LocallyHoveredActivatablePair.CardB, false);
		bHasLocallyHoveredActivatablePair = false;
		LocallyHoveredActivatablePair = FActivatedPair{};
	}
}

void ASHHand::PresentPairTargetSelection(ASHCard* CardA, ASHCard* CardB,
	bool bSelectingTarget, FName EffectPresentationId)
{
	const ASHPlayerController* LocalPC = GetWorld()
		? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	const ASHPlayerState* LocalPS = IsValid(LocalPC)
		? LocalPC->GetPlayerState<ASHPlayerState>() : nullptr;
	if (!IsValid(LocalPC) || !LocalPC->IsLocalController() || !IsValid(LocalPS) ||
		RepresentedPlayerState != LocalPS || GetRepresentedHand() != LocalPS->GetHand() ||
		!IsValid(CardA) || !IsValid(CardB))
	{
		return;
	}

	OnPairEffectTargetSelectionChanged(CardA, CardB, bSelectingTarget, EffectPresentationId);
}

void ASHHand::RefreshPairActivationAvailability(bool bForceNotify)
{
	const ASHHand* LogicalHand = GetRepresentedHand();
	TArray<FActivatedPair> NewActivatablePairs;
	if (IsValid(LogicalHand))
	{
		for (const FActivatedPair& Pair : LogicalHand->ActivationPairs)
		{
			if (IsValid(Pair.CardA) && IsValid(Pair.CardB) &&
				CanLocalPlayerActivatePair(Pair.CardA))
			{
				NewActivatablePairs.Add(Pair);
			}
		}
	}

	for (const FActivatedPair& PreviousPair : LocallyActivatablePairs)
	{
		if (!NewActivatablePairs.Contains(PreviousPair))
		{
			if (bHasLocallyHoveredActivatablePair &&
				LocallyHoveredActivatablePair == PreviousPair)
			{
				OnActivatablePairHoverChanged(PreviousPair.CardA, PreviousPair.CardB, false);
				bHasLocallyHoveredActivatablePair = false;
				LocallyHoveredActivatablePair = FActivatedPair{};
			}
			OnPairActivationAvailabilityChanged(
				PreviousPair.CardA, PreviousPair.CardB, false);
		}
	}
	for (const FActivatedPair& NewPair : NewActivatablePairs)
	{
		if (bForceNotify || !LocallyActivatablePairs.Contains(NewPair))
		{
			OnPairActivationAvailabilityChanged(NewPair.CardA, NewPair.CardB, true);
		}
	}
	LocallyActivatablePairs = MoveTemp(NewActivatablePairs);
}

// Called every frame
void ASHHand::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);

}

void ASHHand::AddCard(ASHCard* Card, int32 Index)
{
    checkf(HasAuthority(), TEXT("AddCard can only be called on the server"));
    checkf(IsValid(Card), TEXT("Cannot add invalid card to hand"));
    checkf(Index >= 0 && Index <= Cards.Num(), TEXT("Invalid hand index: %d"), Index);

    UE_LOG(LogTemp, Warning,
        TEXT("INSIDE ADD: this=%s CardOwnerBefore=%s Card=%s"),
        *GetNameSafe(this),
        *GetNameSafe(Card ? Card->GetOwner() : nullptr),
        *GetNameSafe(Card));

    Card->SetOwner(this);
    Card->SetCardZone(ECardZone::Hand);
	if (bIsNPC)
	{
		Cards.Add(Card);
	}
	else
	{
		Cards.Insert(Card, Index);
	}

    Card->ForceNetUpdate();
    ForceNetUpdate();

    RefreshLocalCardsPresentation();
	OnHandCardsChanged.Broadcast(GetCardCount());
	if (bIsNPC && ShouldShuffleForCard(Card))
	{
		ShuffleStack();
	}
}

void ASHHand::SetIsNPC(bool bNewIsNPC)
{
	checkf(HasAuthority(), TEXT("Hand control mode can only be changed on the server"));
	bIsNPC = bNewIsNPC;
	OnRep_IsNPC();
	ForceNetUpdate();
}

bool ASHHand::IsNPC() const
{
	// Blueprint calls this on a physical BP_Hand used as a local visual slot.
	// Report the participant displayed in that slot, not the slot's own logical
	// role on the authoritative table.
	if (IsValid(RepresentedLogicalHand))
	{
		return RepresentedLogicalHand->bIsNPC;
	}
	if (IsValid(RepresentedPlayerState))
	{
		return false;
	}
	return bIsNPC;
}

bool ASHHand::IsProtectedFromCardEffects() const
{
	const ASHGameState* State = GetWorld()->GetGameState<ASHGameState>();
	if (!State || bIsNPC) { return false; }
	for (APlayerState* Entry : State->PlayerArray)
	{
		const ASHPlayerState* Player = Cast<ASHPlayerState>(Entry);
		if (IsValid(Player) && Player->GetHand() == this) { return Player->IsProtectedFromCardEffects(); }
	}
	return false;
}

ASHCard* ASHHand::GetTopCard() const
{
	return bIsNPC && !Cards.IsEmpty() ? Cards.Last() : nullptr;
}

bool ASHHand::HasSeaHorseCard() const
{
	for (const ASHCard* Card : Cards)
	{
		if (!IsValid(Card))
		{
			continue;
		}
		const UCardEndGameRulesFragment* Rules = Cast<UCardEndGameRulesFragment>(
			UCardDefinition::FindFragmentByClass(Card->CardDefinition, UCardEndGameRulesFragment::StaticClass()));
		if (IsValid(Rules) && Rules->bOwnerAutomaticallyLoses)
		{
			return true;
		}
	}
	return false;
}

bool ASHHand::ReorderCard(ASHCard* Card, int32 InsertIndex)
{
	checkf(HasAuthority(), TEXT("Cards can only be reordered on the server"));
	if (bIsNPC || !IsValid(Card) || Card->GetOwningHand() != this || !HasSeaHorseCard())
	{
		return false;
	}

	const int32 CurrentIndex = Cards.IndexOfByKey(Card);
	if (CurrentIndex == INDEX_NONE)
	{
		return false;
	}
	Cards.RemoveAt(CurrentIndex);
	if (InsertIndex < 0 || InsertIndex > Cards.Num())
	{
		Cards.Insert(Card, CurrentIndex);
		return false;
	}
	Cards.Insert(Card, InsertIndex);
	ForceNetUpdate();
	RefreshLocalCardsPresentation();
	OnHandCardsChanged.Broadcast(GetCardCount());
	return true;
}

ASHCard* ASHHand::TakeTopCard()
{
	checkf(HasAuthority(), TEXT("Cards can only be taken on the server"));
	ASHCard* Card = GetTopCard();
	if (IsValid(Card))
	{
		RemoveCard(Card);
	}
	return Card;
}

void ASHHand::ShuffleStack()
{
	checkf(HasAuthority(), TEXT("Stacks can only be shuffled on the server"));
	if (!bIsNPC) return;
	ShuffleCards();
}

void ASHHand::ShuffleCards()
{
	checkf(HasAuthority(), TEXT("Cards can only be shuffled on the server"));
	Algo::RandomShuffle(Cards);
	ForceNetUpdate();
	OnRep_Cards();
	if (bIsNPC) { OnNPCStackShuffled.Broadcast(); }
}

void ASHHand::RevealStack()
{
	checkf(HasAuthority(), TEXT("Stacks can only be revealed on the server"));
	if (!bIsNPC) return;
	for (ASHCard* Card : Cards) if (IsValid(Card)) Card->Reveal();
}

bool ASHHand::ShouldShuffleForCard(const ASHCard* Card) const
{
	if (!bIsNPC || !IsValid(Card)) return false;
	const UCardEndGameRulesFragment* Rules = Cast<UCardEndGameRulesFragment>(
		UCardDefinition::FindFragmentByClass(Card->CardDefinition, UCardEndGameRulesFragment::StaticClass()));
	return IsValid(Rules) && Rules->bOwnerAutomaticallyLoses;
}

TArray<ASHCard*> ASHHand::GetCards()
{
    return Cards;
}

TArray<FActivatedPair> ASHHand::GetActivationPairs()
{
    const ASHHand* RepresentedHand = GetRepresentedHand();
    return IsValid(RepresentedHand)
        ? RepresentedHand->ActivationPairs
        : ActivationPairs;
}

TArray<ASHCard*> ASHHand::GetActivationCards()
{
    const ASHHand* RepresentedHand = GetRepresentedHand();
    const TArray<FActivatedPair>& PairsToRead = IsValid(RepresentedHand)
        ? RepresentedHand->ActivationPairs
        : ActivationPairs;

    TArray<ASHCard*> ReturnCards;
    ReturnCards.Reserve(PairsToRead.Num() * 2);

    for (const FActivatedPair& Pair : PairsToRead)
    {
        if (IsValid(Pair.CardA))
        {
            ReturnCards.Add(Pair.CardA);
        }

        if (IsValid(Pair.CardB))
        {
            ReturnCards.Add(Pair.CardB);
        }
    }

    return ReturnCards;
}

void ASHHand::RemoveCard(ASHCard* Card)
{
    checkf(HasAuthority(), TEXT("RemoveCard can only be called on the server"));
    checkf(IsValid(Card), TEXT("Cannot remove invalid card from hand"));
    //checkf(Cards.Contains(Card), TEXT("Card %s is not in this hand"), *GetNameSafe(Card));

    const int32 RemovedCount = Cards.RemoveSingle(Card);
    if (RemovedCount == 0)
    {
        return;
    }

    Card->SetFaceUp(false);

    UE_LOG(LogTemp, Warning,
        TEXT("AddCard: Hand=%s ShowFronts=%s Card=%s"),
        *GetName(),
        bShowCardFronts ? TEXT("TRUE") : TEXT("FALSE"),
        *GetNameSafe(Card));

	ForceNetUpdate();
    RefreshLocalCardsPresentation();
	OnHandCardsChanged.Broadcast(GetCardCount());
}

void ASHHand::OnRep_Cards()
{
    RefreshLocalCardsPresentation();
	OnHandCardsChanged.Broadcast(GetCardCount());
	if (ASHPlayerController* PC = Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController());
		IsValid(PC) && PC->IsLocalController())
	{
		PC->TrySetupTableView();
	}
}

void ASHHand::OnRep_IsNPC()
{
	if (ASHPlayerController* PC = Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController());
		IsValid(PC) && PC->IsLocalController())
	{
		const ASHGameState* State = GetWorld()->GetGameState<ASHGameState>();
		const ASHPlayerState* LocalPlayer = PC->GetPlayerState<ASHPlayerState>();
		if (bIsNPC && State && LocalPlayer && LayoutSeatIndex != INDEX_NONE &&
			LocalPlayer->GetSeatIndex() != INDEX_NONE && State->GetParticipantCount() > 0)
		{
			// Table setup runs once. Replication of a disconnected participant's
			// NPC mode must also detach its old PlayerState from the local slot.
			const int32 Seat = (LayoutSeatIndex - LocalPlayer->GetSeatIndex() + State->GetParticipantCount()) % State->GetParticipantCount();
			if (ASHHand* VisualHand = State->FindParticipantHandBySeat(Seat))
			{
				VisualHand->SetRepresentedHand(this);
				VisualHand->SetShowCardFronts(false);
				VisualHand->RefreshActivationPairsPresentation();
			}
		}
		PC->TrySetupTableView();
	}
	RefreshLocalCardsPresentation();
}

void ASHHand::RefreshLocalCardsPresentation()
{
    ASHPlayerController* LocalPC =
        Cast<ASHPlayerController>(
            GetWorld()->GetFirstPlayerController()
        );

    if (!IsValid(LocalPC) || !LocalPC->IsLocalController())
    {
        return;
    }

    ASHHand* VisualHand =
        LocalPC->FindVisualHandForLogicalHand(this);

    if (!IsValid(VisualHand))
    {
        return;
    }

	if (bIsNPC)
	{
		VisualHand->LayoutNPCStack(this);
	}
	else
	{
		VisualHand->RefreshCardsPresentation();
		VisualHand->UpdateCardPositions();
	}
}

void ASHHand::OnRep_ActivationPairs()
{
    ASHPlayerController* LocalPC = Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController());
    if (!IsValid(LocalPC))
    {
        return;
    }

    ASHHand* VisualHand = LocalPC->FindVisualHandForLogicalHand(this);

    UE_LOG(
        LogTemp,
        Warning,
        TEXT("[SH_ACTIVATION][ROUTE] LogicalHand=%s LogicalLayoutSeat=%d VisualHand=%s VisualLayoutSeat=%d PairCount=%d"),
        *GetNameSafe(this),
        LayoutSeatIndex,
        *GetNameSafe(VisualHand),
        IsValid(VisualHand) ? VisualHand->GetLayoutSeatIndex() : INDEX_NONE,
        ActivationPairs.Num());

    if (IsValid(VisualHand))
    {
        VisualHand->RefreshActivationPairsPresentation();
    }
}

int32 ASHHand::GetCardCount() const
{
    return Cards.Num();
}

int32 ASHHand::GetLayoutSeatIndex() const
{
    return LayoutSeatIndex;
}

void ASHHand::SetLayoutSeatIndex(int32 NewLayoutSeatIndex)
{
    checkf(HasAuthority(), TEXT("Layout seats can only be assigned on the server"));
    LayoutSeatIndex = NewLayoutSeatIndex;
	ForceNetUpdate();
}

void ASHHand::OnRep_LayoutSeatIndex()
{
	ASHPlayerController* LocalPC = Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController());
	if (IsValid(LocalPC) && LocalPC->IsLocalController())
	{
		LocalPC->TrySetupTableView();
	}
}

const FTransform& ASHHand::GetLayoutTransform() const
{
    return LayoutTransform;
}

void ASHHand::RefreshCardsPresentation()
{
    if (!IsValid(RepresentedPlayerState))
    {
        return;
    }

    ASHHand* RepresentedHand = RepresentedPlayerState->GetHand();

    if (!IsValid(RepresentedHand))
    {
        return;
    }

    for (ASHCard* Card : RepresentedHand->GetCards())
    {
        if (!IsValid(Card))
        {
            continue;
        }

        UE_LOG(LogTemp, Warning,
            TEXT("FACE: VisualHand=%s RepresentedHand=%s Card=%s -> %s"),
            *GetNameSafe(this),
            *GetNameSafe(RepresentedHand),
            *GetNameSafe(Card),
            bShowCardFronts ? TEXT("FRONT") : TEXT("BACK"));

        // A card can previously have belonged to an NPC stack, where only the
        // logical top card is hit-testable. Restore normal interaction when it
        // is presented in a human player's hand.
        Card->SetActorEnableCollision(true);
        Card->SetFaceUp(bShowCardFronts);
    }
}

void ASHHand::LayoutNPCStack(ASHHand* LogicalNPCStack)
{
    if (!IsValid(LogicalNPCStack))
    {
        return;
    }

    const TArray<ASHCard*> StackCards = LogicalNPCStack->GetCards();
    const int32 TopCardIndex = StackCards.Num() - 1;
    for (int32 CardIndex = 0; CardIndex < StackCards.Num(); ++CardIndex)
    {
        ASHCard* Card = StackCards[CardIndex];
        if (!IsValid(Card))
        {
            continue;
        }

        // Overlapping cards can otherwise win the cursor trace in a different
        // order on each client. Gameplay defines Cards.Last() as the top, so
        // make that the only card in an NPC stack that can be hit.
        Card->SetActorEnableCollision(CardIndex == TopCardIndex);
        Card->SetFaceUp(false);
    }

	// The hand layout component is the sole transform writer. Previously this
	// method snapped cards to the actor while the component interpolated them to
	// its spline, producing visible oscillation during reconciliation/shuffles.
	UpdateCardPositions();
}

bool ASHHand::ContainsCard(ASHCard* CardB)
{
    return Cards.Contains(CardB);
}

FActivatedPair* ASHHand::FindActivationPair(ASHCard* Card)
{
    return ActivationPairs.FindByPredicate(
        [Card](const FActivatedPair& Pair)
        {
            return Pair.CardA == Card || Pair.CardB == Card;
        });
}

void ASHHand::SetActivationPairState(ASHCard* CardA, ASHCard* CardB, EActivationPairState NewState)
{
	checkf(HasAuthority(), TEXT("Activation pair state can only be changed on the server"));
	FActivatedPair* Pair = ActivationPairs.FindByPredicate(
		[CardA, CardB](const FActivatedPair& Candidate)
		{
			return (Candidate.CardA == CardA && Candidate.CardB == CardB) ||
				(Candidate.CardA == CardB && Candidate.CardB == CardA);
		});
	if (Pair)
	{
		Pair->State = NewState;
		Pair->bActivated = NewState >= EActivationPairState::AbilityEffect;
		ForceNetUpdate();
		RefreshLocalPairActivationAvailability();
	}
}

void ASHHand::SetActivationPairOutcomePending(ASHCard* CardA, ASHCard* CardB, bool bPending)
{
	checkf(HasAuthority(), TEXT("Activation pair outcome can only be changed on the server"));
	FActivatedPair* Pair = FindActivationPair(CardA);
	if (Pair && (Pair->CardA == CardB || Pair->CardB == CardB))
	{
		Pair->State = EActivationPairState::Ready;
		Pair->bActivated = bPending;
		Pair->bActivationQueued = false;
		ForceNetUpdate();
		RefreshLocalPairActivationAvailability();
	}
}

void ASHHand::SetActivationPairQueued(ASHCard* CardA, ASHCard* CardB, bool bQueued)
{
	checkf(HasAuthority(), TEXT("Activation queue state can only be changed on the server"));
	FActivatedPair* Pair = FindActivationPair(CardA);
	if (Pair && (Pair->CardA == CardB || Pair->CardB == CardB))
	{
		Pair->bActivationQueued = bQueued;
		ForceNetUpdate();
		RefreshLocalPairActivationAvailability();
	}
}

void ASHHand::RefreshLocalPairActivationAvailability()
{
	// RepNotify handles clients; a listen host must refresh immediately after its own mutation.
	ASHPlayerController* LocalPC = GetWorld()
		? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	if (IsValid(LocalPC) && LocalPC->IsLocalController())
	{
		if (ASHHand* VisualHand = LocalPC->FindVisualHandForLogicalHand(this))
		{
			VisualHand->RefreshPairActivationAvailability();
		}
	}
}

ASHHand* ASHHand::GetRepresentedHand() const
{
	if (IsValid(RepresentedLogicalHand))
	{
		return RepresentedLogicalHand;
	}

	if (!IsValid(RepresentedPlayerState))
    {
        // Before the client-relative table view is ready, every physical hand
        // is also its own logical hand. This keeps Blueprint interaction and
        // replication callbacks valid during initialization.
        return const_cast<ASHHand*>(this);
    }

    ASHHand* PlayerHand = RepresentedPlayerState->GetHand();
	return IsValid(PlayerHand) ? PlayerHand : const_cast<ASHHand*>(this);
}

ASHPlayerState* ASHHand::GetRepresentedPlayerState() const
{
    return RepresentedPlayerState;
}

ASHCard* ASHHand::GetHoveredHandCard() const
{
	auto* PC = GetWorld() ? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	ASHCard* Card = IsValid(PC) ? PC->GetHandCardUnderCursor() : nullptr;
	return IsValid(Card) && Card->GetOwningHand() == GetRepresentedHand() ? Card : nullptr;
}

int32 ASHHand::GetPointerPressedHandCardIndex() const
{
	auto* PC = GetWorld() ? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	ASHCard* Card = IsValid(PC) && PC->IsLocalController() ? PC->GetPointerPressedCard() : nullptr;
	ASHHand* LogicalHand = GetRepresentedHand();
	return IsValid(Card) && Card->GetCardZone() == ECardZone::Hand && IsValid(LogicalHand) && Card->GetOwningHand() == LogicalHand
		? LogicalHand->GetCards().IndexOfByKey(Card) : INDEX_NONE;
}

int32 ASHHand::GetSelectedHandCardIndex() const
{
	const auto* Layout = FindComponentByClass<USHHandCardsLayoutComponent>();
	return IsValid(Layout) ? Layout->GetSelectedCardIndex() : INDEX_NONE;
}

bool ASHHand::TryDeselectLocalHandCard(ASHCard* Card)
{
	auto* PC = GetWorld() ? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	const ASHPlayerState* LocalPS = IsValid(PC) && PC->IsLocalController() ? PC->GetPlayerState<ASHPlayerState>() : nullptr;
	auto* Layout = FindComponentByClass<USHHandCardsLayoutComponent>();
	if (!IsValid(LocalPS) || LocalPS->GetHand() != GetRepresentedHand() ||
		!IsValid(Card) || !IsValid(Layout) || Layout->GetSelectedCard() != Card)
	{
		return false;
	}
	Layout->SetSelectedCardIndex(INDEX_NONE);
	UpdateCardPositions();
	return true;
}
