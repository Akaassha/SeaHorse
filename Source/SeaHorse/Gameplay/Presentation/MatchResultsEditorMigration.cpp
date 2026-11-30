#include "Frontend/FrontendFunctionLibrary.h"

#if WITH_EDITOR
#include "WidgetBlueprint.h"
#include "Blueprint/WidgetTree.h"
#include "K2Node_CallFunction.h"
#include "K2Node_VariableGet.h"
#include "EdGraphSchema_K2.h"
#include "Kismet2/BlueprintEditorUtils.h"
#include "Kismet2/KismetEditorUtilities.h"
#include "Misc/PackageName.h"
#include "UObject/SavePackage.h"
#endif

bool UFrontendFunctionLibrary::UpgradeMatchResultsVisibility(bool bSave)
{
#if WITH_EDITOR
	auto* BP = LoadObject<UWidgetBlueprint>(nullptr, TEXT("/Game/SeaHorse/Widgets/WBP_Winners.WBP_Winners"));
	if (!BP || !BP->WidgetTree || !BP->WidgetTree->FindWidget(TEXT("Reset_Button"))) { return false; }
	UEdGraph* Graph = FBlueprintEditorUtils::FindEventGraph(BP);
	if (!Graph) { return false; }
	UK2Node_CallFunction* Visibility = nullptr;
	for (UEdGraphNode* Node : Graph->Nodes)
	{
		if (auto* Call = Cast<UK2Node_CallFunction>(Node);
			Call && Call->NodeGuid == FGuid(0x2C6D1C69, 0x4B57821B, 0xB9843885, 0xB3AC7069) &&
			Call->FunctionReference.GetMemberName() == TEXT("SetVisibility")) { Visibility = Call; }
	}
	if (!Visibility) { return false; }
	UEdGraphPin* Target = Visibility->FindPin(UEdGraphSchema_K2::PN_Self);
	if (!Target) { return false; }
	if (!Target->LinkedTo.IsEmpty())
	{
		const auto* Existing = Cast<UK2Node_VariableGet>(Target->LinkedTo[0]->GetOwningNode());
		return Target->LinkedTo.Num() == 1 && Existing && Existing->VariableReference.GetMemberName() == TEXT("Reset_Button");
	}
	BP->Modify(); Graph->Modify(); Visibility->Modify();
	auto* Button = NewObject<UK2Node_VariableGet>(Graph);
	Graph->AddNode(Button, false, false); Button->CreateNewGuid();
	Button->VariableReference.SetSelfMember(TEXT("Reset_Button"));
	Button->AllocateDefaultPins();
	Button->NodePosX = Visibility->NodePosX - 220;
	Button->NodePosY = Visibility->NodePosY - 100;
	UEdGraphPin* Value = Button->FindPin(TEXT("Reset_Button"), EGPD_Output);
	if (!Value || !GetDefault<UEdGraphSchema_K2>()->TryCreateConnection(Value, Target)) { return false; }
	FBlueprintEditorUtils::MarkBlueprintAsStructurallyModified(BP);
	FKismetEditorUtilities::CompileBlueprint(BP);
	if (BP->Status == BS_Error) { return false; }
	if (bSave)
	{
		FSavePackageArgs Args; Args.TopLevelFlags = RF_Public | RF_Standalone;
		return UPackage::SavePackage(BP->GetOutermost(), BP,
			*FPackageName::LongPackageNameToFilename(BP->GetOutermost()->GetName(), FPackageName::GetAssetPackageExtension()), Args);
	}
	return true;
#else
	return false;
#endif
}
