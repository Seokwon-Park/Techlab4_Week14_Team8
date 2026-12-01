#include "EnginePCH.h"

#include <algorithm>
#include <cmath>

#include "Asset/AssetManager.h"
#include "Math/Frustum.h"
#include "Render/RenderPacket.h"
#include "Engine/TerrainSceneProxy.h"

#include "Terrain/TerrainComponent.h"
#include "Terrain/Terrain.h"

FPrimitiveSceneProxy* UTerrainComponent::CreateSceneProxy()
{
	return new FTerrainSceneProxy(this);
}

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

bool UTerrainComponent::LineTraceComponentLocal(const FRay& LocalRay, float& OutT)
{
	const ATerrain* Terrain = GetTerrain();
	return Terrain && Terrain->LineTraceLocal(LocalRay, OutT);
}

void UTerrainComponent::SubmitToRenderQueue(FRenderQueue& RenderQueue, const FViewContext& ViewContext)
{
	if (ViewContext.bShadowPass)
	{
		if (const ATerrain* Terrain = GetTerrain(); Terrain && Terrain->HasHeightData())
		{
			SubmitShadowChunks(RenderQueue, *Terrain);
		}
		return;   // 그림자 패스는 ChunkVisible·ChunkLODs·stat을 건드리지 않는다
	}

	VisibleChunkCount = 0;

	const ATerrain* Terrain = GetTerrain();
	if (!Terrain || !Terrain->HasHeightData())
	{
		ChunkVisible.Empty();
		return;
	}

	// [B] Splat 머티리얼이 읽혀 있으면 그것으로, 아니면 기본 머티리얼(흰 지형)로 그린다
	const FTerrainMaterial& TerrainMaterial = Terrain->GetTerrainMaterial();
	UMaterial* Material = TerrainMaterial.IsLoaded() ? TerrainMaterial.GetRenderMaterial() : nullptr;
	if (!Material)
		Material = UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial");
	if (!Material)
	{
		return;
	}

	const TArray<FTerrainChunk>& Chunks = Terrain->GetChunks();
	ChunkVisible.SetNum(Chunks.Num());
	UpdateChunkLODs(*Terrain, ViewContext.CameraPosition);

	const FFrustumPlanes Frustum = ExtractFrustumPlanes(ViewContext.ViewProjection);

	// 쿼드트리 컬링: 루트(지형 전체)부터 내려가며 ChunkVisible을 채운다.
	// 부모가 이미 안쪽에 있는 평면은 마스크에서 지워져 자식이 다시 검사하지 않는다
	for (int32 ChunkIndex = 0; ChunkIndex < ChunkVisible.Num(); ++ChunkIndex)
		ChunkVisible[ChunkIndex] = 0;
	QuadNodesTested = 0;
	const int32 RootLevel = Terrain->GetQuadLevelCount() - 1;
	if (RootLevel >= 0)
		CullQuadNode(*Terrain, Frustum, RootLevel, 0, 0, FrustumAllPlanesMask);
	else
		for (int32 ChunkIndex = 0; ChunkIndex < ChunkVisible.Num(); ++ChunkIndex)
			ChunkVisible[ChunkIndex] = 1;   // 트리가 없으면(청크 수가 격자와 안 맞음) 컬링 없이 전부 그린다

	for (int32 ChunkIndex = 0; ChunkIndex < Chunks.Num(); ++ChunkIndex)
	{
		if (!ChunkVisible[ChunkIndex])
			continue;

		++VisibleChunkCount;   // 청크당 패킷 1개 = 지형 드로우 콜 수

		const FTerrainChunk& Chunk = Chunks[ChunkIndex];
		const int32 LOD = ChunkLODs[ChunkIndex];
		const FTerrainIndexRange Range = Terrain->GetIndexRange(LOD, ComputeEdgeMask(*Terrain, ChunkIndex));
		if (Range.Count == 0)
			continue;   // IndexCount 0은 "IB 전체"라는 뜻이라 그리면 안 된다

		FRenderPacket& Packet = RenderQueue.AddDefaulted_GetRef();
		Packet.Proxy = GetSceneProxy();
		Packet.VertexFactory = &Chunk.VertexFactory;
		Packet.Material = Material;
		Packet.StartIndex = Range.Start;
		Packet.IndexCount = Range.Count;
		// 정렬 키는 하위 2비트(0~3)만 본다. 순서에만 영향이 있고 그리는 결과는 같다.
		Packet.LODIndex = static_cast<uint8>(LOD);
		// [B] 청크 LOD와 지형 디버그 뷰를 머티리얼에 넘긴다. 정적 표의 칸이라 이 프레임이 끝나도 살아 있다
		Packet.MaterialParamData = FTerrainMaterial::GetChunkDrawKey(LOD,
			ViewContext.bShowTerrainLODColor, ViewContext.bShowTerrainWireframe);
	}
}

