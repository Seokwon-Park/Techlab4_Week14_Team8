#pragma once

#include "GameFramework/Actor.h"
#include "LevelTransitionTrigger.generated.h"

class UBoxComponent;

UCLASS()
class ALevelTransitionTrigger : public AActor
{
	GENERATED_BODY()
public:
	ALevelTransitionTrigger();

	// 갈 레벨. "Dungeon"처럼 이름만 쓰면 프로젝트 Scenes 폴더의 Dungeon.scene, 경로를 쓰면 그 파일.
	UPROPERTY(EditAnywhere)
	FString TargetLevel;

	// true면 플레이어가 조종하는 Pawn만 반응한다. false면 겹친 아무 액터나 (굴러온 공 등) 전환을 일으킨다.
	UPROPERTY(EditAnywhere)
	bool bOnlyPlayerPawn = true;

	void BeginPlay() override;
	void NotifyActorBeginOverlap(AActor* OtherActor) override;
private:
	UBoxComponent* BoxComponent = nullptr;
	// 한 번 요청한 뒤에는 무시한다. 전환은 다음 프레임에 일어나므로 그 사이 겹침이 또 와도 두 번 요청하지 않게.
	bool bTransitionRequested = false;
};
