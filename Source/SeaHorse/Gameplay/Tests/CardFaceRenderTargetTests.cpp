#if WITH_DEV_AUTOMATION_TESTS && WITH_EDITOR
#include "Misc/AutomationTest.h"
#include "Misc/App.h"
#include "Blueprint/UserWidget.h"
#include "Engine/Engine.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "Gameplay/Cards/CardDefinition.h"
#include "Gameplay/Cards/SHCard.h"
#include "RenderingThread.h"
#include "Slate/WidgetRenderer.h"
#include "TextureResource.h"
#include "UObject/UnrealType.h"

IMPLEMENT_SIMPLE_AUTOMATION_TEST(FSHCardFaceRenderTargetTest, "SeaHorse.Gameplay.UI.CardFaceRenderTargetReuse",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::EngineFilter)

bool FSHCardFaceRenderTargetTest::RunTest(const FString& Parameters)
{
	if (!FApp::CanEverRender())
	{
		AddInfo(TEXT("Card texture pixel checks require a rendering RHI."));
		return true;
	}
	TGuardValue<bool> ScriptGuard(GAllowActorScriptExecutionInEditor, true);
	UClass* CardClass = LoadClass<ASHCard>(nullptr, TEXT("/Game/SeaHorse/Cards/BP_Card.BP_Card_C"));
	UClass* Definition = LoadClass<UCardDefinition>(nullptr, TEXT("/Game/SeaHorse/Cards/Definitions/Card_SeaHorse.Card_SeaHorse_C"));
	if (!TestNotNull(TEXT("Saved card Blueprint"), CardClass) || !TestNotNull(TEXT("Card definition"), Definition)) { return false; }
	UWorld* World = UWorld::CreateWorld(EWorldType::Game, false);
	GEngine->CreateNewWorldContext(EWorldType::Game).SetCurrentWorld(World);
	auto* Card = World->SpawnActor<ASHCard>(CardClass);
	Card->SetCardDefinition(Definition);
	Card->Initialize();
	const auto* TargetProperty = FindFProperty<FObjectPropertyBase>(ASHCard::StaticClass(), TEXT("CardFaceRenderTarget"));
	const auto* WidgetProperty = FindFProperty<FObjectPropertyBase>(ASHCard::StaticClass(), TEXT("CardFaceWidget"));
	auto GetTarget = [&](ASHCard* Actor)
	{
		return Cast<UTextureRenderTarget2D>(TargetProperty->GetObjectPropertyValue_InContainer(Actor));
	};
	UTextureRenderTarget2D* Target = GetTarget(Card);
	UUserWidget* Widget = Cast<UUserWidget>(WidgetProperty->GetObjectPropertyValue_InContainer(Card));
	if (TestNotNull(TEXT("Card creates its face texture"), Target) && TestNotNull(TEXT("Card initializes its saved face widget"), Widget))
	{
		TestEqual(TEXT("Face width stays unchanged"), Target->SizeX, 512);
		TestEqual(TEXT("Face height stays unchanged"), Target->SizeY, 768);
		auto Read = [&](UTextureRenderTarget2D* Texture)
		{
			FlushRenderingCommands();
			TArray<FColor> Pixels;
			TestTrue(TEXT("Face pixels can be read"), Texture->GameThread_GetRenderTargetResource()->ReadPixels(Pixels));
			return Pixels;
		};
		Widget->SetColorAndOpacity(FLinearColor::Red);
		Card->RefreshCardFace();
		const TArray<FColor> Before = Read(Target);
		Widget->SetColorAndOpacity(FLinearColor::Blue);
		for (int32 Refresh = 0; Refresh < 5; ++Refresh)
		{
			Card->RefreshCardFace();
			TestEqual(TEXT("Explicit refresh reuses the same texture"), GetTarget(Card), Target);
		}
		const TArray<FColor> After = Read(Target);
		TestTrue(TEXT("Reused texture contains the updated widget, not stale pixels"), Before != After);
		FWidgetRenderer ReferenceRenderer(true, true);
		UTextureRenderTarget2D* Reference = ReferenceRenderer.DrawWidget(Widget->TakeWidget(), FVector2D(512, 768));
		if (TestNotNull(TEXT("Original allocating renderer creates the reference"), Reference))
		{
			TestTrue(TEXT("Reused buffer matches original renderer pixels including gamma and alpha"), After == Read(Reference));
		}
		auto* OtherCard = World->SpawnActor<ASHCard>(CardClass);
		OtherCard->SetCardDefinition(Definition);
		OtherCard->Initialize();
		TestNotNull(TEXT("Second card has a texture"), GetTarget(OtherCard));
		TestTrue(TEXT("Different cards retain independent textures"), GetTarget(OtherCard) != Target);
		FlushRenderingCommands();
	}
	World->DestroyWorld(false);
	GEngine->DestroyWorldContext(World);
	return true;
}
#endif
