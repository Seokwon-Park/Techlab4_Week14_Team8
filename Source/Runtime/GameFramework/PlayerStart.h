// Source/Runtime/GameFramework/PlayerStart.h   (담당: B)
// UE APlayerStart 자리. 레벨 전환 후 C가 캐릭터 컨트롤러를 이 위치로 텔레포트한다 (계약 4).
#pragma once

#include "GameFramework/Actor.h"
#include "PlayerStart.generated.h"

class UCapsuleComponent;

UCLASS()
class APlayerStart : public AActor
{
	GENERATED_BODY()
public:
	APlayerStart();

	// 여러 개일 때 고르는 이름. UE APlayerStart::PlayerStartTag 자리. 비어 있으면 첫 번째를 쓴다.
	UPROPERTY(EditAnywhere)
	FName PlayerStartTag = NAME_None;

private:
	UCapsuleComponent* CapsuleComponent = nullptr;
};
