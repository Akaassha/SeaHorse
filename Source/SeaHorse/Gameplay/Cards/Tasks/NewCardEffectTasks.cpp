#include "SeaHorse/Gameplay/Cards/Tasks/NewCardEffectTasks.h"

#include "SeaHorse/Gameplay/Cards/CardDefinition.h"
#include "SeaHorse/Gameplay/Cards/Fragments/CardEffectFragment.h"
#include "SeaHorse/Gameplay/Cards/SHCard.h"
#include "SeaHorse/Gameplay/Components/TurnComponent.h"
#include "SeaHorse/Gameplay/Core/SHGameMode.h"
#include "SeaHorse/Gameplay/Core/SHGameState.h"
#include "SeaHorse/Gameplay/Core/SHPlayerState.h"
#include "SeaHorse/Gameplay/SHHand.h"
#include "TimerManager.h"

void URotateHandsLeftEffectTask::StartEffect_Implementation()
{
	ASHGameMode* GameMode = GetTypedOuter<ASHGameMode>();
	checkf(IsValid(GameMode), TEXT("RotateHandsLeftEffectTask has no valid GameMode"));
	if (IsValid(GameMode->GetTurnComponent()) && GameMode->GetTurnComponent()->HasNamedTurnTransitionBlocks())
	{
		// Keep the task active until presentation releases its authoritative lock.
		FTimerHandle Retry;
		GetWorld()->GetTimerManager().SetTimer(Retry, FTimerDelegate::CreateWeakLambda(this, [this]()
		{
			if (!IsFinished()) { StartEffect_Implementation(); }
		}), 0.02f, false);
		return;
	}
	SetEffectSuccessful(GameMode->PassHandsToLeft());
	FinishEffect();
}

void USkipSelectedPlayerTurnEffectTask::StartEffect_Implementation()
{
	SetEffectSuccessful(false);
	const ASHGameState* GameState = GetWorld()->GetGameState<ASHGameState>();
	checkf(IsValid(GameState), TEXT("Invalid SHGameState"));

	TArray<ASHPlayerState*> Candidates;
	for (APlayerState* PlayerState : GameState->PlayerArray)
	{
		if (ASHPlayerState* Candidate = Cast<ASHPlayerState>(PlayerState); IsValid(Candidate))
		{
			Candidates.Add(Candidate);
		}
	}

	RequestPlayerSelection(Candidates, EPlayerSelectionPurpose::PlayerToSkipTurn);
}

void USkipSelectedPlayerTurnEffectTask::HandlePlayerSelected(ASHPlayerState* SelectedPlayer)
{
	TargetPlayer = SelectedPlayer;
	PlayActivationVFX();
	ResolveAfterPresentation();
}

void USkipSelectedPlayerTurnEffectTask::ResolveAbility()
{
	ASHGameMode* GameMode = GetTypedOuter<ASHGameMode>();
	checkf(IsValid(GameMode), TEXT("SkipSelectedPlayerTurnEffectTask has no valid GameMode"));
	UTurnComponent* TurnComponent = GameMode->GetTurnComponent();
	checkf(IsValid(TurnComponent), TEXT("GameMode has no TurnComponent"));

	const ASHGameState* State = GetWorld()->GetGameState<ASHGameState>();
	if (IsValid(TargetPlayer) && IsValid(State) && State->PlayerArray.Contains(TargetPlayer))
	{
		TurnComponent->ScheduleSkippedTurn(TargetPlayer);
		SetEffectSuccessful();
		ASHCard* SourceCard = GetCardA();
		ASHHand* TargetHand = TargetPlayer->GetHand();
		ASHHand* SourceHand = IsValid(SourceCard) ? SourceCard->GetOwningHand() : nullptr;
		if (IsValid(SourceHand))
		{
			const float PresentationTime = SourceHand->PlayGloriaProjectile(SourceCard, TargetHand);
			if (PresentationTime > 0.0f)
			{
				FTimerHandle Timer;
				GetWorld()->GetTimerManager().SetTimer(Timer, this, &USkipSelectedPlayerTurnEffectTask::FinishEffect,
					PresentationTime, false);
				return;
			}
		}
	}
	FinishEffect();
}

void UCollectAllActivationPairsEffectTask::StartEffect_Implementation()
{
	ASHGameMode* GameMode = GetTypedOuter<ASHGameMode>();
	checkf(IsValid(GameMode), TEXT("CollectAllActivationPairsEffectTask has no valid GameMode"));
	SetEffectSuccessful(GameMode->MoveAllActivationPairsToVictoryStacks(GetCardA()));
	FinishEffect();
}

