// Fill out your copyright notice in the Description page of Project Settings.


#include "SeaHorse/Gameplay/Core/SHGameState.h"
#include "Kismet/GameplayStatics.h"
#include "SeaHorse/Gameplay/Core/SHPlayerController.h"
#include "SeaHorse/Gameplay/Core/SHPlayerState.h"
#include "SeaHorse/Gameplay/SHHand.h"
#include "Net/UnrealNetwork.h"

void ASHGameState::GetLifetimeReplicatedProps(TArray<FLifetimeProperty>& OutLifetimeProps) const
{
    Super::GetLifetimeReplicatedProps(OutLifetimeProps);

    DOREPLIFETIME(ASHGameState, InitialDealtCardCount);
    DOREPLIFETIME(ASHGameState, bMatchReady);
    DOREPLIFETIME(ASHGameState, CurrentPlayer);
    DOREPLIFETIME(ASHGameState, CurrentTurnPhase);
    DOREPLIFETIME(ASHGameState, FinishedMatch);
    DOREPLIFETIME(ASHGameState, ParticipantHands);
	DOREPLIFETIME(ASHGameState, bReactionPending);
	DOREPLIFETIME(ASHGameState, OptionalRules);
}

void ASHGameState::SetOptionalRules(const FSHOptionalRules& Rules)
{
	if (!HasAuthority()) { return; }
	OptionalRules = Rules;
	ForceNetUpdate();
}

void ASHGameState::SetReactionPending(bool bPending)
{
	check(HasAuthority());
	if (bReactionPending == bPending) { return; }
	bReactionPending = bPending;
	OnRep_ReactionPending();
	ForceNetUpdate();
}

void ASHGameState::OnRep_ReactionPending()
{
	// The phase does not change here. Refresh availability without rebroadcasting
	// a turn change, which would replay the Blueprint HUD's new-turn animation.
	ASHPlayerController* PC = Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController());
	ASHPlayerState* Player = IsValid(PC) ? PC->GetPlayerState<ASHPlayerState>() : nullptr;
	if (IsValid(PC) && PC->IsLocalController() && IsValid(Player))
	{
		if (ASHHand* VisualHand = PC->FindVisualHandForLogicalHand(Player->GetHand()))
		{
			VisualHand->RefreshPairActivationAvailability();
		}
	}
}

TArray<ASHHand*> ASHGameState::GetNPCHands() const
{
	TArray<ASHHand*> Result;
	for (ASHHand* Hand : ParticipantHands)
	{
		if (IsValid(Hand) && Hand->IsLogicalNPC()) Result.Add(Hand);
	}
	return Result;
}

int32 ASHGameState::GetParticipantCount() const
{
    return ParticipantHands.Num();
}

ASHHand* ASHGameState::FindParticipantHandBySeat(int32 SeatIndex) const
{
    for (ASHHand* Hand : ParticipantHands)
    {
        if (IsValid(Hand) && Hand->GetLayoutSeatIndex() == SeatIndex)
        {
            return Hand;
        }
    }
    return nullptr;
}

void ASHGameState::SetParticipantHands(const TArray<ASHHand*>& NewHands)
{
    checkf(HasAuthority(), TEXT("Participant hands can only be assigned on the server"));
    ParticipantHands = NewHands;
    OnRep_ParticipantHands();
    ForceNetUpdate();
}

void ASHGameState::OnRep_ParticipantHands()
{
    ASHPlayerController* PC = Cast<ASHPlayerController>(UGameplayStatics::GetPlayerController(this, 0));
    if (IsValid(PC) && PC->IsLocalController())
    {
        PC->TrySetupTableView();
    }
}

void ASHGameState::FinishGame(const TArray<FSHMatchResult>& Results, const TArray<ASHHand*>& AutomaticallyLosingNPCs)
{
    checkf(HasAuthority(), TEXT("FinishGame can only be called on the server"));

    if (FinishedMatch.bFinished)
    {
        return;
    }

    FinishedMatch.Results = Results;
    FinishedMatch.Results.StableSort([](const FSHMatchResult& A, const FSHMatchResult& B)
    {
        if (A.bAutomaticallyLost != B.bAutomaticallyLost)
        {
            return !A.bAutomaticallyLost;
        }

        if (A.bIsWinner != B.bIsWinner)
        {
            return A.bIsWinner;
        }

        return A.Points > B.Points;
    });
    FinishedMatch.AutomaticallyLosingNPCs = AutomaticallyLosingNPCs;
    FinishedMatch.bFinished = true;
    CurrentTurnPhase = ETurnPhase::None;

    OnRep_FinishedMatch();
    NotifyTurnStateChanged();
    OnTurnPhaseChanged();
    ForceNetUpdate();
}

void ASHGameState::OnRep_FinishedMatch()
{
    if (FinishedMatch.bFinished)
    {
        OnGameEnded.Broadcast();
    }
}

void ASHGameState::AddPlayerState(APlayerState* PlayerState)
{
    Super::AddPlayerState(PlayerState);

    UE_LOG(
        LogTemp,
        Warning,
        TEXT("[SH_INIT][%.3f][GS] AddPlayerState | Player=%s | PlayerArray=%d"),
        GetWorld()->GetTimeSeconds(),
        *GetNameSafe(PlayerState),
        PlayerArray.Num()
    );

    if (!bMatchReady)
    {
        return;
    }

    ASHPlayerController* PC =
        Cast<ASHPlayerController>(
            UGameplayStatics::GetPlayerController(this, 0)
        );

    if (IsValid(PC) && PC->IsLocalController())
    {
        PC->TrySetupTableView();
    }
}