void UTerrainComponent::SubmitShadowChunks(FRenderQueue& RenderQueue, const ATerrain& Terrain) const
{
	const TArray<FTerrainChunk>& Chunks = Terrain.GetChunks();
	const bool bHasViewLODs = ChunkLODs.Num() == Chunks.Num();
	const int32 CoarsestLOD = std::max(0, Terrain.GetLODCount() - 1);

	for (int32 ChunkIndex = 0; ChunkIndex < Chunks.Num(); ++ChunkIndex)
	{
		const int32 LOD = bHasViewLODs ? ChunkLODs[ChunkIndex] : CoarsestLOD;
		const uint32 EdgeMask = bHasViewLODs ? ComputeEdgeMask(Terrain, ChunkIndex) : 0;
		const FTerrainIndexRange Range = Terrain.GetIndexRange(LOD, EdgeMask);
		if (Range.Count == 0)
		{
			continue;
		}

		FRenderPacket& Packet = RenderQueue.AddDefaulted_GetRef();
		Packet.Proxy = GetSceneProxy();
		Packet.VertexFactory = &Chunks[ChunkIndex].VertexFactory;
		Packet.StartIndex = Range.Start;
		Packet.IndexCount = Range.Count;
		Packet.LODIndex = static_cast<uint8>(LOD);
	}
}



void UTerrainComponent::CullQuadNode(const ATerrain& Terrain, const FFrustumPlanes& Frustum,
	int32 Level, int32 X, int32 Y, uint32 PlaneMask)
{
	++QuadNodesTested;
	const EFrustumTest Test = ClassifyBoxInFrustum(Terrain.GetQuadNodeWorldBounds(Level, X, Y), Frustum, PlaneMask);
	if (Test == EFrustumTest::Outside)
		return;   // 이 노드 아래 청크는 전부 화면 밖

	if (Level == 0 || Test == EFrustumTest::Inside)
	{
		MarkQuadNodeVisible(Terrain, Level, X, Y);   // 리프이거나, 완전히 안쪽이라 더 검사할 필요가 없다
		return;
	}

	// 걸쳐 있으면 2×2 자식으로. 가장자리 노드는 자식이 범위를 넘을 수 있다 (청크 수가 2^n이 아닐 때)
	const int32 ChildLevel = Level - 1;
	const int32 ChildCountX = Terrain.GetQuadNodeCountX(ChildLevel);
	const int32 ChildCountY = Terrain.GetQuadNodeCountY(ChildLevel);
	for (int32 DY = 0; DY < 2; ++DY)
	{
		for (int32 DX = 0; DX < 2; ++DX)
		{
			const int32 CX = X * 2 + DX;
			const int32 CY = Y * 2 + DY;
			if (CX < ChildCountX && CY < ChildCountY)
				CullQuadNode(Terrain, Frustum, ChildLevel, CX, CY, PlaneMask);   // 마스크는 값으로 넘겨 형제끼리 섞이지 않는다
		}
	}
}

// 노드 (Level, X, Y)는 청크 [X << Level, (X + 1) << Level) × [Y << Level, (Y + 1) << Level) 범위를 덮는다
void UTerrainComponent::MarkQuadNodeVisible(const ATerrain& Terrain, int32 Level, int32 X, int32 Y)
{
	const int32 CountX = Terrain.GetQuadNodeCountX(0);
	const int32 CountY = Terrain.GetQuadNodeCountY(0);
	const int32 BeginX = X << Level;
	const int32 BeginY = Y << Level;
	const int32 EndX = std::min((X + 1) << Level, CountX);
	const int32 EndY = std::min((Y + 1) << Level, CountY);
	for (int32 ChunkY = BeginY; ChunkY < EndY; ++ChunkY)
		for (int32 ChunkX = BeginX; ChunkX < EndX; ++ChunkX)
			ChunkVisible[ChunkY * CountX + ChunkX] = 1;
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
	QuadNodesTested = 0;
	for (int32 ChunkIndex = 0; ChunkIndex < ChunkVisible.Num(); ++ChunkIndex)
	{
		ChunkVisible[ChunkIndex] = 0;
	}
}

int32 UTerrainComponent::GetChunkLOD(int32 ChunkIndex) const
{
	return (ChunkIndex >= 0 && ChunkIndex < ChunkLODs.Num()) ? ChunkLODs[ChunkIndex] : 0;
}

