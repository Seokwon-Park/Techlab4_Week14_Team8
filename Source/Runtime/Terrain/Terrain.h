// Source/Runtime/Terrain/Terrain.h   (담당: A, C·D는 읽기만)
// 공유 계약 1의 ATerrain. 문서: Docs/Week14/SharedContract.md
// UE ALandscape 자리. 회전·스케일은 쓰지 않고 위치만 Origin으로 쓴다 (계약 1 규칙 2).
#pragma once

#include "GameFramework/Actor.h"
#include "Terrain/TerrainTypes.h"
#include "Render/Buffer.h"
#include "Render/Vertex.h"
#include "Render/VertexFactory.h"
#include "Terrain/TerrainMaterial.h"
#include "Terrain.generated.h"

class UTerrainCollisionComponent;
struct FRay;
class UTerrainComponent;


// 청크 하나의 GPU 자원. UObject가 아니고 저장하지 않는다 (로드할 때 하이트맵에서 다시 만든다)
struct FTerrainChunk
{
	int32 ChunkX = 0;
	int32 ChunkY = 0;
	TUniquePtr<FVertexBuffer> VertexBuffer;
	FLocalVertexFactory VertexFactory;   // 이 청크 VB + 공유 IB 포인터 쌍. 소유하지 않는다
	FBox Bounds{};
};

UCLASS()
class ATerrain : public AActor
{
	GENERATED_BODY()
public:
	ATerrain();
	~ATerrain() override;
	UTerrainCollisionComponent* GetCollisionComponent() const { return CollisionComponent; }

	// 월드 ↔ 그리드 변환. C·D는 이 값만 쓰고 따로 계산하지 않는다.
	FTerrainCoordinates GetCoordinates() const 
	{
		FTerrainCoordinates C = Coordinates;
		C.Origin = GetActorLocation();
		return C;
	}

	// 원본 16bit 높이. Heights[Coords.SampleIndex(X, Y)]
	const TArray<uint16>& GetHeights() const { return Heights; }
	UTerrainComponent* GetTerrainComponent() const { return TerrainComponent; }

	FVector GetNormal(int32 X, int32 Y) const { return Coordinates.ComputeNormal(Heights, X, Y); }

	// 월드 좌표 바운드 회전·스케일이 없어서 로컬 바운드에 액터 위치만 더한다.
	FBox GetWorldBounds() const;
	FBox GetChunkWorldBounds(int32 ChunkIndex) const;

	// 청크 쿼드트리 (암시적). 레벨 0 = 청크 하나, 레벨이 오를 때마다 2×2 노드를 합친다. 맨 위 레벨은 노드 1개(지형 전체).
	// 청크가 격자라서 노드는 (Level, X, Y)로 정해지고, 레벨마다 박스 배열만 둔다 (텍스처 밉맵과 같은 모양)
	int32 GetQuadLevelCount() const { return QuadLevels.Num(); }
	int32 GetQuadNodeCountX(int32 Level) const { return QuadLevels[Level].CountX; }
	int32 GetQuadNodeCountY(int32 Level) const { return QuadLevels[Level].CountY; }
	FBox GetQuadNodeWorldBounds(int32 Level, int32 X, int32 Y) const;

	// 렌더 컬링용 지형 AABB (액터 기준 로컬). LoadHeightmap에서 계산한다.
	const FBox& GetLocalBounds() const { return LocalBounds; }


	// D(NavMesh) 입력. LOD0 전체 그리드를 월드 좌표 메시로 돌려준다. 높이 데이터가 없으면 빈 배열.
	// 감김은 위(+Z)가 앞면. Recast로 넘길 때는 삼각형마다 2·3번째 인덱스를 바꾼다 (좌표계 det −1).
	void GetLOD0Geometry(TArray<FVector>& OutVertices, TArray<uint32>& OutIndices) const;

	// 에디터 클릭 선택용. 로컬 레이(액터 기준)로 LOD0 삼각형과 교차한다.
	// 청크 AABB로 먼저 거르고, 통과한 청크의 쿼드만 검사한다. InOutNearestT보다 가까울 때만 갱신
	bool LineTraceLocal(const FRay& LocalRay, float& InOutNearestT) const;

	// FTerrainSubsystem::OnLevelUnload에서 부른다. 청크 VB/IB/SRV 해제.
	// TODO(A): 구현 필요
	void Release();

	bool LoadHeightmap();
	bool HasHeightData() const;
	void PostEditChangeProperty(const FProperty& Property) override;

	bool BuildRenderResources();
	const TArray<FTerrainChunk>& GetChunks() const { return Chunks; }
	int32 GetChunkLOD(int32 ChunkIndex) const;
	int32 GetLODCount() const { return LODCount; }	// LOD 수 = min(log2(ChunkQuads) + 1, TerrainMaxLODCount) (64쿼드면 64→8, LOD 0~3)
	FTerrainIndexRange GetIndexRange(int32 LOD, uint32 EdgeMask) const;
	// 이 지형이 가진 GPU 버퍼 크기 합 (청크 VB들 + 공유 IB). Release 후 0이어야 한다
	uint64 GetGPUBytes() const;

	// [B] Splat 머티리얼. BuildRenderResources가 읽고 Release가 놓는다. 읽기 전이면 IsLoaded() == false
	const FTerrainMaterial& GetTerrainMaterial() const { return TerrainMaterial; }

protected:
	UPROPERTY(EditAnywhere) FString HeightmapPath;            // 역직렬화는 경로와 Coordinates만 읽는다 (GPU 자원 생성 금지)
	UPROPERTY(EditAnywhere) FTerrainCoordinates Coordinates;
	UPROPERTY(EditAnywhere) FTerrainMaterialDesc Material;   // [B] 텍스처 경로 묶음. .scene에 저장된다
	FTerrainMaterial TerrainMaterial;                          // [B] GPU 쪽 (저장하지 않는다)
	TArray<uint16> Heights;
	UTerrainCollisionComponent* CollisionComponent = nullptr;
	UTerrainComponent* TerrainComponent = nullptr;
	FBox LocalBounds{};

	TUniquePtr<FIndexBuffer> SharedIndexBuffer;
	TArray<FTerrainIndexRange> IndexRanges;
	int32 LODCount = 0;
	TArray<FTerrainChunk> Chunks;

	struct FQuadLevel
	{
		int32 CountX = 0;
		int32 CountY = 0;
		TArray<FBox> Bounds;   // 액터 로컬. [Y * CountX + X]
	};
	TArray<FQuadLevel> QuadLevels;
	void BuildQuadTree();

	void BuildChunk(int32 ChunkX, int32 ChunkY, FTerrainChunk& OutChunk);
};
