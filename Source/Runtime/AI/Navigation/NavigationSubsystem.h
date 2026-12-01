#pragma once

#include "NavigationTypes.h"
#include "NavMeshDebugGeometry.h"

#include "Engine/WorldSubsystem.h"
#include "Math/Box.h"

class dtNavMesh;
class dtNavMeshQuery;

class FNavigationSubsystem : public FWorldSubsystem
{
public:
	// NavBounds가 있으면 빌드 또는 캐시 로드, 디버그 지오메트리 생성
	void OnLevelLoad(const FLevelLoadContext& Context) override;
	// 진행 중 경로 취소 → dtFreeNavMeshQuery → dtFreeNavMesh
	void OnLevelUnload() override;
	int32 GetLoadOrder() const override { return 300; }
	void GetStats(FWorldSubsystemStats& Out) const override;

	// 에디터 Build Navigation 버튼이 부른다.
	void BuildNavigation();

	// [B] 지형 편집처럼 일부만 바뀌었을 때. WorldBounds(월드 좌표, Z는 무시)에 걸친 타일만 지우고 다시 만든다.
	// UE의 dirty area 재빌드와 같은 생각. 전체 빌드한 NavMesh가 없으면 아무것도 하지 않고 false.
	bool RebuildTilesInBounds(const FBox& WorldBounds);

	// findNearestPoly → findPath → findStraightPath
	FNavPathResult FindPath(const FVector& Start, const FVector& End) const;

	// B가 오버레이로 그린다. NavMesh가 없으면 nullptr
	const FNavMeshDebugGeometry* GetDebugGeometry() const;

	uint32 GetNavigationRevision() const { return DebugGeometry.Revision; }

private:
	static void FreeNavMesh(dtNavMesh* Mesh);
	static void FreeNavQuery(dtNavMeshQuery* Query);
	void ClearNavigation();
	// 타일별 디버그 지오메트리를 하나로 합쳐 DebugGeometry를 새로 만든다 (Revision +1)
	void MergeTileDebugGeometry();

public:
	// 전체 빌드 때 정한 타일 격자. 부분 재빌드가 같은 격자를 쓴다. (Recast 좌표, 단위 m)
	struct FTileLayout
	{
		float OriginX = 0.0f, OriginZ = 0.0f;   // 격자 (0,0) 모서리 = 전체 bmin의 X, Z
		float MinY = 0.0f, MaxY = 0.0f;         // 높이 범위. 지형을 올리면 넓힌다
		int TilesX = 0, TilesY = 0;
		int TileCells = 0, BorderCells = 0;
		float TileSize = 0.0f, Border = 0.0f;
		bool IsValid() const { return TilesX > 0 && TilesY > 0; }
	};

private:
	FTileLayout Layout;
	TArray<FNavMeshDebugGeometry> TileDebug;   // 타일 번호(Y * TilesX + X)별 오버레이 조각
	TArray<uint64> TileBytes;                  // 타일별 Detour 데이터 크기

	std::unique_ptr<dtNavMesh, void (*)(dtNavMesh*)> NavMesh{ nullptr, &FNavigationSubsystem::FreeNavMesh };
	std::unique_ptr<dtNavMeshQuery, void (*)(dtNavMeshQuery*)> NavQuery{ nullptr, &FNavigationSubsystem::FreeNavQuery };
	FNavMeshDebugGeometry DebugGeometry;

	uint64 NavMeshDataBytes = 0;
};
