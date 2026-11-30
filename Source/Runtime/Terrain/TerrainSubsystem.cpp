#include "EnginePCH.h"
#include "Terrain/TerrainSubsystem.h"
#include "Terrain/TerrainComponent.h"
#include "Terrain/Terrain.h"

#include "Debug/DrawDebugHelpers.h"

void FTerrainSubsystem::OnLevelLoad(const FLevelLoadContext& Context)
{
	Terrain = Context.Terrain;
	if (Terrain)
	{
		if (Terrain->LoadHeightmap())
		{
			Terrain->BuildRenderResources();
		}
	}
}

void FTerrainSubsystem::OnLevelUnload()
{
	if (Terrain)
	{
		Terrain->Release();
		// 해제가 확실한지 확인: 0이 아니면 어딘가 버퍼가 남은 것
		HTR_LOG(Info, "[Terrain] Released {}: GPU bytes after release = {}", Terrain->GetName(), Terrain->GetGPUBytes());
	}
	Terrain = nullptr;   // 로그를 다 찍은 뒤에 비운다
}

void FTerrainSubsystem::OnTerrainDestroyed(const ATerrain* DestroyedTerrain)
{
	// Release()는 부르지 않는다. 지워지는 중인 객체이고, 버퍼는 ATerrain 멤버(TUniquePtr)가 알아서 놓는다.
	if (Terrain == DestroyedTerrain)
		Terrain = nullptr;
}

void FTerrainSubsystem::Tick(float DeltaTime)
{
	UWorld* World = GetWorld();
	UTerrainComponent* Component = Terrain ? Terrain->GetTerrainComponent() : nullptr;
	if (!World || !Component)
	{
		return;
	}

	// 지난 프레임에 그린 청크를 박스로 표시 (선은 이번 프레임 렌더에서 그려진다)
	if (IsDebugShowFlagEnabled(World, EDebugShowFlags::TerrainBounds))
	{
		const FVector4 VisibleColor(0.0f, 1.0f, 0.0f, 1.0f);
		for (int32 ChunkIndex = 0; ChunkIndex < Terrain->GetChunks().Num(); ++ChunkIndex)
		{
			if (Component->IsChunkVisible(ChunkIndex))
				DrawDebugBox(World, Terrain->GetChunkWorldBounds(ChunkIndex), VisibleColor);
		}
	}

	// 이번 프레임 렌더에서 Submit이 불리면 다시 채워지고, BVH에 통째로 컬링되면 0으로 남는다
	Component->ResetChunkVisibility();
}

void FTerrainSubsystem::GetStats(FWorldSubsystemStats& Out) const
{
	if (Terrain)
		Out.GPUBytes += Terrain->GetGPUBytes();
}

ATerrain* FTerrainSubsystem::GetTerrain() const
{
	return Terrain;
}

REGISTER_WORLD_SUBSYSTEM(FTerrainSubsystem);

