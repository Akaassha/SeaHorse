#pragma once

#include "CoreMinimal.h"
#include "Gameplay/Cards/Tasks/ExtendedCardEffectTasks.h"
#include "ExpansionCardEffectTasks.generated.h"

UCLASS()
class SEAHORSE_API UExchangeHandCardsEffectTask : public UResolvedCardEffectTask
{
	GENERATED_BODY()
public:
	virtual bool RequiresTargetSelection() const override { return true; }
	virtual void StartEffect_Implementation() override;
	virtual void HandleHandCardsSelected(const TArray<ASHCard*>& Cards, ASHHand* SelectedParticipant) override;
	virtual void HandleParticipantSelected(ASHHand* Hand) override;
	virtual ECardEffectPairDisposition GetPairDisposition_Implementation() const override
	{ return bTransferred ? ECardEffectPairDisposition::MoveToVictoryStack : ECardEffectPairDisposition::KeepOnTable; }
	virtual bool WasEffectSuccessful_Implementation() const override { return bTransferred && RemainingDraws == 0; }
protected:
	virtual void ResolveAbility() override;
private:
	TArray<ASHHand*> GetRecipientCandidates() const;
	void RequestNextDraw();
	UPROPERTY() TArray<TObjectPtr<ASHCard>> OfferedCards;
	UPROPERTY() TObjectPtr<ASHHand> Recipient;
	int32 RemainingDraws = 0;
	bool bTransferred = false;
};

UCLASS()
class SEAHORSE_API UProtectUntilNextTurnEffectTask : public UResolvedCardEffectTask
{
	GENERATED_BODY()
public:
	virtual void StartEffect_Implementation() override { ResolveAfterPresentation(); }
protected:
	virtual void ResolveAbility() override;
};

UCLASS()
class SEAHORSE_API UDoubleStoredPairEffectTask : public UResolvedCardEffectTask
{
	GENERATED_BODY()
public:
	virtual bool RequiresTargetSelection() const override { return true; }
	virtual void StartEffect_Implementation() override;
	virtual void HandleActivationPairSelected(ASHPlayerState* Owner, ASHCard* A, ASHCard* B) override;
	virtual ECardEffectPairDisposition GetPairDisposition_Implementation() const override
	{ return ECardEffectPairDisposition::KeepOnTable; }
	virtual bool WasEffectSuccessful_Implementation() const override { return bApplied; }
protected:
	virtual void ResolveAbility() override;
private:
	TArray<ASHCard*> GetCandidates() const;
	UPROPERTY() TObjectPtr<ASHCard> SelectedCard;
	bool bApplied = false;
};
