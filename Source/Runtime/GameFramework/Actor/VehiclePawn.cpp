#include "EnginePCH.h"
#include "GameFramework/Actor/VehiclePawn.h"
#include "Physics/PhysicsLock.h"

#include "AI/Racing/RivalDriverComponent.h"
#include "Asset/AssetManager.h"
#include "Camera/CameraComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/AudioComponent.h"
#include "Components/ParticleSystemComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Render/MaterialInstanceDynamic.h"
#include "Core/EngineLog.h"
#include "Engine/Classes/Sound/SoundWave.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/SpringArmComponent.h"
#include "LevelSequence/LevelSequenceActor.h"
#include "LevelSequence/LevelSequencePlayer.h"
#include "Particles/Acceleration/ParticleModuleAccelerationConstant.h"
#include "Particles/Acceleration/ParticleModuleAccelerationDrag.h"
#include "Particles/Color/ParticleModuleColorOverLife.h"
#include "Particles/Lifetime/ParticleModuleLifetime.h"
#include "Particles/Location/ParticleModuleLocation.h"
#include "Particles/ParticleEmitter.h"
#include "Particles/ParticleLODLevel.h"
#include "Particles/ParticleModuleRequired.h"
#include "Particles/ParticleSystem.h"
#include "Particles/Rotation/ParticleModuleRotation.h"
#include "Particles/RotationRate/ParticleModuleRotationRate.h"
#include "Particles/Size/ParticleModuleSize.h"
#include "Particles/Size/ParticleModuleSizeByLife.h"
#include "Particles/Spawn/ParticleModuleSpawn.h"
#include "Particles/TypeData/ParticleModuleTypeDataRibbon.h"
#include "Particles/Velocity/ParticleModuleVelocity.h"
#include "Physics/BodyInstance.h"
#include "Physics/PhysicsScene.h"
#include "Physics/PhysXConversion.h"
#include "Physics/PhysXSDK.h"
#include "Render/RenderCommand.h"
#include "UI/Image.h"
#include "UI/PanelWidget.h"
#include "UI/ProgressBar.h"
#include "UI/TextBlock.h"
#include "UI/UserWidget.h"

#include <PxPhysicsAPI.h>
#include <vehicle/PxVehicleDrive4W.h>
#include <vehicle/PxVehicleTireFriction.h>
#include <vehicle/PxVehicleUpdate.h>
#include <vehicle/PxVehicleUtil.h>
#include <vehicle/PxVehicleUtilControl.h>
#include <vehicle/PxVehicleUtilSetup.h>

using namespace physx;

namespace
{
	constexpr float WheelRadius = 0.35f;
	constexpr float WheelWidth = 0.20f;
	constexpr float AvanteNMeshScale = 0.01f;
	constexpr PxU32 VehicleChassisQueryBit = 1u << 31;
	// 스폿라이트 감쇠가 역제곱이 아니라 중간 거리에서도 강하게 남는다
	constexpr float HeadlightIntensity = 7.0f;
	constexpr float EngineVolumeScale = 0.55f;
	constexpr float RacingStraight = 82.0f;
	constexpr float RacingRadius = 46.0f;
	constexpr float RacingArc = PxPi * RacingRadius;
	constexpr float RacingLap = 4.0f * RacingStraight + 2.0f * RacingArc;

	float RacingProgress(const PxVec3& Position)
	{
		if (Position.x > RacingStraight)
			return 2.0f * RacingStraight + std::atan2(Position.x - RacingStraight, -Position.y) * RacingRadius;
		if (Position.x < -RacingStraight)
			return 4.0f * RacingStraight + RacingArc + std::atan2(-RacingStraight - Position.x, Position.y) * RacingRadius;
		return Position.y < 0.0f ? Position.x + RacingStraight : 3.0f * RacingStraight + RacingArc - Position.x;
	}

	PxVec3 RacingTarget(float Progress, float Lane)
	{
		Progress = std::fmod(Progress, RacingLap);
		const float Radius = RacingRadius + Lane;
		if (Progress < 2.0f * RacingStraight)
			return PxVec3(Progress - RacingStraight, -Radius, 0.0f);
		Progress -= 2.0f * RacingStraight;
		if (Progress < RacingArc)
			return PxVec3(RacingStraight + Radius * PxSin(Progress / RacingRadius), -Radius * PxCos(Progress / RacingRadius), 0.0f);
		Progress -= RacingArc;
		if (Progress < 2.0f * RacingStraight)
			return PxVec3(RacingStraight - Progress, Radius, 0.0f);
		Progress -= 2.0f * RacingStraight;
		return PxVec3(-RacingStraight - Radius * PxSin(Progress / RacingRadius), Radius * PxCos(Progress / RacingRadius), 0.0f);
	}

	FTransform InterpolatePose(const FTransform& Previous, const FTransform& Current, float Alpha)
	{
		return FTransform(FMath::Slerp(Previous.Rotation, Current.Rotation, Alpha),
			FMath::Lerp(Previous.Location, Current.Location, Alpha), FMath::Lerp(Previous.Scale, Current.Scale, Alpha));
	}

	PxQueryHitType::Enum FilterSuspensionHit(
		PxFilterData, PxFilterData ShapeFilter, const void*, PxU32, PxHitFlags&)
	{
		// 트리거 박스나 캐릭터 캡슐 같은 QueryOnly Shape를 바닥으로 밟지 않는다
		if (ShapeFilter.word3 & (VehicleChassisQueryBit | QueryOnlyShapeQueryBit))
			return PxQueryHitType::eNONE;

	return PxQueryHitType::eBLOCK;
	}

	struct FGroundResetFilter : PxQueryFilterCallback
	{
		PxQueryHitType::Enum preFilter(const PxFilterData&, const PxShape* Shape, const PxRigidActor*, PxHitFlags&) override
		{
			if (!Shape) return PxQueryHitType::eNONE;
			const PxFilterData FD = Shape->getQueryFilterData();
			if (FD.word3 & (VehicleChassisQueryBit | QueryOnlyShapeQueryBit))
				return PxQueryHitType::eNONE;
			return PxQueryHitType::eBLOCK;
		}
		PxQueryHitType::Enum postFilter(const PxFilterData&, const PxQueryHit&) override
		{
			return PxQueryHitType::eBLOCK;
		}
	};

	bool HasAutoPlayIntroSequence(const UWorld* World)
	{
		if (!World) return false;
		for (ULevel* Level : World->GetLevels())
		{
			if (!Level) continue;
			for (AActor* Actor : Level->GetActors())
			{
				if (const ALevelSequenceActor* Seq = Cast<ALevelSequenceActor>(Actor))
				{
					if (Seq->bAutoPlay && !Seq->LevelSequenceAsset.empty())
						return true;
				}
			}
		}
		return false;
	}

	bool IsAnyIntroSequencePlaying(const UWorld* World)
	{
		if (!World) return false;
		for (ULevel* Level : World->GetLevels())
		{
			if (!Level) continue;
			for (AActor* Actor : Level->GetActors())
			{
				if (const ALevelSequenceActor* Seq = Cast<ALevelSequenceActor>(Actor))
				{
					if (const ULevelSequencePlayer* Player = Seq->GetSequencePlayer())
					{
						if (Player->IsPlaying())
							return true;
					}
				}
			}
		}
		return false;
	}

	// Control level 2D looping BGM actors (e.g. BGM_Dejavu) so music drops right on GO!
	void SetLevelBGMPlaying(const UWorld* World, bool bPlay)
	{
		if (!World) return;
		for (ULevel* Level : World->GetLevels())
		{
			if (!Level) continue;
			for (AActor* Actor : Level->GetActors())
			{
				if (!Actor || Cast<AVehiclePawn>(Actor)) continue;
				for (UActorComponent* Comp : Actor->GetComponents())
				{
					if (UAudioComponent* Audio = Cast<UAudioComponent>(Comp))
					{
						if (Audio->bLooping && !Audio->bAllowSpatialization && !Audio->SoundPath.empty())
						{
							if (bPlay)
							{
								if (!Audio->IsPlaying())
									Audio->Play();
							}
							else if (Audio->IsPlaying())
							{
								Audio->Stop();
							}
						}
					}
				}
			}
		}
	}

	// Trigger Leg 4 mountain rockfall boulders when player drives onto the 4th road segment
	void TriggerLeg4Rockfall(const UWorld* World)
	{
		if (!World) return;
		int32 Idx = 0;
		for (ULevel* Level : World->GetLevels())
		{
			if (!Level) continue;
			for (AActor* Actor : Level->GetActors())
			{
				if (!Actor) continue;
				const FString& NameStr = Actor->GetName();
				if (NameStr.rfind("Rockfall_Boulder_", 0) != 0) continue;
				for (UActorComponent* Comp : Actor->GetComponents())
				{
					UStaticMeshComponent* Prim = Cast<UStaticMeshComponent>(Comp);
					if (!Prim || !Prim->GetStaticMesh()) continue;
					if (!Prim->BodyInstance.IsValidBodyInstance())
						Prim->RecreatePhysicsState();
					Prim->SetSimulatePhysics(true);
					// Launch boulders cleanly over the stone retaining wall onto Leg 4 road (+Y, slight -X, small upward pop)
					const float SideVel = 11.5f + static_cast<float>(Idx % 3) * 2.4f;
					const float AlongVel = -2.4f - static_cast<float>(Idx % 2) * 1.8f;
					const float UpVel = 2.0f + static_cast<float>(Idx % 2) * 1.2f;
					Prim->BodyInstance.SetLinearVelocity(FVector(AlongVel, SideVel, UpVel), false);
					if (PxRigidDynamic* Dyn = Prim->BodyInstance.GetRigidDynamic())
					{
						if (FPhysicsScene* PhysScene = World->GetPhysicsScene())
						{
							SCOPED_SCENE_WRITE_LOCK(PhysScene->GetPxScene());
							Dyn->setAngularVelocity(PxVec3(6.5f, -3.0f, 2.0f));
							Dyn->wakeUp();
						}
					}
					++Idx;
				}
			}
		}
		if (Idx > 0)
			HTR_LOG(Info, "Leg 4 Rockfall triggered! Released {} boulders onto touge road.", Idx);
	}

	// Exact Akina / Irohazaka Touge downhill centerline (mirrors gen_akina_irohazaka_v4.ps1)
	const std::vector<PxVec2>& GetAkinaTougeWaypoints()
	{
		static const std::vector<PxVec2> Waypoints = []()
		{
			std::vector<PxVec2> Raw;
			Raw.reserve(1600);
			auto CatmullRom = [](const PxVec2& P0, const PxVec2& P1, const PxVec2& P2, const PxVec2& P3, float T)
			{
				const float T2 = T * T;
				const float T3 = T2 * T;
				const float X = 0.5f * ((2.0f * P1.x) + (-P0.x + P2.x) * T +
					(2.0f * P0.x - 5.0f * P1.x + 4.0f * P2.x - P3.x) * T2 +
					(-P0.x + 3.0f * P1.x - 3.0f * P2.x + P3.x) * T3);
				const float Y = 0.5f * ((2.0f * P1.y) + (-P0.y + P2.y) * T +
					(2.0f * P0.y - 5.0f * P1.y + 4.0f * P2.y - P3.y) * T2 +
					(-P0.y + 3.0f * P1.y - 3.0f * P2.y + P3.y) * T3);
				return PxVec2(X, Y);
			};
			auto AddSpline = [&](std::initializer_list<PxVec2> CtrlList, int Steps)
			{
				std::vector<PxVec2> C(CtrlList);
				for (size_t i = 0; i + 1 < C.size(); ++i)
				{
					const PxVec2& P0 = C[i > 0 ? i - 1 : 0];
					const PxVec2& P1 = C[i];
					const PxVec2& P2 = C[i + 1];
					const PxVec2& P3 = C[i + 2 < C.size() ? i + 2 : C.size() - 1];
					for (int k = 0; k < Steps; ++k)
						Raw.push_back(CatmullRom(P0, P1, P2, P3, static_cast<float>(k) / static_cast<float>(Steps)));
				}
			};
			auto AddHairpin = [&](float Cx, float Cy, float R, bool bTurnRight, int Segs)
			{
				for (int i = 0; i <= Segs; ++i)
				{
					const float F = static_cast<float>(i) / static_cast<float>(Segs);
					const float Ang = bTurnRight ? (-0.5f * PxPi + F * PxPi) : (-0.5f * PxPi - F * PxPi);
					Raw.emplace_back(Cx + R * std::cos(Ang), Cy + R * std::sin(Ang));
				}
			};

			constexpr float R = 11.5f;
			AddSpline({ {95.0f, 85.0f}, {165.0f, 85.0f}, {250.0f, 88.0f}, {350.0f, 118.0f}, {455.0f, 84.0f}, {560.0f, 103.5f}, {635.0f, 103.5f} }, 20);
			AddHairpin(635.0f, 115.0f, R, true, 20);
			AddSpline({ {635.0f, 126.5f}, {540.0f, 132.0f}, {420.0f, 178.0f}, {290.0f, 152.0f}, {195.0f, 188.5f}, {140.0f, 188.5f} }, 20);
			AddHairpin(140.0f, 200.0f, R, false, 20);
			AddSpline({ {140.0f, 211.5f}, {220.0f, 222.0f}, {345.0f, 266.0f}, {475.0f, 242.0f}, {565.0f, 278.5f}, {620.0f, 278.5f} }, 20);
			AddHairpin(620.0f, 290.0f, R, true, 20);
			AddSpline({ {620.0f, 301.5f}, {530.0f, 314.0f}, {400.0f, 362.0f}, {270.0f, 336.0f}, {195.0f, 373.5f}, {145.0f, 373.5f} }, 20);
			AddHairpin(145.0f, 385.0f, R, false, 20);
			AddSpline({ {145.0f, 396.5f}, {235.0f, 408.0f}, {360.0f, 456.0f}, {485.0f, 434.0f}, {565.0f, 473.5f}, {615.0f, 473.5f} }, 20);
			AddHairpin(615.0f, 485.0f, R, true, 20);
			AddSpline({ {615.0f, 496.5f}, {515.0f, 514.0f}, {395.0f, 565.0f}, {275.0f, 540.0f}, {180.0f, 595.0f}, {105.0f, 615.0f} }, 20);
			Raw.emplace_back(105.0f, 615.0f);

			// Resample at ~2.5m spacing so look-ahead and curvature queries are uniform
			std::vector<PxVec2> Uniform;
			Uniform.reserve(1400);
			Uniform.push_back(Raw.front());
			float Accum = 0.0f;
			constexpr float StepDist = 2.5f;
			for (size_t i = 1; i < Raw.size(); ++i)
			{
				PxVec2 A = Raw[i - 1];
				const PxVec2 B = Raw[i];
				PxVec2 Diff = B - A;
				float Len = Diff.magnitude();
				if (Len < 1e-3f) continue;
				while (Accum + Len >= StepDist)
				{
					const float T = (StepDist - Accum) / Len;
					A = A + Diff * T;
					Uniform.push_back(A);
					Diff = B - A;
					Len = Diff.magnitude();
					Accum = 0.0f;
				}
				Accum += Len;
			}
			Uniform.push_back(Raw.back());
			return Uniform;
		}();
		return Waypoints;
	}
}

struct AVehiclePawn::FVehiclePhysics
{
	FPhysicsScene* Scene = nullptr;
	FDelegateHandle PreStepHandle = 0;
	FDelegateHandle PostStepHandle = 0;
	PxVehicleDrive4W* Drive = nullptr;
	PxBatchQuery* BatchQuery = nullptr;
	PxVehicleDrivableSurfaceToTireFrictionPairs* Friction = nullptr;
	PxRaycastQueryResult RayHits[WheelCount]{};
	PxWheelQueryResult WheelResults[WheelCount]{};
	PxRigidDynamic* ChassisBody = nullptr;
	bool bAvanteN = false;
	bool bHondaNSX = false;
	bool bToyotaAE86 = false;
	bool bLancerEvo9 = false;
	float OriginalMass = 0.0f;
	PxTransform OriginalCenterOfMass{PxIdentity};
	PxVec3 OriginalInertiaTensor{0.0f};
	PxShape* ChassisShape = nullptr;
	PxBoxGeometry OriginalBox;
	PxTransform OriginalShapePose{PxIdentity};
	bool bRaisedChassis = false;
	PxFilterData OriginalQueryFilter;
	PxFilterData OriginalSimulationFilter;
	FDelegateHandle ContactHandle = 0;
	std::unique_ptr<UStaticMesh> DentedMesh;
	bool bMeshDentDirty = false;
	bool bBoostVignetteApplied = false;
	PxVec3 LastTirePoints[WheelCount]{};
	bool bHasTirePoint[WheelCount]{};
	float OpponentLane = 2.3f;
	int32 LastGroundedWheels = -1;
	struct FPose
	{
		FTransform Chassis;
		FTransform Wheels[WheelCount];
	};
	FPose PreviousPose;
	FPose CurrentPose;
	FVehicleHudTelemetry RawTelemetry;
	FVehicleHudTelemetry SmoothedTelemetry;
	float HudTime = 0.0f;

	// Camera mode cycling ('C'), vehicle reset ('R'), and lights/ribbons ('L') state
	int32 CameraMode = 0;
	bool bPrevCKeyDown = false;
	bool bPrevRKeyDown = false;
	bool bPrevLKeyDown = false;
	// 마우스 입력이 없으면 체이스 카메라를 차 뒤로 되돌린다
	float CameraIdleTime = 0.0f;
	FRotator LastControlRotation;
	float DefaultControlPitch = 0.0f;
	bool bHasLastControlRotation = false;
	bool bLightsOn = true;
	bool bRibbonsEmitting = false;
	USpotLightComponent* Headlights[2]{};
	USpotLightComponent* Taillights[2]{};
	UParticleSystemComponent* TailRibbons[2]{};
	FVector HeadlightBaseLoc[2]{};
	FQuat HeadlightBaseQuat[2]{};
	FVector TaillightBaseLoc[2]{};
	FQuat TaillightBaseQuat[2]{};
	FVector TailRibbonBaseLoc[2]{};
	UParticleSystem* TailRibbonTemplate = nullptr;
	// Drift Tire Smoke (rear wheels L/R) & Skidmark Slip State
	UParticleSystemComponent* DriftSmoke[2]{};
	UParticleSystem* DriftSmokeTemplate = nullptr;
	bool bDriftSmokeActive[2]{};
	float WheelDriftIntensity[WheelCount]{};
	bool bRivalDrifting = false;
	// #3 Hazard / Brake / Reverse lights
	bool bHazardLightsOn = false;
	bool bPrevZKeyDown = false;
	float HazardTimer = 0.0f;
	// #5 Exhaust Backfire (flame burst + orange flash light)
	UParticleSystemComponent* ExhaustBackfire = nullptr;
	UParticleSystem* BackfireTemplate = nullptr;
	UPointLightComponent* ExhaustFlashLight = nullptr;
	float BackfireTimer = 0.0f;
	bool bBackfireActive = false;
	int32 PrevGear = 1;
	float PrevRpmRatio = 0.0f;
	bool bPrevAccelerate = false;
	// #6 Collision Metallic Sparks
	UParticleSystemComponent* CollisionSparks = nullptr;
	UParticleSystem* SparkTemplate = nullptr;
	float SparkTimer = 0.0f;
	bool bSparksActive = false;
	float CollisionShake = 0.0f;
	// Vehicle Audio (Engine RPM pitch, Drift tire skid, Backfire pop, Chassis impact)
	UAudioComponent* EngineAudio = nullptr;
	UAudioComponent* SkidAudio = nullptr;
	UAudioComponent* BackfireAudio = nullptr;
	UAudioComponent* ImpactAudio = nullptr;
	float SmoothedSkidVol = 0.0f;
	bool bBackfirePopPending = false;
	float PendingImpactVol = 0.0f;
	float ImpactSoundCooldown = 0.0f;
	// Intro Sequence -> 3, 2, 1, GO! Race Start Gate & Akina Touge Rival AI
	enum class ERacePhase : uint8 { IntroSequence, Countdown, Racing };
	ERacePhase RacePhase = ERacePhase::Racing;
	float IntroElapsed = 0.0f;
	float CountdownTimer = 0.0f;
	float GoBannerTimer = 0.0f;
	float RaceElapsedSec = 0.0f;
	int32 TougeWaypointIdx = 0;
	bool bLeg4RockfallTriggered = false;
	// Native Runtime UUserWidget HUD (Forza-style Circular Tachometer, Countdown, Heading-Up Circular Radar Minimap)
	UUserWidget* HudWidget = nullptr;
	UTextBlock* HudSpeedText = nullptr;
	UTextBlock* HudGearText = nullptr;
	UTextBlock* HudHintText = nullptr;
	UCanvasPanel* HudCountdownBox = nullptr;
	UTextBlock* HudCountdownMain = nullptr;
	UTextBlock* HudCountdownSub = nullptr;
	UCanvasPanel* HudMinimapHeader = nullptr;
	UTextBlock* HudRankText = nullptr;
	UTextBlock* HudGapText = nullptr;
	UTextBlock* HudTimerText = nullptr;
	// #8 Dynamic FOV / Shake, #9 Drift Look-Ahead, #10 Weight Transfer (Squat/Dive/Roll)
	float SmoothedFov = 70.0f;
	float SmoothedDriftYaw = 0.0f;
	float LiveForwardSpeed = 0.0f;
	float LiveSideSpeed = 0.0f;
	float PrevForwardSpeed = 0.0f;
	float LiveAccelG = 0.0f;
	float LiveLatG = 0.0f;
	float VisualBodyPitchDeg = 0.0f;
	float VisualBodyRollDeg = 0.0f;
	// Animated AE86 Pop-Up Headlights ('L' key opens -90 deg <-> closes 0 deg flush!)
	UStaticMeshComponent* PopUpHeadlights[2]{};
	FVector PopUpBaseLoc[2]{};
	float PopUpOpenAlpha = 1.0f;
	bool bSavedDefaultArm = false;
	float DefaultArmLength = 6.5f;
	FVector DefaultTargetOffset{0.0f, 0.0f, 1.3f};
	FVector DefaultSocketOffset{0.0f, 0.0f, 0.0f};
	FRotator DefaultArmRotation{25.0f, 0.0f, 0.0f};
	bool bDefaultUsePawnControlRot = true;
	bool bDefaultInheritPitch = true;
	bool bDefaultEnableLag = true;
	bool bDefaultDoCollisionTest = true;

