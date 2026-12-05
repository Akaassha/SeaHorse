// Fill out your copyright notice in the Description page of Project Settings.

#pragma once

#include "CoreMinimal.h"
#include "UObject/Object.h"
#include "CardEffectTask.generated.h"

class ASHPlayerState;
class ASHCard;
class ASHHand;

UENUM(BlueprintType)
enum class EPlayerSelectionPurpose : uint8
{
    PlayerWhoWillDraw,
    PlayerToDrawFrom,
    PlayerToSkipTurn,
    CardTransferRecipient,
    CardTransferSource,
    ActivationZoneOwner,
    HandRevealTarget,
    HandComparisonTarget
};

UENUM(BlueprintType)
enum class ECardEffectPairDisposition : uint8
{
	MoveToVictoryStack,
	KeepOnTable,
	RemoveFromGame
};

/**
 * 
 */
UCLASS(Abstract, Blueprintable)
class SEAHORSE_API UCardEffectTask : public UObject
{
	GENERATED_BODY()
	
public:
    void Initialize(ASHPlayerState* InActivatingPlayer, ASHCard* InCardA, ASHCard* InCardB,
        FName InEffectPresentationId);

    UFUNCTION(BlueprintNativeEvent)
    void StartEffect();

    UFUNCTION(BlueprintCallable)
    void FinishEffect();

	/** Override for card abilities whose activating pair must remain on the table. */
	UFUNCTION(BlueprintNativeEvent, Category = "Card Effect")
	ECardEffectPairDisposition GetPairDisposition() const;
	virtual ECardEffectPairDisposition GetPairDisposition_Implementation() const;
	/** Whether the ability completed, independently of where its pair is disposed. */
	UFUNCTION(BlueprintNativeEvent, Category = "Card Effect")
	bool WasEffectSuccessful() const;
	virtual bool WasEffectSuccessful_Implementation() const;

	/** Report a gameplay outcome explicitly; starting presentation is not success. */
	UFUNCTION(BlueprintCallable, Category = "Card Effect")
	void SetEffectSuccessful(bool bSuccessful = true) { bHasExplicitEffectOutcome = true; bEffectSuccessful = bSuccessful; }

    void RequestPlayerSelection(const TArray<ASHPlayerState*>& Candidates, EPlayerSelectionPurpose Purpose);
    void RequestParticipantSelection(const TArray<ASHHand*>& Candidates, EPlayerSelectionPurpose Purpose);
    bool RequestActivationPairSelection(const TArray<ASHCard*>& CandidateCards);
    virtual void HandlePlayerSelected(ASHPlayerState* SelectedPlayer);
    virtual void HandleParticipantSelected(ASHHand* SelectedHand);
    virtual void HandleActivationPairSelected(ASHPlayerState* PairOwner, ASHCard* SelectedCardA, ASHCard* SelectedCardB);
    bool RequestHandCardSelection(const TArray<ASHCard*>& Candidates);
    virtual void HandleHandCardSelected(ASHCard* SelectedCard) {}
    virtual void HandleHandCardsSelected(const TArray<ASHCard*>& Cards, ASHHand*) { if (Cards.Num() == 1) { HandleHandCardSelected(Cards[0]); } }

    ASHPlayerState* GetActivatingPlayer() const { return ActivatingPlayer; }
    ASHCard* GetCardA() const { return CardA; }
    ASHCard* GetCardB() const { return CardB; }
    FName GetEffectPresentationId() const { return EffectPresentationId; }
	bool IsFinished() const { return bFinished; }
	/** Server teardown: invalidate delayed callbacks without resolving or consuming the pair. */
	virtual void AbandonEffect() { bFinished = true; }
	/** Only targeting before gameplay resolution can be cancelled without rollback. */
	bool CancelPendingTargetSelection();
	virtual bool RequiresTargetSelection() const { return false; }
	/** Deferred draw rules stay active for turn completion without owning the pair activation queue. */
	virtual bool BlocksNextPairActivation() const { return true; }
	virtual void RecordDrawnCard(ASHCard* Card) {}
	/** Notifies only draws performed by the ability, excluding the ordinary turn draw. */
	virtual void RecordAdditionalDrawnCard(ASHCard* Card) {}
	virtual int32 GetAdditionalDrawCount() const { return 1; }
	/** Time for moved cards to reach their first destination before a repeat starts. */
	virtual float GetRepeatPresentationDelay() const { return 0.0f; }
	bool IsRepeatedExecution() const { return bRepeatedExecution; }
	void SetRepeatedExecution() { bRepeatedExecution = true; CommitEffect(); }
	/** False keeps the draw sequence open while a mandatory return is selected. */
	virtual bool CompleteDrawSequence() { return true; }
	/** Called at activation for immediate effects, or after the final accepted target. */
	void PlayActivationVFX();
	void CommitEffect() { bGameplayCommitted = true; }

protected:
	/** Pauses after the final target is stored and before gameplay changes if a cancel reaction is available. */
	bool PauseForTargetedReaction();
	virtual void ResumeAfterTargetedReaction() {}

    UPROPERTY()
    TObjectPtr<ASHPlayerState> ActivatingPlayer;

    UPROPERTY()
    TObjectPtr<ASHCard> CardA;

    UPROPERTY()
    TObjectPtr<ASHCard> CardB;

    FName EffectPresentationId;
	bool bFinished = false;
	bool bActivationVFXStarted = false;
	bool bGameplayCommitted = false;
	bool bRepeatedExecution = false;
	bool bTargetedReactionPending = false;
	bool bTargetedReactionResolved = false;
	bool bHasExplicitEffectOutcome = false;
	bool bEffectSuccessful = false;

	friend class ASHGameMode;
};
