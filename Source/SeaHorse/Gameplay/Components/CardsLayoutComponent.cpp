#include "SeaHorse/Gameplay/Components/CardsLayoutComponent.h"

#include "Components/SceneComponent.h"
#include "Components/SplineComponent.h"
#include "Kismet/KismetMathLibrary.h"
#include "SeaHorse/Gameplay/Cards/SHCard.h"
#include "SeaHorse/Gameplay/Core/SHPlayerController.h"
#include "SeaHorse/Gameplay/Core/SHPlayerState.h"
#include "UObject/UnrealType.h"

namespace
{
void InterpolateCardTransform(ASHCard* Card, const FTransform& Target, float DeltaTime)
{
	const FTransform& Current = Card->GetActorTransform();
	// Component transforms can normalize the target quaternion on assignment.
	if (Current.Equals(Target, UE_KINDA_SMALL_NUMBER)) { return; }
	// MoveComponent discards very small translation steps. Finish the last 0.1 mm
	// once rotation/scale have settled, instead of interpolating that tail forever.
	const bool bSettled = Current.TranslationEquals(Target, 0.01) &&
		Current.RotationEquals(Target, UE_KINDA_SMALL_NUMBER) && Current.Scale3DEquals(Target, UE_KINDA_SMALL_NUMBER);
	Card->SetActorTransform(bSettled ? Target : UKismetMathLibrary::TInterpTo(Current, Target, DeltaTime, 5.0f));
}
}

USHCardsLayoutComponent::USHCardsLayoutComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.bStartWithTickEnabled = true;
}

void USHCardsLayoutComponent::BeginPlay()
{
	Super::BeginPlay();
	OwningHand = Cast<ASHHand>(GetOwner());
}

void USHCardsLayoutComponent::TickComponent(float DeltaTime, ELevelTick TickType,
	FActorComponentTickFunction* ThisTickFunction)
{
	Super::TickComponent(DeltaTime, TickType, ThisTickFunction);
	MoveCardsToDesiredPositions(DeltaTime);
}

void USHCardsLayoutComponent::Initialize(const TArray<ASHCard*>& Cards, USplineComponent* Spline,
	USceneComponent* TableCenterDirection)
{
	OwnerSpline = Spline;
	TableCenterDirectionComponent = TableCenterDirection;
	bInitialized = IsValid(OwnerSpline);
	UpdateCardsPositions(Cards);

	for (const TPair<TObjectPtr<ASHCard>, FTransform>& Entry : CardsTransforms)
	{
		if (IsValid(Entry.Key))
		{
			Entry.Key->SetActorTransform(Entry.Value);
		}
	}
}

void USHCardsLayoutComponent::UpdateCardsPositions(const TArray<ASHCard*>& Cards)
{
}

void USHCardsLayoutComponent::MoveCardsToDesiredPositions(float DeltaTime)
{
}

void USHCardsLayoutComponent::UpdateSingleCardPosition(ASHCard* Card, int32 Index, int32 CardsAmount)
{
}

double USHCardsLayoutComponent::CalculateCardDistanceAtSpline(int32 CardsAmount, int32 ArrayIndex) const
{
	if (!IsValid(OwnerSpline))
	{
		return 0.0;
	}

	const double SplineLength = OwnerSpline->GetSplineLength();
	if (CardsAmount <= 1)
	{
		return SplineLength * 0.5;
	}

	const double ActualSpacing = FMath::Min(SplineLength / (CardsAmount - 1), PreferredCardSpacing);
	return ((SplineLength - ActualSpacing * (CardsAmount - 1)) * 0.5) + ActualSpacing * ArrayIndex;
}