void UTransferSpecifiedCardEffectTask::StartEffect_Implementation()
{
	const UTransferCardEffectFragment* Fragment = Cast<UTransferCardEffectFragment>(
		UCardDefinition::FindFragmentByClass(
			GetCardA()->GetCardDefinition(),
			UTransferCardEffectFragment::StaticClass()));

	if (!IsValid(Fragment) || !Fragment->CardDefinitionToTransfer)
	{
		FinishEffect();
		return;
	}

	ASHHand* ActivatingHand = IsValid(GetActivatingPlayer())
		? GetActivatingPlayer()->GetHand()
		: nullptr;
	const bool bHasCardToTransfer = IsValid(ActivatingHand) &&
		ActivatingHand->GetCards().ContainsByPredicate(
			[Fragment](ASHCard* Card)
			{
				return IsValid(Card) &&
					Card->GetCardDefinition() == Fragment->CardDefinitionToTransfer;
			});

	if (!bHasCardToTransfer)
	{
		FinishEffect();
		return;
	}

	const ASHGameState* GameState = GetWorld()->GetGameState<ASHGameState>();
	checkf(IsValid(GameState), TEXT("Invalid SHGameState"));

	TArray<ASHHand*> Candidates;
	for (ASHHand* Candidate : GameState->GetParticipantHands())
	{
		if (IsValid(Candidate) && Candidate != ActivatingHand)
		{
			Candidates.Add(Candidate);
		}
	}

	if (Candidates.IsEmpty())
	{
		FinishEffect();
		return;
	}

	RequestParticipantSelection(Candidates, EPlayerSelectionPurpose::CardTransferRecipient);
}

void UTransferSpecifiedCardEffectTask::HandleParticipantSelected(ASHHand* SelectedHand)
{
	Recipient = SelectedHand;
	PlayActivationVFX();
	ResolveAfterPresentation();
}

void UTransferSpecifiedCardEffectTask::ResolveAbility()
{
	const UTransferCardEffectFragment* Fragment = Cast<UTransferCardEffectFragment>(
		UCardDefinition::FindFragmentByClass(
			GetCardA()->GetCardDefinition(),
			UTransferCardEffectFragment::StaticClass()));

	ASHGameMode* GameMode = GetTypedOuter<ASHGameMode>();
	if (IsValid(GameMode) && IsValid(Fragment))
	{
		bTransferredCard = GameMode->TransferCardToHand(
			GetActivatingPlayer()->GetHand(),
			Recipient,
			Fragment->CardDefinitionToTransfer);
	}

	FinishEffect();
}

void UCollectSelectedActivationPairEffectTask::StartEffect_Implementation()
{
	SetEffectSuccessful(false);
	const ASHGameState* GameState = GetWorld()->GetGameState<ASHGameState>();
	checkf(IsValid(GameState), TEXT("Invalid SHGameState"));

	TArray<ASHCard*> CandidateCards;
	for (APlayerState* PlayerState : GameState->PlayerArray)
	{
		const ASHPlayerState* PairOwner = Cast<ASHPlayerState>(PlayerState);
		const ASHHand* Hand = IsValid(PairOwner) ? PairOwner->GetHand() : nullptr;
		if (!IsValid(Hand))
		{
			continue;
		}

		for (const FActivatedPair& Pair : Hand->GetLogicalActivationPairs())
		{
			// Olga's own pair is collected normally when this effect finishes.
			if (Pair.CardA == GetCardA() || Pair.CardB == GetCardA())
			{
				continue;
			}

			if (IsValid(Pair.CardA) && IsValid(Pair.CardB) && Pair.State < EActivationPairState::VictoryPresentation)
			{
				CandidateCards.Add(Pair.CardA);
				CandidateCards.Add(Pair.CardB);
			}
		}
	}

	if (CandidateCards.IsEmpty() || !RequestActivationPairSelection(CandidateCards))
	{
		FinishEffect();
	}
}

void UCollectSelectedActivationPairEffectTask::HandleActivationPairSelected(
	ASHPlayerState* PairOwner, ASHCard* SelectedCardA, ASHCard* SelectedCardB)
{
	SelectedPairOwner = PairOwner;
	SelectedPairCardA = SelectedCardA;
	SelectedPairCardB = SelectedCardB;
	PlayActivationVFX();
	ResolveAfterPresentation();
}

void UCollectSelectedActivationPairEffectTask::ResolveAbility()
{
	ASHGameMode* GameMode = GetTypedOuter<ASHGameMode>();
	if (IsValid(GameMode) && IsValid(SelectedPairOwner))
	{
		ASHHand* Hand = SelectedPairOwner->GetHand();
		const FActivatedPair* Before = IsValid(Hand) ? Hand->FindActivationPair(SelectedPairCardA) : nullptr;
		const bool bEligible = Before && Before->State < EActivationPairState::VictoryPresentation &&
			IsValid(Before->CardA) && IsValid(Before->CardB);
		// MovePairToVictoryStack deliberately does not run the selected pair's effect.
		GameMode->MovePairToVictoryStack(SelectedPairOwner, SelectedPairCardA, SelectedPairCardB);
		const FActivatedPair* After = IsValid(Hand) ? Hand->FindActivationPair(SelectedPairCardA) : nullptr;
		SetEffectSuccessful(bEligible && (!After || After->State >= EActivationPairState::VictoryPresentation));
	}

	FinishEffect();
}
