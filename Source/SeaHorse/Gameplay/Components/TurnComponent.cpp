#include "SeaHorse/Gameplay/Components/TurnComponent.h"

#include "SeaHorse/Gameplay/Cards/CardDefinition.h"
#include "SeaHorse/Gameplay/Cards/Fragments/CardActivationRulesFragment.h"
#include "SeaHorse/Gameplay/Cards/Fragments/CardEffectFragment.h"
#include "Gameplay/Cards/Fragments/CardReactionFragment.h"
#include "SeaHorse/Gameplay/Cards/SHCard.h"
#include "SeaHorse/Gameplay/Cards/Tasks/CardEffectTask.h"
#include "Gameplay/Cards/Tasks/NewCardEffectTasks.h"
#include "Gameplay/Cards/Tasks/ExtendedCardEffectTasks.h"
#include "Gameplay/Cards/Tasks/RevealHandEffectTask.h"
#include "SeaHorse/Gameplay/Core/SHPlayerController.h"
#include "SeaHorse/Gameplay/Core/SHPlayerState.h"
#include "SeaHorse/Gameplay/Core/SHGameMode.h"
#include "SeaHorse/Gameplay/SHHand.h"

UTurnComponent::UTurnComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void UTurnComponent::InitializeTurns(ASHPlayerState* StartingPlayer)
{
	CheckServerAuthority();

	checkf(IsValid(StartingPlayer), TEXT("Cannot initialize turns without a starting player"));

	ASHGameState* GameState = GetSHGameState();
	GameState->SetCurrentPlayer(StartingPlayer);
	bPairingActionUsed = false;
	GameState->SetTurnPhase(ETurnPhase::FirstPairing);
}

void UTurnComponent::CompleteCurrentPhase(ETurnPhaseEndReason Reason)
{
	CheckServerAuthority();

	ASHGameState* GameState = GetSHGameState();
	const ETurnPhase NextPhase = GetNextTurnPhase(GameState->GetTurnPhase(), Reason);

	if (NextPhase == ETurnPhase::None)
	{
		EndTurn();
		return;
	}

	EnterTurnPhase(NextPhase);
}

void UTurnComponent::SkipCurrentPhase(ASHPlayerState* RequestingPlayer)
{
	CheckServerAuthority();

	ASHGameState* GameState = GetSHGameState();
	if (GameState->bReactionPending) { return; }
	if (!IsValid(RequestingPlayer) || GameState->GetCurrentPlayer() != RequestingPlayer)
	{
		return;
	}

	const ETurnPhase CurrentPhase = GameState->GetTurnPhase();
	if (CurrentPhase != ETurnPhase::FirstPairing && CurrentPhase != ETurnPhase::SecondPairing)
	{
		return;
	}

	CompleteCurrentPhase(ETurnPhaseEndReason::PlayerSkipped);
}

bool UTurnComponent::CanActivatePair(ASHPlayerState* RequestingPlayer, const FActivatedPair& ActivatedPair) const
{
	return CanActivatePairForState(GetSHGameState(), RequestingPlayer, ActivatedPair);
}

