// Source/Runtime/Landscape/LandscapeSubsystem.h   (담당: A)
// 공유 계약 4, 순서 100. UE 랜드스케이프 서브시스템 자리.
#pragma once

#include "Engine/WorldSubsystem.h"

class ALandscape;

class FLandscapeSubsystem : public FWorldSubsystem
{
public:
	// Terrain이 있으면 청크 VB/IB·SRV 생성
	void OnLevelLoad(const FLevelLoadContext& Context) override;
	// Terrain::Release() → VB/IB/SRV 해제, 개수 0 확인
	void OnLevelUnload() override;
	void OnTerrainDestroyed(const ALandscape* DestroyedTerrain);
	int32 GetLoadOrder() const override { return 100; }
	void GetStats(FWorldSubsystemStats& Out) const override;
	// TerrainBounds Show Flag가 켜져 있으면 청크 AABB를 그린다. 월드 Tick 맨 앞에서 불려 렌더까지 선이 남는다.
	void Tick(float DeltaTime) override;

	// 모든 지형 접근은 이 한 함수를 통한다. 결과를 캐시하지 말고 매번 받는다.
	// ★ nullptr 가능 (던전 레벨)
	ALandscape* GetTerrain() const;

	// [B] 레벨을 연 뒤 에디터(Landscape > New)에서 지형을 새로 놓았을 때. 이미 지형이 있으면 바꾸지 않는다 (레벨당 하나)
	void RegisterTerrain(ALandscape* InTerrain) { if (!Terrain) Terrain = InTerrain; }

private:
	ALandscape* Terrain = nullptr;   // 수명은 UWorld 소유. OnLevelUnload에서 끊는다
};
