#include "EnginePCH.h"
#include "GameFramework/TopDownPlayerController.h"
#include "GameFramework/Pawn.h"
#include "Components/PathFollowingComponent.h"
#include "Collision/HitResult.h"
#include "Collision/Ray.h"
#include "Engine/Engine.h"
#include "Engine/GameViewportClient.h"
#include "Engine/World.h"
#include "Physics/PhysicsScene.h"
#include "Input/EnhancedInputComponent.h"
#include "Input/InputAction.h"
#include "Input/InputMappingContext.h"
#include "Input/InputAssetLibrary.h"
#include "Input/InputActionValue.h"
#include "Input/KeyCode.h"

namespace
{
	constexpr float PICK_DISTANCE = 10000.0f;
}

ATopDownPlayerController::ATopDownPlayerController()
{
	PathFollowingComponent = CreateDefaultSubobject<UPathFollowingComponent>("PathFollowingComponent");
	bShowMouseCursor = true;
}

void ATopDownPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();

	UEnhancedInputComponent* Input = GetInputComponent();
	ClickMoveMappingContext = FInputAssetLibrary::LoadMappingContext(ClickMoveMappingContextPath);
	const UInputAction* SetDestinationAction = FInputAssetLibrary::LoadInputAction(SetDestinationActionPath);
	if (!Input || !ClickMoveMappingContext || !SetDestinationAction)
		return;

	GetEnhancedInputSubsystem().AddMappingContext(ClickMoveMappingContext, 50);
	Input->BindAction(SetDestinationAction, ETriggerEvent::Started, this, &ATopDownPlayerController::OnSetDestination);

	// 이 매핑이 마우스 축을 먼저 소비하므로 폰의 IA_Look(시점·몸 회전)은 받지 않는다
	if (const UInputAction* CameraRotateAction = FInputAssetLibrary::LoadInputAction(CameraRotateActionPath))
		Input->BindAction(CameraRotateAction, ETriggerEvent::Triggered, this, &ATopDownPlayerController::OnCameraRotate);
}

void ATopDownPlayerController::OnCameraRotate(const FInputActionValue& Value)
{
	if (IsKeyDown(static_cast<int32>(EKeyCode::MButton)))
		AddYawInput(Value.Get<FVector2>().X);
}

bool ATopDownPlayerController::GetHitResultUnderCursor(FHitResult& OutHit) const
{
	UWorld* World = GetWorld();
	FWorldContext* Context = (GEngine && World) ? GEngine->GetWorldContextFromWorld(World) : nullptr;
	FPhysicsScene* Physics = World ? World->GetPhysicsScene() : nullptr;
	if (!Context || !Context->GameViewport || !Physics)
		return false;

	POINT Cursor{};
	if (!::GetCursorPos(&Cursor))
		return false;

	// 뷰포트 Rect는 화면 좌표라 빼기만 하면 뷰포트 기준 좌표가 된다
	FGameViewportClient* Viewport = Context->GameViewport.get();
	const FRect& Rect = Viewport->GetRect();
	FRay Ray;
	if (!Viewport->ScreenToWorldRay(static_cast<float>(Cursor.x) - Rect.X, static_cast<float>(Cursor.y) - Rect.Y, &Ray))
		return false;

	return Physics->Raycast(Ray, PICK_DISTANCE, OutHit, GetPawn());
}

void ATopDownPlayerController::OnSetDestination()
{
	FHitResult Hit;
	if (GetHitResultUnderCursor(Hit) && PathFollowingComponent)
		PathFollowingComponent->RequestMoveTo(Hit.ImpactPoint);
}