void USHHandCardsLayoutComponent::UpdateCardsPositions(const TArray<ASHCard*>& Cards)
{
	if (!bInitialized || !IsValid(OwnerSpline))
	{
		return;
	}

	// Use the same retained cursor hit as Blueprint clicks and hover queries.
	ASHPlayerController* PC = GetWorld() ? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	ASHCard* HoveredCard = IsValid(PC) ? PC->GetHandCardUnderCursor() : nullptr;
	FocusedCardIndexValue = !bSuppressFocusedCardForTargeting && CanLayoutHandCard(HoveredCard)
		? Cards.IndexOfByKey(HoveredCard) : INDEX_NONE;
	SelectedCardIndexValue = GetSelectedCardIndex();
	if (SelectedCardIndexValue == INDEX_NONE) { SelectedCard.Reset(); }

	ASHCard* PreviewCard = nullptr;
	int32 PreviewInsertIndex = INDEX_NONE;
	const bool bShowDropPreview = GetExternalCardDropPreview(PreviewCard, PreviewInsertIndex);
	bSuppressFocusedCardPresentation = bShowDropPreview;
	const bool bOwnCardReorder = bShowDropPreview && IsValid(PreviewCard) &&
		PreviewCard->GetOwningHand() == OwningHand->GetRepresentedHand();

	CardsTransforms.Reset();
	CardsTransforms_WithNoOffsets.Reset();
	int32 CompactIndex = 0;
	for (int32 Index = 0; Index < Cards.Num(); ++Index)
	{
		if (IsValid(Cards[Index]) && Cards[Index] != DraggedCard)
		{
			const int32 SourceIndex = bOwnCardReorder ? CompactIndex : Index;
			const int32 LayoutIndex = bShowDropPreview && SourceIndex >= PreviewInsertIndex
				? SourceIndex + 1 : SourceIndex;
			const int32 LayoutCount = Cards.Num() + (bShowDropPreview && !bOwnCardReorder ? 1 : 0);
			UpdateSingleCardPosition(Cards[Index], LayoutIndex, LayoutCount);
			++CompactIndex;
		}
	}
}

void USHHandCardsLayoutComponent::MoveCardsToDesiredPositions(float DeltaTime)
{
	for (const TPair<TObjectPtr<ASHCard>, FTransform>& Entry : CardsTransforms)
	{
		ASHCard* Card = Entry.Key;
		if (CanLayoutHandCard(Card) && Card != DraggedCard && !IsLocallyDraggedCard(Card))
		{
			InterpolateCardTransform(Card, Entry.Value, DeltaTime);
		}
	}
}

bool USHHandCardsLayoutComponent::CanLayoutHandCard(const ASHCard* Card) const
{
	if (!IsValid(Card) || Card->GetCardZone() != ECardZone::Hand || !IsValid(OwningHand))
	{
		return false;
	}
	const ASHHand* RepresentedHand = OwningHand->GetRepresentedHand();
	return IsValid(RepresentedHand) && Card->GetOwningHand() == RepresentedHand;
}

bool USHHandCardsLayoutComponent::GetUnfocusedCardTransform(const ASHCard* Card, FTransform& OutTransform) const
{
	if (const FTransform* Transform = CardsTransforms_WithNoOffsets.Find(Card))
	{
		OutTransform = *Transform;
		return true;
	}
	return false;
}

bool USHHandCardsLayoutComponent::GetHoverReturnTransform(const ASHCard* Card, FTransform& OutTransform) const
{
	const FTransform* Target = CardsTransforms.Find(Card);
	// A selected card remains elevated intentionally and must keep its visible hit area.
	return IsValid(Card) && Target && GetUnfocusedCardTransform(Card, OutTransform) &&
		Target->Equals(OutTransform, 0.01) && !Card->GetActorTransform().Equals(OutTransform, 0.01);
}

FTransform USHHandCardsLayoutComponent::MakeFocusedCardTransform(const FTransform& BaseTransform) const
{
	FTransform Focused = BaseTransform;
	if (IsValid(TableCenterDirectionComponent))
	{
		Focused.AddToTranslation(TableCenterDirectionComponent->GetForwardVector() * ForwardFocusedOffser);
	}
	Focused.AddToTranslation(FVector(0.0, 0.0, FocusLiftHeight));
	Focused.SetScale3D(FVector(FocusCardScale));
	return Focused;
}

