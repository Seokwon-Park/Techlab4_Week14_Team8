#pragma once

#include "GameFramework/GameModeBase.h"
#include "TopDownGameMode.generated.h"

// 클릭 이동 데모용. World Settings의 GameMode Override로 고른다
UCLASS()
class ATopDownGameMode : public AGameModeBase
{
	GENERATED_BODY()
public:
	ATopDownGameMode();
};