bool UTurnComponent::CanActivatePairForState(const ASHGameState* GameState,
	const ASHPlayerState* RequestingPlayer, const FActivatedPair& ActivatedPair)
{
	if (!IsValid(RequestingPlayer) || !IsValid(ActivatedPair.CardA) ||
		!IsValid(ActivatedPair.CardB) || ActivatedPair.bActivated || ActivatedPair.bActivationQueued ||
		IsValid(ActivatedPair.ActivationRetryBlockedUntilTurnOf))
	{
		return false;
	}

	if (!IsValid(GameState) || GameState->IsGameEnded() || GameState->bReactionPending)
	{
		return false;
	}

	const bool bIsOwnTurn = GameState->CurrentPlayer == RequestingPlayer;
	const auto* Effect = Cast<UCardEffectFragment>(UCardDefinition::FindFragmentByClass(
		ActivatedPair.CardA->GetKnownCardDefinition(), UCardEffectFragment::StaticClass()));
	if (Effect && Effect->EffectTaskClass)
	{
		if (Effect->EffectTaskClass->IsChildOf(URevealHandEffectTask::StaticClass()))
		{
			const bool bHasTarget = GameState->GetParticipantHands().ContainsByPredicate([RequestingPlayer](ASHHand* Hand)
			{
				return IsValid(Hand) && Hand != RequestingPlayer->GetHand() &&
					Hand->GetCardCount() > 0 && !Hand->IsProtectedFromCardEffects();
			});
			if (!bHasTarget) { return false; }
		}
		if (Effect->EffectTaskClass->IsChildOf(UTransferSpecifiedCardEffectTask::StaticClass()))
		{
			const auto* Transfer = Cast<UTransferCardEffectFragment>(Effect);
			ASHHand* Hand = RequestingPlayer->GetHand();
			if (!Transfer || !Transfer->CardDefinitionToTransfer || !IsValid(Hand) ||
				!Hand->GetCards().ContainsByPredicate([Transfer](const ASHCard* Card)
				{
					return IsValid(Card) && Card->GetKnownCardDefinition() == Transfer->CardDefinitionToTransfer;
				})) { return false; }
		}
		if (Effect->EffectTaskClass->IsChildOf(URotateActivationZonesRightEffectTask::StaticClass()))
		{
			bool bHasOtherPair = false;
			for (ASHHand* Hand : GameState->GetParticipantHands())
			{
				if (!IsValid(Hand) || Hand->IsLogicalNPC()) { continue; }
				for (const FActivatedPair& Pair : Hand->GetLogicalActivationPairs())
				{
					if (Pair.CardA != ActivatedPair.CardA && Pair.CardB != ActivatedPair.CardA &&
						IsValid(Pair.CardA) && IsValid(Pair.CardB) && Pair.State < EActivationPairState::VictoryPresentation)
					{ bHasOtherPair = true; break; }
				}
				if (bHasOtherPair) { break; }
			}
			if (!bHasOtherPair) { return false; }
		}
	}
	// Reaction pairs are offered by the server, never activated by ordinary clicks.
	if (UCardDefinition::FindFragmentByClass(ActivatedPair.CardA->GetKnownCardDefinition(), UCardReactionFragment::StaticClass())) { return false; }
	const auto* PairFilter = Cast<UStoredPairFilterEffectFragment>(UCardDefinition::FindFragmentByClass(
		ActivatedPair.CardA->CardDefinition, UStoredPairFilterEffectFragment::StaticClass()));
	if (PairFilter)
	{
		bool bHasTarget = false;
		for (APlayerState* State : GameState->PlayerArray)
		{
			if (!PairFilter->GetEligibleCards(RequestingPlayer, Cast<ASHPlayerState>(State)).IsEmpty()) { bHasTarget = true; break; }
		}
		if (!bHasTarget) { return false; }
	}
	const UCardActivationRulesFragment* Rules = Cast<UCardActivationRulesFragment>(
		UCardDefinition::FindFragmentByClass(
			ActivatedPair.CardA->CardDefinition,
			UCardActivationRulesFragment::StaticClass()));

	if (!IsValid(Rules))
	{
		return bIsOwnTurn;
	}

	if (!Rules->bCanBeActivated)
	{
		return false;
	}

	switch (Rules->TurnRestriction)
	{
	case ECardActivationRules::OwnTurn:
		if (!bIsOwnTurn)
		{
			return false;
		}
		break;

	case ECardActivationRules::OutsideOwnTurn:
		if (bIsOwnTurn)
		{
			return false;
		}
		break;

	case ECardActivationRules::AnyTurn:
		break;
	}

	return Rules->AllowedPhases.IsEmpty() || Rules->AllowedPhases.Contains(GameState->GetTurnPhase());
}