void USHHandCardsLayoutComponent::UpdateSingleCardPosition(ASHCard* Card, int32 Index, int32 CardsAmount)
{
	if (!IsValid(Card) || !IsValid(OwnerSpline))
	{
		return;
	}

	const double Distance = CalculateCardDistanceAtSpline(CardsAmount, Index) + CalculateFocusOffset(Index);
	FVector Location = OwnerSpline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World);
	FRotator Rotation = OwnerSpline->GetRotationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World);
	Location.Z += Index * CardDepthSpacing;
	Rotation.Yaw += 90.0;
	const FTransform BaseTransform(Rotation, Location, FVector::OneVector);
	CardsTransforms_WithNoOffsets.Add(Card, BaseTransform);

	const bool bIsFocused = !bSuppressFocusedCardPresentation &&
		!bSuppressFocusedCardForTargeting && Index == FocusedCardIndexValue;
	if (bIsFocused || Index == SelectedCardIndexValue)
	{
		CardsTransforms.Add(Card, MakeFocusedCardTransform(BaseTransform));
	}
	else
	{
		CardsTransforms.Add(Card, BaseTransform);
	}
}

double USHHandCardsLayoutComponent::CalculateFocusOffset(int32 Index) const
{
	if (bSuppressFocusedCardPresentation || bSuppressFocusedCardForTargeting ||
		FocusedCardIndexValue == INDEX_NONE ||
		Index == FocusedCardIndexValue)
	{
		return 0.0;
	}
	return Index < FocusedCardIndexValue ? -FocusSpreadDistance : FocusSpreadDistance;
}

void USHHandCardsLayoutComponent::SetFocusedCardIndex(int32 FocusedCardIndex)
{
	FocusedCardIndexValue = bSuppressFocusedCardForTargeting ? INDEX_NONE : FocusedCardIndex;
}

void USHHandCardsLayoutComponent::SetTargetingFocusSuppressed(bool bSuppressed)
{
	bSuppressFocusedCardForTargeting = bSuppressed;
	if (bSuppressed)
	{
		FocusedCardIndexValue = INDEX_NONE;
	}
}

void USHHandCardsLayoutComponent::SetSelectedCardIndex(int32 SelectedCardIndex)
{
	ASHHand* VisualHand = Cast<ASHHand>(GetOwner());
	ASHHand* LogicalHand = IsValid(VisualHand) ? VisualHand->GetRepresentedHand() : nullptr;
	const TArray<ASHCard*> Cards = IsValid(LogicalHand) ? LogicalHand->GetCards() : TArray<ASHCard*>();
	SelectedCard = Cards.IsValidIndex(SelectedCardIndex) ? Cards[SelectedCardIndex] : nullptr;
	SelectedCardIndexValue = GetSelectedCardIndex();
}

ASHCard* USHHandCardsLayoutComponent::GetSelectedCard() const
{
	ASHCard* Card = SelectedCard.Get();
	const ASHHand* VisualHand = Cast<ASHHand>(GetOwner());
	ASHHand* LogicalHand = IsValid(VisualHand) ? VisualHand->GetRepresentedHand() : nullptr;
	return IsValid(Card) && IsValid(LogicalHand) && !LogicalHand->IsLogicalNPC() &&
		Card->GetCardZone() == ECardZone::Hand && Card->GetOwningHand() == LogicalHand &&
		LogicalHand->ContainsCard(Card) ? Card : nullptr;
}

int32 USHHandCardsLayoutComponent::GetSelectedCardIndex() const
{
	ASHCard* Card = GetSelectedCard();
	return IsValid(Card) ? Card->GetOwningHand()->GetCards().IndexOfByKey(Card) : INDEX_NONE;
}

bool USHHandCardsLayoutComponent::AreCardsAtLayoutPositions(const TArray<ASHCard*>& Cards) const
{
	if (!bInitialized) { return true; }
	for (const ASHCard* Card : Cards)
	{
		const FTransform* Target = CardsTransforms.Find(Card);
		if (!IsValid(Card) || !Target || !Card->GetActorLocation().Equals(Target->GetLocation(), 0.5) ||
			!Card->GetActorQuat().Equals(Target->GetRotation(), 0.01) ||
			!Card->GetActorScale3D().Equals(Target->GetScale3D(), 0.01)) { return false; }
	}
	return true;
}