	void ApplyCorneringAssist(float ForwardSpeed, const PxVec3& GroundNormal) const
	{
		const float Strength = PxClamp((ForwardSpeed - 5.0f) / 7.0f, 0.0f, 1.0f);
		if (Strength == 0.0f)
			return;

		// 접지면 위에서만 횡미끄럼을 줄인다. 앞쪽 속도는 타이어와 구동계가 결정한다.
		const PxVec3 Up = GroundNormal.getNormalized();
		const PxVec3 Right = Up.cross(ChassisBody->getGlobalPose().q.getBasisVector0()).getNormalized();
		const float SideSpeed = ChassisBody->getLinearVelocity().dot(Right);
		const float SideAcceleration = PxClamp(-5.2f * SideSpeed, -10.5f, 10.5f);
		ChassisBody->addForce(Right * (SideAcceleration * Strength), PxForceMode::eACCELERATION);

		const float SteerAngle = 0.5f * (WheelResults[0].steerAngle + WheelResults[1].steerAngle);
		const float Wheelbase = Drive->mDriveSimData.getAckermannGeometryData().mAxleSeparation;
		const float YawRate = ForwardSpeed * PxTan(SteerAngle) / Wheelbase;
		const float MaxYawRate = 24.0f / PxMax(ForwardSpeed, 5.0f);
		const float TargetYawRate = PxClamp(YawRate, -MaxYawRate, MaxYawRate);
		const float ActualYawRate = ChassisBody->getAngularVelocity().dot(Up);
		const float YawAcceleration = PxClamp(6.5f * (TargetYawRate - ActualYawRate), -5.0f, 5.0f);
		ChassisBody->addTorque(Up * (YawAcceleration * Strength), PxForceMode::eACCELERATION);
	}

	~FVehiclePhysics()
	{
		if (ChassisShape)
		{
			ChassisShape->setQueryFilterData(OriginalQueryFilter);
			if (ContactHandle)
				ChassisShape->setSimulationFilterData(OriginalSimulationFilter);
			if (bRaisedChassis)
			{
				ChassisShape->setGeometry(OriginalBox);
				ChassisShape->setLocalPose(OriginalShapePose);
			}
		}
		if (BatchQuery)
			BatchQuery->release();
		if (Drive)
			Drive->free();
		if (ChassisBody)
		{
			ChassisBody->setMass(OriginalMass);
			ChassisBody->setCMassLocalPose(OriginalCenterOfMass);
			ChassisBody->setMassSpaceInertiaTensor(OriginalInertiaTensor);
		}
		if (Friction)
			Friction->release();
	}
};

AVehiclePawn::AVehiclePawn()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = ETickingGroup::PostPhysics;

	UStaticMeshComponent* Chassis = CreateDefaultSubobject<UStaticMeshComponent>("Chassis");
	SetRootComponent(Chassis);
	Chassis->SetSimulatePhysics(true);
	Chassis->bReceivesDecals = false;

	const char* WheelNames[WheelCount] = {"WheelFL", "WheelFR", "WheelRL", "WheelRR"};
	UStaticMesh* Cylinder = UAssetManager::GetAssetByPath<UStaticMesh>("Cylinder");
	for (PxU32 Index = 0; Index < WheelCount; ++Index)
	{
		UVehicleWheelMeshComponent* WheelMesh = CreateDefaultSubobject<UVehicleWheelMeshComponent>(WheelNames[Index]);
		WheelMesh->SetStaticMesh(Cylinder);
		WheelMesh->SetupAttachment(Chassis);
		WheelMesh->bGenerateOverlapEvents = false;
		WheelMesh->bReceivesDecals = false;
		WheelMesh->SetVisibility(false);
		WheelMeshes[Index] = WheelMesh;
	}

	USpringArmComponent* SpringArm = CreateDefaultSubobject<USpringArmComponent>("SpringArmComponent");
	SpringArm->SetupAttachment(Chassis);
	SpringArm->PrimaryComponentTick.TickGroup = ETickingGroup::PostUpdateWork;
	SpringArm->TargetArmLength = 6.5f;
	// 장애물에 막혀 팔이 짧아져도 카메라가 차체 위에 머물도록 한다.
	SpringArm->TargetOffset = FVector(0.0f, 0.0f, 1.30f);
	SpringArm->SetRelativeRotation({25.0f, 0.0f, 0.0f});
	SpringArm->bInheritPitch = false;
	SpringArm->bInheritRoll = false;
	SpringArm->bEnableCameraLag = true;
	SpringArm->CameraLagSpeed = 15.0f;
	SpringArm->CameraLagMaxDistance = 1.75f;
	SpringArm->bEnableCameraRotationLag = true;
	SpringArm->CameraRotationLagSpeed = 8.0f;
	SpringArm->CameraCollisionRecoverySpeed = 5.0f;
	SpringArm->bDrawDebug = false;

	UCameraComponent* Camera = CreateDefaultSubobject<UCameraComponent>("CameraComponent");
	Camera->SetupAttachment(SpringArm);
	Camera->SetExternalInputManaged(true);
}

AVehiclePawn::~AVehiclePawn() = default;