bool UTurnComponent::CanDrawCard(ASHPlayerState* DrawingPlayer, ASHPlayerState* SourcePlayer) const
{
	if (!IsValid(SourcePlayer))
	{
		return false;
	}
	return CanDrawCardFromHand(DrawingPlayer, SourcePlayer->GetHand());
}

bool UTurnComponent::CanDrawCardFromHand(ASHPlayerState* DrawingPlayer, ASHHand* SourceHand) const
{
	if (bWaitingForDrawReturn) { return false; }
	if (!IsValid(DrawingPlayer) || !IsValid(SourceHand) || DrawingPlayer->GetHand() == SourceHand)
	{
		return false;
	}

	const ASHGameState* GameState = GetSHGameState();
	if (GameState->IsGameEnded() || GameState->bReactionPending || GameState->GetCurrentPlayer() != DrawingPlayer)
	{
		return false;
	}
	if (SourceHand->IsProtectedFromCardEffects()) { return false; }

	const ETurnPhase Phase = GameState->GetTurnPhase();
	if (Phase != ETurnPhase::FirstPairing && Phase != ETurnPhase::DrawCard)
	{
		return false;
	}

	if (SourceHand->GetCardCount() <= 0)
	{
		return false;
	}

	if (bWaitingForAdditionalDraw)
	{
		if (DrawingPlayer != AdditionalDrawPlayer || !IsValid(FirstDrawSourceHand))
		{
			return false;
		}

		return AdditionalDrawSourceRule == EAdditionalDrawSourceRule::SamePlayer
			? SourceHand == FirstDrawSourceHand
			: SourceHand != FirstDrawSourceHand;
	}

	if (ASHHand* ForcedSourceHand = GetFirstForcedDrawSourceHand(DrawingPlayer))
	{
		if (SourceHand != ForcedSourceHand)
		{
			return false;
		}
	}

	if (DrawingPlayer == AdditionalDrawPlayer)
	{
		// The first draw remains legal even when no second source will be
		// available afterwards. In that case the effect is completed after
		// the first card has actually been drawn.
		return true;
	}

	return true;
}

void UTurnComponent::HandleCardDrawn(ASHPlayerState* DrawingPlayer, ASHPlayerState* SourcePlayer)
{
	checkf(IsValid(SourcePlayer), TEXT("Invalid card draw source"));
	HandleCardDrawnFromHand(DrawingPlayer, SourcePlayer->GetHand());
}

void UTurnComponent::HandleCardDrawnFromHand(ASHPlayerState* DrawingPlayer, ASHHand* SourceHand, ASHCard* DrawnCard)
{
	CheckServerAuthority();
	checkf(IsValid(DrawingPlayer) && IsValid(SourceHand), TEXT("Invalid card draw notification"));
	if (IsValid(AdditionalDrawEffectTask)) { AdditionalDrawEffectTask->RecordDrawnCard(DrawnCard); }

	if (bWaitingForAdditionalDraw)
	{
		if (IsValid(AdditionalDrawEffectTask)) { AdditionalDrawEffectTask->RecordAdditionalDrawnCard(DrawnCard); }
		ClearDrawGuidance(DrawingPlayer);
		if (--RemainingSequenceDraws > 0) { BeginWaitingForAdditionalDraw(); return; }
		FinishAdditionalDraw();
		return;
	}

	if (FForcedDrawSourceQueue* ForcedQueue = ForcedDrawSources.Find(DrawingPlayer))
	{
		if (!ForcedQueue->Sources.IsEmpty())
		{
			ForcedQueue->Sources.RemoveAt(0);
		}

		if (ForcedQueue->Sources.IsEmpty())
		{
			ForcedDrawSources.Remove(DrawingPlayer);
		}
	}

	FirstDrawSourceHand = SourceHand;
	FirstDrawnCard = DrawnCard;
	if (DrawingPlayer == AdditionalDrawPlayer)
	{
		BeginWaitingForAdditionalDraw();
		return;
	}

	ClearDrawGuidance(DrawingPlayer);
	CompleteCurrentPhase(ETurnPhaseEndReason::CardDrawn);
}