void USHHandCardsLayoutComponent::RemoveCardFromLayout(ASHCard* Card)
{
	CardsTransforms_WithNoOffsets.Remove(Card);
	CardsTransforms.Remove(Card);
}

void USHHandCardsLayoutComponent::SetDraggedCard(ASHCard* Card)
{
	ASHPlayerController* PC = GetWorld() ? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	const bool bLocalController = IsValid(PC) && PC->IsLocalController();
	if (bLocalController && PC->IsCardDragBlockedByProtection(Card))
	{
		return;
	}

	ASHCard* PreviousCard = DraggedCard;
	DraggedCard = Card;
	if (IsValid(Card)) { SetSelectedCardIndex(INDEX_NONE); }
	if (bLocalController)
	{
		if (IsValid(Card))
		{
			PC->BeginLocalCardDrag(Card);
		}
		else
		{
			PC->EndLocalCardDrag(PreviousCard);
		}
	}
}

void USHHandCardsLayoutComponent::SetDreggedCard(ASHCard* Card)
{
	SetDraggedCard(Card);
}

double USHHandCardsLayoutComponent::GetDistanceToLayout(const FVector& WorldLocation) const
{
	if (!IsValid(OwnerSpline))
	{
		return TNumericLimits<double>::Max();
	}
	return FVector::Dist(WorldLocation,
		OwnerSpline->FindLocationClosestToWorldLocation(WorldLocation, ESplineCoordinateSpace::World));
}

bool USHHandCardsLayoutComponent::GetExternalCardDropPreview(ASHCard*& OutDraggedCard, int32& OutInsertIndex)
{
	OutDraggedCard = nullptr;
	OutInsertIndex = INDEX_NONE;
	if (!IsValid(OwningHand) || OwningHand->IsNPC() || !IsValid(OwnerSpline))
	{
		PreviewTrackingCard = nullptr;
		StablePreviewInsertIndex = INDEX_NONE;
		return false;
	}

	ASHPlayerController* PC = GetWorld() ? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	ASHPlayerState* LocalPS = IsValid(PC) ? PC->GetPlayerState<ASHPlayerState>() : nullptr;
	if (!IsValid(PC) || !PC->IsLocalController() || OwningHand->GetRepresentedPlayerState() != LocalPS)
	{
		return false;
	}

	ASHCard* Card = PC->GetLocallyDraggedCard();
	ASHHand* TargetLogicalHand = OwningHand->GetRepresentedHand();
	if (!IsValid(Card) || !IsValid(TargetLogicalHand) || Card->GetCardZone() != ECardZone::Hand)
	{
		PreviewTrackingCard = nullptr;
		StablePreviewInsertIndex = INDEX_NONE;
		return false;
	}
	const bool bOwnCardReorder = Card->GetOwningHand() == TargetLogicalHand;
	if (bOwnCardReorder && !TargetLogicalHand->HasSeaHorseCard())
	{
		PreviewTrackingCard = nullptr;
		StablePreviewInsertIndex = INDEX_NONE;
		return false;
	}

	OutDraggedCard = Card;
	const int32 CurrentCardCount = TargetLogicalHand->GetCardCount() - (bOwnCardReorder ? 1 : 0);
	const int32 CandidateIndex = CalculateDropInsertIndex(Card, CurrentCardCount);
	if (PreviewTrackingCard != Card || StablePreviewInsertIndex < 0 ||
		StablePreviewInsertIndex > CurrentCardCount)
	{
		PreviewTrackingCard = Card;
		StablePreviewInsertIndex = CandidateIndex;
	}
	else if (CandidateIndex != StablePreviewInsertIndex)
	{
		const double InputKey = OwnerSpline->FindInputKeyClosestToWorldLocation(Card->GetActorLocation());
		const double DragDistance = OwnerSpline->GetDistanceAlongSplineAtSplineInputKey(InputKey);
		const double StableDistance = CalculateCardDistanceAtSpline(CurrentCardCount + 1, StablePreviewInsertIndex);
		const double CandidateDistance = CalculateCardDistanceAtSpline(CurrentCardCount + 1, CandidateIndex);
		if (FMath::Abs(DragDistance - CandidateDistance) + DropPreviewSwitchHysteresis <
			FMath::Abs(DragDistance - StableDistance))
		{
			StablePreviewInsertIndex = CandidateIndex;
		}
	}
	OutInsertIndex = StablePreviewInsertIndex;
	PC->UpdateLocalCardDropPreview(Card, OutInsertIndex, bOwnCardReorder);
	return OutInsertIndex != INDEX_NONE;
}

