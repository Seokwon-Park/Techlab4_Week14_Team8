// 언리얼 ULandscapeComponent와 같은 이름·역할. 청크 하나 = 컴포넌트 하나 = 프록시 하나.
// 청크 데이터(VB·바운드)와 LOD 표는 ALandscape이 갖고, 이 컴포넌트는 청크 번호만 가진다.
// 청크 AABB가 곧 이 프리미티브의 바운드라서 프러스텀·그림자 캐스케이드·오클루전 컬링은 엔진 BVH가 한다

#pragma once

#include "Components/PrimitiveComponent.h"
#include "LandscapeComponent.generated.h"

class ALandscape;

UCLASS()
class ULandscapeComponent : public UPrimitiveComponent
{
	GENERATED_BODY()
public:
	ULandscapeComponent() = default;

	void SubmitToRenderQueue(FRenderQueue& RenderQueue, const FViewContext& ViewContext) override;

	FBox CalcLocalBounds() const override;
	// 에디터 클릭 선택(UWorld::LineTraceSingle)이 부른다. BVH가 이 청크 박스에 맞은 레이만 넘긴다
	bool LineTraceComponentLocal(const FRay& LocalRay, float& OutT) override;
	FPrimitiveSceneProxy* CreateSceneProxy() override;

	void SetChunkIndex(int32 InChunkIndex) { ChunkIndex = InChunkIndex; }
	int32 GetChunkIndex() const { return ChunkIndex; }

private:
	// 소유자가 ALandscape이고 번호가 청크 범위 안일 때만. PIE 복제본·예전 씬의 컴포넌트는 nullptr
	ALandscape* GetTerrain() const;
	// 이 청크의 LOD·모서리 마스크로 패킷 하나를 낸다. 인덱스가 0개면 nullptr
	FRenderPacket* AddChunkPacket(FRenderQueue& RenderQueue, const ALandscape& Terrain, int32 LOD) const;

	int32 ChunkIndex = -1;   // UPROPERTY 아님 (저장·복제하지 않는다)
};
