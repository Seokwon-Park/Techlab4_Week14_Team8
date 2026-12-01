// UE ULandscapeComponent 자리. 다만 청크마다가 아니라 지형 하나에 하나만 둔다.
// 엔진 렌더 경로(프록시 → GetDynamicMeshElements → SubmitToRenderQueue)에 지형을 등록하는 창구다.
// 청크 데이터는 ATerrain이 갖고, 이 컴포넌트는 청크마다 렌더 패킷을 낸다. 청크 컬링도 여기서 한다

#pragma once

#include "Components/PrimitiveComponent.h"
#include "TerrainComponent.generated.h"

class ATerrain;
struct FFrustumPlanes;

UCLASS()
class UTerrainComponent : public UPrimitiveComponent
{
	GENERATED_BODY()
public:
	UTerrainComponent() = default;

	void SubmitToRenderQueue(FRenderQueue& RenderQueue, const FViewContext& ViewContext) override;

	FBox CalcLocalBounds() const override;
	// 에디터 클릭 선택(UWorld::LineTraceSingle)이 부른다. 메시가 없어서 기본 구현은 항상 false
	bool LineTraceComponentLocal(const FRay& LocalRay, float& OutT) override;
	FPrimitiveSceneProxy* CreateSceneProxy() override;

	int32 GetVisibleChunkCount() const;
	bool IsChunkVisible(int32 ChunkIndex) const;
	// 매 프레임 렌더 전에 지운다. BVH가 지형을 통째로 컬링하면 Submit이 안 불려 지난 값이 남기 때문
	void ResetChunkVisibility();
	// 마지막으로 그린 뷰에서 고른 청크 LOD (B의 LOD 컬러, ATerrain::GetChunkLOD가 쓴다)
	int32 GetChunkLOD(int32 ChunkIndex) const;
	// 이번 뷰에서 쿼드트리가 검사한 노드 박스 수 (청크를 하나씩 검사하면 청크 수와 같다)
	int32 GetQuadNodesTested() const { return QuadNodesTested; }

private:
	ATerrain* GetTerrain() const;
	void SubmitShadowChunks(FRenderQueue& RenderQueue, const ATerrain& Terrain) const;
	// 거리로 LOD를 고르고 이웃과 차이를 1 이하로 맞춘다. 컬링과 상관없이 모든 청크를 계산한다
	// (화면 밖 이웃도 보이는 청크의 모서리 판정에 쓰이기 때문)
	void UpdateChunkLODs(const ATerrain& Terrain, const FVector& CameraPosition);
	// 이웃이 나보다 거친 방향의 비트(ETerrainEdge)를 켠 4비트 마스크
	uint32 ComputeEdgeMask(const ATerrain& Terrain, int32 ChunkIndex) const;
	// 쿼드트리 컬링. 밖이면 아래를 통째로 버리고, 완전히 안이면 아래 청크를 검사 없이 전부 보이게 한다
	void CullQuadNode(const ATerrain& Terrain, const FFrustumPlanes& Frustum, int32 Level, int32 X, int32 Y, uint32 PlaneMask);
	void MarkQuadNodeVisible(const ATerrain& Terrain, int32 Level, int32 X, int32 Y);

	// LOD0 거리 = 청크 한 변 길이 × 이 값. 거리가 두 배가 될 때마다 LOD가 1 오른다
	UPROPERTY(EditAnywhere) float LODDistanceScale = 1.0f;

	TArray<uint8> ChunkLODs;
	// TArray<bool>은 std::vector<bool>이라 원소 참조가 안 돼서 uint8로 둔다 (0 = 컬링, 1 = 그림)
	TArray<uint8> ChunkVisible;
	int32 VisibleChunkCount = 0;
	int32 QuadNodesTested = 0;
};