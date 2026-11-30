// UE ULandscapeComponent 자리. 다만 청크마다가 아니라 지형 하나에 하나만 둔다.
// 엔진 렌더 경로(프록시 → GetDynamicMeshElements → SubmitToRenderQueue)에 지형을 등록하는 창구다.
// 청크 데이터는 ATerrain이 갖고, 이 컴포넌트는 청크마다 렌더 패킷을 낸다. 청크 컬링도 여기서 한다

#pragma once

#include "Components/PrimitiveComponent.h"
#include "TerrainComponent.generated.h"

class ATerrain;

UCLASS()
class UTerrainComponent : public UPrimitiveComponent
{
	GENERATED_BODY()
public:
	UTerrainComponent() = default;

	void SubmitToRenderQueue(FRenderQueue& RenderQueue, const FViewContext& ViewContext) override;

	FBox CalcLocalBounds() const override;

	int32 GetVisibleChunkCount() const;
	bool IsChunkVisible(int32 ChunkIndex) const;
	// 매 프레임 렌더 전에 지운다. BVH가 지형을 통째로 컬링하면 Submit이 안 불려 지난 값이 남기 때문
	void ResetChunkVisibility();

private:
	ATerrain* GetTerrain() const;
	// TArray<bool>은 std::vector<bool>이라 원소 참조가 안 돼서 uint8로 둔다 (0 = 컬링, 1 = 그림)
	TArray<uint8> ChunkVisible;
	int32 VisibleChunkCount = 0;
};