bool USHHandCardsLayoutComponent::IsLocallyDraggedCard(const ASHCard* Card) const
{
	const ASHPlayerController* PC = GetWorld()
		? Cast<ASHPlayerController>(GetWorld()->GetFirstPlayerController()) : nullptr;
	return IsValid(PC) && PC->IsLocalController() && PC->GetLocallyDraggedCard() == Card;
}

int32 USHHandCardsLayoutComponent::CalculateDropInsertIndex(const ASHCard* PreviewCard, int32 CurrentCardCount) const
{
	if (!IsValid(PreviewCard) || !IsValid(OwnerSpline))
	{
		return INDEX_NONE;
	}

	const double InputKey = OwnerSpline->FindInputKeyClosestToWorldLocation(PreviewCard->GetActorLocation());
	const double DragDistance = OwnerSpline->GetDistanceAlongSplineAtSplineInputKey(InputKey);
	int32 BestIndex = 0;
	double BestDistance = TNumericLimits<double>::Max();
	for (int32 CandidateIndex = 0; CandidateIndex <= CurrentCardCount; ++CandidateIndex)
	{
		const double CandidateDistance = CalculateCardDistanceAtSpline(CurrentCardCount + 1, CandidateIndex);
		const double Difference = FMath::Abs(CandidateDistance - DragDistance);
		if (Difference < BestDistance)
		{
			BestDistance = Difference;
			BestIndex = CandidateIndex;
		}
	}
	return BestIndex;
}

void USHHandCardsLayoutComponent::UpdateNPCCardsPositions(const TArray<ASHCard*>& Cards)
{
	if (!bInitialized || !IsValid(OwnerSpline))
	{
		return;
	}

	CardsTransforms.Reset();
	CardsTransforms_WithNoOffsets.Reset();
	const double Distance = OwnerSpline->GetSplineLength() * 0.5;
	const FVector SplineLocation = OwnerSpline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World);
	const FTransform OwnerTransform = GetOwner() ? GetOwner()->GetActorTransform() : FTransform::Identity;
	for (int32 Index = 0; Index < Cards.Num(); ++Index)
	{
		ASHCard* Card = Cards[Index];
		if (!IsValid(Card) || Card == DraggedCard)
		{
			continue;
		}
		FVector Location = SplineLocation;
		Location.Z += Index * CardDepthSpacing;
		FRotator Rotation = OwnerTransform.Rotator();
		Rotation.Yaw += 90.0;
		const FTransform Target(Rotation, Location, OwnerTransform.GetScale3D());
		CardsTransforms.Add(Card, Target);
		CardsTransforms_WithNoOffsets.Add(Card, Target);
	}
}

void USHHandCardsLayoutComponent::UpdateNPCCardsPositons(const TArray<ASHCard*>& Cards)
{
	UpdateNPCCardsPositions(Cards);
}

void USHActivatableCardsLayoutComponent::UpdateCardsPositions(const TArray<ASHCard*>& Cards)
{
	Pairs.SetNum(Cards.Num() / 2);
	for (int32 Index = 0; Index < Pairs.Num(); ++Index)
	{
		Pairs[Index] = FActivatedPair{Cards[Index * 2], Cards[Index * 2 + 1], false};
	}

	PairsTransform.Reset();
	for (int32 Index = 0; Index < Pairs.Num(); ++Index)
	{
		UpdatePairPositions(Pairs[Index], Index, Pairs.Num());
	}
}