void UTurnComponent::FinishAdditionalDraw()
{
	CheckServerAuthority();
	ClearDrawGuidance(AdditionalDrawPlayer);
	UCardEffectTask* CompletedEffectTask = AdditionalDrawEffectTask;
	if (IsValid(CompletedEffectTask) && !CompletedEffectTask->CompleteDrawSequence())
	{
		bWaitingForDrawReturn = true;
		return;
	}
	bWaitingForDrawReturn = false;
	if (IsValid(CompletedEffectTask))
	{
		CompletedEffectTask->FinishEffect();
	}

	if (!PendingAdditionalDraws.IsEmpty())
	{
		const FPendingAdditionalDraw NextDraw = PendingAdditionalDraws[0];
		PendingAdditionalDraws.RemoveAt(0);
		AdditionalDrawPlayer = NextDraw.Player;
		AdditionalDrawEffectTask = NextDraw.EffectTask;
		AdditionalDrawSourceRule = NextDraw.SourceRule;
		RemainingSequenceDraws = IsValid(AdditionalDrawEffectTask) ? AdditionalDrawEffectTask->GetAdditionalDrawCount() : 1;
		if (IsValid(AdditionalDrawEffectTask) && !AdditionalDrawEffectTask->IsRepeatedExecution()) { AdditionalDrawEffectTask->RecordDrawnCard(FirstDrawnCard); }
		BeginWaitingForAdditionalDraw();
		return;
	}

	AdditionalDrawPlayer = nullptr;
	// Keep the original draw source until turn end: another queued pair may start after its animation.
	AdditionalDrawEffectTask = nullptr;
	bWaitingForAdditionalDraw = false;
	EnterTurnPhase(ETurnPhase::SecondPairing);
	TryCompleteDeferredEndTurn();
}

void UTurnComponent::BeginWaitingForAdditionalDraw()
{
	bWaitingForAdditionalDraw = true;
	TArray<ASHPlayerState*> ValidSources;
	TArray<ASHHand*> ValidSourceHands;

	for (APlayerState* PlayerState : GetSHGameState()->PlayerArray)
	{
		ASHPlayerState* Candidate = Cast<ASHPlayerState>(PlayerState);
		if (CanDrawCard(AdditionalDrawPlayer, Candidate))
		{
			ValidSources.Add(Candidate);
			ValidSourceHands.Add(Candidate->GetHand());
		}
	}
	for (ASHHand* NPCHand : GetSHGameState()->GetNPCHands())
	{
		if (CanDrawCardFromHand(AdditionalDrawPlayer, NPCHand))
		{
			ValidSourceHands.Add(NPCHand);
		}
	}

	if (ValidSourceHands.IsEmpty())
	{
		UE_LOG(LogTemp, Log,
			TEXT("[SH_ADDITIONAL_DRAW] No valid source; completing queued effect without a draw"));
		FinishAdditionalDraw();
		return;
	}

	ASHPlayerController* Controller = Cast<ASHPlayerController>(AdditionalDrawPlayer->GetOwner());
	if (IsValid(Controller))
	{
		const ECardDrawGuidanceType GuidanceType =
			AdditionalDrawSourceRule == EAdditionalDrawSourceRule::SamePlayer
			? ECardDrawGuidanceType::AdditionalFromSamePlayer
			: ECardDrawGuidanceType::AdditionalFromDifferentPlayer;
		Controller->ClientUpdateCardDrawGuidance(ValidSources, GuidanceType);
		Controller->ClientSetGuidedDrawHands(ValidSourceHands);
	}
}