void AVehiclePawn::BeginPlay()
{
	Super::BeginPlay();
	if (!HasBegunPlay() || VehiclePhysics)
		return;

	for (UActorComponent* Comp : GetComponents())
	{
		if (URivalDriverComponent* Driver = Cast<URivalDriverComponent>(Comp))
		{
			RivalDriver = Driver;
			break;
		}
	}

	FPhysicsScene* Scene = GetWorld()->GetPhysicsScene();
	UStaticMeshComponent* Chassis = Cast<UStaticMeshComponent>(GetRootComponent());
	PxRigidDynamic* Body = Chassis ? Chassis->GetBodyInstance()->GetRigidDynamic() : nullptr;
	if (!Scene || !Scene->GetPxScene() || !Body)
		return;

	SCOPED_SCENE_WRITE_LOCK(Scene->GetPxScene());

	PxShape* Shape = nullptr;
	PxBoxGeometry Box;
	PxMaterial* Material = nullptr;
	if (Body->getNbShapes() != 1 || Body->getShapes(&Shape, 1) != 1 ||
		!Shape->getBoxGeometry(Box) || Shape->getMaterials(&Material, 1) != 1)
	{
		HTR_LOG(Warning, "Vehicle Pawn requires a single box chassis");
		return;
	}

	auto State = std::make_unique<FVehiclePhysics>();
	State->Scene = Scene;

	PxBatchQueryDesc QueryDesc(WheelCount, 0, 0);
	QueryDesc.preFilterShader = FilterSuspensionHit;
	QueryDesc.queryMemory.userRaycastResultBuffer = State->RayHits;
	State->BatchQuery = Scene->GetPxScene()->createBatchQuery(QueryDesc);
	State->Friction = PxVehicleDrivableSurfaceToTireFrictionPairs::allocate(1, 1);
	if (!State->BatchQuery || !State->Friction)
		return;

	const PxMaterial* SurfaceMaterials[] = {Material};
	const PxVehicleDrivableSurfaceType SurfaceTypes[] = {{0}};
	State->Friction->setup(1, 1, SurfaceMaterials, SurfaceTypes);

	const UStaticMesh* ChassisMesh = Chassis->GetStaticMesh();
	const bool bAvanteN = ChassisMesh && ChassisMesh->GetPath().ends_with("/AvanteN_Body_Static.fbx.bin");
	const bool bHondaNSX = ChassisMesh && ChassisMesh->GetPath().ends_with("/HondaNSX_Body_Static.fbx.bin");
	const bool bToyotaAE86 = ChassisMesh && ChassisMesh->GetPath().ends_with("/AE86_Body_Static.fbx.bin");
	const bool bLancerEvo9 = ChassisMesh && ChassisMesh->GetPath().ends_with("/Evo9_Body_Static.fbx.bin");
	const bool bTunedCar = bAvanteN || bHondaNSX || bToyotaAE86 || bLancerEvo9;
	State->bAvanteN = bTunedCar;
	State->bHondaNSX = bHondaNSX;
	State->bToyotaAE86 = bToyotaAE86;
	State->bLancerEvo9 = bLancerEvo9;
	if (bTunedCar || bRacingOpponent)
		State->Friction->setTypePairFriction(0, 0, 1.45f);
	State->ChassisBody = Body;
	State->ChassisShape = Shape;
	State->OriginalQueryFilter = Shape->getQueryFilterData();
	State->OriginalMass = Body->getMass();
	State->OriginalCenterOfMass = Body->getCMassLocalPose();
	State->OriginalInertiaTensor = Body->getMassSpaceInertiaTensor();
	const PxVec3 ShapeCenter = Shape->getLocalPose().p;
	if (bUseIntegratedWheelMesh)
	{
		// The imported wheel geometry reaches the ground. Leave room below the collision box for suspension travel.
		State->OriginalBox = Box;
		State->OriginalShapePose = Shape->getLocalPose();
		const float Clearance = PxMin(WheelRadius * 0.7f, Box.halfExtents.z * 0.4f);
		PxBoxGeometry RaisedBox = Box;
		RaisedBox.halfExtents.z -= Clearance;
		PxTransform RaisedPose = State->OriginalShapePose;
		RaisedPose.p.z += Clearance;
		Shape->setGeometry(RaisedBox);
		Shape->setLocalPose(RaisedPose);
		State->bRaisedChassis = true;
	}
	if ((bTunedCar || bRacingOpponent) && !PxRigidBodyExt::setMassAndUpdateInertia(*Body, bTunedCar ? 1450.0f : 2200.0f))
		return;

	PxVehicleWheelsSimData* Wheels = PxVehicleWheelsSimData::allocate(WheelCount);
	Wheels->setChassisMass(Body->getMass());

	PxVehicleWheelData Wheel;
	Wheel.mRadius = bToyotaAE86 ? 0.3305f : (bLancerEvo9 ? 0.3242f : (bHondaNSX ? 0.3293f : WheelRadius));
	Wheel.mWidth = bToyotaAE86 ? 0.2175f : (bLancerEvo9 ? 0.2630f : (bHondaNSX ? 0.2896f : (bAvanteN ? 0.23f : WheelWidth)));
	Wheel.mMOI = 0.5f * Wheel.mMass * Wheel.mRadius * Wheel.mRadius;

	const float FrontX = bToyotaAE86 ? 1.2651f : (bLancerEvo9 ? 1.3486f : (bHondaNSX ? 1.31715f : (bAvanteN ? 1.38677f : Box.halfExtents.x * 0.8f)));
	const float RearX = bToyotaAE86 ? 1.1433f : (bLancerEvo9 ? 1.2981f : FrontX);
	const float Y = bToyotaAE86 ? 0.6934f : (bLancerEvo9 ? 0.7725f : (bHondaNSX ? 0.79531f : (bAvanteN ? 0.80915f : Box.halfExtents.y * (bUseIntegratedWheelMesh ? 0.84f : 1.0f) +
		(bUseIntegratedWheelMesh ? 0.0f : Wheel.mWidth * 0.5f))));
	const float Z = bToyotaAE86 ? -0.3206f : (bLancerEvo9 ? -0.3146f : (bHondaNSX ? -0.26090f : (bAvanteN ? -0.39166f : -Box.halfExtents.z + (bUseIntegratedWheelMesh ? WheelRadius : 0.0f))));
	const PxVec3 WheelPositions[] = {
		{  FrontX, -Y, Z}, {  FrontX, Y, Z}, // 앞 왼쪽, 앞 오른쪽
		{ -RearX,  -Y, Z}, { -RearX,  Y, Z}  // 뒤 왼쪽, 뒤 오른쪽
	};

	const PxVec3 WheelOrigin = bTunedCar ? PxVec3(0.0f) : ShapeCenter;
	PxTransform CenterOfMass = Body->getCMassLocalPose();
	CenterOfMass.p.z = ShapeCenter.z - Box.halfExtents.z * 0.7f;
	Body->setCMassLocalPose(CenterOfMass);

	float SprungMasses[WheelCount]{};
	if (bTunedCar || bRacingOpponent)
	{
		PxVehicleComputeSprungMasses(WheelCount, WheelPositions, CenterOfMass.p - WheelOrigin, Body->getMass(), 2, SprungMasses);
		Wheels->setSubStepCount(5.0f, 4, 3);
	}

	PxVec3 InertiaTensor = Body->getMassSpaceInertiaTensor();
	InertiaTensor.y *= 2.0f;
	Body->setMassSpaceInertiaTensor(InertiaTensor);

	for (PxU32 Index = 0; Index < WheelCount; ++Index)
	{
		const PxVec3 WheelPosition = WheelPositions[Index] + WheelOrigin;
		const PxVec3 Offset = WheelPosition - CenterOfMass.p;
		const bool bFrontWheel =
			Index == PxVehicleDrive4WWheelOrder::eFRONT_LEFT ||
			Index == PxVehicleDrive4WWheelOrder::eFRONT_RIGHT;
		Wheel.mMaxSteer = bFrontWheel ? PxPi * (bTunedCar ? (48.0f / 180.0f) : (42.0f / 180.0f)) : 0.0f;
		Wheel.mMaxBrakeTorque = bFrontWheel ? 3600.0f : 2600.0f;
		Wheel.mMaxHandBrakeTorque = bFrontWheel ? 0.0f : 4800.0f;
		Wheels->setWheelData(Index, Wheel);
		Wheels->setTireData(Index, PxVehicleTireData{});
		if (bTunedCar || bRacingOpponent)
		{
			PxVehicleSuspensionData Suspension = Wheels->getSuspensionData(Index);
			Suspension.mSprungMass = SprungMasses[Index];
			Suspension.mSpringStrength = Suspension.mSprungMass * 120.0f;
			Suspension.mSpringDamperRate = Suspension.mSprungMass * 17.0f;
			Suspension.mMaxCompression = 0.16f;
			Suspension.mMaxDroop = 0.18f;
			Wheels->setSuspensionData(Index, Suspension);
		}
		Wheels->setWheelCentreOffset(Index, Offset);
		Wheels->setSuspTravelDirection(Index, PxVec3(0.0f, 0.0f, -1.0f));
		Wheels->setSuspForceAppPointOffset(Index, Offset);
		Wheels->setTireForceAppPointOffset(Index, Offset);
		Wheels->setWheelShapeMapping(Index, -1);
		State->WheelResults[Index].localPose = PxTransform(WheelPosition);
	}

	PxVehicleAckermannGeometryData Steering;
	Steering.mAxleSeparation = FrontX + RearX;
	Steering.mFrontWidth = 2.0f * Y;
	Steering.mRearWidth = 2.0f * Y;

	PxVehicleEngineData Engine;
	PxVehicleGearsData Gears;
	PxVehicleAutoBoxData AutoBox;
	if (bTunedCar || bRacingOpponent)
	{
		// 데모용 레이스 튜닝: 저단의 구동력을 높이고 변속 중 가속이 끊기는 시간을 줄인다.
		Engine.mPeakTorque = 720.0f;
		Engine.mMaxOmega = 720.0f;
		Gears.setGearRatio(PxVehicleGearsData::eSECOND, 2.55f);
		Gears.setGearRatio(PxVehicleGearsData::eTHIRD, 1.75f);
		Gears.setGearRatio(PxVehicleGearsData::eFOURTH, 1.24f);
		Gears.mSwitchTime = 0.15f;
		AutoBox.setLatency(0.35f);
		for (PxU32 Gear = PxVehicleGearsData::eFIRST; Gear < Gears.mNbRatios; ++Gear)
			AutoBox.mUpRatios[Gear] = 0.84f;
	}

	PxVehicleDriveSimData4W DriveSettings;
	DriveSettings.setEngineData(Engine);
	DriveSettings.setGearsData(Gears);
	DriveSettings.setClutchData(PxVehicleClutchData{});
	DriveSettings.setAutoBoxData(AutoBox);
	DriveSettings.setDiffData(PxVehicleDifferential4WData{});
	DriveSettings.setAckermannGeometryData(Steering);
	State->Drive = PxVehicleDrive4W::create(
		PhysXSDK::GetPhysics(), Body, *Wheels, DriveSettings, 0);
	Wheels->free();
	if (!State->Drive)
		return;

	State->Drive->mDriveDynData.forceGearChange(PxVehicleGearsData::eFIRST);
	State->Drive->mDriveDynData.setUseAutoGears(true);

	PxFilterData QueryFilter = State->OriginalQueryFilter;
	QueryFilter.word3 |= VehicleChassisQueryBit;
	Shape->setQueryFilterData(QueryFilter);

	State->CurrentPose.Chassis = GetActorTransform();
	for (uint32 Index = 0; Index < WheelCount; ++Index)
		State->CurrentPose.Wheels[Index] = WheelMeshes[Index]->GetTransform();
	State->PreviousPose = State->CurrentPose;

	State->PreStepHandle = Scene->OnPreStep.AddDynamic(this, &AVehiclePawn::TickVehiclePhysics);
	if (State->PreStepHandle != 0)
	{
		State->PostStepHandle = Scene->OnPostStep.AddDynamic(this, &AVehiclePawn::SyncWheelMeshes);
		if (bRacingDemo || RivalDriver)
		{
			State->OriginalSimulationFilter = Shape->getSimulationFilterData();
			PxFilterData SimulationFilter = State->OriginalSimulationFilter;
			SimulationFilter.word3 |= FPhysicsScene::ContactReportBit;
			Shape->setSimulationFilterData(SimulationFilter);
			State->ContactHandle = Chassis->OnComponentContact.AddDynamic(this, &AVehiclePawn::HandleChassisContact);
			if (!bRacingOpponent)
				GetWorld()->GetScene().TireMarkTexture = UAssetManager::GetAssetByPath<UTexture2D>("Models/RacingDemo/TireMark.png");
		}
		for (UActorComponent* Comp : GetComponents())
		{
			if (USpringArmComponent* Arm = Cast<USpringArmComponent>(Comp))
			{
				State->bSavedDefaultArm = true;
				State->DefaultArmLength = Arm->TargetArmLength;
				State->DefaultTargetOffset = Arm->TargetOffset;
				State->DefaultSocketOffset = Arm->SocketOffset;
				State->DefaultArmRotation = Arm->GetRelativeRotation();
				State->bDefaultUsePawnControlRot = Arm->bUsePawnControlRotation;
				State->bDefaultInheritPitch = Arm->bInheritPitch;
				State->bDefaultEnableLag = Arm->bEnableCameraLag;
				State->bDefaultDoCollisionTest = Arm->bDoCollisionTest;
				break;
			}
		}
		if (HasAutoPlayIntroSequence(GetWorld()))
		{
			State->RacePhase = FVehiclePhysics::ERacePhase::IntroSequence;
			State->IntroElapsed = 0.0f;
			State->SmoothedTelemetry.bIntroPlaying = true;
		}

		// Build Native Runtime UUserWidget HUD (Forza Horizon Circular Tachometer + Heading-Up Circular Radar Minimap)
		if (!bRacingOpponent && GetWorld() && GetWorld()->IsGameWorld())
		{
			auto MakeText = [](UPanelWidget* Parent, const FString& Str, float FontSize, int32 Justify,
				const FVector4& Anchors, const FVector4& Offsets, const FLinearColor& Col,
				float AlignX = 0.0f, float AlignY = 0.0f, int32 ZOrd = 2) -> UTextBlock*
			{
				UTextBlock* Txt = NewObject<UTextBlock>();
				Txt->Text = Str;
				Txt->FontSize = FontSize;
				Txt->Justification = Justify;
				Txt->Anchors = Anchors;
				Txt->Offsets = Offsets;
				Txt->AlignmentX = AlignX;
				Txt->AlignmentY = AlignY;
				Txt->ColorAndOpacity = Col;
				Txt->ZOrder = ZOrd;
				Txt->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);
				Txt->OnLoaded();
				Parent->AddChild(Txt);
				return Txt;
			};

			UUserWidget* Hud = NewObject<UUserWidget>();
			Hud->SetOwningWorld(GetWorld());
			Hud->Visibility = static_cast<int32>(
				State->SmoothedTelemetry.bIntroPlaying ? EUIVisibility::Hidden : EUIVisibility::HitTestInvisible);

			UCanvasPanel* Root = NewObject<UCanvasPanel>();
			Root->Visibility = static_cast<int32>(EUIVisibility::HitTestInvisible);

			// 1) Bottom-Right Circular Tachometer & Speedometer MSDF Text labels (aligned to circle center at (-182, -154))
			State->HudGearText = MakeText(Root, "1", 38.0f, 1,
				FVector4(1, 1, 1, 1), FVector4(-182.0f, -154.0f, 64.0f, 48.0f),
				FLinearColor(0.98f, 0.99f, 1.0f, 1.0f), 0.5f, 0.5f, 3);
			MakeText(Root, "KM/H", 16.0f, 2,
				FVector4(1, 1, 1, 1), FVector4(-44.0f, -118.0f, 80.0f, 22.0f),
				FLinearColor(0.84f, 0.87f, 0.92f, 0.92f), 1.0f, 0.5f, 3);
			State->HudSpeedText = MakeText(Root, "0", 72.0f, 2,
				FVector4(1, 1, 1, 1), FVector4(-44.0f, -72.0f, 210.0f, 76.0f),
				FLinearColor(1.0f, 1.0f, 1.0f, 1.0f), 1.0f, 0.5f, 3);
			State->HudHintText = MakeText(Root, "[C] CHASE  [L] LIGHT ON  [R] RESET", 13.0f, 2,
				FVector4(1, 1, 1, 1), FVector4(-44.0f, -24.0f, 290.0f, 20.0f),
				FLinearColor(0.76f, 0.80f, 0.86f, 0.82f), 1.0f, 0.5f, 3);

			// 2) Center 3-2-1-GO! Countdown Text (backed by circular glow ring in OnPaintBackground)
			UCanvasPanel* CdBox = NewObject<UCanvasPanel>();
			CdBox->Anchors = FVector4(0.5f, 0.36f, 0.5f, 0.36f);
			CdBox->Offsets = FVector4(0.0f, 0.0f, 360.0f, 220.0f);
			CdBox->AlignmentX = 0.5f;
			CdBox->AlignmentY = 0.5f;
			CdBox->Visibility = static_cast<int32>(EUIVisibility::Hidden);
			Root->AddChild(CdBox);
			State->HudCountdownBox = CdBox;

			State->HudCountdownMain = MakeText(CdBox, "3", 122.0f, 1,
				FVector4(0.5f, 0.5f, 0.5f, 0.5f), FVector4(0.0f, -4.0f, 300.0f, 140.0f),
				FLinearColor(1.0f, 0.88f, 0.42f, 1.0f), 0.5f, 0.5f, 3);
			State->HudCountdownSub = MakeText(CdBox, "GET READY", 20.0f, 1,
				FVector4(0.5f, 1.0f, 0.5f, 1.0f), FVector4(0.0f, 22.0f, 340.0f, 28.0f),
				FLinearColor(0.94f, 0.96f, 1.0f, 0.94f), 0.5f, 0.0f, 3);

			// 3) Bottom-Left Circular Radar Minimap Status Strip (just above circular radar at (140, -142), R=106)
			UCanvasPanel* MapHdr = NewObject<UCanvasPanel>();
			MapHdr->Anchors = FVector4(0.0f, 1.0f, 0.0f, 1.0f);
			MapHdr->Offsets = FVector4(34.0f, -262.0f, 212.0f, 28.0f);
			MapHdr->AlignmentX = 0.0f;
			MapHdr->AlignmentY = 1.0f;
			MapHdr->Visibility = static_cast<int32>(EUIVisibility::Hidden);
			Root->AddChild(MapHdr);
			State->HudMinimapHeader = MapHdr;

			State->HudRankText = MakeText(MapHdr, "1ST", 18.0f, 0,
				FVector4(0, 0, 0, 1), FVector4(0.0f, 0.0f, 52.0f, 0.0f),
				FLinearColor(1.0f, 0.84f, 0.33f, 1.0f), 0, 0, 3);
			State->HudGapText = MakeText(MapHdr, "+0m", 15.0f, 0,
				FVector4(0, 0, 0, 1), FVector4(50.0f, 0.0f, 70.0f, 0.0f),
				FLinearColor(0.84f, 0.88f, 0.94f, 0.92f), 0, 0, 3);
			State->HudTimerText = MakeText(MapHdr, "00:00.0", 16.0f, 2,
				FVector4(1, 0, 1, 1), FVector4(0.0f, 0.0f, 96.0f, 0.0f),
				FLinearColor(0.95f, 0.97f, 1.0f, 0.95f), 1.0f, 0, 3);

			// Native Vector Painting inside UUserWidget::Paint() via FUIDrawList!
			FVehiclePhysics* RawState = State.get();
			Hud->OnPaintBackground = [RawState](FUIDrawList& DrawList, const FUIRect& Rect, float Scale, float Opacity)
			{
				if (!RawState || Opacity <= 0.01f) return;
				const FVehicleHudTelemetry& T = RawState->SmoothedTelemetry;
				if (T.bIntroPlaying) return;

				constexpr float Deg2Rad = 3.14159265359f / 180.0f;
				constexpr float TwoPi = 6.28318530718f;
				const float S = Scale;

				// === A) Bottom-Right Forza Horizon Circular Tachometer ===
				{
					const FVector2 Center(Rect.X + Rect.W - 182.0f * S, Rect.Y + Rect.H - 154.0f * S);
					const float R = 112.0f * S;
					constexpr float StartRad = 128.0f * Deg2Rad;
					constexpr float SweepRad = 240.0f * Deg2Rad;
					constexpr float RedlineRad = StartRad + SweepRad * (7.0f / 8.0f);
					constexpr float EndRad = StartRad + SweepRad;

					// Soft dark circular dial backdrop
					DrawList.AddCircleFilled(Center, R * 1.12f, FLinearColor(0.04f, 0.05f, 0.07f, 0.36f * Opacity), 48);
					DrawList.AddCircleFilled(Center, R * 0.96f, FLinearColor(0.05f, 0.06f, 0.09f, 0.44f * Opacity), 48);

					// Outer tachometer arc (0..7 crisp light grey, 7..8 vibrant crimson-pink redline)
					DrawList.AddArc(Center, R, StartRad, RedlineRad, 2.8f * S, FLinearColor(0.80f, 0.83f, 0.88f, 0.80f * Opacity), 44);
					DrawList.AddArc(Center, R, RedlineRad, EndRad, 7.5f * S, FLinearColor(0.95f, 0.16f, 0.44f, 0.42f * Opacity), 14);
					DrawList.AddArc(Center, R, RedlineRad, EndRad, 3.6f * S, FLinearColor(0.98f, 0.22f, 0.48f, 0.96f * Opacity), 14);

					// 17 crisp major & minor RPM ticks around the circle
					for (int32 i = 0; i <= 16; ++i)
					{
						const float Frac = static_cast<float>(i) / 16.0f;
						const float Ang = StartRad + SweepRad * Frac;
						const bool bMajor = (i % 2 == 0);
						const bool bRed = (i >= 14);
						const float ca = std::cos(Ang), sa = std::sin(Ang);
						const float InnerR = R - (bMajor ? 11.0f : 5.5f) * S;
						const FLinearColor TickCol = bRed
							? FLinearColor(0.98f, 0.24f, 0.50f, 0.96f * Opacity)
							: (bMajor ? FLinearColor(0.88f, 0.90f, 0.94f, 0.88f * Opacity) : FLinearColor(0.68f, 0.71f, 0.76f, 0.55f * Opacity));
						DrawList.AddLine(
							FVector2(Center.X + ca * InnerR, Center.Y + sa * InnerR),
							FVector2(Center.X + ca * R, Center.Y + sa * R),
							(bMajor ? 2.4f : 1.4f) * S, TickCol);
					}

					// Dynamic trailing sweep glow behind the animated RPM needle
					const float Rpm = std::clamp(T.RpmRatio, 0.0f, 1.0f);
					const float NeedleAng = StartRad + SweepRad * Rpm;
					const bool bInRedline = Rpm >= (7.0f / 8.0f);
					const float TrailSpan = std::min(Rpm * SweepRad, 34.0f * Deg2Rad);
					if (TrailSpan > 0.01f)
					{
						constexpr int32 TrailSteps = 10;
						for (int32 i = 0; i < TrailSteps; ++i)
						{
							const float t0 = static_cast<float>(i) / static_cast<float>(TrailSteps);
							const float t1 = static_cast<float>(i + 1) / static_cast<float>(TrailSteps);
							const float a0 = NeedleAng - TrailSpan * (1.0f - t0);
							const float a1 = NeedleAng - TrailSpan * (1.0f - t1);
							const float Alpha = t1 * t1 * (bInRedline ? 0.58f : 0.36f) * Opacity;
							const FLinearColor TrailCol = bInRedline
								? FLinearColor(0.98f, 0.22f, 0.50f, Alpha)
								: FLinearColor(0.88f, 0.94f, 1.0f, Alpha);
							DrawList.AddArcBand(Center, R * 0.58f, R * 0.99f, a0, a1, TrailCol, 2);
						}
					}

					// Floating white-core animated tachometer needle ("작대기")
					const float cn = std::cos(NeedleAng), sn = std::sin(NeedleAng);
					const FVector2 NeedleIn(Center.X + cn * (R * 0.52f), Center.Y + sn * (R * 0.52f));
					const FVector2 NeedleOut(Center.X + cn * (R * 1.04f), Center.Y + sn * (R * 1.04f));
					DrawList.AddLine(NeedleIn, NeedleOut, 8.0f * S,
						bInRedline ? FLinearColor(1.0f, 0.25f, 0.52f, 0.55f * Opacity) : FLinearColor(0.82f, 0.92f, 1.0f, 0.45f * Opacity));
					DrawList.AddLine(NeedleIn, NeedleOut, 3.4f * S, FLinearColor(1.0f, 1.0f, 1.0f, 1.0f * Opacity));

					// Center gear ring
					const float GearR = 29.0f * S;
					DrawList.AddCircleFilled(Center, GearR, FLinearColor(0.06f, 0.07f, 0.10f, 0.72f * Opacity), 32);
					DrawList.AddArc(Center, GearR, 0.0f, TwoPi, 2.2f * S,
						bInRedline ? FLinearColor(0.98f, 0.25f, 0.50f, 0.95f * Opacity) : FLinearColor(0.82f, 0.85f, 0.90f, 0.82f * Opacity), 32);
				}

				// === B) Center 3-2-1-GO! Circular Glow Backdrop ===
				if (T.CountdownStage >= 0 && T.CountdownAlpha > 0.01f)
				{
					const float A = std::clamp(T.CountdownAlpha, 0.0f, 1.0f) * Opacity;
					const float Pop = std::clamp(T.CountdownScale, 0.85f, 1.65f);
					const bool bGo = (T.CountdownStage == 0);
					const FVector2 CdCenter(Rect.X + Rect.W * 0.5f, Rect.Y + Rect.H * 0.36f);
					const float RingR = (bGo ? 104.0f : 90.0f) * S * (0.90f + 0.10f * Pop);
					DrawList.AddCircleFilled(CdCenter, RingR * 1.15f, FLinearColor(0.03f, 0.04f, 0.07f, 0.44f * A), 48);
					DrawList.AddCircleFilled(CdCenter, RingR * 0.94f, FLinearColor(0.05f, 0.06f, 0.10f, 0.68f * A), 48);
					DrawList.AddArc(CdCenter, RingR, 0.0f, TwoPi, 8.0f * S,
						bGo ? FLinearColor(1.0f, 0.25f, 0.40f, 0.48f * A) : FLinearColor(1.0f, 0.76f, 0.22f, 0.42f * A), 48);
					DrawList.AddArc(CdCenter, RingR, 0.0f, TwoPi, 3.0f * S,
						bGo ? FLinearColor(1.0f, 0.38f, 0.52f, 0.96f * A) : FLinearColor(1.0f, 0.86f, 0.44f, 0.94f * A), 48);
				}

				// === C) Bottom-Left Forza Horizon Circular Heading-Up Radar Minimap (Grey Road Only!) ===
				if (T.bHasMinimap)
				{
					const FVector2 MapCenter(Rect.X + 140.0f * S, Rect.Y + Rect.H - 142.0f * S);
					const float MapR = 106.0f * S;
					// Offset player slightly below circle center so you see ~115m of road ahead!
					const FVector2 PlayerScreen(MapCenter.X, MapCenter.Y + MapR * 0.28f);
					const float PxPerMeter = MapR / 78.0f;
					const float ClipR = MapR - 3.5f * S;

					// Soft dark translucent circular radar backdrop
					DrawList.AddCircleFilled(MapCenter, MapR, FLinearColor(0.05f, 0.06f, 0.09f, 0.48f * Opacity), 48);

					// Transform world (Wx, Wy) into heading-up screen coordinates around PlayerScreen
					const float cy = std::cos(T.PlayerYawRad);
					const float sy = std::sin(T.PlayerYawRad);
					auto WorldToRadar = [&](float Wx, float Wy) -> FVector2
					{
						const float Dx = Wx - T.PlayerPosX;
						const float Dy = Wy - T.PlayerPosY;
						const float Fwd   =  Dx * cy + Dy * sy; // forward -> UP (-Y on screen)
						const float Right = -Dx * sy + Dy * cy; // right   -> RIGHT (+X on screen)
						return FVector2(PlayerScreen.X + Right * PxPerMeter, PlayerScreen.Y - Fwd * PxPerMeter);
					};

					// Analytic line-segment clip against circle (MapCenter, ClipR)
					auto ClipToCircle = [&](FVector2& A, FVector2& B) -> bool
					{
						const float Ax = A.X - MapCenter.X, Ay = A.Y - MapCenter.Y;
						const float Dx = B.X - A.X, Dy = B.Y - A.Y;
						const float a = Dx * Dx + Dy * Dy;
						if (a < 1e-5f) return (Ax * Ax + Ay * Ay <= ClipR * ClipR);
						const float b = 2.0f * (Ax * Dx + Ay * Dy);
						const float c = Ax * Ax + Ay * Ay - ClipR * ClipR;
						const float Disc = b * b - 4.0f * a * c;
						if (Disc < 0.0f) return false;
						const float Sq = std::sqrt(Disc);
						float t0 = (-b - Sq) / (2.0f * a);
						float t1 = (-b + Sq) / (2.0f * a);
						if (t1 < 0.0f || t0 > 1.0f) return false;
						t0 = std::max(0.0f, t0);
						t1 = std::min(1.0f, t1);
						const FVector2 NA(A.X + Dx * t0, A.Y + Dy * t0);
						const FVector2 NB(A.X + Dx * t1, A.Y + Dy * t1);
						A = NA; B = NB;
						return true;
					};

					// Draw ONLY the nearby Akina/Irohazaka road segments in clean Forza grey!
					const std::vector<PxVec2>& Wps = GetAkinaTougeWaypoints();
					const int32 TotalWps = static_cast<int32>(Wps.size());
					const float CasingW = 13.5f * S;
					const float RoadW = 9.5f * S;
					const FLinearColor CasingCol(0.16f, 0.18f, 0.22f, 0.80f * Opacity);
					const FLinearColor RoadCol(0.68f, 0.71f, 0.75f, 0.88f * Opacity);

					// Two passes (dark casing then light grey road) so joints stay seamless
					for (int32 Pass = 0; Pass < 2; ++Pass)
					{
						const float W = (Pass == 0) ? CasingW : RoadW;
						const FLinearColor Col = (Pass == 0) ? CasingCol : RoadCol;
						for (int32 i = 0; i + 1 < TotalWps; i += 2)
						{
							const int32 Next = std::min(TotalWps - 1, i + 2);
							// Fast world-space AABB reject (~175m)
							if (std::abs(Wps[i].x - T.PlayerPosX) > 175.0f || std::abs(Wps[i].y - T.PlayerPosY) > 175.0f)
								continue;
							FVector2 A = WorldToRadar(Wps[i].x, Wps[i].y);
							FVector2 B = WorldToRadar(Wps[Next].x, Wps[Next].y);
							if (ClipToCircle(A, B))
								DrawList.AddLine(A, B, W, Col);
						}
					}

					// Crisp Forza-style thin white-silver circular radar rim
					DrawList.AddArc(MapCenter, MapR, 0.0f, TwoPi, 2.2f * S, FLinearColor(0.86f, 0.89f, 0.94f, 0.78f * Opacity), 48);

					// Rival crimson marker dot (clamped cleanly to radar rim when far away)
					if (T.bHasRivalPos)
					{
						FVector2 RPt = WorldToRadar(T.RivalPosX, T.RivalPosY);
						const float Rx = RPt.X - MapCenter.X, Ry = RPt.Y - MapCenter.Y;
						const float Dist = std::sqrt(Rx * Rx + Ry * Ry);
						const float MaxR = MapR - 6.0f * S;
						if (Dist > MaxR && Dist > 1e-4f)
						{
							RPt.X = MapCenter.X + (Rx / Dist) * MaxR;
							RPt.Y = MapCenter.Y + (Ry / Dist) * MaxR;
						}
						DrawList.AddCircleFilled(RPt, 8.5f * S, FLinearColor(1.0f, 0.18f, 0.30f, 0.38f * Opacity), 18);
						DrawList.AddCircleFilled(RPt, 5.2f * S, FLinearColor(1.0f, 0.24f, 0.36f, 1.0f * Opacity), 18);
						DrawList.AddArc(RPt, 5.2f * S, 0.0f, TwoPi, 1.4f * S, FLinearColor(1.0f, 0.94f, 0.96f, 0.95f * Opacity), 18);
					}

					// Player white chevron arrow (fixed at PlayerScreen, always pointing UP!)
					const float L = 9.5f * S;
					const float W = 6.8f * S;
					const FVector2 Nose(PlayerScreen.X, PlayerScreen.Y - L);
					const FVector2 Left(PlayerScreen.X - W, PlayerScreen.Y + L * 0.68f);
					const FVector2 Right(PlayerScreen.X + W, PlayerScreen.Y + L * 0.68f);
					const FVector2 Notch(PlayerScreen.X, PlayerScreen.Y + L * 0.26f);
					// Dark shadow outline + crisp white Forza arrow
					DrawList.AddTriangle(
						FVector2(Nose.X, Nose.Y - 1.6f * S),
						FVector2(Left.X - 1.6f * S, Left.Y + 1.4f * S),
						FVector2(Right.X + 1.6f * S, Right.Y + 1.4f * S),
						FLinearColor(0.05f, 0.07f, 0.11f, 0.92f * Opacity));
					DrawList.AddTriangle(Nose, Left, Notch, FLinearColor(1.0f, 1.0f, 1.0f, 1.0f * Opacity));
					DrawList.AddTriangle(Nose, Notch, Right, FLinearColor(0.88f, 0.93f, 1.0f, 1.0f * Opacity));
				}
			};

			Hud->SetRootWidget(Root);
			Hud->AddToViewport(10);
			Hud->OnDestroyed = [RawState]()
			{
				if (RawState) RawState->HudWidget = nullptr;
			};
			State->HudWidget = Hud;
		}

		VehiclePhysics = std::move(State);
		SetupVehicleLightsAndTrails();
	}
}

