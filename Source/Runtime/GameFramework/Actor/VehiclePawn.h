#pragma once

#include "Components/StaticMeshComponent.h"
#include "GameFramework/Pawn.h"
#include <memory>
#include "VehiclePawn.generated.h"

class URivalDriverComponent;

UCLASS()
class UVehicleWheelMeshComponent : public UStaticMeshComponent
{
	GENERATED_BODY()

protected:
	bool ShouldCreatePhysicsState() const override { return false; }
};

struct FVehicleHudTelemetry
{
	float SpeedKmh = 0.0f;
	float RpmRatio = 0.0f; // 0..1 (0..8000 RPM dial)
	int32 Gear = 1;        // -1=R, 0=N, 1..6
	int32 CameraMode = 0;  // 0=CHASE, 1=FAR, 2=HOOD, 3=WHEEL
	bool bLightsOn = true;
	bool bBoosting = false;
	bool bBraking = false;
	bool bHandbraking = false;
	bool bIntroPlaying = false;
	int32 CountdownStage = -1; // -1=none, 3/2/1=countdown, 0=GO!
	float CountdownAlpha = 0.0f;
	float CountdownScale = 1.0f;
	// Bottom-left Touge Minimap telemetry (Player & Rival positions + race status)
	bool bHasMinimap = false;
	float PlayerPosX = 0.0f;
	float PlayerPosY = 0.0f;
	float PlayerYawRad = 0.0f;
	bool bHasRivalPos = false;
	float RivalPosX = 0.0f;
	float RivalPosY = 0.0f;
	float RaceElapsedSec = 0.0f;
	bool bPlayerLeading = true;
	float RivalGapMeters = 0.0f;
};

UCLASS()
class AVehiclePawn : public APawn
{
	GENERATED_BODY()
public:
	AVehiclePawn();
	~AVehiclePawn() override;
	void BeginPlay() override;
	void Tick(float DeltaTime) override;
	void EndPlay() override;
	FVehicleHudTelemetry GetHudTelemetry() const;

private:
	UPROPERTY(EditAnywhere) bool bRacingDemo = false;
	UPROPERTY(EditAnywhere) bool bRacingOpponent = false;
	UPROPERTY(EditAnywhere) bool bUseIntegratedWheelMesh = false;

	static constexpr uint32 WheelCount = 4;
	UVehicleWheelMeshComponent* WheelMeshes[WheelCount]{};

	struct FVehiclePhysics;
	std::unique_ptr<FVehiclePhysics> VehiclePhysics;
	URivalDriverComponent* RivalDriver = nullptr;

	void TickVehiclePhysics(float StepDelta);
	void TeleportVehicle(const FVector& Location, float Yaw);
	void SyncWheelMeshes(float StepDelta);
	void HandleChassisContact(const FVector& Point, const FVector& Inward, float Impulse);
	void ResetVehicleAboveGround();
	void ApplyCameraMode(int32 Mode);
	void SetupVehicleLightsAndTrails();
	void ApplyVehicleLightState();
};
