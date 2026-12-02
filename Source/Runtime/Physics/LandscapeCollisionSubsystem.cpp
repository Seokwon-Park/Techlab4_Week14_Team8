#include "EnginePCH.h"
#include "Physics/LandscapeCollisionSubsystem.h"

#include "Engine/World.h"
#include "Landscape/Landscape.h"
#include "Landscape/LandscapeSubsystem.h"
#include "Landscape/LandscapeTypes.h"

#include "Components/LandscapeCollisionComponent.h"
#include "Components/CapsuleComponent.h"
#include "Components/CharacterMovementComponent.h"
#include "Engine/Level.h"
#include "GameFramework/Character.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/PlayerStart.h"
#include "Physics/PhysXConversion.h"
#include "Physics/PhysXSDK.h"

#include <algorithm>
#include <cmath>

namespace
{
	// H 뒤 숫자 = 셀 왼쪽 아래 샘플에서의 (X, Y) 오프셋
	struct FLandscapeCellSample
	{
		int32 CellX = 0;
		int32 CellY = 0;
		float Fx = 0.0f;
		float Fy = 0.0f;
		float H00 = 0.0f;
		float H10 = 0.0f;
		float H01 = 0.0f;
		float H11 = 0.0f;
	};

	struct FLandscapeCellWeights
	{
		float W00 = 0.0f;
		float W10 = 0.0f;
		float W01 = 0.0f;
		float W11 = 0.0f;
	};

	bool FindCell(const FLandscapeCoordinates& Coords, const TArray<uint16>& Heights,
		const FVector& WorldLocation, FLandscapeCellSample& OutCell)
	{
		if (Coords.SizeX < 2 || Coords.SizeY < 2)
			return false;
		if (static_cast<int32>(Heights.Num()) != Coords.SizeX * Coords.SizeY)
			return false;

		const FVector2 Grid = Coords.WorldToGrid(WorldLocation);

		// NaN도 비교가 모두 false라 여기서 걸러진다
		if (!Coords.IsInside(Grid))
			return false;

		// 끝 경계(Grid == Size-1)에서 +1 샘플이 배열 밖으로 나가지 않게 Size-2로 자른다
		const int32 CellX = std::clamp(static_cast<int32>(std::floor(Grid.X)), 0, Coords.SizeX - 2);
		const int32 CellY = std::clamp(static_cast<int32>(std::floor(Grid.Y)), 0, Coords.SizeY - 2);

		OutCell.CellX = CellX;
		OutCell.CellY = CellY;
		// Frac이 아니라 (Grid - Cell). 끝 경계에서 1이 나와야 마지막 샘플 높이가 정확하다
		OutCell.Fx = Grid.X - static_cast<float>(CellX);
		OutCell.Fy = Grid.Y - static_cast<float>(CellY);

		OutCell.H00 = Coords.DecodeHeight(Heights[Coords.SampleIndex(CellX, CellY)]);
		OutCell.H10 = Coords.DecodeHeight(Heights[Coords.SampleIndex(CellX + 1, CellY)]);
		OutCell.H01 = Coords.DecodeHeight(Heights[Coords.SampleIndex(CellX, CellY + 1)]);
		OutCell.H11 = Coords.DecodeHeight(Heights[Coords.SampleIndex(CellX + 1, CellY + 1)]);
		return true;
	}

	FLandscapeCellWeights ComputeWeights(const FLandscapeCellSample& Cell, ELandscapeHeightInterp Mode)
	{
		const float Fx = Cell.Fx;
		const float Fy = Cell.Fy;
		FLandscapeCellWeights W;

		if (Mode == ELandscapeHeightInterp::Bilinear)
		{
			W.W00 = (1.0f - Fx) * (1.0f - Fy);
			W.W10 = Fx * (1.0f - Fy);
			W.W01 = (1.0f - Fx) * Fy;
			W.W11 = Fx * Fy;
			return W;
		}

		// 대각선 (0,0)→(1,1)로 나눈 두 삼각형 중 점이 있는 쪽의 barycentric
		if (Fx >= Fy)
		{
			// 아래쪽 삼각형 (H00, H10, H11): h = H00 + Fx(H10-H00) + Fy(H11-H10)
			W.W00 = 1.0f - Fx;
			W.W10 = Fx - Fy;
			W.W11 = Fy;
		}
		else
		{
			// 위쪽 삼각형 (H00, H11, H01): h = H00 + Fy(H01-H00) + Fx(H11-H01)
			W.W00 = 1.0f - Fy;
			W.W01 = Fy - Fx;
			W.W11 = Fx;
		}
		return W;
	}

	const APlayerStart* FindPlayerStart(const UWorld& World)
	{
		const ULevel* Level = World.GetPersistentLevel();
		if (!Level)
			return nullptr;
		for (AActor* Actor : Level->GetActors())
			if (const APlayerStart* Start = Cast<APlayerStart>(Actor))
				return Start;
		return nullptr;
	}

	// 레벨을 왕복해도 이 숫자가 레벨별로 처음과 같아야 한다 (PxPhysics 전역 객체라 모든 월드 합계)
	void LogPhysXObjectCounts(const char* When)
	{
		if (physx::PxPhysics* Physics = PhysXSDK::GetPhysics())
			HTR_LOG(Info, "[TerrainCollision] {}: heightfields={}, shapes={}",
				When, Physics->getNbHeightFields(), Physics->getNbShapes());
	}
}