void AVehiclePawn::TickVehiclePhysics(float StepDelta)
{
	// 차체 충돌 해제 중 서스펜션 레이캐스트와 접지력 적용 생략
	if (!GetActorEnableCollision())
	{
		return;
	}
	FVehiclePhysics& State = *VehiclePhysics;
	PxScene& Scene = *State.Scene->GetPxScene();
	SCOPED_SCENE_WRITE_LOCK(&Scene);

	const PxVec3 Gravity = Scene.getGravity();
	if (Gravity.magnitudeSquared() == 0.0f)
		return;

	PxVehicleWheels* Vehicles[] = {State.Drive};
	PxVehicleSuspensionRaycasts(State.BatchQuery, 1, Vehicles, WheelCount, State.RayHits);

	// 잠든 차체는 PxVehicleUpdates가 바퀴 결과를 갱신하지 않는다.
	PxVehicleWheelQueryResult Results{State.WheelResults, WheelCount};
	const APlayerController* Controller = GetController();
	const auto IsDown = [Controller](EKeyCode Key) {
		return Controller && Controller->IsKeyDown(static_cast<int32>(Key));
	};

	const bool bBoost = bRacingDemo && !bRacingOpponent && IsDown(EKeyCode::Shift);
	const bool bReverse = IsDown(EKeyCode::S) || IsDown(EKeyCode::Down);
	const bool bForward = IsDown(EKeyCode::W) || IsDown(EKeyCode::Up) || (bBoost && !bReverse);
	const bool bHandbrake = IsDown(EKeyCode::Space);
	const bool bBrake = bForward && bReverse;
	// Allow power-slide drifting when holding W + Space (only cut drive if handbraking without W)
	const bool bPowerDrift = !bRacingOpponent && bForward && bHandbrake && !bReverse;
	const bool bWantsDrive = (bForward != bReverse) && (!bHandbrake || bPowerDrift);

	constexpr float ShiftSpeedLimit = 0.25f; // m/s
	const float ForwardSpeed = State.Drive->computeForwardSpeed();
	auto& DriveData = State.Drive->mDriveDynData;
	const bool bInReverse = DriveData.getTargetGear() == PxVehicleGearsData::eREVERSE;
	const bool bChangingDirection = bWantsDrive && (bReverse != bInReverse);
	if (bChangingDirection && PxAbs(ForwardSpeed) <= ShiftSpeedLimit)
	{
		DriveData.forceGearChange(
			bReverse ? PxVehicleGearsData::eREVERSE : PxVehicleGearsData::eFIRST);
	}

	const bool bOppositeMotion =
		bReverse ? ForwardSpeed > ShiftSpeedLimit : ForwardSpeed < -ShiftSpeedLimit;
	const bool bBrakeBeforeDrive = bWantsDrive &&
		(bOppositeMotion || (bChangingDirection && PxAbs(ForwardSpeed) > ShiftSpeedLimit));

	const bool bAccelerate = bWantsDrive && !bBrakeBeforeDrive;
	const bool bServiceBrake = bBrake || bBrakeBeforeDrive;
	const bool bSteerLeft = IsDown(EKeyCode::A) || IsDown(EKeyCode::Left);
	const bool bSteerRight = IsDown(EKeyCode::D) || IsDown(EKeyCode::Right);
	const bool bInAir = PxVehicleIsInAir(Results);
	PxVehicleDrive4WRawInputData Input;
	FRivalDriveInput RivalInput;
	if (State.RacePhase != FVehiclePhysics::ERacePhase::Racing)
	{
		// Lock both Player and Rival at the starting grid during Intro Sequence & 3-2-1 Countdown!
		State.Drive->mDriveDynData.setAnalogInput(PxVehicleDrive4WControl::eANALOG_INPUT_ACCEL, 0.0f);
		State.Drive->mDriveDynData.setAnalogInput(PxVehicleDrive4WControl::eANALOG_INPUT_BRAKE, 1.0f);
		State.Drive->mDriveDynData.setAnalogInput(PxVehicleDrive4WControl::eANALOG_INPUT_HANDBRAKE, 1.0f);
		State.Drive->mDriveDynData.setAnalogInput(PxVehicleDrive4WControl::eANALOG_INPUT_STEER_LEFT, 0.0f);
		State.Drive->mDriveDynData.setAnalogInput(PxVehicleDrive4WControl::eANALOG_INPUT_STEER_RIGHT, 0.0f);
	}
	else if (RivalDriver && RivalDriver->IsReady())
	{
		const PxTransform Pose = State.ChassisBody->getGlobalPose();
		FRivalVehicleState Vehicle;
		Vehicle.Location = P2UVector(Pose.p);
		Vehicle.Forward = P2UVector(Pose.q.getBasisVector0());
		Vehicle.Right = P2UVector(Pose.q.getBasisVector1());
		Vehicle.Velocity = P2UVector(State.ChassisBody->getLinearVelocity());
		Vehicle.YawRate = State.ChassisBody->getAngularVelocity().z;
		Vehicle.ForwardSpeed = ForwardSpeed;
		Vehicle.Wheelbase = State.Drive->mDriveSimData.getAckermannGeometryData().mAxleSeparation;
		RivalInput = RivalDriver->ComputeInput(Vehicle, StepDelta);
		Input.setAnalogAccel(RivalInput.Accel);
		Input.setAnalogBrake(RivalInput.Brake);
		Input.setAnalogSteer(RivalInput.Steer);
		Input.setAnalogHandbrake(RivalInput.Handbrake);
		static const PxVehiclePadSmoothingData Smoothing{
			{6.0f, 8.0f, 6.0f, 5.0f, 5.0f},
			{10.0f, 12.0f, 10.0f, 6.0f, 6.0f}
		};
		static const PxReal SteerPairs[] = { 0.0f, 1.0f, 24.375f, 0.22f };
		static const PxFixedSizeLookupTable<8> SteerBySpeed(SteerPairs, 2);
		PxVehicleDrive4WSmoothAnalogRawInputsAndSetAnalogInputs(
			Smoothing, SteerBySpeed, Input, StepDelta, bInAir, *State.Drive);
	}
	else if (bRacingOpponent && !bRacingDemo)
	{
		// Akina / Irohazaka Touge Rival AI — launches cleanly at GO!
		const std::vector<PxVec2>& Wps = GetAkinaTougeWaypoints();
		const int32 TotalWps = static_cast<int32>(Wps.size());
		const PxTransform Pose = State.ChassisBody->getGlobalPose();
		const PxVec2 Pos2D(Pose.p.x, Pose.p.y);

		// Track closest waypoint forward along the downhill road
		int32 BestIdx = State.TougeWaypointIdx;
		float BestDistSq = (Wps[BestIdx] - Pos2D).magnitudeSquared();
		const int32 SearchEnd = std::min(TotalWps - 1, State.TougeWaypointIdx + 45);
		for (int32 i = std::max(0, State.TougeWaypointIdx - 3); i <= SearchEnd; ++i)
		{
			const float D2 = (Wps[i] - Pos2D).magnitudeSquared();
			if (D2 < BestDistSq)
			{
				BestDistSq = D2;
				BestIdx = i;
			}
		}
		State.TougeWaypointIdx = BestIdx;

		if (BestIdx >= TotalWps - 5)
		{
			// Reached valley finish — brake smoothly to a stop
			State.bRivalDrifting = false;
			Input.setAnalogAccel(0.0f);
			Input.setAnalogBrake(1.0f);
			Input.setAnalogHandbrake(ForwardSpeed < 2.0f ? 1.0f : 0.0f);
			Input.setAnalogSteer(0.0f);
		}
		else
		{
			const float LookAheadDist = PxClamp(6.5f + PxMax(0.0f, ForwardSpeed) * 0.45f, 6.5f, 15.5f);
			const int32 LookSteps = static_cast<int32>(LookAheadDist / 2.5f);
			const int32 TargetIdx = std::min(TotalWps - 1, BestIdx + std::max(2, LookSteps));
			PxVec2 Target2D = Wps[TargetIdx];

			// Hold right-hand starting lane for the first ~40m so side-by-side launch with AE86 is clean
			if (BestIdx < 18)
			{
				const float Blend = 1.0f - static_cast<float>(BestIdx) / 18.0f;
				Target2D.y -= 2.2f * Blend;
			}

			const PxVec3 ToTarget(Target2D.x - Pose.p.x, Target2D.y - Pose.p.y, 0.0f);
			const PxVec3 Local = Pose.q.rotateInv(ToTarget);
			const bool bTurningAround = Local.x < 0.0f;
			const float Wheelbase = State.Drive->mDriveSimData.getAckermannGeometryData().mAxleSeparation;
			const float WheelAngle = std::atan2(2.0f * Wheelbase * Local.y, PxMax(Local.x * Local.x + Local.y * Local.y, 1.0f));
			const float Speed = PxMax(0.0f, ForwardSpeed);
			const float SteeringLimit = PxClamp(1.0f - Speed * 0.028f, 0.25f, 1.0f);
			const float Steer = bTurningAround ? (Local.y >= 0.0f ? 1.0f : -1.0f) :
				PxClamp(WheelAngle / (SteeringLimit * 42.0f * (PxPi / 180.0f)), -1.0f, 1.0f);

			// Look ahead along centerline to brake early for tight R=11.5m Irohazaka hairpins
			auto TangentAt = [&](int32 Idx) -> PxVec2
			{
				const int32 A = std::clamp(Idx, 0, TotalWps - 2);
				const int32 B = std::clamp(Idx + 2, 1, TotalWps - 1);
				PxVec2 D = Wps[B] - Wps[A];
				const float M = D.magnitude();
				return (M > 1e-4f) ? (D / M) : PxVec2(1.0f, 0.0f);
			};
			const PxVec2 T0 = TangentAt(BestIdx);
			float MaxTurnRad = 0.0f;
			for (int32 Off : { 6, 12, 20, 28 })
			{
				const PxVec2 Tf = TangentAt(BestIdx + Off);
				const float Dot = PxClamp(T0.dot(Tf), -1.0f, 1.0f);
				MaxTurnRad = PxMax(MaxTurnRad, std::acos(Dot));
			}

			float DesiredSpeed = 26.5f; // ~95 km/h downhill straight pace
			if (bTurningAround)
				DesiredSpeed = 6.5f;
			else if (MaxTurnRad > 0.22f)
			{
				const float CornerAlpha = PxClamp((MaxTurnRad - 0.22f) / 1.35f, 0.0f, 1.0f);
				DesiredSpeed = 26.5f - CornerAlpha * 16.5f; // smoothly drops to ~10.0 m/s for tight hairpins
			}

			const float Pedal = (DesiredSpeed - ForwardSpeed) * 0.55f;
			Input.setAnalogAccel(PxClamp(Pedal, 0.0f, 1.0f));
			Input.setAnalogBrake(PxClamp(-Pedal, 0.0f, 1.0f));
			Input.setAnalogHandbrake(0.0f);
			Input.setAnalogSteer(Steer);
			State.bRivalDrifting = (MaxTurnRad > 0.90f && ForwardSpeed > 8.5f);
		}

		static const PxVehiclePadSmoothingData Smoothing{
			{6.0f, 8.0f, 6.0f, 5.0f, 5.0f},
			{10.0f, 12.0f, 10.0f, 6.0f, 6.0f}
		};
		static const PxReal SteerPairs[] = { 0.0f, 1.0f, 24.375f, 0.22f };
		static const PxFixedSizeLookupTable<8> SteerBySpeed(SteerPairs, 2);
		PxVehicleDrive4WSmoothAnalogRawInputsAndSetAnalogInputs(
			Smoothing, SteerBySpeed, Input, StepDelta, bInAir, *State.Drive);
	}
	else if (bRacingOpponent)
	{
		const PxTransform Pose = State.ChassisBody->getGlobalPose();
		const float Progress = RacingProgress(Pose.p);
		const PxVec3 Center = RacingTarget(Progress, 0.0f);
		const PxVec3 Outward(Center.x - PxClamp(Center.x, -RacingStraight, RacingStraight), Center.y, 0.0f);
		const PxVec3 Outer = Outward.getNormalized();
		const PxVec3 Tangent(-Outer.y, Outer.x, 0.0f);
		float DesiredLane = 2.3f;
		if (const APawn* Player = GetWorld()->GetPlayerPawn(); Player && Player != this)
		{
			const PxVec3 ToPlayer = U2PVector(Player->GetActorLocation()) - Pose.p;
			const float Ahead = ToPlayer.dot(Tangent);
			if (Ahead > -5.0f && Ahead < 18.0f && PxAbs(ToPlayer.dot(Outer)) < 5.0f)
				DesiredLane = (U2PVector(Player->GetActorLocation()) - Center).dot(Outer) > 0.0f ? -2.3f : 2.3f;
		}
		State.OpponentLane += PxClamp(DesiredLane - State.OpponentLane, -2.5f * StepDelta, 2.5f * StepDelta);
		const float LookAhead = PxClamp(6.0f + ForwardSpeed * 0.55f, 6.0f, 17.0f);
		const PxVec3 ToTarget = RacingTarget(Progress + LookAhead, State.OpponentLane) - Pose.p;
		const PxVec3 Local = Pose.q.rotateInv(PxVec3(ToTarget.x, ToTarget.y, 0.0f));
		const bool bTurningAround = Local.x < 0.0f;
		const float Wheelbase = State.Drive->mDriveSimData.getAckermannGeometryData().mAxleSeparation;
		const float WheelAngle = std::atan2(2.0f * Wheelbase * Local.y, PxMax(Local.x * Local.x + Local.y * Local.y, 1.0f));
		const float Speed = PxMax(0.0f, ForwardSpeed);
		const float SteeringLimit = PxClamp(1.0f - Speed * 0.032f, 0.22f, 1.0f);
		const float Steer = bTurningAround ? (Local.y >= 0.0f ? 1.0f : -1.0f) :
			PxClamp(WheelAngle / (SteeringLimit * 40.0f * (PxPi / 180.0f)), -1.0f, 1.0f);
		const PxVec3 Ahead = RacingTarget(Progress + LookAhead + 6.0f, 0.0f);
		const bool bApproachingCurve = PxAbs(Ahead.x) > RacingStraight + 0.5f;
		const bool bApproachingCrest = Ahead.y > 0.0f && Ahead.x > -62.0f && Ahead.x < 10.0f;
		const float DesiredSpeed = bTurningAround ? 6.0f : (bApproachingCurve || bApproachingCrest ? 16.5f : 24.0f);
		const float Pedal = (DesiredSpeed - ForwardSpeed) * 0.6f;
		Input.setAnalogAccel(PxClamp(Pedal, 0.0f, 1.0f));
		Input.setAnalogBrake(PxClamp(-Pedal, 0.0f, 1.0f));
		Input.setAnalogSteer(Steer);
		static const PxVehiclePadSmoothingData Smoothing{
			{6.0f, 8.0f, 6.0f, 5.0f, 5.0f},
			{10.0f, 12.0f, 10.0f, 6.0f, 6.0f}
		};
		static const PxReal SteerPairs[] = { 0.0f, 1.0f, 24.375f, 0.22f };
		static const PxFixedSizeLookupTable<8> SteerBySpeed(SteerPairs, 2);
		PxVehicleDrive4WSmoothAnalogRawInputsAndSetAnalogInputs(
			Smoothing, SteerBySpeed, Input, StepDelta, bInAir, *State.Drive);
	}
	else if (State.bAvanteN)
	{
		const float Steer = static_cast<float>(bSteerRight) - static_cast<float>(bSteerLeft);
		const bool bCornering = Steer != 0.0f && !bHandbrake && State.LastGroundedWheels >= 3;
		const float CornerWeight = bCornering ? PxClamp((ForwardSpeed - 15.0f) / 14.0f, 0.0f, 1.0f) : 0.0f;
		const float SpeedCorrection = CornerWeight * PxClamp((ForwardSpeed - 28.0f) * 0.04f, 0.0f, 0.45f);
		const float Pedal = (bAccelerate ? 1.0f - 0.35f * CornerWeight : 0.0f) - SpeedCorrection;
		Input.setAnalogAccel(PxMax(Pedal, 0.0f));
		Input.setAnalogBrake(bServiceBrake ? 1.0f : PxMax(-Pedal, 0.0f));
		// During W+Space power-slide, release full rear brake lock so the car accelerates forward through the drift!
		Input.setAnalogHandbrake(bHandbrake ? (bPowerDrift ? 0.12f : 1.0f) : 0.0f);
		Input.setAnalogSteer(Steer);

		static const PxVehiclePadSmoothingData Smoothing{
			{7.0f, 10.0f, 8.0f, 7.5f, 7.5f},
			{10.0f, 14.0f, 12.0f, 11.0f, 11.0f}
		};
		static const PxReal SteerPairs[] = {
			0.0f, 1.00f, 8.0f, 0.85f, 14.0f, 0.62f, 20.0f, 0.44f,
			28.0f, 0.28f, 36.0f, 0.20f, 46.0f, 0.14f
		};
		static const PxFixedSizeLookupTable<8> SteerBySpeed(SteerPairs, 7);
		PxVehicleDrive4WSmoothAnalogRawInputsAndSetAnalogInputs(
			Smoothing, SteerBySpeed, Input, StepDelta, bInAir, *State.Drive);
	}
	else
	{
		Input.setDigitalAccel(bAccelerate);
		Input.setDigitalBrake(bServiceBrake);
		Input.setDigitalHandbrake(bHandbrake && !bPowerDrift);
		Input.setDigitalSteerLeft(bSteerLeft);
		Input.setDigitalSteerRight(bSteerRight);
		static const PxVehicleKeySmoothingData Smoothing{
			{7.5f, 10.0f, 9.0f, 7.5f, 7.5f},
			{12.0f, 14.0f, 12.0f, 11.0f, 11.0f}
		};
		static const PxReal SteerPairs[] = {
			0.0f, 1.00f, 8.0f, 0.85f, 14.0f, 0.62f, 20.0f, 0.44f, 28.0f, 0.28f, 40.0f, 0.18f
		};
		static const PxFixedSizeLookupTable<8> SteerBySpeed(SteerPairs, 6);
		PxVehicleDrive4WSmoothDigitalRawInputsAndSetAnalogInputs(
			Smoothing, SteerBySpeed, Input, StepDelta, bInAir, *State.Drive);
	}

	PxVehicleUpdates(StepDelta, Gravity, *State.Friction, 1, Vehicles, &Results);

	int32 GroundedWheels = 0;
	PxVec3 GroundNormal(0.0f);
	for (const PxWheelQueryResult& Wheel : State.WheelResults)
	{
		if (!Wheel.isInAir)
		{
			++GroundedWheels;
			GroundNormal += Wheel.tireContactNormal;
		}
	}
	if (GroundedWheels >= 3)
	{
		const float PlayerSteerDir = static_cast<float>(bSteerRight) - static_cast<float>(bSteerLeft);
		const bool bPlayerDriftAssist = !bRacingOpponent && State.RacePhase == FVehiclePhysics::ERacePhase::Racing &&
			bHandbrake && ForwardSpeed > 5.5f;

		if (bPlayerDriftAssist)
		{
			// Initial D Power-Slide Drift Assist: redirects momentum along the car's nose + stylish ~22 deg drift angle
			// so the car rockets forward around hairpins instead of spinning in place!
			const PxVec3 Up = GroundNormal.getNormalized();
			const PxVec3 Fwd = State.ChassisBody->getGlobalPose().q.getBasisVector0();
			const PxVec3 AlongRoad = (Fwd - Up * Fwd.dot(Up)).getNormalized();
			const PxVec3 Right = Up.cross(AlongRoad).getNormalized();
			const PxVec3 Vel = State.ChassisBody->getLinearVelocity();
			const float VertSpeed = Vel.dot(Up);
			const PxVec3 HorizVel = Vel - Up * VertSpeed;
			const float HorizSpeed = HorizVel.magnitude();
			const float ActualYawRate = State.ChassisBody->getAngularVelocity().dot(Up);

			// 1) Controlled, responsive drift yaw rate (stops rotating immediately when A/D is released!)
			const float SpeedFactor = PxClamp((HorizSpeed - 4.0f) / 10.0f, 0.35f, 1.0f);
			const float TargetYawRate = PlayerSteerDir * 1.42f * SpeedFactor;
			const float YawTorque = PxClamp(8.0f * (TargetYawRate - ActualYawRate), -9.0f, 9.0f);
			State.ChassisBody->addTorque(Up * YawTorque, PxForceMode::eACCELERATION);

			// 2) Redirect horizontal velocity toward the new nose direction with a ~22 deg drift slip angle!
			if (bPowerDrift && HorizSpeed > 4.0f)
			{
				constexpr float DriftSlipRad = 22.0f * (PxPi / 180.0f);
				const float SlipSign = (PlayerSteerDir != 0.0f) ? -PlayerSteerDir : 0.0f;
				const PxVec3 TargetDir = (AlongRoad * std::cos(DriftSlipRad) + Right * (SlipSign * std::sin(DriftSlipRad))).getNormalized();
				// Keep strong forward momentum & accelerate cleanly through the hairpin exit
				const float TargetSpeed = PxClamp(HorizSpeed + 6.5f * StepDelta, 8.0f, 25.0f);
				const PxVec3 DesiredHorizVel = TargetDir * TargetSpeed;
				const float Blend = 1.0f - std::exp(-4.8f * StepDelta);
				const PxVec3 NewHorizVel = HorizVel + (DesiredHorizVel - HorizVel) * Blend;
				State.ChassisBody->setLinearVelocity(NewHorizVel + Up * VertSpeed);
			}
		}
		else if ((State.bAvanteN || State.bToyotaAE86 || bRacingOpponent) && !bHandbrake && !RivalInput.bDrifting)
		{
			State.ApplyCorneringAssist(ForwardSpeed, GroundNormal);
		}

		// Crisp downhill service braking boost when player presses S while moving forward!
		if (!bRacingOpponent && bServiceBrake && ForwardSpeed > 2.0f && !bHandbrake)
		{
			const PxVec3 Up = GroundNormal.getNormalized();
			const PxVec3 Fwd = State.ChassisBody->getGlobalPose().q.getBasisVector0();
			const PxVec3 AlongRoad = (Fwd - Up * Fwd.dot(Up)).getNormalized();
			State.ChassisBody->addForce(AlongRoad * -7.5f, PxForceMode::eACCELERATION);
		}
		if (RivalDriver)
			State.ChassisBody->addForce(U2PVector(RivalInput.AssistAccel), PxForceMode::eACCELERATION);
		if (RivalInput.bDrifting)
			State.ChassisBody->addTorque(GroundNormal.getNormalized() * RivalInput.AssistYawAccel, PxForceMode::eACCELERATION);
		if (bBoost && bAccelerate && !bReverse)
		{
			const PxVec3 Up = GroundNormal.getNormalized();
			const PxVec3 Forward = State.ChassisBody->getGlobalPose().q.getBasisVector0();
			const PxVec3 AlongRoad = (Forward - Up * Forward.dot(Up)).getNormalized();
			const float Acceleration = 10.0f * PxClamp((47.0f - ForwardSpeed) / 8.0f, 0.0f, 1.0f);
			State.ChassisBody->addForce(AlongRoad * Acceleration, PxForceMode::eACCELERATION);
		}
	}

	FScene& RenderScene = GetWorld()->GetScene();
	if (!RenderScene.TireMarkTexture)
	{
		RenderScene.TireMarkTexture = UAssetManager::GetAssetByPath<UTexture2D>("Content/Effects/Textures/T_TireSkidMark.png");
	}
	{
		const PxVec3 LinVel = State.ChassisBody->getLinearVelocity();
		const float GroundSpeed = LinVel.magnitude();
		const float SideSpeed = LinVel.dot(State.ChassisBody->getGlobalPose().q.getBasisVector1());
		const float TireHalfWidth = (State.bToyotaAE86 || State.bHondaNSX || State.bLancerEvo9) ? 0.135f : 0.115f;

		for (uint32 Index = 0; Index < WheelCount; ++Index)
		{
			const PxWheelQueryResult& Wheel = State.WheelResults[Index];
			const float AbsLatSlip = PxAbs(Wheel.lateralSlip);
			const float AbsLongSlip = PxAbs(Wheel.longitudinalSlip);
			const float AbsSideSpeed = PxAbs(SideSpeed);

			const bool bGrounded = !Wheel.isInAir && Wheel.tireContactShape && Wheel.tireContactNormal.z >= 0.65f;
			if (!bGrounded || GroundSpeed < 2.2f)
			{
				State.bHasTirePoint[Index] = false;
				State.WheelDriftIntensity[Index] = 0.0f;
				continue;
			}

			// Trigger skidmarks & tire smoke ONLY during actual drifting (lateral slide + slip angle) or handbrake slides!
			float LatIntensity = 0.0f;
			if (AbsSideSpeed > 2.2f && AbsLatSlip > 0.16f)
			{
				const float FromSide = PxClamp((AbsSideSpeed - 2.0f) / 5.0f, 0.0f, 1.0f);
				const float FromSlip = PxClamp((AbsLatSlip - 0.14f) / 0.35f, 0.0f, 1.0f);
				LatIntensity = PxClamp(FromSide * 0.6f + FromSlip * 0.4f, 0.0f, 1.0f);
			}
			const float HandbrakeIntensity = (bHandbrake && Index >= 2 && GroundSpeed > 3.5f)
				? PxClamp((GroundSpeed - 3.0f) / 7.0f, 0.45f, 1.0f)
				: 0.0f;

			const float RivalDriftIntensity = (RivalInput.bDrifting && Index >= 2 && GroundSpeed > 3.5f)
				? PxClamp(RivalInput.DriftStrength, 0.45f, 1.0f)
				: 0.0f;

			const float SlipIntensity = PxClamp(PxMax(PxMax(LatIntensity, HandbrakeIntensity), RivalDriftIntensity), 0.0f, 1.0f);
			State.WheelDriftIntensity[Index] = SlipIntensity;

			// FR (AE86) drift skidmarks come from the rear drive wheels (Index >= 2) only!
			if (Index < 2 || SlipIntensity <= 0.08f)
			{
				State.bHasTirePoint[Index] = false;
				continue;
			}

			if (RenderScene.TireMarkTexture)
			{
				const PxVec3 Point = Wheel.tireContactPoint;
				if (State.bHasTirePoint[Index])
				{
					const PxVec3 Delta = Point - State.LastTirePoints[Index];
					const PxVec3 Normal = Wheel.tireContactNormal;
					const PxVec3 Tangent = Delta - Normal * Delta.dot(Normal);
					const float Distance = Tangent.magnitude();
					if (Distance < 0.26f) continue;
					if (Distance < 2.2f)
					{
						const PxVec3 Along = Tangent / Distance;
						const PxVec3 Center = (Point + State.LastTirePoints[Index]) * 0.5f;
						const float MarkOpacity = 0.38f + 0.57f * SlipIntensity;
						RenderScene.AddTireMark({
							FVector4(P2UVector(Center), 0.14f),
							FVector4(P2UVector(Along), Distance * 0.5f + 0.055f),
							FVector4(P2UVector(Normal.cross(Along)), TireHalfWidth),
							FVector4(P2UVector(Normal), MarkOpacity)
						});
					}
				}
				State.LastTirePoints[Index] = Point;
				State.bHasTirePoint[Index] = true;
			}
		}
	}

	State.bRivalDrifting = RivalInput.bDrifting && GroundedWheels >= 2;

	if (GroundedWheels != State.LastGroundedWheels)
	{
		State.LastGroundedWheels = GroundedWheels;
		HTR_LOG(Info, "Vehicle grounded wheels: {}/4", GroundedWheels);
	}

	// Update thread-safe HUD telemetry snapshot + live kinematics for backfire, camera & weight transfer
	const PxVec3 CurLinVel = State.ChassisBody->getLinearVelocity();
	const PxQuat CurRot = State.ChassisBody->getGlobalPose().q;
	const float SignedFwdSpeed = CurLinVel.dot(CurRot.getBasisVector0());
	const float SignedSideSpeed = CurLinVel.dot(CurRot.getBasisVector1());
	const float LiveSpeedKmh = PxAbs(State.Drive->computeForwardSpeed()) * 3.6f;
	const float MaxOmega = PxMax(State.Drive->mDriveSimData.getEngineData().mMaxOmega, 1.0f);
	const float EngineOmega = State.Drive->mDriveDynData.getEngineRotationSpeed();
	const float NormRpm = PxClamp(EngineOmega / MaxOmega, 0.09f, 1.0f);
	const PxU32 CurGear = State.Drive->mDriveDynData.getCurrentGear();
	int32 DisplayGear = 1;
	if (CurGear == PxVehicleGearsData::eREVERSE) DisplayGear = -1;
	else if (CurGear == PxVehicleGearsData::eNEUTRAL) DisplayGear = 0;
	else DisplayGear = static_cast<int32>(CurGear) - static_cast<int32>(PxVehicleGearsData::eFIRST) + 1;

	// Compute longitudinal & lateral G-forces for #10 Weight Transfer (Squat/Dive/Roll)
	const float InvDt = (StepDelta > 1e-4f) ? (1.0f / StepDelta) : 60.0f;
	const float RawAccelG = PxClamp((SignedFwdSpeed - State.PrevForwardSpeed) * InvDt / 9.81f, -2.0f, 2.0f);
	const float YawRate = State.ChassisBody->getAngularVelocity().dot(CurRot.getBasisVector2());
	const float RawLatG = PxClamp((SignedFwdSpeed * YawRate) / 9.81f, -2.5f, 2.5f);
	State.PrevForwardSpeed = SignedFwdSpeed;
	State.LiveForwardSpeed = SignedFwdSpeed;
	State.LiveSideSpeed = SignedSideSpeed;
	State.LiveAccelG = RawAccelG;
	State.LiveLatG = RawLatG;

	// #5 Exhaust Backfire trigger: high-RPM upshift, high-RPM throttle lift-off, or mid/high-speed downshift!
	if (LiveSpeedKmh > 25.0f)
	{
		const bool bHighRpmUpshift = (DisplayGear > State.PrevGear && State.PrevGear >= 1 && State.PrevRpmRatio > 0.70f);
		const bool bHighRpmLiftOff = (State.bPrevAccelerate && !bAccelerate && State.PrevRpmRatio > 0.74f);
		const bool bFastDownshift  = (DisplayGear < State.PrevGear && DisplayGear >= 1 && LiveSpeedKmh > 42.0f);
		if (bHighRpmUpshift || bHighRpmLiftOff || bFastDownshift)
		{
			State.BackfireTimer = 0.13f;
			State.bBackfirePopPending = true;
		}
	}
	State.PrevGear = DisplayGear;
	State.PrevRpmRatio = NormRpm;
	State.bPrevAccelerate = bAccelerate;

	State.RawTelemetry.SpeedKmh = LiveSpeedKmh;
	State.RawTelemetry.RpmRatio = NormRpm;
	State.RawTelemetry.Gear = DisplayGear;
	State.RawTelemetry.bBoosting = bBoost && bAccelerate && !bReverse;
	State.RawTelemetry.bBraking = bServiceBrake;
	State.RawTelemetry.bHandbraking = bHandbrake;
}

