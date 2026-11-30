#include "EnginePCH.h"
#include "AI/Racing/RivalDriverComponent.h"

#include "Core/EngineLog.h"
#include "Debug/DrawDebugHelpers.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "GameFramework/Pawn.h"

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <fstream>
#include <sstream>

namespace
{
	constexpr float Pi = 3.14159265f;
	constexpr float MaxSteerAngle = 40.0f * (Pi / 180.0f);
	constexpr float CurvatureSpan = 6.0f;
	constexpr float MinCornerSpeed = 7.0f;
	constexpr float SpawnHeight = 1.25f;

	FVector Flatten(const FVector& V) { return FVector(V.X, V.Y, 0.0f); }

	FVector RightOf(const FVector& Tangent) { return FVector(-Tangent.Y, Tangent.X, 0.0f).GetSafeNormal(); }

	float WrapAngle(float Angle)
	{
		while (Angle > Pi) Angle -= 2.0f * Pi;
		while (Angle < -Pi) Angle += 2.0f * Pi;
		return Angle;
	}
}

URivalDriverComponent::URivalDriverComponent()
{
	PrimaryComponentTick.bCanEverTick = false;
}

void URivalDriverComponent::BeginPlay()
{
	Super::BeginPlay();
	if (!LoadRoad())
		return;

	BuildSpeedProfile();
	if (bDrawDebug && GetOwner())
		DrawDebugPath(GetOwner()->GetWorld(), Points, FVector4(0.1f, 0.9f, 1.0f, 1.0f), true);
}

bool URivalDriverComponent::LoadRoad()
{
	Points.Empty();
	Distances.Empty();
	HalfWidths.Empty();

	std::ifstream File(RoadMeshPath);
	if (!File)
	{
		HTR_LOG(Warning, "RivalDriver: cannot open road mesh {}", RoadMeshPath);
		return false;
	}

	// OBJ는 Y-up이라 ObjImporter와 같은 (-Z, X, Y) 변환을 쓴다
	TArray<FVector> Vertices;
	std::string Line;
	while (std::getline(File, Line))
	{
		if (Line.size() < 2 || Line[0] != 'v' || Line[1] != ' ')
			continue;
		std::istringstream Stream(Line.substr(2));
		float X, Y, Z;
		if (Stream >> X >> Y >> Z)
			Vertices.Add(FVector(-Z, X, Y));
	}

	if (Vertices.Num() < 8 || Vertices.Num() % 4 != 0)
	{
		HTR_LOG(Warning, "RivalDriver: {} is not a 4-vertex road ribbon ({} vertices)", RoadMeshPath, Vertices.Num());
		return false;
	}

	float Total = 0.0f;
	for (int32 Index = 0; Index + 3 < Vertices.Num(); Index += 4)
	{
		const FVector& Left = Vertices[Index + 1];
		const FVector& Right = Vertices[Index + 2];
		const FVector Center = (Left + Right) * 0.5f;
		if (Points.Num() > 0)
		{
			const float Step = (Center - Points[Points.Num() - 1]).Size();
			if (Step < 0.05f)
				continue;
			Total += Step;
		}
		Points.Add(Center);
		Distances.Add(Total);
		HalfWidths.Add((Right - Left).Size() * 0.5f);
	}

	HTR_LOG(Info, "RivalDriver: loaded {} road sections, {:.0f} m", Points.Num(), Total);
	return Points.Num() >= 2;
}