void FLandscapeCollisionSubsystem::OnLevelLoad(const FLevelLoadContext& Context)
{
	if (Context.Terrain)
	{
		if (ULandscapeCollisionComponent* Collision = Context.Terrain->GetCollisionComponent())
			Collision->RecreatePhysicsState();
	}
	LogPhysXObjectCounts("after load");
}

void FLandscapeCollisionSubsystem::OnLevelUnload()
{
	UWorld* World = GetWorld();
	FLandscapeSubsystem* TerrainSubsystem = World ? World->GetSubsystem<FLandscapeSubsystem>() : nullptr;
	ALandscape* Terrain = TerrainSubsystem ? TerrainSubsystem->GetTerrain() : nullptr;
	if (Terrain && Terrain->GetCollisionComponent())
		Terrain->GetCollisionComponent()->DestroyPhysicsState();
	LogPhysXObjectCounts("after unload");
}

void FLandscapeCollisionSubsystem::GetStats(FWorldSubsystemStats& Out) const
{
	const ALandscape* Terrain = FindTerrain();
	const ULandscapeCollisionComponent* Collision = Terrain ? Terrain->GetCollisionComponent() : nullptr;
	if (Collision && Collision->HasValidPhysicsBody())
		Out.PhysXActors += 1;
}

void FLandscapeCollisionSubsystem::OnWorldBeginPlay(UWorld& World)
{
	APawn* Pawn = World.GetPlayerPawn();
	const APlayerStart* Start = FindPlayerStart(World);
	if (!Pawn || !Start || !Pawn->GetRootComponent())
		return;

	FVector Location = Start->GetActorLocation();
	const FRotator Rotation(0.0f, Start->GetActorRotation().Yaw, 0.0f);

	// PlayerStart가 지형에 묻혀 있으면 캡슐 바닥이 지형 위에 오도록 올린다
	const ACharacter* Character = Cast<ACharacter>(Pawn);
	const float HalfHeight = (Character && Character->CapsuleComponent)
		? Character->CapsuleComponent->GetScaledCapsuleHalfHeight() : 0.0f;
	float GroundZ = 0.0f;
	if (GetHeightAt(Location, GroundZ))
		Location.Z = std::max(Location.Z, GroundZ + HalfHeight + 0.05f);

	Pawn->GetRootComponent()->SetWorldLocationAndRotation(Location, Rotation, false);
	if (APlayerController* Controller = Pawn->GetController())
		Controller->ControlRotation = Rotation;
	if (Character && Character->CharacterMovementComponent)
		Character->CharacterMovementComponent->OnTeleported();

	HTR_LOG(Info, "[TerrainCollision] {} teleported to {}", Pawn->GetName(), Start->GetName());
}

const ALandscape* FLandscapeCollisionSubsystem::FindTerrain() const
{
	UWorld* World = GetWorld();
	if (!World)
		return nullptr;

	FLandscapeSubsystem* TerrainSubsystem = World->GetSubsystem<FLandscapeSubsystem>();
	if (!TerrainSubsystem)
		return nullptr;

	// 로드 실패로 높이 배열이 비어 있어도 지형이 없는 것으로 본다
	const ALandscape* Terrain = TerrainSubsystem->GetTerrain();
	if (!Terrain || !Terrain->HasHeightData())
		return nullptr;

	return Terrain;
}

bool FLandscapeCollisionSubsystem::GetHeightAt(const FVector& WorldLocation, float& OutZ,
	ELandscapeHeightInterp Mode) const
{
	const ALandscape* Terrain = FindTerrain();
	if (!Terrain)
		return false;

	const FLandscapeCoordinates Coords = Terrain->GetCoordinates();

	FLandscapeCellSample Cell;
	if (!FindCell(Coords, Terrain->GetHeights(), WorldLocation, Cell))
		return false;

	const FLandscapeCellWeights W = ComputeWeights(Cell, Mode);
	OutZ = Cell.H00 * W.W00 + Cell.H10 * W.W10 + Cell.H01 * W.W01 + Cell.H11 * W.W11;
	return true;
}

bool FLandscapeCollisionSubsystem::GetNormalAt(const FVector& WorldLocation, FVector& OutNormal,
	ELandscapeHeightInterp Mode) const
{
	const ALandscape* Terrain = FindTerrain();
	if (!Terrain)
		return false;

	const FLandscapeCoordinates Coords = Terrain->GetCoordinates();
	const TArray<uint16>& Heights = Terrain->GetHeights();

	FLandscapeCellSample Cell;
	if (!FindCell(Coords, Heights, WorldLocation, Cell))
		return false;

	const int32 X = Cell.CellX;
	const int32 Y = Cell.CellY;
	const FVector N00 = Coords.ComputeNormal(Heights, X, Y);
	const FVector N10 = Coords.ComputeNormal(Heights, X + 1, Y);
	const FVector N01 = Coords.ComputeNormal(Heights, X, Y + 1);
	const FVector N11 = Coords.ComputeNormal(Heights, X + 1, Y + 1);

	// 높이와 같은 가중치로 섞는다. Triangle이면 GPU의 정점 노멀 보간과 같고,
	// 섞으면 길이가 1보다 짧아지므로 다시 정규화한다
	const FLandscapeCellWeights W = ComputeWeights(Cell, Mode);
	const FVector Blended = N00 * W.W00 + N10 * W.W10 + N01 * W.W01 + N11 * W.W11;
	OutNormal = Blended.GetSafeNormal();
	return true;
}

REGISTER_WORLD_SUBSYSTEM(FLandscapeCollisionSubsystem);
