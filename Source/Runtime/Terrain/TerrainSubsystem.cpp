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
		Terrain->Release();
	Terrain = nullptr;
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
	if (!Terrain || !World || !IsDebugShowFlagEnabled(World, EDebugShowFlags::TerrainBounds))
	{
		return;
	}

	const UTerrainComponent* Component = Terrain->GetTerrainComponent();
	if (!Component)
	{
		return;
	}

	const FVector4 VisibleColor(0.0f, 1.0f, 0.0f, 1.0f);
	for (int32 ChunkIndex = 0; ChunkIndex < Terrain->GetChunks().Num(); ++ChunkIndex)
	{
		if (Component->IsChunkVisible(ChunkIndex))
			DrawDebugBox(World, Terrain->GetChunkWorldBounds(ChunkIndex), VisibleColor);
	}
}

void FTerrainSubsystem::GetStats(FWorldSubsystemStats& Out) const
{
}

ATerrain* FTerrainSubsystem::GetTerrain() const
{
	return Terrain;
}

REGISTER_WORLD_SUBSYSTEM(FTerrainSubsystem);

