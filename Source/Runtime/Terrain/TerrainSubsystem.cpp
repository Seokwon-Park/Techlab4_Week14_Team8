#include "EnginePCH.h"
#include "Terrain/TerrainSubsystem.h"
#include "Terrain/Terrain.h"

#include "Debug/DrawDebugHelpers.h"
#include "Engine/World.h"

void FTerrainSubsystem::OnLevelLoad(const FLevelLoadContext& Context)
{
	Terrain = Context.Terrain;
	if (!Terrain)
	{
		return;
	}

	const auto* SourceSubsystem = Context.PIESourceWorld ? Context.PIESourceWorld->GetSubsystem<FTerrainSubsystem>() : nullptr;
	const ATerrain* Source = SourceSubsystem ? SourceSubsystem->GetTerrain() : nullptr;
	const bool bEditedHeight = Source && Source->AreHeightsModified();
	const bool bCopiedHeight = bEditedHeight && Terrain->CopyHeightmapForPlay(*Source);
	if (bEditedHeight && !bCopiedHeight)
	{
		HTR_LOG(Warning, "[Terrain] could not copy edited heightmap to PIE");
	}

	if (!bCopiedHeight && !Terrain->LoadHeightmap())
	{
		return;
	}

	Terrain->BuildRenderResources();
	if (Source && Source->IsSplatModified() && !Terrain->CopySplatForPlay(*Source))
	{
		HTR_LOG(Warning, "[Terrain] could not copy edited SplatMap to PIE");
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
	if (!World || !Terrain)
	{
		return;
	}

	// 지난 프레임에 그린 청크를 박스로 표시 (선은 이번 프레임 렌더에서 그려진다)
	if (IsDebugShowFlagEnabled(World, EDebugShowFlags::TerrainBounds))
	{
		const FVector4 VisibleColor(0.0f, 1.0f, 0.0f, 1.0f);
		for (int32 ChunkIndex = 0; ChunkIndex < Terrain->GetChunks().Num(); ++ChunkIndex)
		{
			if (Terrain->IsChunkVisible(ChunkIndex))
				DrawDebugBox(World, Terrain->GetChunkWorldBounds(ChunkIndex), VisibleColor);
		}
	}

	// 이번 프레임 렌더에서 BVH를 통과한 청크 컴포넌트가 Submit하면 다시 채워지고, 걸러진 청크는 0으로 남는다
	Terrain->ResetChunkVisibility();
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