void AVehiclePawn::SyncWheelMeshes(float)
{
	FVehiclePhysics& State = *VehiclePhysics;
	State.PreviousPose = State.CurrentPose;
	State.CurrentPose.Chassis = GetActorTransform();
	if (bUseIntegratedWheelMesh) return;

	const float ChassisScale = GetRootComponent()->GetWorldScale3D().X;
	const bool bAvanteN = State.bAvanteN;
	const bool bMeterScaleCar = State.bHondaNSX || State.bToyotaAE86 || State.bLancerEvo9;
	const PxQuat MeshBasis = bAvanteN ? PxQuat(PxIdentity) : PxQuat(-PxHalfPi, PxVec3(1.0f, 0.0f, 0.0f));
	const FVector MeshScale = bMeterScaleCar
		? FVector(1.0f, 1.0f, 1.0f)
		: (bAvanteN
			? FVector(AvanteNMeshScale, AvanteNMeshScale, AvanteNMeshScale)
			: FVector(WheelRadius, WheelRadius, WheelWidth));

	for (PxU32 Index = 0; Index < WheelCount; ++Index)
	{
		const PxTransform& Pose = State.WheelResults[Index].localPose;
		FTransform& Wheel = State.CurrentPose.Wheels[Index];
		Wheel = FTransform(
			P2UQuat(Pose.q * MeshBasis),
			P2UVector(Pose.p) / ChassisScale,
			MeshScale / ChassisScale);
		WheelMeshes[Index]->SetTransform(Wheel);
		WheelMeshes[Index]->SetVisibility(true);
	}
}

void AVehiclePawn::HandleChassisContact(const FVector& Point, const FVector& Inward, float Impulse)
{
	FVehiclePhysics& State = *VehiclePhysics;
	const float ImpactSpeed = Impulse / (State.bAvanteN ? 1450.0f : 2200.0f);
	if (ImpactSpeed < 0.7f || PxAbs(Inward.Z) > 0.65f) return;

	const UStaticMesh* Original = CastChecked<UStaticMeshComponent>(GetRootComponent())->GetStaticMesh();
	if (!Original) return;
	const FStaticMeshData& Source = Original->GetMeshData();
	if (!State.DentedMesh)
	{
		State.DentedMesh.reset(NewObject<UStaticMesh>());
		State.DentedMesh->Materials = Original->Materials;
		State.DentedMesh->MeshData.Vertices = Source.Vertices;
		State.DentedMesh->MeshData.Indices = Source.Indices;
		State.DentedMesh->MeshData.Sections = Source.Sections;
		State.DentedMesh->MeshData.MaterialSlots = Source.MaterialSlots;
		State.DentedMesh->MeshData.AABB = Source.AABB;
	}

	const float Scale = GetActorScale3D().X;
	// #6 Collision Metallic Sparks + #8 Collision Camera Shake!
	if (State.CollisionSparks)
	{
		State.CollisionSparks->SetRelativeLocation(Point / std::max(Scale, 0.01f));
		State.SparkTimer = 0.20f;
	}
	if (!bRacingOpponent)
	{
		State.CollisionShake = PxMax(State.CollisionShake, PxClamp(ImpactSpeed * 0.14f, 0.08f, 0.32f));
		State.PendingImpactVol = PxMax(State.PendingImpactVol, PxClamp(ImpactSpeed * 0.22f, 0.20f, 0.72f));
	}
	if (RivalDriver)
		return;
	const FVector DentCenter = Point + FVector(0.0f, 0.0f, 0.13f);
	const float Radius = 0.95f;
	const float Depth = FMath::Clamp(ImpactSpeed * 0.045f, 0.04f, 0.24f);
	TArray<FVertex>& Vertices = State.DentedMesh->MeshData.Vertices;
	for (uint32 Index = 0; Index < static_cast<uint32>(Vertices.Num()); ++Index)
	{
		const FVector Offset = Source.Vertices[Index].Position * Scale - DentCenter;
		const float Weight = 1.0f - Offset.SizeSquared() / (Radius * Radius);
		if (Weight <= 0.0f) continue;

		FVertex& Vertex = Vertices[Index];
		const FVector Displacement = (Vertex.Position - Source.Vertices[Index].Position) * Scale;
		const FVector Dented = (Displacement + Inward * (Depth * Weight * Weight)).GetClampedToMaxSize(0.32f);
		Vertex.Position = Source.Vertices[Index].Position + Dented / Scale;
		const FVector Gradient = Offset * (-4.0f * Depth * Weight / (Radius * Radius));
		const FVector NewNormal = (Vertex.Normal - Gradient * Vertex.Normal.Dot(Inward)).GetSafeNormal();
		if (NewNormal.SizeSquared() > 0.0f) Vertex.Normal = NewNormal;
		State.bMeshDentDirty = true;
	}
}

