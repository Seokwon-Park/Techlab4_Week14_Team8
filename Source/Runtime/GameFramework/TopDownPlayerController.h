#pragma once

#include "GameFramework/PlayerController.h"
#include "TopDownPlayerController.generated.h"

class UPathFollowingComponent;
class UInputMappingContext;
struct FHitResult;

// 우클릭한 지점으로 NavMesh 경로를 따라 이동한다
UCLASS()
class ATopDownPlayerController : public APlayerController
{
	GENERATED_BODY()
public:
	ATopDownPlayerController();
	UPathFollowingComponent* GetPathFollowingComponent() const { return PathFollowingComponent; }

	UPROPERTY(EditAnywhere)
	FString ClickMoveMappingContextPath = "Content/Input/IMC_ClickMove.inputcontext";
	UPROPERTY(EditAnywhere)
	FString SetDestinationActionPath = "Content/Input/IA_SetDestination.inputaction";

protected:
	void SetupInputComponent() override;

private:
	void OnSetDestination();
	bool GetHitResultUnderCursor(FHitResult& OutHit) const;

	UPathFollowingComponent* PathFollowingComponent = nullptr;
	UInputMappingContext* ClickMoveMappingContext = nullptr;
};