void UTurnComponent::ScheduleAdditionalDraw(
	UCardEffectTask* EffectTask,
	ASHPlayerState* PlayerState,
	EAdditionalDrawSourceRule SourceRule)
{
	CheckServerAuthority();
	checkf(IsValid(EffectTask), TEXT("Cannot schedule an additional draw without its effect task"));
	checkf(IsValid(PlayerState), TEXT("Cannot schedule a draw for an invalid player"));
	checkf(GetSHGameState()->GetCurrentPlayer() == PlayerState, TEXT("Additional draw must target the current player"));
	if (!IsValid(AdditionalDrawPlayer))
	{
		AdditionalDrawPlayer = PlayerState;
		AdditionalDrawEffectTask = EffectTask;
		AdditionalDrawSourceRule = SourceRule;
		RemainingSequenceDraws = EffectTask->GetAdditionalDrawCount();
		if (!EffectTask->IsRepeatedExecution()) { EffectTask->RecordDrawnCard(FirstDrawnCard); }
		if (IsValid(FirstDrawSourceHand))
		{
			EnterTurnPhase(ETurnPhase::DrawCard);
			BeginWaitingForAdditionalDraw();
		}
		else if (GetSHGameState()->GetTurnPhase() == ETurnPhase::SecondPairing)
		{
			// No initial draw happened this turn, so there is no source to repeat or exclude.
			FinishAdditionalDraw();
		}
		return;
	}

	FPendingAdditionalDraw& Pending = PendingAdditionalDraws.AddDefaulted_GetRef();
	Pending.EffectTask = EffectTask;
	Pending.Player = PlayerState;
	Pending.SourceRule = SourceRule;
	UE_LOG(LogTemp, Log, TEXT("[SH_ADDITIONAL_DRAW] Queued effect; pending count=%d"), PendingAdditionalDraws.Num());
}

void UTurnComponent::SetForcedDrawSource(ASHPlayerState* DrawingPlayer, ASHPlayerState* SourcePlayer)
{
	SetForcedDrawSourceHand(DrawingPlayer, IsValid(SourcePlayer) ? SourcePlayer->GetHand() : nullptr);
}

void UTurnComponent::SetForcedDrawSourceHand(ASHPlayerState* DrawingPlayer, ASHHand* SourceHand)
{
	CheckServerAuthority();
	checkf(IsValid(DrawingPlayer) && IsValid(SourceHand) && DrawingPlayer->GetHand() != SourceHand,
		TEXT("Invalid forced draw participants"));

	ForcedDrawSources.FindOrAdd(DrawingPlayer).Sources.Add(SourceHand);
	SourceHand->OnHandCardsChanged.AddUniqueDynamic(this, &ThisClass::HandleForcedSourceCardsChanged);
	UpdateForcedDrawGuidance(DrawingPlayer);
}

void UTurnComponent::ScheduleSkippedTurn(ASHPlayerState* PlayerState)
{
	CheckServerAuthority();
	checkf(IsValid(PlayerState), TEXT("Cannot skip a turn for an invalid player"));

	++PendingSkippedTurns.FindOrAdd(PlayerState);
	UE_LOG(LogTemp, Log, TEXT("[SH_SKIP_TURN] Scheduled one skip for %s; pending=%d"),
		*GetNameSafe(PlayerState), PendingSkippedTurns.FindChecked(PlayerState));
}

ETurnPhase UTurnComponent::GetNextTurnPhase_Implementation(
	ETurnPhase CurrentPhase,
	ETurnPhaseEndReason Reason) const
{
	switch (CurrentPhase)
	{
	case ETurnPhase::FirstPairing:
		return Reason == ETurnPhaseEndReason::CardDrawn
			? ETurnPhase::SecondPairing
			: ETurnPhase::DrawCard;

	case ETurnPhase::DrawCard:
		return ETurnPhase::SecondPairing;

	case ETurnPhase::SecondPairing:
	case ETurnPhase::None:
	default:
		return ETurnPhase::None;
	}
}