void URivalDriverComponent::BuildSpeedProfile()
{
	const int32 Count = Points.Num();
	SpeedLimits.SetNum(Count);
	Curvatures.SetNum(Count);

	int32 Back = 0;
	int32 Front = 0;
	for (int32 Index = 0; Index < Count; ++Index)
	{
		while (Back < Index && Distances[Index] - Distances[Back + 1] >= CurvatureSpan)
			++Back;
		Front = std::max(Front, Index);
		while (Front < Count - 1 && Distances[Front] - Distances[Index] < CurvatureSpan)
			++Front;

		float Limit = MaxSpeed;
		float Signed = 0.0f;
		if (Back < Index && Front > Index)
		{
			const FVector In = Flatten(Points[Index] - Points[Back]);
			const FVector Out = Flatten(Points[Front] - Points[Index]);
			const float Turn = WrapAngle(std::atan2(Out.Y, Out.X) - std::atan2(In.Y, In.X));
			const float Arc = 0.5f * (Distances[Front] - Distances[Back]);
			Signed = Turn / std::max(Arc, 0.1f);
			const float Curvature = std::abs(Signed);
			const bool bDriftCorner = bEnableDrift && Curvature > 1.0f / std::max(DriftMaxRadius, 1.0f);
			const float Grip = bDriftCorner ? DriftGrip : CornerGrip;
			if (Curvature > 1e-4f)
				Limit = std::clamp(std::sqrt(Grip / Curvature), MinCornerSpeed, MaxSpeed);
		}
		SpeedLimits[Index] = Limit;
		Curvatures[Index] = Signed;
	}

	// 코너와 결승점 앞에서 미리 감속하도록 뒤에서부터 제동 거리를 반영한다
	SpeedLimits[Count - 1] = 0.0f;
	for (int32 Index = Count - 2; Index >= 0; --Index)
	{
		const float Step = Distances[Index + 1] - Distances[Index];
		const float Reachable = std::sqrt(SpeedLimits[Index + 1] * SpeedLimits[Index + 1] + 2.0f * BrakeDecel * Step);
		SpeedLimits[Index] = std::min(SpeedLimits[Index], Reachable);
	}
}

URivalDriverComponent::FTrackQuery URivalDriverComponent::QueryTrack(const FVector& Location)
{
	// 헤어핀이 이어지는 코스라 옆 구간으로 튀지 않도록 지난 위치 근처만 찾는다
	const int32 LastSegment = Points.Num() - 2;
	const int32 First = SegmentHint < 0 ? 0 : std::max(0, SegmentHint - 8);
	const int32 Last = SegmentHint < 0 ? LastSegment : std::min(LastSegment, SegmentHint + 40);

	FTrackQuery Best;
	float BestDistSq = FLT_MAX;
	for (int32 Index = First; Index <= Last; ++Index)
	{
		const FVector& A = Points[Index];
		const FVector Segment = Points[Index + 1] - A;
		const float LengthSq = std::max(Segment.SizeSquared(), 1e-4f);
		const float T = std::clamp((Location - A).Dot(Segment) / LengthSq, 0.0f, 1.0f);
		const FVector Closest = A + Segment * T;
		const float DistSq = (Location - Closest).SizeSquared();
		if (DistSq < BestDistSq)
		{
			BestDistSq = DistSq;
			SegmentHint = Index;
			Best.Closest = Closest;
			Best.Distance = Distances[Index] + (Distances[Index + 1] - Distances[Index]) * T;
		}
	}
	return Best;
}

int32 URivalDriverComponent::FindSegment(float Distance) const
{
	const float* Begin = &Distances[0];
	const float* End = Begin + Distances.Num();
	const int32 Upper = static_cast<int32>(std::upper_bound(Begin, End, Distance) - Begin);
	return std::clamp(Upper - 1, 0, Points.Num() - 2);
}

FVector URivalDriverComponent::SampleLocation(float Distance, float LaneOffset) const
{
	const int32 Index = FindSegment(Distance);
	const float Length = std::max(Distances[Index + 1] - Distances[Index], 1e-4f);
	const float T = std::clamp((Distance - Distances[Index]) / Length, 0.0f, 1.0f);
	const FVector Center = Points[Index] + (Points[Index + 1] - Points[Index]) * T;
	return Center + RightOf(SampleTangent(Distance)) * LaneOffset;
}

FVector URivalDriverComponent::SampleTangent(float Distance) const
{
	const int32 Index = FindSegment(Distance);
	return Flatten(Points[Index + 1] - Points[Index]).GetSafeNormal();
}