void ASHGameState::SetMatchReady(bool bReady)
{
    checkf(HasAuthority(), TEXT("SetMatchReady can only be called on server"));

    bMatchReady = bReady;

    UE_LOG(LogTemp, Warning,
        TEXT("[SH_INIT][%.3f][GS] SetMatchReady=%d | InitialCards=%d"),
        GetWorld()->GetTimeSeconds(),
        bMatchReady,
        InitialDealtCardCount);

    HandleMatchReady();
}

void ASHGameState::OnRep_MatchReady()
{
    UE_LOG(LogTemp, Warning,
        TEXT("[SH_INIT][%.3f][GS] OnRep_MatchReady=%d | InitialCards=%d"),
        GetWorld()->GetTimeSeconds(),
        bMatchReady,
        InitialDealtCardCount);

    HandleMatchReady();
}

void ASHGameState::OnRep_CurrentPlayer()
{
    bReplicatedCurrentPlayerChanged = true;
}

void ASHGameState::OnRep_TurnPhase()
{
    bReplicatedTurnPhaseChanged = true;
}

void ASHGameState::PostRepNotifies()
{
    Super::PostRepNotifies();

    const bool bPlayerChanged = bReplicatedCurrentPlayerChanged;
    const bool bPhaseChanged = bReplicatedTurnPhaseChanged;
    bReplicatedCurrentPlayerChanged = false;
    bReplicatedTurnPhaseChanged = false;
    if (bPlayerChanged || bPhaseChanged)
    {
        // The HUD starts its turn animation from this event. Publish once
        // when both replicated fields are delivered in the same update.
        NotifyTurnStateChanged();
    }
    if (bPlayerChanged)
    {
        OnCurrentPlayerChanged();
    }
    if (bPhaseChanged)
    {
        OnTurnPhaseChanged();
    }
}

void ASHGameState::RefreshTurnPresentation()
{
    NotifyTurnStateChanged();
    OnCurrentPlayerChanged();
    OnTurnPhaseChanged();
}

void ASHGameState::SetCurrentPlayer(ASHPlayerState* PlayerState, TOptional<ETurnPhase> NewTurnPhase)
{
    checkf(HasAuthority(), TEXT("CurrentPlayer can only be changed by server"));
	// SetCurrentPlayer marks a turn start, also when only one human remains.
	if (IsValid(PlayerState))
	{
		for (ASHHand* Hand : GetParticipantHands())
		{
			if (!IsValid(Hand)) { continue; }
			for (const FActivatedPair& Pair : Hand->GetLogicalActivationPairs())
			{
				if (Pair.ActivationRetryBlockedUntilTurnOf == PlayerState)
				{
					Hand->FindActivationPair(Pair.CardA)->ActivationRetryBlockedUntilTurnOf = nullptr;
					Hand->ForceNetUpdate();
				}
			}
		}
	}

    CurrentPlayer = PlayerState;
    if (NewTurnPhase.IsSet())
    {
        CurrentTurnPhase = NewTurnPhase.GetValue();
    }

    NotifyTurnStateChanged();
    OnCurrentPlayerChanged();
    if (NewTurnPhase.IsSet())
    {
        OnTurnPhaseChanged();
    }
}

bool ASHGameState::IsCurrentPlayer(const ASHPlayerState* PlayerState) const
{
    
    return CurrentPlayer == PlayerState;
    
}

ASHPlayerState* ASHGameState::GetCurrentPlayer() const
{
    return CurrentPlayer;
}

ETurnPhase ASHGameState::GetTurnPhase() const
{
    return CurrentTurnPhase;
}

void ASHGameState::SetTurnPhase(ETurnPhase NewTurnPhase)
{
    checkf(HasAuthority(), TEXT("TurnPhase can only be changed by server"));

    CurrentTurnPhase = NewTurnPhase;

    NotifyTurnStateChanged();
    OnTurnPhaseChanged();
}

void ASHGameState::HandleMatchReady()
{

    if (!bMatchReady)
    {
        return;
    }

    ASHPlayerController* PC =Cast<ASHPlayerController>(UGameplayStatics::GetPlayerController(this, 0));

    if (!IsValid(PC) || !PC->IsLocalController())
    {
        return;
    }

    UE_LOG(LogTemp, Warning,
        TEXT("[SH_INIT][%.3f][GS] HandleMatchReady | LocalPC=%s"),
        GetWorld()->GetTimeSeconds(),
        *GetNameSafe(PC));

    PC->TrySetupTableView();
}

void ASHGameState::NotifyTurnStateChanged()
{
    APlayerController* LocalPC = GetWorld()->GetFirstPlayerController();

    if (!IsValid(LocalPC))
    {
        return;
    }

    ASHPlayerState* LocalPS =
        LocalPC->GetPlayerState<ASHPlayerState>();

    if (!IsValid(LocalPS))
    {
        return;
    }

    OnTurnStateChanged.Broadcast(CurrentPlayer, CurrentTurnPhase);
}
