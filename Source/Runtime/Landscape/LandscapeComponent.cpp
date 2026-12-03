#include "EnginePCH.h"

#include <algorithm>

#include "Asset/AssetManager.h"
#include "Render/RenderPacket.h"
#include "Engine/LandscapeSceneProxy.h"

#include "Landscape/LandscapeComponent.h"
#include "Landscape/Landscape.h"

FPrimitiveSceneProxy* ULandscapeComponent::CreateSceneProxy()
{
	return new FLandscapeSceneProxy(this);
}

ALandscape* ULandscapeComponent::GetTerrain() const
{
	ALandscape* Terrain = Cast<ALandscape>(GetOwner());
	if (!Terrain || ChunkIndex < 0 || ChunkIndex >= Terrain->GetChunks().Num())
		return nullptr;
	return Terrain;
}

FBox ULandscapeComponent::CalcLocalBounds() const
{
	// 루트에 상대 변환 0으로 붙어 있어서 컴포넌트 로컬 = 액터 로컬 = 청크 Bounds 좌표계
	if (const ALandscape* Terrain = GetTerrain())
		return Terrain->GetChunks()[ChunkIndex].Bounds;
	return Super::CalcLocalBounds();
}

bool ULandscapeComponent::LineTraceComponentLocal(const FRay& LocalRay, float& OutT)
{
	const ALandscape* Terrain = GetTerrain();
	return Terrain && Terrain->LineTraceChunkLocal(ChunkIndex, LocalRay, OutT);
}

FRenderPacket* ULandscapeComponent::AddChunkPacket(FRenderQueue& RenderQueue, const ALandscape& Terrain, int32 LOD) const
{
	const FLandscapeIndexRange Range = Terrain.GetIndexRange(LOD, Terrain.ComputeEdgeMask(ChunkIndex));
	if (Range.Count == 0)
		return nullptr;   // IndexCount 0은 "IB 전체"라는 뜻이라 그리면 안 된다

	FRenderPacket& Packet = RenderQueue.AddDefaulted_GetRef();
	Packet.Proxy = GetSceneProxy();
	Packet.VertexFactory = &Terrain.GetChunks()[ChunkIndex].VertexFactory;
	Packet.StartIndex = Range.Start;
	Packet.IndexCount = Range.Count;
	// 정렬 키는 하위 2비트(0~3)만 본다. 순서에만 영향이 있고 그리는 결과는 같다.
	Packet.LODIndex = static_cast<uint8>(LOD);
	return &Packet;
}

void ULandscapeComponent::SubmitToRenderQueue(FRenderQueue& RenderQueue, const FViewContext& ViewContext)
{
	ALandscape* Terrain = GetTerrain();
	if (!Terrain || !Terrain->HasHeightData())
		return;

	// 그림자 패스: 이 청크가 캐스케이드에 걸쳤는지는 BVH가 이미 판정했다.
	// LOD 표는 읽기만 한다 (메인 뷰와 같은 모양 → LOD 차이로 생기는 그림자 줄무늬 없음)
	if (ViewContext.bShadowPass)
	{
		const int32 LOD = Terrain->HasViewLODs()
			? Terrain->GetChunkLOD(ChunkIndex)
			: std::max(0, Terrain->GetLODCount() - 1);   // 메인 뷰가 아직 없으면 전부 가장 거친 LOD (마스크 0이라 틈 없음)
		AddChunkPacket(RenderQueue, *Terrain, LOD);
		return;
	}

	Terrain->PrepareViewLODs(ViewContext);   // 이 뷰에서 처음 불린 청크만 전체를 계산한다

	// [B] Splat 머티리얼이 읽혀 있으면 그것으로, 아니면 기본 머티리얼(흰 지형)로 그린다
	const FLandscapeMaterial& TerrainMaterial = Terrain->GetTerrainMaterial();
	UMaterialInterface* Material = TerrainMaterial.IsLoaded() ? TerrainMaterial.GetRenderMaterial() : nullptr;
	if (!Material)
		Material = UAssetManager::GetAssetByPath<UMaterialInterface>("DefaultMaterial");
	if (!Material)
		return;

	const int32 LOD = Terrain->GetChunkLOD(ChunkIndex);
	if (FRenderPacket* Packet = AddChunkPacket(RenderQueue, *Terrain, LOD))
	{
		Packet->Material = Material;
		// [B] 청크 LOD와 지형 디버그 뷰를 머티리얼에 넘긴다. 정적 표의 칸이라 이 프레임이 끝나도 살아 있다
		Packet->MaterialParamData = FLandscapeMaterial::GetChunkDrawKey(LOD,
			ViewContext.bShowTerrainLODColor, ViewContext.bShowTerrainWireframe);
		Terrain->MarkChunkVisible(ChunkIndex);   // 여기까지 왔다 = BVH 컬링을 통과했다 (stat)
	}
}