float URivalDriverComponent::SampleHalfWidth(float Distance) const
{
	return HalfWidths[FindSegment(Distance)];
}

float URivalDriverComponent::SampleSpeed(float Distance) const
{
	const int32 Index = FindSegment(Distance);
	const float Length = std::max(Distances[Index + 1] - Distances[Index], 1e-4f);
	const float T = std::clamp((Distance - Distances[Index]) / Length, 0.0f, 1.0f);
	return SpeedLimits[Index] + (SpeedLimits[Index + 1] - SpeedLimits[Index]) * T;
}

float URivalDriverComponent::PeakCurvatureAhead(float Distance, float Window) const
{
	// 가장 가까운 드리프트 코너 하나만 본다. 반대 방향 코너가 이어질 때 미리 꺾지 않도록 한다.
	const float MinCurvature = 1.0f / std::max(DriftMaxRadius, 1.0f);
	float Peak = 0.0f;
	for (int32 Index = FindSegment(Distance); Index < Points.Num() && Distances[Index] <= Distance + Window; ++Index)
	{
		const float Curvature = Curvatures[Index];
		if (std::abs(Curvature) <= MinCurvature)
		{
			if (Peak != 0.0f)
				break;
			continue;
		}
		if (Peak != 0.0f && (Curvature > 0.0f) != (Peak > 0.0f))
			break;
		if (std::abs(Curvature) > std::abs(Peak))
			Peak = Curvature;
	}
	return Peak;
}

void URivalDriverComponent::UpdateDrift(const FRivalVehicleState& Vehicle, const FTrackQuery& Track, const FVector& Target,
	float DesiredSpeed, float StepDelta, FRivalDriveInput& Input)
{
	const FVector Velocity = Flatten(Vehicle.Velocity);
	const float Speed = Velocity.Size();

	float TargetBeta = 0.0f;
	if (bEnableDrift && Speed > DriftMinSpeed)
	{
		const float Peak = PeakCurvatureAhead(Track.Distance, std::max(15.0f, Speed * 1.0f));
		const float MinCurvature = 1.0f / std::max(DriftMaxRadius, 1.0f);
		if (std::abs(Peak) > MinCurvature)
		{
			const float Strength = std::clamp(std::abs(Peak) / (MinCurvature * 3.0f), 0.5f, 1.0f);
			TargetBeta = (Peak > 0.0f ? 1.0f : -1.0f) * DriftAngle * (Pi / 180.0f) * Strength;
		}
	}
	const float BetaRate = 2.0f * StepDelta;
	DriftBeta += std::clamp(TargetBeta - DriftBeta, -BetaRate, BetaRate);
	const bool bDrifting = std::abs(DriftBeta) >= 0.03f && Speed >= 4.0f;
	if (bDrifting != bWasDrifting)
	{
		bWasDrifting = bDrifting;
		HTR_LOG(Info, "RivalDriver: drift {} at {:.0f} m, {:.0f} km/h", bDrifting ? "start" : "end", Track.Distance, Speed * 3.6f);
	}
	if (!bDrifting)
		return;

	// 속도 방향은 추종 목표점으로 돌리고, 차체는 그보다 Beta만큼 코너 안쪽을 보게 한다
	const float VelocityHeading = std::atan2(Velocity.Y, Velocity.X);
	const FVector ToTarget = Flatten(Target - Vehicle.Location);
	const float TargetHeading = std::atan2(ToTarget.Y, ToTarget.X);
	const FVector VelocityDir = Velocity * (1.0f / Speed);
	const FVector VelocityRight(-VelocityDir.Y, VelocityDir.X, 0.0f);
	const float Curvature = Curvatures[FindSegment(Track.Distance + Speed * 0.2f)];
	const float SideAccel = std::clamp(0.8f * Speed * Speed * Curvature + 3.0f * Speed * WrapAngle(TargetHeading - VelocityHeading),
		-30.0f, 30.0f);
	// 헤어핀에서 안쪽을 파고들었다가 출구에서 바깥 가드레일로 밀려나지 않도록 중심선과의 횡오차를 잡는다
	const FVector PathRight = RightOf(SampleTangent(Track.Distance));
	const float CrossTrack = Flatten(Vehicle.Location - Track.Closest).Dot(PathRight) - Lane;
	const float CrossTrackSpeed = Velocity.Dot(PathRight);
	const float CrossTrackAccel = std::clamp(-4.0f * CrossTrack - 2.5f * CrossTrackSpeed, -12.0f, 12.0f);
	// 미끄러지는 타이어가 깎아 먹는 속도를 목표 속도로 맞춘다. 돌고 있는 동안에는 세게 가속하지 않는다.
	const float AlongAccel = std::clamp(1.5f * (DesiredSpeed - Speed), -BrakeDecel, 2.5f);

	const float BodyHeading = std::atan2(Vehicle.Forward.Y, Vehicle.Forward.X);
	const float DesiredYawRate = Speed * Curvature;
	const float YawError = WrapAngle(VelocityHeading + DriftBeta - BodyHeading);

	Input.bDrifting = true;
	Input.DriftStrength = std::clamp(std::abs(DriftBeta) / std::max(DriftAngle * (Pi / 180.0f) * 0.5f, 0.01f), 0.0f, 1.0f);
	Input.AssistAccel = VelocityRight * SideAccel + PathRight * CrossTrackAccel + VelocityDir * AlongAccel;
	Input.AssistYawAccel = std::clamp(12.0f * YawError + 4.0f * (DesiredYawRate - Vehicle.YawRate), -30.0f, 30.0f);
	// 뒷바퀴가 계속 헛돌도록 스로틀을 유지하고 감속은 보조 힘이 맡는다
	Input.Accel = 0.7f;
	Input.Brake = 0.0f;

	// 앞바퀴를 진행 방향으로 돌리는 카운터스티어
	const float SteeringLimit = std::clamp(1.0f - Vehicle.ForwardSpeed * 0.032f, 0.22f, 1.0f);
	Input.Steer = std::clamp(-DriftBeta / (SteeringLimit * MaxSteerAngle), -0.7f, 0.7f);
}