void AVehiclePawn::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!VehiclePhysics) return;

	// 고정 스텝이 없는 프레임에도 차체와 바퀴의 렌더 위치만 갱신한다.
	FVehiclePhysics& State = *VehiclePhysics;

	// Intro Sequence -> 3, 2, 1, GO! Race Start State Machine
	if (State.RacePhase == FVehiclePhysics::ERacePhase::IntroSequence)
	{
		if (!bRacingOpponent && State.IntroElapsed == 0.0f)
			SetLevelBGMPlaying(GetWorld(), false);
		State.IntroElapsed += DeltaTime;
		if (State.IntroElapsed >= 0.25f && !IsAnyIntroSequencePlaying(GetWorld()))
		{
			State.RacePhase = FVehiclePhysics::ERacePhase::Countdown;
			State.CountdownTimer = 3.0f;
		}
	}
	else if (State.RacePhase == FVehiclePhysics::ERacePhase::Countdown)
	{
		State.CountdownTimer -= DeltaTime;
		if (State.CountdownTimer <= 0.0f)
		{
			State.RacePhase = FVehiclePhysics::ERacePhase::Racing;
			State.CountdownTimer = 0.0f;
			State.GoBannerTimer = 1.15f;
			if (!bRacingOpponent)
				SetLevelBGMPlaying(GetWorld(), true);
		}
	}
	else if (State.GoBannerTimer > 0.0f)
	{
		State.GoBannerTimer = std::max(0.0f, State.GoBannerTimer - DeltaTime);
	}
	if (State.RacePhase == FVehiclePhysics::ERacePhase::Racing)
	{
		State.RaceElapsedSec += DeltaTime;
	}

	// Leg 4 Rockfall Trigger: release hillside boulders right as player enters the 4th road segment!
	if (!bRacingOpponent && !State.bLeg4RockfallTriggered && State.RacePhase == FVehiclePhysics::ERacePhase::Racing)
	{
		const FVector Loc = GetActorLocation();
		const float Dx = Loc.X - 465.0f;
		const float Dy = Loc.Y - 335.0f;
		if (Dx * Dx + Dy * Dy < 68.0f * 68.0f)
		{
			State.bLeg4RockfallTriggered = true;
			TriggerLeg4Rockfall(GetWorld());
		}
	}

	if (RivalDriver)
	{
		FVector ResetLocation;
		float ResetYaw = 0.0f;
		if (RivalDriver->ConsumeResetRequest(ResetLocation, ResetYaw))
			TeleportVehicle(ResetLocation, ResetYaw);
	}
	UStaticMeshComponent* ChassisComponent = CastChecked<UStaticMeshComponent>(GetRootComponent());
	if (State.bMeshDentDirty)
	{
		UStaticMesh& Mesh = *State.DentedMesh;
		const FStaticMeshData& Data = Mesh.GetMeshData();
		auto Buffer = RenderCommand::CreateStaticVertexBuffer(
			Data.Vertices.GetData(), static_cast<uint32>(Data.Vertices.Num()) * sizeof(FVertex), sizeof(FVertex));
		if (!Mesh.IndexBuffer)
			Mesh.IndexBuffer = RenderCommand::CreateStaticIndexBuffer(Data.Indices.GetData(), Data.Indices.Num());
		if (Buffer && Mesh.IndexBuffer)
		{
			Mesh.VertexBuffer = std::move(Buffer);
			Mesh.RebuildRenderData();
			ChassisComponent->SetRenderMeshOverride(&Mesh);
			State.bMeshDentDirty = false;
		}
	}
	if (APlayerController* PC = GetController(); PC && !bRacingOpponent && State.CameraMode <= 1)
	{
		FRotator& ControlRot = PC->ControlRotation;
		if (!State.bHasLastControlRotation)
		{
			// Slightly elevated downward-looking chase pitch (+14 deg) for clear downhill corner visibility
			State.DefaultControlPitch = 14.0f;
			ControlRot.Pitch = State.DefaultControlPitch;
			State.bHasLastControlRotation = true;
		}
		else
		{
			const bool bLooked =
				std::abs(FMath::NormalizeAxis(ControlRot.Yaw - State.LastControlRotation.Yaw)) > 0.01f ||
				std::abs(ControlRot.Pitch - State.LastControlRotation.Pitch) > 0.01f;
			State.CameraIdleTime = bLooked ? 0.0f : State.CameraIdleTime + DeltaTime;
		}

		constexpr float RecenterDelay = 1.0f;
		constexpr float RecenterSpeed = 3.0f;
		if (State.CameraIdleTime > RecenterDelay && State.RawTelemetry.SpeedKmh > 5.0f)
		{
			const float Alpha = 1.0f - std::exp(-RecenterSpeed * DeltaTime);
			ControlRot.Yaw += FMath::NormalizeAxis(GetActorRotation().Yaw - ControlRot.Yaw) * Alpha;
			ControlRot.Pitch += (State.DefaultControlPitch - ControlRot.Pitch) * Alpha;
		}
		State.LastControlRotation = ControlRot;
	}

	const APlayerController* Controller = GetController();
	if (Controller && !bRacingOpponent && State.RacePhase != FVehiclePhysics::ERacePhase::IntroSequence)
	{
		const bool bCDown = Controller->IsKeyDown(static_cast<int32>(EKeyCode::C));
		if (bCDown && !State.bPrevCKeyDown)
		{
			State.CameraMode = (State.CameraMode + 1) % 4;
			ApplyCameraMode(State.CameraMode);
		}
		State.bPrevCKeyDown = bCDown;

		const bool bRDown = Controller->IsKeyDown(static_cast<int32>(EKeyCode::R));
		if (bRDown && !State.bPrevRKeyDown && State.RacePhase == FVehiclePhysics::ERacePhase::Racing)
		{
			ResetVehicleAboveGround();
		}
		State.bPrevRKeyDown = bRDown;

		const bool bLDown = Controller->IsKeyDown(static_cast<int32>(EKeyCode::L));
		if (bLDown && !State.bPrevLKeyDown)
		{
			State.bLightsOn = !State.bLightsOn;
			ApplyVehicleLightState();
		}
		State.bPrevLKeyDown = bLDown;

		// #3 Hazard lights toggle ('Z' key)
		const bool bZDown = Controller->IsKeyDown(static_cast<int32>(EKeyCode::Z));
		if (bZDown && !State.bPrevZKeyDown)
		{
			State.bHazardLightsOn = !State.bHazardLightsOn;
			State.HazardTimer = 0.0f;
		}
		State.bPrevZKeyDown = bZDown;
	}

	// #3 Brake / Reverse / Hazard lights real-time updates
	{
		const bool bBrakeGlow = State.RawTelemetry.bBraking || State.RawTelemetry.bHandbraking;
		const bool bReversing = (State.RawTelemetry.Gear == -1);
		if (State.bHazardLightsOn) State.HazardTimer += DeltaTime;
		const bool bHazardFlashOn = State.bHazardLightsOn && (std::fmod(State.HazardTimer, 0.62f) < 0.31f);

		// Rear spotlight: bright white when reversing, strong crimson when braking, dim crimson when lights ON
		const FColor RearColor = bReversing ? FColor(245, 250, 255, 255) : FColor(255, 22, 42, 255);
		const float RearIntensity = bReversing ? 3.8f : (bBrakeGlow ? 5.6f : (State.bLightsOn ? 1.8f : 0.0f));
		for (USpotLightComponent* Tail : State.Taillights)
		{
			if (!Tail) continue;
			Tail->SetLightColor(RearColor);
			Tail->SetIntensity(RearIntensity);
		}

		// Update 3D taillight brake brightness & hazard blinker emissive on Chassis
		if (UStaticMesh* Mesh = ChassisComponent->GetStaticMesh())
		{
			const TArray<FStaticMaterialSlot>& Slots = Mesh->GetMeshData().MaterialSlots;
			for (int32 i = 0; i < Slots.Num(); ++i)
			{
				const FString& SlotName = Slots[i].Name;
				if (SlotName == "rear_taillight_led" || SlotName == "taillights" || SlotName == "taillight")
				{
					if (UMaterialInstanceDynamic* Mat = ChassisComponent->CreateDynamicMaterialInstance(i))
					{
						if (bBrakeGlow)
						{
							// Deep vivid crimson red when braking (prevents ACES whiteout!)
							Mat->SetVectorParameterValue("BaseColor", FVector4(1.0f, 0.05f, 0.03f, 1.0f));
							Mat->SetScalarParameterValue("EmissiveIntensity", 5.5f);
						}
						else if (State.bLightsOn)
						{
							Mat->SetVectorParameterValue("BaseColor", FVector4(1.0f, 0.32f, 0.28f, 1.0f));
							Mat->SetScalarParameterValue("EmissiveIntensity", 1.6f);
						}
						else
						{
							Mat->SetVectorParameterValue("BaseColor", FVector4(1.0f, 1.0f, 1.0f, 1.0f));
							Mat->SetScalarParameterValue("EmissiveIntensity", 0.0f);
						}
					}
				}
				else if (SlotName == "turnlight" || SlotName == "blinker" || SlotName == "warnings")
				{
					if (UMaterialInstanceDynamic* Mat = ChassisComponent->CreateDynamicMaterialInstance(i))
						Mat->SetScalarParameterValue("EmissiveIntensity", bHazardFlashOn ? 4.8f : (State.bLightsOn ? 0.45f : 0.0f));
				}
			}
		}

		// Restore crimson ribbon trail whenever moving with lights ON
		if (State.bLightsOn)
		{
			const bool bShouldEmit = State.RawTelemetry.SpeedKmh > 5.0f;
			if (bShouldEmit != State.bRibbonsEmitting)
			{
				State.bRibbonsEmitting = bShouldEmit;
				for (UParticleSystemComponent* Ribbon : State.TailRibbons)
				{
					if (!Ribbon) continue;
					if (bShouldEmit) Ribbon->Activate(false);
					else Ribbon->Deactivate();
				}
			}
		}
	}

	// #5 Exhaust Backfire flame burst + orange flash light
	if (State.BackfireTimer > 0.0f)
	{
		State.BackfireTimer = std::max(0.0f, State.BackfireTimer - DeltaTime);
		if (State.ExhaustBackfire && !State.bBackfireActive)
		{
			State.bBackfireActive = true;
			State.ExhaustBackfire->Activate(false);
		}
		if (State.ExhaustFlashLight)
		{
			const float Flicker = 0.7f + 0.3f * std::sin(State.HudTime * 140.0f);
			State.ExhaustFlashLight->SetIntensity(9.5f * Flicker);
		}
	}
	else
	{
		if (State.ExhaustBackfire && State.bBackfireActive)
		{
			State.bBackfireActive = false;
			State.ExhaustBackfire->Deactivate();
		}
		if (State.ExhaustFlashLight) State.ExhaustFlashLight->SetIntensity(0.0f);
	}

	// #6 Collision Metallic Sparks burst
	if (State.SparkTimer > 0.0f)
	{
		State.SparkTimer = std::max(0.0f, State.SparkTimer - DeltaTime);
		if (State.CollisionSparks && !State.bSparksActive)
		{
			State.bSparksActive = true;
			State.CollisionSparks->Activate(false);
		}
	}
	else if (State.CollisionSparks && State.bSparksActive)
	{
		State.bSparksActive = false;
		State.CollisionSparks->Deactivate();
	}

	// Trigger billowing rear tire drift smoke when rear tires are sliding or handbraking
	for (int32 i = 0; i < 2; ++i)
	{
		if (!State.DriftSmoke[i]) continue;
		const bool bShouldSmoke = State.WheelDriftIntensity[2 + i] > 0.14f || State.bRivalDrifting;
		if (bShouldSmoke != State.bDriftSmokeActive[i])
		{
			State.bDriftSmokeActive[i] = bShouldSmoke;
			if (bShouldSmoke) State.DriftSmoke[i]->Activate(false);
			else State.DriftSmoke[i]->Deactivate(); // Let existing smoke plumes linger & fade naturally!
		}
	}

	const float Alpha = State.Scene->GetInterpolationAlpha();
	State.HudTime += DeltaTime;
	const float RpmLerp = 1.0f - std::exp(-18.0f * DeltaTime);
	const float SpeedLerp = 1.0f - std::exp(-14.0f * DeltaTime);
	float TargetRpm = State.RawTelemetry.RpmRatio;
	// Allow launch-control revving on the starting grid during 3-2-1 countdown!
	if (!bRacingOpponent && State.RacePhase == FVehiclePhysics::ERacePhase::Countdown && Controller &&
		(Controller->IsKeyDown(static_cast<int32>(EKeyCode::W)) || Controller->IsKeyDown(static_cast<int32>(EKeyCode::Up))))
	{
		TargetRpm = 0.68f + 0.045f * std::sin(State.HudTime * 36.0f);
	}
	// Subtle lively engine idle hum + energetic redline limiter bounce so the needle feels alive!
	if (TargetRpm > 0.90f)
		TargetRpm = PxClamp(TargetRpm + 0.022f * std::sin(State.HudTime * 48.0f), 0.0f, 1.0f);
	else if (TargetRpm < 0.14f)
		TargetRpm = PxClamp(TargetRpm + 0.008f * std::sin(State.HudTime * 11.0f), 0.06f, 0.20f);
	State.SmoothedTelemetry.RpmRatio += (TargetRpm - State.SmoothedTelemetry.RpmRatio) * RpmLerp;
	State.SmoothedTelemetry.SpeedKmh += (State.RawTelemetry.SpeedKmh - State.SmoothedTelemetry.SpeedKmh) * SpeedLerp;
	State.SmoothedTelemetry.Gear = State.RawTelemetry.Gear;
	State.SmoothedTelemetry.CameraMode = State.CameraMode;
	State.SmoothedTelemetry.bLightsOn = State.bLightsOn;
	State.SmoothedTelemetry.bBoosting = State.RawTelemetry.bBoosting;
	State.SmoothedTelemetry.bBraking = State.RawTelemetry.bBraking;
	State.SmoothedTelemetry.bHandbraking = State.RawTelemetry.bHandbraking;
	State.SmoothedTelemetry.bIntroPlaying = (State.RacePhase == FVehiclePhysics::ERacePhase::IntroSequence);
	if (State.RacePhase == FVehiclePhysics::ERacePhase::Countdown)
	{
		const int32 Stage = std::clamp(static_cast<int32>(std::ceil(State.CountdownTimer)), 1, 3);
		const float Frac = static_cast<float>(Stage) - State.CountdownTimer; // 0..1 within this second
		State.SmoothedTelemetry.CountdownStage = Stage;
		State.SmoothedTelemetry.CountdownScale = 1.48f - 0.48f * std::min(1.0f, Frac * 4.5f);
		State.SmoothedTelemetry.CountdownAlpha = (Frac < 0.72f) ? 1.0f : std::max(0.0f, 1.0f - (Frac - 0.72f) / 0.28f);
	}
	else if (State.GoBannerTimer > 0.0f)
	{
		const float Frac = 1.0f - (State.GoBannerTimer / 1.15f);
		State.SmoothedTelemetry.CountdownStage = 0; // GO!
		State.SmoothedTelemetry.CountdownScale = 1.62f - 0.56f * std::min(1.0f, Frac * 5.0f);
		State.SmoothedTelemetry.CountdownAlpha = (Frac < 0.55f) ? 1.0f : std::max(0.0f, 1.0f - (Frac - 0.55f) / 0.45f);
	}
	else
	{
		State.SmoothedTelemetry.CountdownStage = -1;
		State.SmoothedTelemetry.CountdownAlpha = 0.0f;
		State.SmoothedTelemetry.CountdownScale = 1.0f;
	}

	// Update Bottom-Left Touge Minimap telemetry (Player + Rival positions & gap)
	if (!bRacingOpponent)
	{
		const FVector PLoc = GetActorLocation();
		const bool bOnAkinaTouge =
			PLoc.X >= 40.0f && PLoc.X <= 740.0f && PLoc.Y >= 40.0f && PLoc.Y <= 740.0f;
		State.SmoothedTelemetry.bHasMinimap = bOnAkinaTouge;
		State.SmoothedTelemetry.PlayerPosX = PLoc.X;
		State.SmoothedTelemetry.PlayerPosY = PLoc.Y;
		State.SmoothedTelemetry.PlayerYawRad = GetActorRotation().Yaw * (PxPi / 180.0f);
		State.SmoothedTelemetry.RaceElapsedSec = State.RaceElapsedSec;
		State.SmoothedTelemetry.bHasRivalPos = false;

		if (bOnAkinaTouge)
		{
			const std::vector<PxVec2>& Wps = GetAkinaTougeWaypoints();
			const int32 TotalWps = static_cast<int32>(Wps.size());
			auto NearestWp = [&](float X, float Y, int32 HintIdx) -> int32
			{
				const PxVec2 P(X, Y);
				int32 Best = std::clamp(HintIdx, 0, TotalWps - 1);
				float BestD2 = (Wps[Best] - P).magnitudeSquared();
				const int32 Lo = std::max(0, Best - 25);
				const int32 Hi = std::min(TotalWps - 1, Best + 45);
				for (int32 i = Lo; i <= Hi; ++i)
				{
					const float D2 = (Wps[i] - P).magnitudeSquared();
					if (D2 < BestD2) { BestD2 = D2; Best = i; }
				}
				if (BestD2 > 45.0f * 45.0f)
				{
					for (int32 i = 0; i < TotalWps; i += 4)
					{
						const float D2 = (Wps[i] - P).magnitudeSquared();
						if (D2 < BestD2) { BestD2 = D2; Best = i; }
					}
				}
				return Best;
			};

			State.TougeWaypointIdx = NearestWp(PLoc.X, PLoc.Y, State.TougeWaypointIdx);

			if (const UWorld* World = GetWorld())
			{
				for (ULevel* Level : World->GetLevels())
				{
					if (!Level) continue;
					for (AActor* Actor : Level->GetActors())
					{
						const AVehiclePawn* Other = Cast<AVehiclePawn>(Actor);
						if (!Other || Other == this || !Other->bRacingOpponent) continue;
						const FVector RLoc = Other->GetActorLocation();
						State.SmoothedTelemetry.bHasRivalPos = true;
						State.SmoothedTelemetry.RivalPosX = RLoc.X;
						State.SmoothedTelemetry.RivalPosY = RLoc.Y;
						const int32 RivalIdx = Other->VehiclePhysics
							? Other->VehiclePhysics->TougeWaypointIdx
							: NearestWp(RLoc.X, RLoc.Y, State.TougeWaypointIdx);
						const float GapM = static_cast<float>(State.TougeWaypointIdx - RivalIdx) * 2.5f;
						State.SmoothedTelemetry.bPlayerLeading = (GapM >= 0.0f);
						State.SmoothedTelemetry.RivalGapMeters = std::abs(GapM);
						break;
					}
					if (State.SmoothedTelemetry.bHasRivalPos) break;
				}
			}
		}

		// Sync Native UUserWidget HUD elements every frame
		if (State.HudWidget)
		{
			const FVehicleHudTelemetry& T = State.SmoothedTelemetry;
			State.HudWidget->Visibility = static_cast<int32>(
				T.bIntroPlaying ? EUIVisibility::Hidden : EUIVisibility::HitTestInvisible);

			if (!T.bIntroPlaying)
			{
				// Speed, Gear, RPM Bar, BST/ABS badges, Hints
				if (State.HudSpeedText)
				{
					char Buf[16];
					std::snprintf(Buf, sizeof(Buf), "%d", static_cast<int32>(std::round(std::max(0.0f, T.SpeedKmh))));
					State.HudSpeedText->SetText(Buf);
				}
				if (State.HudGearText)
				{
					char GearBuf[4];
					if (T.Gear < 0) std::snprintf(GearBuf, sizeof(GearBuf), "R");
					else if (T.Gear == 0) std::snprintf(GearBuf, sizeof(GearBuf), "N");
					else std::snprintf(GearBuf, sizeof(GearBuf), "%d", T.Gear);
					State.HudGearText->SetText(GearBuf);
					const bool bRedline = T.RpmRatio >= (7.0f / 8.0f);
					State.HudGearText->ColorAndOpacity = bRedline
						? FLinearColor(1.0f, 0.34f, 0.56f, 1.0f)
						: FLinearColor(0.98f, 0.99f, 1.0f, 1.0f);
				}
				if (State.HudHintText)
				{
					static constexpr const char* CamLabels[4] = { "CHASE", "FAR", "HOOD", "WHEEL" };
					char HintBuf[64];
					std::snprintf(HintBuf, sizeof(HintBuf), "[C] %s  [L] %s  [R] RESET",
						CamLabels[std::clamp(T.CameraMode, 0, 3)], T.bLightsOn ? "LIGHT ON" : "LIGHT OFF");
					State.HudHintText->SetText(HintBuf);
				}

				// Countdown 3-2-1-GO!
				if (State.HudCountdownBox)
				{
					const bool bShowCd = (T.CountdownStage >= 0 && T.CountdownAlpha > 0.01f);
					State.HudCountdownBox->Visibility = static_cast<int32>(
						bShowCd ? EUIVisibility::HitTestInvisible : EUIVisibility::Hidden);
					if (bShowCd)
					{
						const float A = std::clamp(T.CountdownAlpha, 0.0f, 1.0f);
						const bool bGo = (T.CountdownStage == 0);
						State.HudCountdownBox->RenderOpacity = A;
						if (State.HudCountdownMain)
						{
							State.HudCountdownMain->SetText(bGo ? "GO!" : (T.CountdownStage == 3 ? "3" : (T.CountdownStage == 2 ? "2" : "1")));
							State.HudCountdownMain->FontSize = (bGo ? 104.0f : 122.0f) * std::clamp(T.CountdownScale, 0.85f, 1.65f);
							State.HudCountdownMain->ColorAndOpacity = bGo
								? FLinearColor(1.0f, 0.34f, 0.50f, 1.0f)
								: FLinearColor(1.0f, 0.88f, 0.42f, 1.0f);
						}
						if (State.HudCountdownSub)
						{
							State.HudCountdownSub->SetText(bGo ? "DOWNHILL BATTLE START" : "GET READY");
							State.HudCountdownSub->ColorAndOpacity = bGo
								? FLinearColor(1.0f, 0.56f, 0.66f, 1.0f)
								: FLinearColor(0.92f, 0.94f, 0.98f, 0.95f);
						}
					}
				}

				// Bottom-Left Circular Radar Minimap Header
				if (State.HudMinimapHeader)
				{
					State.HudMinimapHeader->Visibility = static_cast<int32>(
						T.bHasMinimap ? EUIVisibility::HitTestInvisible : EUIVisibility::Hidden);
					if (T.bHasMinimap)
					{
						if (State.HudRankText && State.HudGapText)
						{
							if (T.bHasRivalPos)
							{
								State.HudRankText->SetText(T.bPlayerLeading ? "1ST" : "2ND");
								State.HudRankText->ColorAndOpacity = T.bPlayerLeading
									? FLinearColor(1.0f, 0.84f, 0.33f, 1.0f)
									: FLinearColor(1.0f, 0.34f, 0.44f, 1.0f);
								char GapBuf[24];
								std::snprintf(GapBuf, sizeof(GapBuf), "%s%.0fm", T.bPlayerLeading ? "+" : "-", T.RivalGapMeters);
								State.HudGapText->SetText(GapBuf);
							}
							else
							{
								State.HudRankText->SetText("AKINA");
								State.HudGapText->SetText("");
							}
						}
						if (State.HudTimerText)
						{
							const int32 TotalTenths = static_cast<int32>(std::max(0.0f, T.RaceElapsedSec) * 10.0f);
							char TimeBuf[20];
							std::snprintf(TimeBuf, sizeof(TimeBuf), "%02d:%02d.%d",
								TotalTenths / 600, (TotalTenths / 10) % 60, TotalTenths % 10);
							State.HudTimerText->SetText(TimeBuf);
						}
					}
				}
			}
		}
	}

	// #8 Dynamic FOV + Camera Shake & #9 Drift Look-Ahead Swing!
	if (!bRacingOpponent)
	{
		const float SpeedRatio = PxClamp(State.SmoothedTelemetry.SpeedKmh / 160.0f, 0.0f, 1.0f);
		const float BoostFov = State.RawTelemetry.bBoosting ? 6.0f : 0.0f;
		const float TargetFov = 70.0f + 14.0f * SpeedRatio + BoostFov;
		State.SmoothedFov += (TargetFov - State.SmoothedFov) * (1.0f - std::exp(-7.0f * DeltaTime));

		// #9 Drift look-ahead yaw (swing camera smoothly toward actual velocity slip direction in chase modes!)
		const float RearDrift = PxMax(State.WheelDriftIntensity[2], State.WheelDriftIntensity[3]);
		float TargetDriftYaw = 0.0f;
		if ((State.CameraMode == 0 || State.CameraMode == 1) && State.LiveForwardSpeed > 4.0f && RearDrift > 0.10f)
		{
			const float SlipDeg = std::atan2(State.LiveSideSpeed, State.LiveForwardSpeed) * (180.0f / PxPi);
			TargetDriftYaw = PxClamp(SlipDeg * 0.45f, -15.0f, 15.0f);
		}
		State.SmoothedDriftYaw += (TargetDriftYaw - State.SmoothedDriftYaw) * (1.0f - std::exp(-5.5f * DeltaTime));

		// #8 Procedural road rumble + drift vibration + collision impact shake
		State.CollisionShake *= std::exp(-9.0f * DeltaTime);
		const float RoadAmp = 0.008f * SpeedRatio * SpeedRatio + 0.016f * RearDrift + State.CollisionShake;
		const FVector ShakeOffset(
			0.0f,
			RoadAmp * std::sin(State.HudTime * 41.0f + 0.7f),
			RoadAmp * std::cos(State.HudTime * 53.0f));

		// Vehicle Audio Update (RPM pitch, Drift tire skid, Backfire pop, Impact hit)
		if (State.EngineAudio)
		{
			const float Rpm = State.SmoothedTelemetry.RpmRatio;
			// Smooth, natural pitch curve for real recorded 4A-GE sample (0.62x idle -> 1.50x redline, never shrill!)
			const float EngPitch = 0.62f + 0.88f * Rpm + (State.RawTelemetry.bBoosting ? 0.08f : 0.0f);
			const float IntroAtten = (State.RacePhase == FVehiclePhysics::ERacePhase::IntroSequence) ? 0.25f : 1.0f;
			const float EngVol = (0.22f + 0.34f * Rpm + (State.bPrevAccelerate ? 0.08f : 0.0f)) * IntroAtten;
			State.EngineAudio->SetPitchMultiplier(PxClamp(EngPitch, 0.55f, 1.65f));
			State.EngineAudio->SetVolumeMultiplier(PxClamp(EngVol, 0.05f, 0.70f) * EngineVolumeScale);
		}
		if (State.SkidAudio)
		{
			const float TargetSkidVol = (RearDrift > 0.08f && State.SmoothedTelemetry.SpeedKmh > 12.0f)
				? PxClamp((RearDrift - 0.08f) * 0.62f, 0.0f, 0.52f)
				: 0.0f;
			const float SkidLerp = 1.0f - std::exp((TargetSkidVol > State.SmoothedSkidVol ? -16.0f : -10.0f) * DeltaTime);
			State.SmoothedSkidVol += (TargetSkidVol - State.SmoothedSkidVol) * SkidLerp;
			State.SkidAudio->SetVolumeMultiplier(State.SmoothedSkidVol);
			State.SkidAudio->SetPitchMultiplier(0.88f + 0.28f * SpeedRatio);
		}
		if (State.bBackfirePopPending)
		{
			State.bBackfirePopPending = false;
			if (State.BackfireAudio)
			{
				const float PopPitch = 0.94f + 0.16f * std::abs(std::sin(State.HudTime * 19.3f));
				State.BackfireAudio->SetPitchMultiplier(PopPitch);
				State.BackfireAudio->Play();
			}
		}
		State.ImpactSoundCooldown = std::max(0.0f, State.ImpactSoundCooldown - DeltaTime);
		if (State.PendingImpactVol > 0.0f)
		{
			if (State.ImpactAudio && State.ImpactSoundCooldown <= 0.0f)
			{
				State.ImpactAudio->SetVolumeMultiplier(State.PendingImpactVol);
				State.ImpactAudio->SetPitchMultiplier(0.90f + 0.18f * std::abs(std::cos(State.HudTime * 13.7f)));
				State.ImpactAudio->Play();
				State.ImpactSoundCooldown = 0.16f;
			}
			State.PendingImpactVol = 0.0f;
		}

		for (UActorComponent* Comp : GetComponents())
		{
			if (UCameraComponent* Cam = Cast<UCameraComponent>(Comp))
			{
				Cam->SetFieldOfView(State.SmoothedFov);
				Cam->SetRelativeRotation(FRotator(0.0f, State.SmoothedDriftYaw, 0.0f));
			}
			else if (USpringArmComponent* Arm = Cast<USpringArmComponent>(Comp))
			{
				const FVector BaseSocket = (State.CameraMode == 0 && State.bSavedDefaultArm)
					? State.DefaultSocketOffset
					: FVector(0.0f, 0.0f, 0.0f);
				Arm->SocketOffset = BaseSocket + ShakeOffset;
			}
		}
	}

	// #10 Weight Transfer (Squat on launch/boost, Dive on braking, Body Roll in corners!)
	const float TargetPitchDeg = PxClamp(
		-State.LiveAccelG * 2.1f - (State.RawTelemetry.bBoosting ? 1.1f : 0.0f) + (State.RawTelemetry.bBraking ? 1.4f : 0.0f),
		-2.4f, 2.8f);
	const float TargetRollDeg = PxClamp(-State.LiveLatG * 2.4f, -3.4f, 3.4f);
	const float WeightLerp = 1.0f - std::exp(-9.5f * DeltaTime);
	State.VisualBodyPitchDeg += (TargetPitchDeg - State.VisualBodyPitchDeg) * WeightLerp;
	State.VisualBodyRollDeg  += (TargetRollDeg  - State.VisualBodyRollDeg)  * WeightLerp;
	const FQuat WeightRot = FQuat::MakeFromEuler(
		State.VisualBodyRollDeg * (PxPi / 180.0f),
		State.VisualBodyPitchDeg * (PxPi / 180.0f),
		0.0f);

	const FTransform Chassis = InterpolatePose(State.PreviousPose.Chassis, State.CurrentPose.Chassis, Alpha);
	const FTransform VisualChassis(Chassis.Rotation * WeightRot, Chassis.Location, Chassis.Scale);
	ChassisComponent->SetRenderTransformOverride(VisualChassis);
	const FMatrix ChassisMatrix = Chassis.GetLocalMatrix();
	const FMatrix VisualChassisMatrix = VisualChassis.GetLocalMatrix();

	// Smoothly animate AE86 Pop-Up Headlights using exact FBX Take 001 range (0 deg = CLOSED flush, -90 deg = OPEN!)
	const float TargetPopUp = State.bLightsOn ? 1.0f : 0.0f;
	const float PopUpStep = DeltaTime * 2.8f; // ~0.35s classic motor flip speed!
	if (State.PopUpOpenAlpha < TargetPopUp) State.PopUpOpenAlpha = std::min(TargetPopUp, State.PopUpOpenAlpha + PopUpStep);
	else if (State.PopUpOpenAlpha > TargetPopUp) State.PopUpOpenAlpha = std::max(TargetPopUp, State.PopUpOpenAlpha - PopUpStep);
	const float SmoothPop = State.PopUpOpenAlpha * State.PopUpOpenAlpha * (3.0f - 2.0f * State.PopUpOpenAlpha);
	const float PopPitchRad = SmoothPop * (-90.0f * (PxPi / 180.0f));
	const FQuat PopLocalRot = FQuat::MakeFromEuler(0.0f, PopPitchRad, 0.0f);
	for (int32 i = 0; i < 2; ++i)
	{
		if (State.PopUpHeadlights[i])
		{
			State.PopUpHeadlights[i]->SetRenderTransformOverride(FTransform(
				VisualChassis.Rotation * PopLocalRot,
				VisualChassisMatrix.TransformPosition(State.PopUpBaseLoc[i]),
				VisualChassis.Scale));
		}
		// Sync Headlights, Taillights, and TailRibbons to interpolated VisualChassis so lights never jitter at 60Hz!
		if (State.Headlights[i])
		{
			State.Headlights[i]->SetWorldLocationAndRotation(
				VisualChassisMatrix.TransformPosition(State.HeadlightBaseLoc[i]),
				(VisualChassis.Rotation * State.HeadlightBaseQuat[i]).ToFRotator(),
				false);
		}
		if (State.Taillights[i])
		{
			State.Taillights[i]->SetWorldLocationAndRotation(
				VisualChassisMatrix.TransformPosition(State.TaillightBaseLoc[i]),
				(VisualChassis.Rotation * State.TaillightBaseQuat[i]).ToFRotator(),
				false);
		}
		if (State.TailRibbons[i])
		{
			State.TailRibbons[i]->SetWorldLocation(
				VisualChassisMatrix.TransformPosition(State.TailRibbonBaseLoc[i]),
				false);
		}
	}

	if (bUseIntegratedWheelMesh) return;
	for (uint32 Index = 0; Index < WheelCount; ++Index)
	{
		const FTransform Wheel = InterpolatePose(State.PreviousPose.Wheels[Index], State.CurrentPose.Wheels[Index], Alpha);
		WheelMeshes[Index]->SetRenderTransformOverride(FTransform(Chassis.Rotation * Wheel.Rotation,
			ChassisMatrix.TransformPosition(Wheel.Location), Chassis.Scale * Wheel.Scale));
	}
}