void USHActivatableCardsLayoutComponent::MoveCardsToDesiredPositions(float DeltaTime)
{
	MovePairsToDesiredPositions(DeltaTime);
}

void USHActivatableCardsLayoutComponent::UpdatePairPositions(const FActivatedPair& Pair, int32 Index, int32 CardsAmount)
{
	if (!IsPairValid(Pair) || !IsValid(OwnerSpline))
	{
		return;
	}
	const double Distance = CalculateCardDistanceAtSpline(CardsAmount, Index);
	FVector Location = OwnerSpline->GetLocationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World);
	FRotator Rotation = OwnerSpline->GetRotationAtDistanceAlongSpline(Distance, ESplineCoordinateSpace::World);
	Location.Z += Index * CardDepthSpacing;
	Rotation.Yaw += 90.0;
	PairsTransform.Add(Pair, FTransform(Rotation, Location, FVector::OneVector));
}

void USHActivatableCardsLayoutComponent::MovePairsToDesiredPositions(float DeltaTime)
{
	for (const TPair<FActivatedPair, FTransform>& Entry : PairsTransform)
	{
		const FActivatedPair& Pair = Entry.Key;
		if (!IsPairValid(Pair) || !IsValid(OwningHand) || OwningHand->IsPairMovementBlocked())
		{
			continue;
		}
		const ASHHand* RepresentedHand = OwningHand->GetRepresentedHand();
		if (!IsValid(RepresentedHand) || Pair.CardA->GetOwningHand() != RepresentedHand ||
			Pair.CardB->GetOwningHand() != RepresentedHand ||
			Pair.CardA->GetCardZone() != ECardZone::Activation ||
			Pair.CardB->GetCardZone() != ECardZone::Activation)
		{
			continue;
		}

		FTransform CardATarget = Entry.Value;
		CardATarget.AddToTranslation(FVector(0.0, 0.0, 2.0));
		FTransform CardBTarget = Entry.Value;
		FRotator CardBRotation = CardBTarget.Rotator();
		CardBRotation.Yaw += 8.0;
		CardBTarget.SetRotation(CardBRotation.Quaternion());
		InterpolateCardTransform(Pair.CardA, CardATarget, DeltaTime);
		InterpolateCardTransform(Pair.CardB, CardBTarget, DeltaTime);

		if (FVector::Dist(Pair.CardA->GetActorLocation(), CardATarget.GetLocation()) <= 5.0 &&
			FVector::Dist(Pair.CardB->GetActorLocation(), CardBTarget.GetLocation()) <= 5.0)
		{
			// Finish interpolation at an exact transform so presentation code has a
			// deterministic moment at which card movement is complete on every client.
			if (!Pair.CardA->GetActorTransform().Equals(CardATarget, UE_KINDA_SMALL_NUMBER)) { Pair.CardA->SetActorTransform(CardATarget); }
			if (!Pair.CardB->GetActorTransform().Equals(CardBTarget, UE_KINDA_SMALL_NUMBER)) { Pair.CardB->SetActorTransform(CardBTarget); }
			SetCardActivatable(Pair.CardA, true);
			SetCardActivatable(Pair.CardB, true);
			OwningHand->NotifyPairSettled(Pair.CardA, Pair.CardB);
		}
	}
}

bool USHActivatableCardsLayoutComponent::IsPairValid(const FActivatedPair& Pair) const
{
	return IsValid(Pair.CardA) && IsValid(Pair.CardB);
}

void USHActivatableCardsLayoutComponent::SetCardActivatable(ASHCard* Card, bool bActivatable) const
{
	if (!IsValid(Card))
	{
		return;
	}
	for (TFieldIterator<FBoolProperty> It(Card->GetClass(), EFieldIterationFlags::IncludeSuper); It; ++It)
	{
		FBoolProperty* Property = *It;
		if (Property && (Property->GetName() == TEXT("IsActivatable?") ||
			Property->GetAuthoredName() == TEXT("IsActivatable?")))
		{
			Property->SetPropertyValue_InContainer(Card, bActivatable);
			return;
		}
	}
}