void URivalDriverComponent::RequestReset(float Distance)
{
	const FVector Tangent = SampleTangent(Distance);
	ResetLocation = SampleLocation(Distance, 0.0f) + FVector(0.0f, 0.0f, SpawnHeight);
	ResetYaw = std::atan2(Tangent.Y, Tangent.X);
	bResetPending = true;
	HTR_LOG(Warning, "RivalDriver: reset at {:.0f} m", Distance);	StuckTime = 0.0f;
	Lane = 0.0f;
	DriftBeta = 0.0f;
}

bool URivalDriverComponent::ConsumeResetRequest(FVector& OutLocation, float& OutYaw)
{
	if (!bResetPending)
		return false;
	bResetPending = false;
	OutLocation = ResetLocation;
	OutYaw = ResetYaw;
	return true;
}

FRivalDriveInput URivalDriverComponent::ComputeInput(const FRivalVehicleState& Vehicle, float StepDelta)
{
	FRivalDriveInput Input;
	Input.Brake = 1.0f;
	Input.Handbrake = 1.0f;
	if (!IsReady())
		return Input;

	Elapsed += StepDelta;
	const FTrackQuery Track = QueryTrack(Vehicle.Location);
	const float TrackLength = Distances[Distances.Num() - 1];
	if (Elapsed < StartDelay || Track.Distance >= TrackLength - 2.0f)
		return Input;

	const float Speed = std::max(0.0f, Vehicle.ForwardSpeed);
	const float HalfWidth = SampleHalfWidth(Track.Distance);
	const FVector PathTangent = SampleTangent(Track.Distance);
	const FVector PathRight = RightOf(PathTangent);

	const float Lateral = Flatten(Vehicle.Location - Track.Closest).Size();
	const float Height = Vehicle.Location.Z - Track.Closest.Z;
	const bool bOffTrack = Lateral > HalfWidth + 3.0f || Height < -3.0f;
	StuckTime = (Speed < 1.0f || bOffTrack) ? StuckTime + StepDelta : 0.0f;
	if (StuckTime > (bOffTrack ? 1.0f : 3.0f))
	{
		RequestReset(Track.Distance);
		return Input;
	}

	const float MaxLane = std::clamp(HalfWidth - 1.8f, 0.0f, 2.5f);
	float DesiredLane = 0.0f;
	const AActor* Owner = GetOwner();
	if (const APawn* Player = Owner ? Owner->GetWorld()->GetPlayerPawn() : nullptr; Player && Player != Owner)
	{
		const FVector PlayerLocation = Player->GetActorLocation();
		const FVector ToPlayer = PlayerLocation - Vehicle.Location;
		const float Ahead = ToPlayer.Dot(PathTangent);
		if (Ahead > -5.0f && Ahead < 18.0f && std::abs(ToPlayer.Dot(PathRight)) < 5.0f && std::abs(ToPlayer.Z) < 4.0f)
			DesiredLane = (PlayerLocation - Track.Closest).Dot(PathRight) > 0.0f ? -MaxLane : MaxLane;
	}
	Lane += std::clamp(DesiredLane - Lane, -2.5f * StepDelta, 2.5f * StepDelta);
	Lane = std::clamp(Lane, -MaxLane, MaxLane);

	const float LookAhead = std::clamp(5.0f + Speed * 0.5f, 6.0f, 17.0f);
	const FVector Target = SampleLocation(Track.Distance + LookAhead, Lane);
	const FVector ToTarget = Flatten(Target - Vehicle.Location);
	const float LocalX = ToTarget.Dot(Vehicle.Forward);
	const float LocalY = ToTarget.Dot(Vehicle.Right);

	// 속도별 조향 감쇠 테이블(24.375 m/s에서 0.22)을 되돌려 실제 바퀴 각을 맞춘다
	const float WheelAngle = std::atan2(2.0f * Vehicle.Wheelbase * LocalY, std::max(LocalX * LocalX + LocalY * LocalY, 1.0f));
	const float SteeringLimit = std::clamp(1.0f - Speed * 0.032f, 0.22f, 1.0f);
	Input.Steer = LocalX < 0.0f ? (LocalY >= 0.0f ? 1.0f : -1.0f)
		: std::clamp(WheelAngle / (SteeringLimit * MaxSteerAngle), -1.0f, 1.0f);

	const float DesiredSpeed = LocalX < 0.0f ? 6.0f : SampleSpeed(Track.Distance + Speed * 0.35f);
	const float Pedal = (DesiredSpeed - Vehicle.ForwardSpeed) * 0.6f;
	Input.Accel = std::clamp(Pedal, 0.0f, 1.0f);
	Input.Brake = std::clamp(-Pedal, 0.0f, 1.0f);
	Input.Handbrake = 0.0f;

	// 기본 브레이크 토크로는 프로파일의 감속을 못 내서 모자란 만큼 진행 방향으로 보탠다
	const FVector Velocity = Flatten(Vehicle.Velocity);
	const float Overspeed = Vehicle.ForwardSpeed - DesiredSpeed;
	if (Overspeed > 0.5f && Velocity.SizeSquared() > 1.0f)
		Input.AssistAccel = Velocity.GetSafeNormal() * -std::clamp(2.0f * Overspeed, 0.0f, 0.5f * BrakeDecel);
	else if (Overspeed < -1.0f && Velocity.SizeSquared() > 1.0f)
		Input.AssistAccel = Velocity.GetSafeNormal() * std::min(StraightBoost, -Overspeed);

	UpdateDrift(Vehicle, Track, Target, DesiredSpeed, StepDelta, Input);

	if (bDrawDebug)
		DrawDebugLine(Owner->GetWorld(), Vehicle.Location, Target, FVector4(1.0f, 0.8f, 0.1f, 1.0f));
	return Input;
}
