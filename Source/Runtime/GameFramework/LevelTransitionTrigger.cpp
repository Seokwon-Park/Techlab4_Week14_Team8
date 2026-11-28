#include "EnginePCH.h"
#include "LevelTransitionTrigger.h"
#include "Pawn.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "Engine/GameplayStatics.h"

ALevelTransitionTrigger::ALevelTransitionTrigger()
{
	// 루트 상자: 겹침만 감지한다(QueryOnly는 UShapeComponent 기본값). 막지 않으므로 캐릭터가 걸어 들어올 수 있다.
	BoxComponent = CreateDefaultSubobject<UBoxComponent>("BoxComponent");
	BoxComponent->BoxExtent = FVector(1.0f, 1.0f, 1.0f);// 반 크기 1m → 2m 정육면체. 스케일로 늘린다
	BoxComponent->bGenerateOverlapEvents = true;
	BoxComponent->bBlockComponent = false;
	SetRootComponent(BoxComponent);
}

void ALevelTransitionTrigger::BeginPlay()
{
	Super::BeginPlay();
	// PIE를 다시 시작하거나 레벨에 다시 들어오면 새 액터이므로 원래 false지만, 명시적으로 초기화해 둔다.
	bTransitionRequested = false;
	if (TargetLevel.empty())
		HTR_LOG(Warning, "LevelTransitionTrigger '{}' has no TargetLevel", GetName());
}

void ALevelTransitionTrigger::NotifyActorBeginOverlap(AActor* OtherActor)
{
	Super::NotifyActorBeginOverlap(OtherActor);

	UWorld* World = GetWorld();
	// 에디터 월드에서는 기즈모로 캐릭터를 끌어다 놓아도 전환하면 안 된다. 게임/PIE 월드에서만 동작한다.
	if (!World || !World->IsGameWorld() || bTransitionRequested || TargetLevel.empty())
		return;

	if (bOnlyPlayerPawn && OtherActor != World->GetPlayerPawn())
		return;

	bTransitionRequested = true;
	HTR_LOG(Info, "LevelTransitionTrigger '{}': {} entered -> OpenLevel('{}')", GetName(), OtherActor->GetName(), TargetLevel);
	// 요청만 기록된다(SetClientTravel). 실제 전환은 다음 Tick 시작의 TickWorldTravel → LoadMap에서 일어난다.
	UGameplayStatics::OpenLevel(World, TargetLevel);
}

