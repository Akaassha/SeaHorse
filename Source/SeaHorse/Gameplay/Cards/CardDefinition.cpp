#include "SeaHorse/Gameplay/Cards/CardDefinition.h"
#include "Gameplay/Cards/Fragments/CardEffectFragment.h"
#include "SeaHorse/Gameplay/Cards/Fragments/CardFragment.h"

bool UCardDefinition::CanReceivePanchoBoost(TSubclassOf<UCardDefinition> Definition)
{
	if (!Definition) { return false; }
	// Fimarik currently shares BP_DefaultCardEffect with other definitions. This
	// restriction belongs to the card identity, not to that shared task class.
	static const FSoftClassPath Fimarik(TEXT("/Game/SeaHorse/Cards/Definitions/Card_Fimarik.Card_Fimarik_C"));
	for (const UClass* Class = Definition.Get(); Class; Class = Class->GetSuperClass())
	{
		if (FSoftClassPath(Class) == Fimarik) { return false; }
	}
	return true;
}

bool UCardDefinition::ArePairDefinitionsCompatible(TSubclassOf<UObject> A, TSubclassOf<UObject> B)
{
	if (!A || !B || !A->IsChildOf(StaticClass()) || !B->IsChildOf(StaticClass())) { return false; }
	const auto* RulesA = Cast<UImmediateVictoryPairFragment>(FindFragmentByClass(A.Get(), UImmediateVictoryPairFragment::StaticClass()));
	const auto* RulesB = Cast<UImmediateVictoryPairFragment>(FindFragmentByClass(B.Get(), UImmediateVictoryPairFragment::StaticClass()));
	if (RulesA || RulesB)
	{
		return (!RulesA || RulesA->AllowedPartners.Contains(FSoftClassPath(B.Get()))) &&
			(!RulesB || RulesB->AllowedPartners.Contains(FSoftClassPath(A.Get())));
	}
	return A == B;
}

const UCardFragment* UCardDefinition::FindFragmentByClass(TSubclassOf<UCardDefinition> CardDefinition, TSubclassOf<UCardFragment> FragmentClass)
{
	if (CardDefinition && FragmentClass)
	{
		UCardDefinition* CardCDO = CardDefinition.GetDefaultObject();
		for (const TObjectPtr<UCardFragment>& Fragment : CardCDO->CardFragments)
		{
			if (IsValid(Fragment) && Fragment->IsA(FragmentClass))
			{
				return Fragment;
			}
		}
	}
	
	return nullptr;
}