void AVehiclePawn::EndPlay()
{
	if (VehiclePhysics)
	{
		UStaticMeshComponent* Chassis = CastChecked<UStaticMeshComponent>(GetRootComponent());
		Chassis->ClearRenderTransformOverride();
		Chassis->SetRenderMeshOverride(nullptr);
		if (VehiclePhysics->ContactHandle)
			Chassis->OnComponentContact.Remove(VehiclePhysics->ContactHandle);
		for (UVehicleWheelMeshComponent* Wheel : WheelMeshes)
			Wheel->ClearRenderTransformOverride();
		for (UStaticMeshComponent*& Pop : VehiclePhysics->PopUpHeadlights)
		{
			if (Pop) { Pop->ClearRenderTransformOverride(); Pop = nullptr; }
		}
		for (USpotLightComponent*& Head : VehiclePhysics->Headlights)
		{
			if (Head) { DestroyComponent(Head); Head = nullptr; }
		}
		for (USpotLightComponent*& Tail : VehiclePhysics->Taillights)
		{
			if (Tail) { DestroyComponent(Tail); Tail = nullptr; }
		}
		for (UParticleSystemComponent*& Ribbon : VehiclePhysics->TailRibbons)
		{
			if (Ribbon) { Ribbon->ResetParticles(); DestroyComponent(Ribbon); Ribbon = nullptr; }
		}
		if (VehiclePhysics->TailRibbonTemplate)
		{
			VehiclePhysics->TailRibbonTemplate->DeleteEmitters();
			VehiclePhysics->TailRibbonTemplate = nullptr;
		}
		for (UParticleSystemComponent*& Smoke : VehiclePhysics->DriftSmoke)
		{
			if (Smoke) { Smoke->ResetParticles(); DestroyComponent(Smoke); Smoke = nullptr; }
		}
		if (VehiclePhysics->DriftSmokeTemplate)
		{
			VehiclePhysics->DriftSmokeTemplate->DeleteEmitters();
			VehiclePhysics->DriftSmokeTemplate = nullptr;
		}
		if (VehiclePhysics->ExhaustBackfire)
		{
			VehiclePhysics->ExhaustBackfire->ResetParticles();
			DestroyComponent(VehiclePhysics->ExhaustBackfire);
			VehiclePhysics->ExhaustBackfire = nullptr;
		}
		if (VehiclePhysics->BackfireTemplate)
		{
			VehiclePhysics->BackfireTemplate->DeleteEmitters();
			VehiclePhysics->BackfireTemplate = nullptr;
		}
		if (VehiclePhysics->ExhaustFlashLight)
		{
			DestroyComponent(VehiclePhysics->ExhaustFlashLight);
			VehiclePhysics->ExhaustFlashLight = nullptr;
		}
		if (VehiclePhysics->CollisionSparks)
		{
			VehiclePhysics->CollisionSparks->ResetParticles();
			DestroyComponent(VehiclePhysics->CollisionSparks);
			VehiclePhysics->CollisionSparks = nullptr;
		}
		if (VehiclePhysics->SparkTemplate)
		{
			VehiclePhysics->SparkTemplate->DeleteEmitters();
			VehiclePhysics->SparkTemplate = nullptr;
		}
		auto CleanupAudio = [&](UAudioComponent*& Comp)
		{
			if (Comp)
			{
				Comp->Stop();
				DestroyComponent(Comp);
				Comp = nullptr;
			}
		};
		CleanupAudio(VehiclePhysics->EngineAudio);
		CleanupAudio(VehiclePhysics->SkidAudio);
		CleanupAudio(VehiclePhysics->BackfireAudio);
		CleanupAudio(VehiclePhysics->ImpactAudio);
		if (VehiclePhysics->HudWidget)
		{
			UUserWidget* HudToDestroy = VehiclePhysics->HudWidget;
			VehiclePhysics->HudWidget = nullptr;
			HudToDestroy->OnDestroyed = nullptr;
			HudToDestroy->Destroy();
		}
		FPhysicsScene& Scene = *VehiclePhysics->Scene;
		Scene.OnPreStep.Remove(VehiclePhysics->PreStepHandle);
		Scene.OnPostStep.Remove(VehiclePhysics->PostStepHandle);
		SCOPED_SCENE_WRITE_LOCK(Scene.GetPxScene());
		VehiclePhysics.reset();
	}

	Super::EndPlay();
}

FVehicleHudTelemetry AVehiclePawn::GetHudTelemetry() const
{
	return VehiclePhysics ? VehiclePhysics->SmoothedTelemetry : FVehicleHudTelemetry{};
}

void AVehiclePawn::ResetVehicleAboveGround()
{
	if (!VehiclePhysics || !VehiclePhysics->Scene || !VehiclePhysics->Scene->GetPxScene() ||
		!VehiclePhysics->ChassisBody || !VehiclePhysics->Drive)
		return;

	FVehiclePhysics& State = *VehiclePhysics;
	PxScene& PxScn = *State.Scene->GetPxScene();
	PxTransform NewPose{PxIdentity};
	{
		SCOPED_SCENE_WRITE_LOCK(&PxScn);

		const PxTransform CurPose = State.ChassisBody->getGlobalPose();
		// Shoot downward raycast from 20m above current (X, Y) to find the exact ground surface below
		const PxVec3 RayOrigin(CurPose.p.x, CurPose.p.y, CurPose.p.z + 20.0f);
		const PxVec3 RayDir(0.0f, 0.0f, -1.0f);
		PxRaycastBuffer Hit;
		FGroundResetFilter FilterCb;
		PxQueryFilterData FilterData(PxQueryFlag::eSTATIC | PxQueryFlag::eDYNAMIC | PxQueryFlag::ePREFILTER);

		constexpr float SpawnHeightAboveGround = 1.25f;
		float SpawnZ = CurPose.p.z + 2.0f;
		if (PxScn.raycast(RayOrigin, RayDir, 120.0f, Hit, PxHitFlag::ePOSITION, FilterData, &FilterCb) && Hit.hasBlock)
		{
			SpawnZ = Hit.block.position.z + SpawnHeightAboveGround;
		}

		// Preserve current horizontal heading (Yaw) while leveling Pitch & Roll to 0
		const PxVec3 Fwd = CurPose.q.getBasisVector0();
		const float Yaw = (Fwd.x * Fwd.x + Fwd.y * Fwd.y > 1e-4f) ? std::atan2(Fwd.y, Fwd.x) : 0.0f;
		const PxQuat UprightRot(Yaw, PxVec3(0.0f, 0.0f, 1.0f));
		NewPose = PxTransform(PxVec3(CurPose.p.x, CurPose.p.y, SpawnZ), UprightRot);

		State.ChassisBody->setGlobalPose(NewPose);
		State.ChassisBody->setLinearVelocity(PxVec3(0.0f));
		State.ChassisBody->setAngularVelocity(PxVec3(0.0f));
		State.ChassisBody->wakeUp();

		State.Drive->setToRestState();
		State.Drive->mDriveDynData.forceGearChange(PxVehicleGearsData::eFIRST);
		for (uint32 i = 0; i < WheelCount; ++i)
			State.bHasTirePoint[i] = false;
	}

	// Sync actor & render interpolation immediately so there is no 1-frame visual smear
	const FTransform ResetTransform(P2UQuat(NewPose.q), P2UVector(NewPose.p), GetActorScale3D());
	if (USceneComponent* Root = GetRootComponent())
		Root->SetTransform(ResetTransform);
	State.PreviousPose.Chassis = ResetTransform;
	State.CurrentPose.Chassis = ResetTransform;
	State.RawTelemetry.SpeedKmh = 0.0f;
	State.RawTelemetry.RpmRatio = 0.09f;
	State.RawTelemetry.Gear = 1;
	State.SmoothedTelemetry = State.RawTelemetry;
	State.SmoothedTelemetry.CameraMode = State.CameraMode;

	for (UParticleSystemComponent* Ribbon : State.TailRibbons)
	{
		if (Ribbon) Ribbon->ResetParticles();
	}
	State.bRibbonsEmitting = false;
	for (UActorComponent* Comp : GetComponents())
	{
		if (USpringArmComponent* Arm = Cast<USpringArmComponent>(Comp))
		{
			Arm->ResetCameraLag();
			break;
		}
	}
	HTR_LOG(Info, "Vehicle reset above ground at ({:.2f}, {:.2f}, {:.2f})", NewPose.p.x, NewPose.p.y, NewPose.p.z);
}

void AVehiclePawn::TeleportVehicle(const FVector& Location, float Yaw)
{
	if (!VehiclePhysics || !VehiclePhysics->Scene || !VehiclePhysics->Scene->GetPxScene() ||
		!VehiclePhysics->ChassisBody || !VehiclePhysics->Drive)
		return;

	FVehiclePhysics& State = *VehiclePhysics;
	const PxTransform NewPose(U2PVector(Location), PxQuat(Yaw, PxVec3(0.0f, 0.0f, 1.0f)));
	{
		SCOPED_SCENE_WRITE_LOCK(State.Scene->GetPxScene());
		State.ChassisBody->setGlobalPose(NewPose);
		State.ChassisBody->setLinearVelocity(PxVec3(0.0f));
		State.ChassisBody->setAngularVelocity(PxVec3(0.0f));
		State.ChassisBody->wakeUp();
		State.Drive->setToRestState();
		State.Drive->mDriveDynData.forceGearChange(PxVehicleGearsData::eFIRST);
		for (uint32 i = 0; i < WheelCount; ++i)
			State.bHasTirePoint[i] = false;
	}

	const FTransform ResetTransform(P2UQuat(NewPose.q), Location, GetActorScale3D());
	if (USceneComponent* Root = GetRootComponent())
		Root->SetTransform(ResetTransform);
	State.PreviousPose.Chassis = ResetTransform;
	State.CurrentPose.Chassis = ResetTransform;
	for (UParticleSystemComponent* Ribbon : State.TailRibbons)
	{
		if (Ribbon) Ribbon->ResetParticles();
	}
	State.bRibbonsEmitting = false;
}

void AVehiclePawn::ApplyCameraMode(int32 Mode)
{
	if (!VehiclePhysics) return;
	FVehiclePhysics& State = *VehiclePhysics;
	USpringArmComponent* Arm = nullptr;
	for (UActorComponent* Comp : GetComponents())
	{
		if ((Arm = Cast<USpringArmComponent>(Comp)) != nullptr)
			break;
	}
	if (!Arm) return;

	switch (Mode)
	{
	case 0: // Default Chase (mouse orbit enabled)
		Arm->TargetArmLength = State.bSavedDefaultArm ? State.DefaultArmLength : 6.5f;
		Arm->TargetOffset = State.bSavedDefaultArm ? State.DefaultTargetOffset : FVector(0.0f, 0.0f, 1.3f);
		Arm->SocketOffset = State.bSavedDefaultArm ? State.DefaultSocketOffset : FVector(0.0f, 0.0f, 0.0f);
		Arm->SetRelativeRotation(State.bSavedDefaultArm ? State.DefaultArmRotation : FRotator(25.0f, 0.0f, 0.0f));
		Arm->bUsePawnControlRotation = State.bSavedDefaultArm ? State.bDefaultUsePawnControlRot : true;
		Arm->bInheritPitch = State.bSavedDefaultArm ? State.bDefaultInheritPitch : true;
		Arm->bEnableCameraLag = State.bSavedDefaultArm ? State.bDefaultEnableLag : true;
		Arm->bDoCollisionTest = State.bSavedDefaultArm ? State.bDefaultDoCollisionTest : true;
		break;
	case 1: // Far Wide Chase (mouse orbit enabled)
		Arm->TargetArmLength = 9.0f;
		Arm->TargetOffset = FVector(0.0f, 0.0f, 1.95f);
		Arm->SocketOffset = FVector(0.0f, 0.0f, 0.0f);
		Arm->SetRelativeRotation(FRotator(22.0f, 0.0f, 0.0f));
		Arm->bUsePawnControlRotation = true;
		Arm->bInheritPitch = true;
		Arm->bEnableCameraLag = true;
		Arm->bDoCollisionTest = true;
		break;
	case 2: // Hood / Bonnet Cam (locked forward over Bocchi hood)
		Arm->TargetArmLength = 0.0f;
		Arm->TargetOffset = FVector(0.35f, 0.0f, 0.72f);
		Arm->SocketOffset = FVector(0.0f, 0.0f, 0.0f);
		Arm->SetRelativeRotation(FRotator(-4.0f, 0.0f, 0.0f));
		Arm->bUsePawnControlRotation = false;
		Arm->bInheritPitch = true;
		Arm->bEnableCameraLag = false;
		Arm->bDoCollisionTest = false;
		break;
	case 3: // Low Side Wheel Action Cam
		Arm->TargetArmLength = 3.1f;
		Arm->TargetOffset = FVector(0.20f, -1.65f, 0.10f);
		Arm->SocketOffset = FVector(0.0f, 0.0f, 0.0f);
		Arm->SetRelativeRotation(FRotator(2.0f, 15.0f, 0.0f));
		Arm->bUsePawnControlRotation = false;
		Arm->bInheritPitch = false;
		Arm->bEnableCameraLag = true;
		Arm->bDoCollisionTest = false;
		break;
	default:
		break;
	}
	Arm->ResetCameraLag();
}

