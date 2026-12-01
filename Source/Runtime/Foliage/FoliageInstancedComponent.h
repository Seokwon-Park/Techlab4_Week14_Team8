// Source/Runtime/Foliage/FoliageInstancedComponent.h   (담당: B)
// UE UHierarchicalInstancedStaticMeshComponent 자리 (계층 컬링 없이 인스턴스 단위 컬링만).
// 매 뷰마다 타입별로
//   1) 카메라 거리 > CullDistance인 인스턴스를 버리고
//   2) 경계 구가 절두체 밖인 인스턴스를 버린 뒤
//   3) 남은 행렬을 FRenderQueue의 인스턴스 배열에 담아 섹션마다 패킷 하나를 낸다.
// 인스턴스 스트림은 메시 파티클과 같은 FMeshParticleVertexFactory를 쓴다 (UberLit 등의 MeshParticle 변형 셰이더).
// 변형 셰이더가 없는 패스는 MeshPassProcessor가 인스턴스마다 Local로 나눠 그린다.
#pragma once

#include "Components/PrimitiveComponent.h"
#include "FoliageInstancedComponent.generated.h"

class AInstancedFoliageActor;

UCLASS()
class UFoliageInstancedComponent : public UPrimitiveComponent
{
	GENERATED_BODY()
public:
	UFoliageInstancedComponent() = default;

	void SubmitToRenderQueue(FRenderQueue& RenderQueue, const FViewContext& ViewContext) override;
	// 모든 인스턴스를 덮는 박스. 인스턴스는 월드 기준이고 Foliage 액터는 원점에 있으므로 그대로 로컬로 쓴다
	FBox CalcLocalBounds() const override;

	// 마지막 뷰에서 그린 인스턴스 수 / 전체 (Foliage 탭 표시용)
	int32 GetLastDrawnInstances() const { return LastDrawnInstances; }

private:
	AInstancedFoliageActor* GetFoliageActor() const;

	int32 LastDrawnInstances = 0;
};
