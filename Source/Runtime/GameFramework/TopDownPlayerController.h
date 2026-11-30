#pragma once

#include "GameFramework/PlayerController.h"
#include "TopDownPlayerController.generated.h"

class UInputMappingContext;
struct FHitResult;
struct FInputActionValue;

// 우클릭한 지점으로 NavMesh 경로를 따라 이동한다. 휠클릭 드래그로 카메라 Yaw를 돌린다
UCLASS()
class ATopDownPlayerController : public APlayerController
{
	GENERATED_BODY()
public:
	ATopDownPlayerController();

	UPROPERTY(EditAnywhere)
	FString ClickMoveMappingContextPath = "Content/Input/IMC_ClickMove.inputcontext";
	UPROPERTY(EditAnywhere)
	FString SetDestinationActionPath = "Content/Input/IA_SetDestination.inputaction";
	UPROPERTY(EditAnywhere)
	FString CameraRotateActionPath = "Content/Input/IA_CameraRotate.inputaction";

protected:
	void SetupInputComponent() override;

private:
	void OnSetDestination();
	void OnCameraRotate(const FInputActionValue& Value);
	bool GetHitResultUnderCursor(FHitResult& OutHit) const;

	UInputMappingContext* ClickMoveMappingContext = nullptr;
};