void AVehiclePawn::SetupVehicleLightsAndTrails()
{
	if (!VehiclePhysics) return;
	FVehiclePhysics& State = *VehiclePhysics;

	// 1) Front Headlights: 2x crisp bright white SpotLights pointing forward-down onto the road
	const FVector HeadPos[2] = {
		State.bToyotaAE86 ? FVector(2.06f, -0.52f, 0.08f) : (State.bLancerEvo9 ? FVector(2.18f, -0.66f, 0.10f) : FVector(2.14f, -0.70f, 0.02f)),
		State.bToyotaAE86 ? FVector(2.06f,  0.52f, 0.08f) : (State.bLancerEvo9 ? FVector(2.18f,  0.66f, 0.10f) : FVector(2.14f,  0.70f, 0.02f))
	};
	const FRotator HeadRot[2] = { FRotator(-6.0f, -2.0f, 0.0f), FRotator(-6.0f, 2.0f, 0.0f) };
	const char* HeadNames[2] = { "VehicleHeadlightL", "VehicleHeadlightR" };
	for (int32 i = 0; i < 2; ++i)
	{
		if (auto* Spot = Cast<USpotLightComponent>(AddComponent(USpotLightComponent::StaticClass(), FName(HeadNames[i]))))
		{
			Spot->SetRelativeLocationAndRotation(HeadPos[i], HeadRot[i]);
			Spot->SetLightColor(FColor(248, 246, 232, 255));
			Spot->SetIntensity(HeadlightIntensity);
			Spot->SetAttenuationRadius(38.0f);
			Spot->SetInnerConeAngle(14.0f);
			Spot->SetOuterConeAngle(36.0f);
			Spot->SetFalloff(1.4f);
			Spot->SetCastShadows(false);
			State.Headlights[i] = Spot;
			State.HeadlightBaseLoc[i] = HeadPos[i];
			State.HeadlightBaseQuat[i] = HeadRot[i].Quaternion();
		}
	}

	// Find optional hinged Pop-Up Headlight child meshes (Toyota AE86 Trueno)
	const char* PopNames[2] = { "PopUpHeadlightL", "PopUpHeadlightR" };
	for (int32 i = 0; i < 2; ++i)
	{
		if (auto* Pop = Cast<UStaticMeshComponent>(FindComponentByName(FName(PopNames[i]))))
		{
			State.PopUpHeadlights[i] = Pop;
			State.PopUpBaseLoc[i] = Pop->GetRelativeLocation();
		}
	}
	State.PopUpOpenAlpha = 1.0f;

	// 2) Rear Taillights: compute exact L/R positions from the chassis mesh's rear_taillight_led geometry
	FVector TailPos[2] = { FVector(-2.22f, -0.68f, 0.16f), FVector(-2.22f, 0.68f, 0.16f) };
	FVector RibbonPos[2] = { FVector(-2.16f, -0.74f, 0.17f), FVector(-2.16f, 0.74f, 0.17f) };
	float RibbonWidth = 0.16f;

	if (UStaticMeshComponent* Chassis = Cast<UStaticMeshComponent>(GetRootComponent()))
	{
		if (const UStaticMesh* Mesh = Chassis->GetStaticMesh())
		{
			const FStaticMeshData& MeshData = Mesh->GetMeshData();
			int32 TailSlotIndex = -1;
			for (int32 s = 0; s < MeshData.MaterialSlots.Num(); ++s)
			{
				if (MeshData.MaterialSlots[s].Name == "rear_taillight_led" ||
					MeshData.MaterialSlots[s].Name == "taillights" ||
					MeshData.MaterialSlots[s].Name == "taillight")
				{
					TailSlotIndex = s;
					break;
				}
			}

			if (TailSlotIndex >= 0)
			{
				const FVector ActorScale = GetActorScale3D();
				const float ScaleX = std::max(0.01f, std::abs(ActorScale.X));
				const float ScaleY = std::max(0.01f, std::abs(ActorScale.Y));
				const float ScaleZ = std::max(0.01f, std::abs(ActorScale.Z));

				FVector SideMin[2] = { FVector(1e9f, 1e9f, 1e9f), FVector(1e9f, 1e9f, 1e9f) };
				FVector SideMax[2] = { FVector(-1e9f, -1e9f, -1e9f), FVector(-1e9f, -1e9f, -1e9f) };
				bool bSideValid[2] = { false, false };

				for (const FStaticMeshSection& Section : MeshData.Sections)
				{
					if (static_cast<int32>(Section.MaterialSlotIndex) != TailSlotIndex) continue;
					const uint32 EndIdx = std::min<uint32>(Section.StartIndex + Section.IndexCount, static_cast<uint32>(MeshData.Indices.Num()));
					for (uint32 k = Section.StartIndex; k < EndIdx; ++k)
					{
						const uint32 VIdx = MeshData.Indices[k];
						if (VIdx >= static_cast<uint32>(MeshData.Vertices.Num())) continue;
						const FVector& P = MeshData.Vertices[VIdx].Position;
						// Exclude center high-mount stop lamp (|Y_world| < 0.30m) so we only anchor to the outer L/R taillights
						if (std::abs(P.Y) * ScaleY < 0.30f) continue;
						const int32 Side = (P.Y < 0.0f) ? 0 : 1;
						SideMin[Side].X = std::min(SideMin[Side].X, P.X);
						SideMin[Side].Y = std::min(SideMin[Side].Y, P.Y);
						SideMin[Side].Z = std::min(SideMin[Side].Z, P.Z);
						SideMax[Side].X = std::max(SideMax[Side].X, P.X);
						SideMax[Side].Y = std::max(SideMax[Side].Y, P.Y);
						SideMax[Side].Z = std::max(SideMax[Side].Z, P.Z);
						bSideValid[Side] = true;
					}
				}

				if (bSideValid[0] && bSideValid[1])
				{
					float AvgHeight = 0.0f;
					for (int32 i = 0; i < 2; ++i)
					{
						const FVector Center = (SideMin[i] + SideMax[i]) * 0.5f;
						// Anchor ribbon right at the glowing LED center (slightly inset into the housing so there's no floating gap)
						RibbonPos[i] = FVector(Center.X + 0.02f / ScaleX, Center.Y, Center.Z);
						// Place rear spotlight just behind the taillight lens
						TailPos[i] = FVector(SideMin[i].X - 0.04f / ScaleX, Center.Y, Center.Z);
						AvgHeight += (SideMax[i].Z - SideMin[i].Z);
					}
					AvgHeight *= 0.5f;
					RibbonWidth = PxClamp(AvgHeight * ScaleZ * 2.8f, 0.26f, 0.34f);
				}
			}
		}
	}

	const FRotator TailRot[2] = { FRotator(-6.0f, 180.0f, 0.0f), FRotator(-6.0f, 180.0f, 0.0f) };
	const char* TailNames[2] = { "VehicleTaillightL", "VehicleTaillightR" };
	for (int32 i = 0; i < 2; ++i)
	{
		if (auto* Spot = Cast<USpotLightComponent>(AddComponent(USpotLightComponent::StaticClass(), FName(TailNames[i]))))
		{
			Spot->SetRelativeLocationAndRotation(TailPos[i], TailRot[i]);
			Spot->SetLightColor(FColor(255, 22, 42, 255));
			Spot->SetIntensity(1.8f);
			Spot->SetAttenuationRadius(3.2f);
			Spot->SetInnerConeAngle(18.0f);
			Spot->SetOuterConeAngle(48.0f);
			Spot->SetFalloff(2.6f);
			Spot->SetCastShadows(false);
			State.Taillights[i] = Spot;
			State.TaillightBaseLoc[i] = TailPos[i];
			State.TaillightBaseQuat[i] = TailRot[i].Quaternion();
		}
	}

	// 3) Rear Taillight Smooth Glowing Crimson Light-Band Ribbon Trail Template
	UParticleSystem* RibbonSys = NewObject<UParticleSystem>();
	UParticleEmitter* Emitter = NewObject<UParticleEmitter>();
	UParticleLODLevel* LOD = NewObject<UParticleLODLevel>();

	auto* Req = NewObject<UParticleModuleRequired>();
	Req->Texture = UAssetManager::GetAssetByPath<UTexture2D>("VehicleTailRibbonTexture");
	Req->bAdditive = false;                        // AlphaBlend + HDR crimson: stays vivid crimson even on bright floors
	Req->bUseLocalSpace = false;                   // World space so the light band streams smoothly along the driving path
	Req->EmitterDuration = 1.0f;
	Req->EmitterLoops = 0;
	LOD->RequiredModule = Req;

	auto* RibbonType = NewObject<UParticleModuleTypeDataRibbon>();
	RibbonType->bConnectToSource = true;
	RibbonType->TilingDistance = 0.0f;
	LOD->TypeDataModule = RibbonType;

	auto* SpawnMod = NewObject<UParticleModuleSpawn>();
	SpawnMod->Rate = 120.0f;
	LOD->Modules.Add(SpawnMod);

	auto* LifeMod = NewObject<UParticleModuleLifetime>();
	LifeMod->Lifetime = FRawDistributionFloat::MakeConstant(0.68f);
	LOD->Modules.Add(LifeMod);

	auto* SizeMod = NewObject<UParticleModuleSize>();
	SizeMod->StartSize = FRawDistributionVector::MakeConstant(FVector(RibbonWidth, RibbonWidth, RibbonWidth));
	LOD->Modules.Add(SizeMod);

	auto* SizeByLifeMod = NewObject<UParticleModuleSizeByLife>();
	SizeByLifeMod->LifeMultiplier = FRawDistributionVector::MakeConstantCurve(
		FVector(1.0f, 1.0f, 1.0f), FVector(0.72f, 0.72f, 0.72f));
	LOD->Modules.Add(SizeByLifeMod);

	auto* ColorMod = NewObject<UParticleModuleColorOverLife>();
	ColorMod->ColorOverLife = FRawDistributionVector::MakeConstantCurve(
		FVector(1.0f, 1.0f, 1.0f), FVector(0.88f, 0.08f, 0.08f));
	ColorMod->AlphaOverLife = FRawDistributionFloat::MakeConstantCurve(0.96f, 0.0f);
	LOD->Modules.Add(ColorMod);

	Emitter->LODLevels.Add(LOD);
	RibbonSys->Emitters.Add(Emitter);
	RibbonSys->PostEditStructure();
	State.TailRibbonTemplate = RibbonSys;

	const char* RibbonNames[2] = { "VehicleTailRibbonL", "VehicleTailRibbonR" };
	for (int32 i = 0; i < 2; ++i)
	{
		if (auto* PSC = Cast<UParticleSystemComponent>(AddComponent(UParticleSystemComponent::StaticClass(), FName(RibbonNames[i]))))
		{
			PSC->SetRelativeLocation(RibbonPos[i]);
			PSC->SetAutoActivate(false);
			PSC->SetTemplate(RibbonSys);
			PSC->Deactivate();
			State.TailRibbons[i] = PSC;
			State.TailRibbonBaseLoc[i] = RibbonPos[i];
		}
	}

	// 4) Drift Tire Smoke Particle System (world-space billowing AlphaBlend soft clouds from rear tires)
	if (GetWorld() && !GetWorld()->GetScene().TireMarkTexture)
	{
		GetWorld()->GetScene().TireMarkTexture =
			UAssetManager::GetAssetByPath<UTexture2D>("Content/Effects/Textures/T_TireSkidMark.png");
	}
	{
		UParticleSystem* SmokeSys = NewObject<UParticleSystem>();
		UParticleEmitter* SmokeEmitter = NewObject<UParticleEmitter>();
		UParticleLODLevel* SmokeLOD = NewObject<UParticleLODLevel>();

		auto* SmokeReq = NewObject<UParticleModuleRequired>();
		SmokeReq->Texture = UAssetManager::GetAssetByPath<UTexture2D>("Content/Effects/Textures/T_DriftSmoke.png");
		SmokeReq->bAdditive = false; // AlphaBlend soft cloud puffs (visible on both dark asphalt and bright floors)
		SmokeReq->bUseLocalSpace = false; // World space so smoke billows and trails behind the drifting car
		SmokeReq->SortMode = PSORTMODE_DistanceToView;
		SmokeReq->EmitterDuration = 1.0f;
		SmokeReq->EmitterLoops = 0;
		SmokeLOD->RequiredModule = SmokeReq;

		auto* SmokeSpawn = NewObject<UParticleModuleSpawn>();
		SmokeSpawn->Rate = 55.0f;
		SmokeLOD->Modules.Add(SmokeSpawn); // Must be in Modules so PostEditStructure() binds SpawnModule!

		auto* SmokeLife = NewObject<UParticleModuleLifetime>();
		SmokeLife->Lifetime = FRawDistributionFloat::MakeUniform(0.95f, 1.70f);
		SmokeLOD->Modules.Add(SmokeLife);

		auto* SmokeLoc = NewObject<UParticleModuleLocation>();
		SmokeLoc->StartLocation = FRawDistributionVector::MakeUniform(
			FVector(-0.14f, -0.10f, 0.04f), FVector(0.14f, 0.10f, 0.14f));
		SmokeLOD->Modules.Add(SmokeLoc);

		auto* SmokeVel = NewObject<UParticleModuleVelocity>();
		SmokeVel->StartVelocity = FRawDistributionVector::MakeUniform(
			FVector(-1.20f, -1.20f, 0.42f), FVector(1.20f, 1.20f, 1.25f));
		SmokeLOD->Modules.Add(SmokeVel);

		auto* SmokeAccel = NewObject<UParticleModuleAccelerationConstant>();
		SmokeAccel->Acceleration = FVector(0.0f, 0.0f, 0.60f); // Warm tire smoke gently rises
		SmokeLOD->Modules.Add(SmokeAccel);

		auto* SmokeDrag = NewObject<UParticleModuleAccelerationDrag>();
		SmokeDrag->DragCoefficient = FRawDistributionFloat::MakeConstant(1.40f); // Air drag makes clouds linger & billow
		SmokeLOD->Modules.Add(SmokeDrag);

		auto* SmokeSize = NewObject<UParticleModuleSize>();
		SmokeSize->StartSize = FRawDistributionVector::MakeUniform(
			FVector(0.50f, 0.50f, 0.50f), FVector(0.78f, 0.78f, 0.78f));
		SmokeLOD->Modules.Add(SmokeSize);

		auto* SmokeSizeLife = NewObject<UParticleModuleSizeByLife>();
		SmokeSizeLife->LifeMultiplier = FRawDistributionVector::MakeConstantCurve(
			FVector(1.0f, 1.0f, 1.0f), FVector(4.0f, 4.0f, 4.0f));
		SmokeLOD->Modules.Add(SmokeSizeLife);

		auto* SmokeRot = NewObject<UParticleModuleRotation>();
		SmokeRot->StartRotation = FRawDistributionFloat::MakeUniform(0.0f, 1.0f);
		SmokeLOD->Modules.Add(SmokeRot);

		auto* SmokeRotRate = NewObject<UParticleModuleRotationRate>();
		SmokeRotRate->StartRotationRate = FRawDistributionFloat::MakeUniform(-0.18f, 0.18f);
		SmokeLOD->Modules.Add(SmokeRotRate);

		auto* SmokeColor = NewObject<UParticleModuleColorOverLife>();
		// Medium warm-grey tire smoke so it reads clearly on BOTH bright white floors and dark asphalt!
		SmokeColor->ColorOverLife = FRawDistributionVector::MakeConstantCurve(
			FVector(0.58f, 0.58f, 0.60f), FVector(0.74f, 0.74f, 0.76f));
		SmokeColor->AlphaOverLife = FRawDistributionFloat::MakeConstantCurve(0.72f, 0.0f);
		SmokeLOD->Modules.Add(SmokeColor);

		SmokeEmitter->LODLevels.Add(SmokeLOD);
		SmokeSys->Emitters.Add(SmokeEmitter);
		SmokeSys->PostEditStructure();
		State.DriftSmokeTemplate = SmokeSys;

		const std::array<FVector, 2> SmokePos = State.bToyotaAE86
			? std::array<FVector, 2>{ FVector(-1.14f, -0.69f, -0.58f), FVector(-1.14f, 0.69f, -0.58f) }
			: (State.bLancerEvo9
				? std::array<FVector, 2>{ FVector(-1.30f, -0.77f, -0.52f), FVector(-1.30f, 0.77f, -0.52f) }
			: (State.bHondaNSX
				? std::array<FVector, 2>{ FVector(-1.34f, -0.85f, -0.56f), FVector(-1.34f, 0.85f, -0.56f) }
				: (State.bAvanteN
					? std::array<FVector, 2>{ FVector(-136.0f, -82.0f, -20.0f), FVector(-136.0f, 82.0f, -20.0f) }
					: std::array<FVector, 2>{ FVector(-1.25f, -0.75f, -0.45f), FVector(-1.25f, 0.75f, -0.45f) })));

		const char* SmokeNames[2] = { "VehicleDriftSmokeRL", "VehicleDriftSmokeRR" };
		for (int32 i = 0; i < 2; ++i)
		{
			if (auto* PSC = Cast<UParticleSystemComponent>(AddComponent(UParticleSystemComponent::StaticClass(), FName(SmokeNames[i]))))
			{
				PSC->SetRelativeLocation(SmokePos[i]);
				PSC->SetAutoActivate(false);
				PSC->SetTemplate(SmokeSys);
				PSC->Deactivate();
				State.DriftSmoke[i] = PSC;
				State.bDriftSmokeActive[i] = false;
			}
		}
	}

	// 5) #5 Exhaust Backfire (blue-core/orange-tip flame burst + momentary orange flash light at left-rear muffler)
	{
		UParticleSystem* BfSys = NewObject<UParticleSystem>();
		UParticleEmitter* BfEmitter = NewObject<UParticleEmitter>();
		UParticleLODLevel* BfLOD = NewObject<UParticleLODLevel>();

		auto* BfReq = NewObject<UParticleModuleRequired>();
		BfReq->Texture = UAssetManager::GetAssetByPath<UTexture2D>("Content/Effects/Textures/T_BackfireFlame.png");
		BfReq->bAdditive = true;
		BfReq->bUseLocalSpace = true; // Streams straight out of the moving tailpipe
		BfReq->EmitterDuration = 1.0f;
		BfReq->EmitterLoops = 0;
		BfLOD->RequiredModule = BfReq;

		auto* BfSpawn = NewObject<UParticleModuleSpawn>();
		BfSpawn->Rate = 110.0f;
		BfLOD->Modules.Add(BfSpawn);

		auto* BfLife = NewObject<UParticleModuleLifetime>();
		BfLife->Lifetime = FRawDistributionFloat::MakeUniform(0.08f, 0.15f);
		BfLOD->Modules.Add(BfLife);

		auto* BfVel = NewObject<UParticleModuleVelocity>();
		BfVel->StartVelocity = FRawDistributionVector::MakeUniform(
			FVector(-7.5f, -0.35f, -0.15f), FVector(-4.2f, 0.35f, 0.45f));
		BfLOD->Modules.Add(BfVel);

		auto* BfSize = NewObject<UParticleModuleSize>();
		BfSize->StartSize = FRawDistributionVector::MakeUniform(
			FVector(0.18f, 0.18f, 0.18f), FVector(0.32f, 0.32f, 0.32f));
		BfLOD->Modules.Add(BfSize);

		auto* BfSizeLife = NewObject<UParticleModuleSizeByLife>();
		BfSizeLife->LifeMultiplier = FRawDistributionVector::MakeConstantCurve(
			FVector(1.0f, 1.0f, 1.0f), FVector(1.9f, 1.9f, 1.9f));
		BfLOD->Modules.Add(BfSizeLife);

		auto* BfColor = NewObject<UParticleModuleColorOverLife>();
		BfColor->ColorOverLife = FRawDistributionVector::MakeConstantCurve(
			FVector(1.8f, 1.5f, 1.2f), FVector(1.4f, 0.35f, 0.05f));
		BfColor->AlphaOverLife = FRawDistributionFloat::MakeConstantCurve(1.0f, 0.0f);
		BfLOD->Modules.Add(BfColor);

		BfEmitter->LODLevels.Add(BfLOD);
		BfSys->Emitters.Add(BfEmitter);
		BfSys->PostEditStructure();
		State.BackfireTemplate = BfSys;

		const FVector MufflerPos = State.bToyotaAE86 ? FVector(-2.10f, -0.48f, -0.32f)
			: (State.bHondaNSX ? FVector(-2.22f, 0.0f, -0.28f) : FVector(-2.10f, -0.48f, -0.30f));

		if (auto* PSC = Cast<UParticleSystemComponent>(AddComponent(UParticleSystemComponent::StaticClass(), FName("VehicleExhaustBackfire"))))
		{
			PSC->SetRelativeLocation(MufflerPos);
			PSC->SetAutoActivate(false);
			PSC->SetTemplate(BfSys);
			PSC->Deactivate();
			State.ExhaustBackfire = PSC;
		}
		if (auto* Pt = Cast<UPointLightComponent>(AddComponent(UPointLightComponent::StaticClass(), FName("VehicleExhaustFlash"))))
		{
			Pt->SetRelativeLocation(MufflerPos + FVector(-0.18f, 0.0f, 0.05f));
			Pt->SetLightColor(FColor(255, 130, 35, 255));
			Pt->SetIntensity(0.0f);
			Pt->SetAttenuationRadius(2.8f);
			Pt->SetCastShadows(false);
			State.ExhaustFlashLight = Pt;
		}
	}

	// 6) #6 Collision Metallic Sparks (gravity-driven golden spark shower on hard impacts!)
	{
		UParticleSystem* SpSys = NewObject<UParticleSystem>();
		UParticleEmitter* SpEmitter = NewObject<UParticleEmitter>();
		UParticleLODLevel* SpLOD = NewObject<UParticleLODLevel>();

		auto* SpReq = NewObject<UParticleModuleRequired>();
		SpReq->Texture = UAssetManager::GetAssetByPath<UTexture2D>("Content/Effects/Textures/T_Spark.png");
		SpReq->bAdditive = true;
		SpReq->bUseLocalSpace = false;
		SpReq->EmitterDuration = 1.0f;
		SpReq->EmitterLoops = 0;
		SpLOD->RequiredModule = SpReq;

		auto* SpSpawn = NewObject<UParticleModuleSpawn>();
		SpSpawn->Rate = 180.0f;
		SpLOD->Modules.Add(SpSpawn);

		auto* SpLife = NewObject<UParticleModuleLifetime>();
		SpLife->Lifetime = FRawDistributionFloat::MakeUniform(0.25f, 0.55f);
		SpLOD->Modules.Add(SpLife);

		auto* SpVel = NewObject<UParticleModuleVelocity>();
		SpVel->StartVelocity = FRawDistributionVector::MakeUniform(
			FVector(-4.5f, -4.5f, 1.0f), FVector(4.5f, 4.5f, 5.5f));
		SpLOD->Modules.Add(SpVel);

		auto* SpGrav = NewObject<UParticleModuleAccelerationConstant>();
		SpGrav->Acceleration = FVector(0.0f, 0.0f, -9.8f);
		SpLOD->Modules.Add(SpGrav);

		auto* SpSize = NewObject<UParticleModuleSize>();
		SpSize->StartSize = FRawDistributionVector::MakeUniform(
			FVector(0.06f, 0.06f, 0.06f), FVector(0.14f, 0.14f, 0.14f));
		SpLOD->Modules.Add(SpSize);

		auto* SpColor = NewObject<UParticleModuleColorOverLife>();
		SpColor->ColorOverLife = FRawDistributionVector::MakeConstantCurve(
			FVector(2.2f, 1.7f, 0.7f), FVector(1.4f, 0.35f, 0.02f));
		SpColor->AlphaOverLife = FRawDistributionFloat::MakeConstantCurve(1.0f, 0.0f);
		SpLOD->Modules.Add(SpColor);

		SpEmitter->LODLevels.Add(SpLOD);
		SpSys->Emitters.Add(SpEmitter);
		SpSys->PostEditStructure();
		State.SparkTemplate = SpSys;

		if (auto* PSC = Cast<UParticleSystemComponent>(AddComponent(UParticleSystemComponent::StaticClass(), FName("VehicleCollisionSparks"))))
		{
			PSC->SetRelativeLocation(FVector(0.0f, 0.0f, 0.0f));
			PSC->SetAutoActivate(false);
			PSC->SetTemplate(SpSys);
			PSC->Deactivate();
			State.CollisionSparks = PSC;
		}
	}

	// 7) Vehicle Audio (Engine RPM pitch, Drift Tire Skid, Exhaust Backfire Pop, Chassis Impact)
	if (!bRacingOpponent)
	{
		auto CreateVehAudio = [&](const char* CompName, const char* SoundPath, bool bLoop, float InitVol, bool bStartNow) -> UAudioComponent*
		{
			USoundWave* Wave = UAssetManager::Get().LoadSound(SoundPath);
			if (!Wave) return nullptr;
			auto* AC = Cast<UAudioComponent>(AddComponent(UAudioComponent::StaticClass(), FName(CompName)));
			if (!AC) return nullptr;
			AC->SetAutoActivate(false);
			AC->bAllowSpatialization = false;
			AC->bLooping = bLoop;
			AC->VolumeMultiplier = InitVol;
			AC->PitchMultiplier = 1.0f;
			AC->SetSound(Wave);
			if (bStartNow) AC->Play();
			return AC;
		};
		State.EngineAudio   = CreateVehAudio("VehicleEngineAudio",   "Content/Sounds/AE86_EngineLoop.wav",   true,  0.22f * EngineVolumeScale, true);
		State.SkidAudio     = CreateVehAudio("VehicleSkidAudio",     "Content/Sounds/AE86_TireSkidLoop.wav", true,  0.00f, true);
		State.BackfireAudio = CreateVehAudio("VehicleBackfireAudio", "Content/Sounds/AE86_BackfirePop.wav",  false, 0.65f, false);
		State.ImpactAudio   = CreateVehAudio("VehicleImpactAudio",   "Content/Sounds/Hit.wav",               false, 0.55f, false);
	}

	RegisterAllActorTickFunctions(true);
	State.bLightsOn = true;
	State.bRibbonsEmitting = false;
	ApplyVehicleLightState();
}

void AVehiclePawn::ApplyVehicleLightState()
{
	if (!VehiclePhysics) return;
	FVehiclePhysics& State = *VehiclePhysics;
	const bool bOn = State.bLightsOn;

	for (USpotLightComponent* Spot : State.Headlights)
	{
		if (Spot) Spot->SetIntensity(bOn ? HeadlightIntensity : 0.0f);
	}
	for (USpotLightComponent* Tail : State.Taillights)
	{
		if (Tail) Tail->SetIntensity(bOn ? 1.8f : 0.0f);
	}
	if (!bOn)
	{
		State.bRibbonsEmitting = false;
		for (UParticleSystemComponent* Ribbon : State.TailRibbons)
		{
			if (Ribbon)
			{
				Ribbon->Deactivate();
				Ribbon->ResetParticles();
			}
		}
	}

	// Also toggle 3D mesh LED emissive intensity on front_headlight_jewel_led & rear_taillight_led slots!
	if (UStaticMeshComponent* Chassis = Cast<UStaticMeshComponent>(GetRootComponent()))
	{
		if (UStaticMesh* Mesh = Chassis->GetStaticMesh())
		{
			const TArray<FStaticMaterialSlot>& Slots = Mesh->GetMeshData().MaterialSlots;
			for (int32 i = 0; i < Slots.Num(); ++i)
			{
				if (Slots[i].Name == "front_headlight_jewel_led")
				{
					if (UMaterialInstanceDynamic* Mat = Chassis->CreateDynamicMaterialInstance(i))
						Mat->SetScalarParameterValue("EmissiveIntensity", bOn ? 3.2f : 0.0f);
				}
				else if (Slots[i].Name == "rear_taillight_led" || Slots[i].Name == "taillights" || Slots[i].Name == "taillight")
				{
					if (UMaterialInstanceDynamic* Mat = Chassis->CreateDynamicMaterialInstance(i))
						Mat->SetScalarParameterValue("EmissiveIntensity", bOn ? 2.4f : 0.0f);
				}
			}
		}
	}
	// Toggle emissive on hinged Pop-Up Headlight lamp & lens materials (AE86)
	for (UStaticMeshComponent* Pop : State.PopUpHeadlights)
	{
		if (!Pop || !Pop->GetStaticMesh()) continue;
		const TArray<FStaticMaterialSlot>& Slots = Pop->GetStaticMesh()->GetMeshData().MaterialSlots;
		for (int32 i = 0; i < Slots.Num(); ++i)
		{
			if (Slots[i].Name == "phares" || Slots[i].Name == "vitre phares" || Slots[i].Name == "bulb" || Slots[i].Name == "glass")
			{
				if (UMaterialInstanceDynamic* Mat = Pop->CreateDynamicMaterialInstance(i))
					Mat->SetScalarParameterValue("EmissiveIntensity", bOn ? 3.2f : 0.0f);
			}
		}
	}
}