ASHPlayerState* UTurnComponent::ChooseNextPlayer_Implementation(ASHPlayerState* CurrentPlayer) const
{
	checkf(IsValid(CurrentPlayer), TEXT("Invalid current player"));

	ASHGameState* GameState = GetSHGameState();
	const int32 ParticipantCount = GameState->GetParticipantCount();
	checkf(ParticipantCount > 0, TEXT("Cannot choose the next player without participants"));

	// Seats can contain NPCs and human seat indices are therefore not
	// necessarily contiguous. Walk clockwise through every table seat and
	// return the next human; NPC turns are skipped entirely.
	for (int32 Offset = 1; Offset <= ParticipantCount; ++Offset)
	{
		const int32 CandidateSeat = (CurrentPlayer->GetSeatIndex() + Offset) % ParticipantCount;
		for (APlayerState* PlayerState : GameState->PlayerArray)
		{
			ASHPlayerState* SHPlayerState = Cast<ASHPlayerState>(PlayerState);
			if (IsValid(SHPlayerState) && SHPlayerState->GetSeatIndex() == CandidateSeat)
			{
				return SHPlayerState;
			}
		}
	}

	return nullptr;
}

void UTurnComponent::EndTurn()
{
	checkf(!bWaitingForAdditionalDraw, TEXT("Cannot end turn while an additional draw is pending"));
	if (HasTurnTransitionBlockers())
	{
		bEndTurnRequested = true;
		const ASHGameMode* BlockingGameMode = GetWorld()->GetAuthGameMode<ASHGameMode>();
		UE_LOG(LogTemp, Log,
			TEXT("[SH_TURN_QUEUE] Deferring end turn: pairs=%d named=%d activeTasks=%d"),
			PendingPairSettlements.Num(), NamedTurnTransitionBlocks.Num(),
			IsValid(BlockingGameMode) && BlockingGameMode->HasActiveEffectTasks());
		return;
	}
	bEndTurnRequested = false;

	ASHGameMode* GameMode = GetWorld()->GetAuthGameMode<ASHGameMode>();
	if (IsValid(GameMode) && GameMode->TryFinishGame())
	{
		return;
	}

	ASHGameState* GameState = GetSHGameState();
	ASHPlayerState* CurrentPlayer = GameState->GetCurrentPlayer();
	checkf(IsValid(CurrentPlayer), TEXT("Cannot end a turn without a current player"));

	ASHPlayerState* NextPlayer = ChooseNextPlayer(CurrentPlayer);
	checkf(IsValid(NextPlayer), TEXT("ChooseNextPlayer returned an invalid player"));

	while (int32* SkipCount = PendingSkippedTurns.Find(NextPlayer))
	{
		UE_LOG(LogTemp, Log,
			TEXT("[SH_SKIP_TURN] Skipping turn for %s; pending skips before consume: %d"),
			*GetNameSafe(NextPlayer),
			*SkipCount);

		--(*SkipCount);
		if (*SkipCount <= 0)
		{
			PendingSkippedTurns.Remove(NextPlayer);
		}

		NextPlayer = ChooseNextPlayer(NextPlayer);
		checkf(IsValid(NextPlayer), TEXT("ChooseNextPlayer returned an invalid player while skipping turns"));
	}

	FirstDrawSourceHand = nullptr;
	FirstDrawnCard = nullptr;
	if (IsValid(GameMode)) { GameMode->ExpirePanchoBoosts(); }
	for (ASHHand* Hand : GameState->GetParticipantHands())
	{
		if (!IsValid(Hand)) { continue; }
		for (const FActivatedPair& Pair : Hand->GetLogicalActivationPairs())
		{
			if (Pair.bDoubleEffectThisTurn) { Hand->FindActivationPair(Pair.CardA)->bDoubleEffectThisTurn = false; Hand->ForceNetUpdate(); }
		}
	}
	GameState->SetCurrentPlayer(NextPlayer);
	NextPlayer->SetProtectedFromCardEffects(false);
	bPairingActionUsed = false;
	GameState->SetTurnPhase(ETurnPhase::FirstPairing);
}

