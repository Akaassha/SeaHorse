#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Engine/Engine.h"
#include "Engine/LocalPlayer.h"
#include "Engine/World.h"
#include "Blueprint/UserWidget.h"
#include "Gameplay/Core/SHGameState.h"
#include "Gameplay/Core/SHPlayerController.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSHMatchResultsVisibilityTest, "SeaHorse.Gameplay.UI.MatchResultsVisibility",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSHMatchResultsVisibilityTest::RunTest(const FString& Parameters)
{
	TGuardValue<bool> ScriptGuard(GAllowActorScriptExecutionInEditor, true);
	UClass* WidgetClass = LoadClass<UUserWidget>(nullptr, TEXT("/Game/SeaHorse/Widgets/WBP_Winners.WBP_Winners_C"));
	UClass* ControllerClass = LoadClass<ASHPlayerController>(nullptr, TEXT("/Game/SeaHorse/Core/BP_SHPlayerController.BP_SHPlayerController_C"));
	UClass* StateClass = LoadClass<ASHGameState>(nullptr, TEXT("/Game/SeaHorse/Core/BP_SHGameState.BP_SHGameState_C"));
	if (!TestNotNull(TEXT("Results widget"), WidgetClass) || !ControllerClass || !StateClass) { return false; }
	for (bool bHost : {true, false})
	{
		UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
		GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
		auto* State = World->SpawnActor<ASHGameState>(StateClass);
		World->SetGameState(State);
		State->FinishGame({});
		auto* PC = World->SpawnActor<ASHPlayerController>(ControllerClass);
		// This isolated world has not routed actor initialization; register the
		// controller so UMG's player context and Blueprint GetPlayerController resolve it.
		World->AddController(PC);
		PC->SetAsLocalPlayerController();
		auto* LocalPlayer = NewObject<ULocalPlayer>(GEngine);
		PC->Player = LocalPlayer;
		LocalPlayer->PlayerController = PC;
		TestEqual(TEXT("Local player resolves its controller in the test world"), LocalPlayer->GetPlayerController(World), static_cast<APlayerController*>(PC));
		// Exercise the exact host predicate used by the saved Blueprint, without a server GameMode.
		FindFProperty<FByteProperty>(AActor::StaticClass(), TEXT("Role"))->SetPropertyValue_InContainer(
			PC, bHost ? ROLE_Authority : ROLE_AutonomousProxy);
		TestEqual(TEXT("Controller has the requested host/client role"), PC->IsMatchHost(), bHost);
		auto* Widget = CreateWidget<UUserWidget>(PC, WidgetClass);
		if (TestNotNull(TEXT("Results widget can be created locally"), Widget))
		{
			const TSharedRef<SWidget> SlateWidget = Widget->TakeWidget();
			TestTrue(bHost ? TEXT("Host sees results") : TEXT("Client sees results"), Widget->IsVisible());
			UWidget* Restart = Widget->GetWidgetFromName(TEXT("Reset_Button"));
			if (TestNotNull(TEXT("Restart control exists"), Restart))
			{
				TestEqual(bHost ? TEXT("Host sees restart") : TEXT("Client cannot see restart"), Restart->IsVisible(), bHost);
			}
			UWidget* Exit = Widget->GetWidgetFromName(TEXT("MainMenu_Button"));
			TestTrue(TEXT("Both roles retain the leave button"), Exit && Exit->IsVisible());
		}
		PC->Player = nullptr; LocalPlayer->PlayerController = nullptr;
		World->DestroyWorld(false);
		GEngine->DestroyWorldContext(World);
	}
	return true;
}
#endif