void UTerrainComponent::UpdateChunkLODs(const ATerrain& Terrain, const FVector& CameraPosition)
{
	const int32 ChunkCount = Terrain.GetChunks().Num();
	const FTerrainCoordinates Coords = Terrain.GetCoordinates();
	const int32 CountX = Coords.GetChunkCountX();
	const int32 CountY = Coords.GetChunkCountY();
	const int32 MaxLOD = std::max(Terrain.GetLODCount() - 1, 0);
	const float LOD0Distance = static_cast<float>(Coords.ChunkQuads) * Coords.GetWorldCellSize() * LODDistanceScale;

	ChunkLODs.SetNum(ChunkCount);

	// 1) 카메라에서 청크 AABB까지 가장 가까운 거리로 LOD를 고른다.
	//    중심 거리를 쓰면 카메라 바로 밑의 큰 청크가 멀다고 판정돼 거칠어진다.
	for (int32 ChunkIndex = 0; ChunkIndex < ChunkCount; ++ChunkIndex)
	{
		const FBox Box = Terrain.GetChunkWorldBounds(ChunkIndex);
		const float DX = std::max({ Box.Min.X - CameraPosition.X, 0.0f, CameraPosition.X - Box.Max.X });
		const float DY = std::max({ Box.Min.Y - CameraPosition.Y, 0.0f, CameraPosition.Y - Box.Max.Y });
		const float DZ = std::max({ Box.Min.Z - CameraPosition.Z, 0.0f, CameraPosition.Z - Box.Max.Z });
		const float Distance = std::sqrt(DX * DX + DY * DY + DZ * DZ);

		// 거리가 LOD0Distance, 2배, 4배 ... 를 넘을 때마다 한 단계씩 거칠게
		int32 LOD = 0;
		float Threshold = LOD0Distance;
		while (LOD < MaxLOD && Distance >= Threshold)
		{
			++LOD;
			Threshold *= 2.0f;
		}
		ChunkLODs[ChunkIndex] = static_cast<uint8>(LOD);
	}

	if (CountX * CountY != ChunkCount)
		return;   // 청크 배열이 좌표와 안 맞으면 이웃을 찾을 수 없다

	// 2) 이웃보다 2 이상 거칠면 이웃 + 1로 내린다 (세밀한 쪽으로만 고친다).
	//    값이 줄기만 하므로 반드시 끝나고, 거리 기반 LOD는 부드러워 보통 1~2번이면 멈춘다.
	bool bChanged = true;
	while (bChanged)
	{
		bChanged = false;
		for (int32 ChunkY = 0; ChunkY < CountY; ++ChunkY)
		{
			for (int32 ChunkX = 0; ChunkX < CountX; ++ChunkX)
			{
				const int32 Index = ChunkY * CountX + ChunkX;
				auto ClampTo = [&](int32 NeighborX, int32 NeighborY)
				{
					if (NeighborX < 0 || NeighborX >= CountX || NeighborY < 0 || NeighborY >= CountY)
						return;
					const uint8 Limit = static_cast<uint8>(ChunkLODs[NeighborY * CountX + NeighborX] + 1);
					if (ChunkLODs[Index] > Limit)
					{
						ChunkLODs[Index] = Limit;
						bChanged = true;
					}
				};
				ClampTo(ChunkX, ChunkY + 1);
				ClampTo(ChunkX + 1, ChunkY);
				ClampTo(ChunkX, ChunkY - 1);
				ClampTo(ChunkX - 1, ChunkY);
			}
		}
	}
}

uint32 UTerrainComponent::ComputeEdgeMask(const ATerrain& Terrain, int32 ChunkIndex) const
{
	const FTerrainCoordinates Coords = Terrain.GetCoordinates();
	const int32 CountX = Coords.GetChunkCountX();
	const int32 CountY = Coords.GetChunkCountY();
	if (CountX <= 0 || CountX * CountY != ChunkLODs.Num())
		return 0;

	// 청크 번호는 BuildRenderResources가 Y 바깥, X 안쪽 순서로 만들었다
	const int32 ChunkX = ChunkIndex % CountX;
	const int32 ChunkY = ChunkIndex / CountX;
	const uint8 MyLOD = ChunkLODs[ChunkIndex];

	// 이웃이 나보다 거칠면 그 방향 비트를 켠다. 지형 바깥(이웃 없음)은 0
	auto IsCoarser = [&](int32 NeighborX, int32 NeighborY)
	{
		if (NeighborX < 0 || NeighborX >= CountX || NeighborY < 0 || NeighborY >= CountY)
			return false;
		return ChunkLODs[NeighborY * CountX + NeighborX] > MyLOD;
	};

	uint32 Mask = 0;
	if (IsCoarser(ChunkX, ChunkY + 1))
	{
		Mask |= TerrainEdge_North;
	}
	if (IsCoarser(ChunkX + 1, ChunkY))
	{
		Mask |= TerrainEdge_East;
	}
	if (IsCoarser(ChunkX, ChunkY - 1))
	{
		Mask |= TerrainEdge_South;
	}
	if (IsCoarser(ChunkX - 1, ChunkY))
	{
		Mask |= TerrainEdge_West;
	}
	return Mask;
}