void UTurnComponent::RegisterPendingPairSettlement(ASHCard* CardA, ASHCard* CardB)
{
	CheckServerAuthority();
	if (GetNetMode() == NM_DedicatedServer || !IsValid(CardA) || !IsValid(CardB))
	{
		return;
	}
	PendingPairSettlements.AddUnique(FActivatedPair{CardA, CardB, false});
}

void UTurnComponent::NotifyPairSettled(ASHCard* CardA, ASHCard* CardB)
{
	CheckServerAuthority();
	PendingPairSettlements.Remove(FActivatedPair{CardA, CardB, false});
	if (ASHGameMode* GameMode = GetWorld()->GetAuthGameMode<ASHGameMode>())
	{
		GameMode->NotifyActivationPairSettled(CardA, CardB);
	}
	TryCompleteDeferredEndTurn();
}

void UTurnComponent::NotifyEffectTaskFinished()
{
	CheckServerAuthority();
	TryCompleteDeferredEndTurn();
}

void UTurnComponent::NotifyPairLeftActivationZone(ASHCard* CardA, ASHCard* CardB)
{
	CheckServerAuthority();
	// Release only this movement barrier, without replaying the pair-settled
	// presentation or making a pair in the victory stack ready for activation.
	PendingPairSettlements.Remove(FActivatedPair{CardA, CardB, false});
	TryCompleteDeferredEndTurn();
}

void UTurnComponent::BeginTurnTransitionBlock(FName EffectId)
{
	CheckServerAuthority();
	if (!EffectId.IsNone())
	{
		++NamedTurnTransitionBlocks.FindOrAdd(EffectId);
	}
}

void UTurnComponent::FinishTurnTransitionBlock(FName EffectId)
{
	CheckServerAuthority();
	if (int32* Count = NamedTurnTransitionBlocks.Find(EffectId))
	{
		if (--(*Count) <= 0)
		{
			NamedTurnTransitionBlocks.Remove(EffectId);
		}
	}
	if (ASHGameMode* GameMode = GetWorld()->GetAuthGameMode<ASHGameMode>())
	{
		GameMode->FlushCompletedEffectPairs();
	}
	TryCompleteDeferredEndTurn();
}

bool UTurnComponent::HasTurnTransitionBlockers() const
{
	const ASHGameMode* GameMode = GetWorld()->GetAuthGameMode<ASHGameMode>();
	return bWaitingForAdditionalDraw || !PendingPairSettlements.IsEmpty() || !NamedTurnTransitionBlocks.IsEmpty() ||
		(IsValid(GameMode) && GameMode->HasActiveEffectTasks());
}

void UTurnComponent::TryCompleteDeferredEndTurn()
{
	if (ASHGameMode* GameMode = GetWorld()->GetAuthGameMode<ASHGameMode>())
	{
		GameMode->RemoveOrphanedRatfolkAutomatically();
	}
	if (bEndTurnRequested && !HasTurnTransitionBlockers())
	{
		EndTurn();
	}
}

void UTurnComponent::EnterTurnPhase(ETurnPhase NewPhase)
{
	if (NewPhase == ETurnPhase::FirstPairing || NewPhase == ETurnPhase::SecondPairing)
	{
		bPairingActionUsed = false;
	}

	GetSHGameState()->SetTurnPhase(NewPhase);

	if (NewPhase == ETurnPhase::FirstPairing || NewPhase == ETurnPhase::DrawCard)
	{
		UpdateForcedDrawGuidance(GetSHGameState()->GetCurrentPlayer());
	}
}

