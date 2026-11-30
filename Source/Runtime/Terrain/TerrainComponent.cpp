#include "EnginePCH.h"

#include "Asset/AssetManager.h"
#include "Math/Frustum.h"
#include "Render/RenderPacket.h"

#include "Terrain/TerrainComponent.h"
#include "Terrain/Terrain.h"

ATerrain* UTerrainComponent::GetTerrain() const
{
	ATerrain* Terrain = Cast<ATerrain>(GetOwner());
	if (!Terrain || Terrain->GetTerrainComponent() != this)
		return nullptr;
	return Terrain;

}

FBox UTerrainComponent::CalcLocalBounds() const
{
	if (const ATerrain* Terrain = GetTerrain())
	{
		return Terrain->GetLocalBounds();
	}
	return Super::CalcLocalBounds();
}

void UTerrainComponent::SubmitToRenderQueue(FRenderQueue& RenderQueue, const FViewContext& ViewContext)
{
	VisibleChunkCount = 0;

	const ATerrain* Terrain = GetTerrain();
	if (!Terrain || !Terrain->HasHeightData())
	{
		ChunkVisible.Empty();
		return;
	}

	UMaterial* Material = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial");
	if (!Material)
	{
		return;
	}

	const TArray<FTerrainChunk>& Chunks = Terrain->GetChunks();
	ChunkVisible.SetNum(Chunks.Num());

	const FFrustumPlanes Frustum = ExtractFrustumPlanes(ViewContext.ViewProjection);

	// 1) 지형 전체를 먼저 검사한다. 완전히 안쪽이면 청크 검사를 건너뛰고,
	//    지형이 이미 안쪽에 있는 평면은 마스크에서 지워져 청크가 다시 검사하지 않는다.
	uint32 TerrainMask = FrustumAllPlanesMask;
	const EFrustumTest TerrainTest = ClassifyBoxInFrustum(Terrain->GetWorldBounds(), Frustum, TerrainMask);

	for (int32 ChunkIndex = 0; ChunkIndex < Chunks.Num(); ++ChunkIndex)
	{
		// 2) 청크 검사
		bool bVisible = (TerrainTest == EFrustumTest::Inside);
		if (TerrainTest == EFrustumTest::Intersect)
		{
			uint32 ChunkMask = TerrainMask;   // 청크마다 지형 마스크에서 다시 시작한다
			bVisible = ClassifyBoxInFrustum(Terrain->GetChunkWorldBounds(ChunkIndex), Frustum, ChunkMask) != EFrustumTest::Outside;
		}
		ChunkVisible[ChunkIndex] = bVisible ? 1 : 0;
		if (!bVisible)
			continue;

		++VisibleChunkCount;   // 청크당 패킷 1개 = 지형 드로우 콜 수

		const FTerrainChunk& Chunk = Chunks[ChunkIndex];
		FRenderPacket& Packet = RenderQueue.AddDefaulted_GetRef();
		Packet.Proxy = GetSceneProxy();
		Packet.VertexFactory = &Chunk.VertexFactory;
		Packet.Material = Material;
		Packet.IndexCount = 0;
		// 정렬 키는 하위 2비트(0~3)만 본다. 순서에만 영향이 있고 그리는 결과는 같다.
		Packet.LODIndex = static_cast<uint8>(Terrain->GetChunkLOD(ChunkIndex));
	}
}

int32 UTerrainComponent::GetVisibleChunkCount() const
{
	return VisibleChunkCount;
}

bool UTerrainComponent::IsChunkVisible(int32 ChunkIndex) const
{
	return ChunkIndex >= 0 && ChunkIndex < ChunkVisible.Num() && ChunkVisible[ChunkIndex] != 0;
}

void UTerrainComponent::ResetChunkVisibility()
{
	VisibleChunkCount = 0;
	for (int32 ChunkIndex = 0; ChunkIndex < ChunkVisible.Num(); ++ChunkIndex)
	{
		ChunkVisible[ChunkIndex] = 0;
	}
}
