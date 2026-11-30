#pragma once

#include "Components/ActorComponent.h"
#include "RivalDriverComponent.generated.h"

struct FRivalDriveInput
{
	float Accel = 0.0f;
	float Brake = 0.0f;
	float Steer = 0.0f;
	float Handbrake = 0.0f;
	// 드리프트 중에만 쓴다. 차체에 가속도로 직접 더한다.
	bool bDrifting = false;
	// 0..1. 타이어 연기와 스키드 마크 세기로 쓴다.
	float DriftStrength = 0.0f;
	FVector AssistAccel{0.0f, 0.0f, 0.0f};
	float AssistYawAccel = 0.0f;
};

struct FRivalVehicleState
{
	FVector Location;
	FVector Forward;
	FVector Right;
	FVector Velocity;
	float YawRate = 0.0f;
	float ForwardSpeed = 0.0f;
	float Wheelbase = 2.6f;
};

// 도로 메시 리본의 중심선을 따라 차를 운전한다
UCLASS()
class URivalDriverComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	URivalDriverComponent();
	void BeginPlay() override;

	bool IsReady() const { return Points.Num() >= 2; }
	FRivalDriveInput ComputeInput(const FRivalVehicleState& Vehicle, float StepDelta);
	bool ConsumeResetRequest(FVector& OutLocation, float& OutYaw);

	// 정점 4개(좌하, 좌상, 우상, 우하)가 단면 하나인 OBJ 리본
	UPROPERTY(EditAnywhere) FString RoadMeshPath = "Content/Terrain/AkinaTouge/Akina_Road.obj";
	UPROPERTY(EditAnywhere) float StartDelay = 0.0f;
	// m/s
	UPROPERTY(EditAnywhere) float MaxSpeed = 50.0f;
	// 목표 속도보다 느릴 때 엔진 위에 더하는 가속 (m/s^2)
	UPROPERTY(EditAnywhere) float StraightBoost = 3.0f;
	// 그립 코너에서 허용하는 횡가속 (m/s^2)
	UPROPERTY(EditAnywhere) float CornerGrip = 17.0f;
	// 드리프트 코너에서 허용하는 횡가속 (m/s^2). 보조 힘이 받쳐 준다.
	UPROPERTY(EditAnywhere) float DriftGrip = 30.0f;
	// 속도 프로파일에 쓰는 감속 한계 (m/s^2). 모자란 제동력은 보조 힘이 채운다.
	UPROPERTY(EditAnywhere) float BrakeDecel = 10.0f;
	UPROPERTY(EditAnywhere) bool bEnableDrift = true;
	// 차체가 진행 방향보다 코너 안쪽으로 돌아가는 최대 각도 (deg)
	UPROPERTY(EditAnywhere) float DriftAngle = 32.0f;
	// 이 반경(m)보다 급한 코너가 앞에 있으면 드리프트로 들어간다
	UPROPERTY(EditAnywhere) float DriftMaxRadius = 30.0f;
	UPROPERTY(EditAnywhere) float DriftMinSpeed = 8.0f;
	UPROPERTY(EditAnywhere) bool bDrawDebug = false;

private:
	struct FTrackQuery
	{
		float Distance = 0.0f;
		FVector Closest;
	};

	bool LoadRoad();
	void BuildSpeedProfile();
	FTrackQuery QueryTrack(const FVector& Location);
	int32 FindSegment(float Distance) const;
	FVector SampleLocation(float Distance, float LaneOffset) const;
	FVector SampleTangent(float Distance) const;
	float SampleHalfWidth(float Distance) const;
	float SampleSpeed(float Distance) const;
	float PeakCurvatureAhead(float Distance, float Window) const;
	void UpdateDrift(const FRivalVehicleState& Vehicle, const FTrackQuery& Track, const FVector& Target,
		float DesiredSpeed, float StepDelta, FRivalDriveInput& Input);
	void RequestReset(float Distance);

	TArray<FVector> Points;
	TArray<float> Distances;
	TArray<float> HalfWidths;
	TArray<float> SpeedLimits;
	// 부호 있는 곡률 (1/m). 양수면 오른쪽으로 꺾인다.
	TArray<float> Curvatures;
	int32 SegmentHint = -1;
	float Lane = 0.0f;
	float DriftBeta = 0.0f;
	bool bWasDrifting = false;
	float Elapsed = 0.0f;
	float StuckTime = 0.0f;
	bool bResetPending = false;
	FVector ResetLocation;
	float ResetYaw = 0.0f;
};