void UTurnComponent::UpdateForcedDrawGuidance(ASHPlayerState* DrawingPlayer)
{
	const ASHGameState* GameState = GetSHGameState();
	const ETurnPhase Phase = GameState->GetTurnPhase();
	if (!IsValid(DrawingPlayer) || GameState->GetCurrentPlayer() != DrawingPlayer ||
		(Phase != ETurnPhase::FirstPairing && Phase != ETurnPhase::DrawCard))
	{
		return;
	}

	FForcedDrawSourceQueue* ForcedQueue = ForcedDrawSources.Find(DrawingPlayer);
	while (ForcedQueue && !ForcedQueue->Sources.IsEmpty())
	{
		ASHHand* CandidateHand = ForcedQueue->Sources[0];
		if (IsValid(CandidateHand) && CandidateHand->GetCardCount() > 0)
		{
			break;
		}

		ForcedQueue->Sources.RemoveAt(0);
	}

	if (ForcedQueue && ForcedQueue->Sources.IsEmpty())
	{
		ForcedDrawSources.Remove(DrawingPlayer);
		ForcedQueue = nullptr;
	}

	ASHHand* ForcedHand = ForcedQueue ? ForcedQueue->Sources[0].Get() : nullptr;

	if (!IsValid(ForcedHand) || ForcedHand->GetCardCount() <= 0)
	{
		ClearDrawGuidance(DrawingPlayer);
		return;
	}

	ASHPlayerController* Controller = Cast<ASHPlayerController>(DrawingPlayer->GetOwner());
	if (IsValid(Controller))
	{
		TArray<ASHPlayerState*> ValidSources;
		for (APlayerState* State : GameState->PlayerArray)
		{
			ASHPlayerState* Candidate = Cast<ASHPlayerState>(State);
			if (IsValid(Candidate) && Candidate->GetHand() == ForcedHand)
			{
				ValidSources.Add(Candidate);
				break;
			}
		}
		Controller->ClientUpdateCardDrawGuidance(
			ValidSources,
			ECardDrawGuidanceType::ForcedSelectedPlayer);
		Controller->ClientSetGuidedDrawHands({ForcedHand});
	}
}

void UTurnComponent::HandleForcedSourceCardsChanged(int32 CardCount)
{
	if (!ForcedDrawSources.IsEmpty())
	{
		ASHPlayerState* CurrentPlayer = GetSHGameState()->GetCurrentPlayer();
		if (ForcedDrawSources.Contains(CurrentPlayer) && !GetFirstForcedDrawSourceHand(CurrentPlayer))
		{
			// Do not consume the queue here: RemoveCard broadcasts before the draw
			// notification, which must consume exactly one queued effect.
			ClearDrawGuidance(CurrentPlayer);
		}
		else if (ForcedDrawSources.Contains(CurrentPlayer))
		{
			UpdateForcedDrawGuidance(CurrentPlayer);
		}
	}
}

ASHHand* UTurnComponent::GetFirstForcedDrawSourceHand(const ASHPlayerState* DrawingPlayer) const
{
	const FForcedDrawSourceQueue* ForcedQueue = ForcedDrawSources.Find(DrawingPlayer);
	ASHHand* Source = ForcedQueue && !ForcedQueue->Sources.IsEmpty() ? ForcedQueue->Sources[0].Get() : nullptr;
	return IsValid(Source) && Source->GetCardCount() > 0 ? Source : nullptr;
}

void UTurnComponent::ClearDrawGuidance(ASHPlayerState* DrawingPlayer)
{
	ASHPlayerController* Controller = IsValid(DrawingPlayer)
		? Cast<ASHPlayerController>(DrawingPlayer->GetOwner())
		: nullptr;

	if (IsValid(Controller))
	{
		Controller->ClientUpdateCardDrawGuidance({}, ECardDrawGuidanceType::None);
		Controller->ClientSetGuidedDrawHands({});
	}
}

ASHGameState* UTurnComponent::GetSHGameState() const
{
	ASHGameState* GameState = GetWorld()->GetGameState<ASHGameState>();
	checkf(IsValid(GameState), TEXT("Invalid SHGameState"));
	return GameState;
}

void UTurnComponent::CheckServerAuthority() const
{
	checkf(GetOwner() && GetOwner()->HasAuthority(), TEXT("Turns can only be controlled on the server"));
}
