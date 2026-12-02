// Source/Runtime/Landscape/Landscape.h   (담당: A, C·D는 읽기만)
// 공유 계약 1의 ALandscape. 문서: Docs/Week14/SharedContract.md
// 언리얼 ALandscape와 같은 이름·역할. 회전·스케일은 쓰지 않고 위치만 Origin으로 쓴다 (계약 1 규칙 2).
#pragma once

#include "GameFramework/Actor.h"
#include "Landscape/LandscapeTypes.h"
#include "Render/Buffer.h"
#include "Render/Vertex.h"
#include "Render/VertexFactory.h"
#include "Landscape/LandscapeMaterial.h"
#include "Landscape.generated.h"

class ULandscapeCollisionComponent;
struct FRay;
struct FViewContext;
class ULandscapeComponent;


// 청크 하나의 GPU 자원. UObject가 아니고 저장하지 않는다 (로드할 때 하이트맵에서 다시 만든다)
struct FLandscapeChunk
{
	int32 ChunkX = 0;
	int32 ChunkY = 0;
	TUniquePtr<FVertexBuffer> VertexBuffer;
	FLocalVertexFactory VertexFactory;   // 이 청크 VB + 공유 IB 포인터 쌍. 소유하지 않는다
	FBox Bounds{};
};

UCLASS()
class ALandscape : public AActor
{
	GENERATED_BODY()
public:
	ALandscape();
	~ALandscape() override;
	ULandscapeCollisionComponent* GetCollisionComponent() const { return CollisionComponent; }

	// 월드 ↔ 그리드 변환. C·D는 이 값만 쓰고 따로 계산하지 않는다.
	FLandscapeCoordinates GetCoordinates() const 
	{
		FLandscapeCoordinates C = Coordinates;
		C.Origin = GetActorLocation();
		return C;
	}

	// 원본 16bit 높이. Heights[Coords.SampleIndex(X, Y)]
	const TArray<uint16>& GetHeights() const { return Heights; }

	FVector GetNormal(int32 X, int32 Y) const { return Coordinates.ComputeNormal(Heights, X, Y); }

	// 월드 좌표 바운드 회전·스케일이 없어서 로컬 바운드에 액터 위치만 더한다.
	FBox GetWorldBounds() const;
	FBox GetChunkWorldBounds(int32 ChunkIndex) const;

	// 렌더 컬링용 지형 AABB (액터 기준 로컬). LoadHeightmap에서 계산한다.
	const FBox& GetLocalBounds() const { return LocalBounds; }


	// D(NavMesh) 입력. LOD0 전체 그리드를 월드 좌표 메시로 돌려준다. 높이 데이터가 없으면 빈 배열.
	// 감김은 위(+Z)가 앞면. Recast로 넘길 때는 삼각형마다 2·3번째 인덱스를 바꾼다 (좌표계 det −1).
	void GetLOD0Geometry(TArray<FVector>& OutVertices, TArray<uint32>& OutIndices) const;
	// [B] 위와 같지만 샘플 사각형 [MinX..MaxX] x [MinY..MaxY]만. NavMesh 부분 재빌드가 쓴다.
	void GetLOD0GeometryInRegion(int32 MinX, int32 MinY, int32 MaxX, int32 MaxY,
		TArray<FVector>& OutVertices, TArray<uint32>& OutIndices) const;

	// 청크 컴포넌트 하나가 자기 청크만 트레이스할 때 쓴다. LineTraceLocal은 이걸 전부 돈다 (B의 브러시가 사용)
	bool LineTraceChunkLocal(int32 ChunkIndex, const FRay& LocalRay, float& InOutNearestT) const;

	// ---- 뷰별 LOD 표 (UE FLandscapeRenderSystem 자리) ----
	// 뷰에서 처음 불린 청크가 부른다. 같은 뷰·같은 카메라면 다시 계산하지 않는다
	void PrepareViewLODs(const FViewContext& View);
	bool HasViewLODs() const { return ChunkLODs.Num() == Chunks.Num() && !Chunks.IsEmpty(); }
	// 이웃이 나보다 거친 방향의 비트(ELandscapeEdge)를 켠 4비트 마스크
	uint32 ComputeEdgeMask(int32 ChunkIndex) const;

	// ---- 이번 프레임에 그린 청크 (stat, TerrainBounds 디버그 박스) ----
	void MarkChunkVisible(int32 ChunkIndex);
	bool IsChunkVisible(int32 ChunkIndex) const;
	int32 GetVisibleChunkCount() const { return VisibleChunkCount; }
	void ResetChunkVisibility();

	// 에디터 클릭 선택용. 로컬 레이(액터 기준)로 LOD0 삼각형과 교차한다.
	// 청크 AABB로 먼저 거르고, 통과한 청크의 쿼드만 검사한다. InOutNearestT보다 가까울 때만 갱신
	bool LineTraceLocal(const FRay& LocalRay, float& InOutNearestT) const;

	// [B] 에디터 Landscape 모드의 높이 편집. 높이를 고친 뒤 RebuildChunksInRegion으로 그 범위의 청크를 다시 만든다.
	TArray<uint16>& GetMutableHeights() { return Heights; }
	// 그리드 샘플 범위 [MinX..MaxX] x [MinY..MaxY]가 바뀌었다. 걸친 청크의 정점 버퍼와 바운드를 다시 만든다.
	// 노멀이 이웃 샘플을 읽으므로 1칸 넓혀서 본다. 충돌은 비싸서 여기서 만들지 않는다 (OnHeightEditFinished).
	void RebuildChunksInRegion(int32 MinX, int32 MinY, int32 MaxX, int32 MaxY);
	// 브러시 획 하나가 끝났을 때: 지형 충돌(PxHeightField)을 새 높이로 다시 만든다.
	void OnHeightEditFinished();
	// 높이를 고쳤지만 아직 HeightmapPath 파일에 쓰지 않았다. 레벨을 저장할 때 SaveHeightmapIfModified가 쓴다.
	void MarkHeightsModified() { bHeightsModified = true; }
	bool AreHeightsModified() const { return bHeightsModified; }
	// 고친 높이를 HeightmapPath 파일(.png / .r16 / .raw)에 쓴다. 고친 게 없으면 아무것도 하지 않고 true
	bool SaveHeightmapIfModified(FString& OutError);

	// [B] Landscape Paint. SplatMap(Material.SplatMap)을 칠할 수 있게 준비한다.
	// SplatMap 경로가 비어 있으면 하이트맵 옆에 흰색(네 레이어 같은 비율) PNG를 새로 만들고 경로를 채운다 (씬을 저장해야 씬에 남는다).
	bool BeginSplatEdit(FString& OutError);
	// BeginSplatEdit 뒤의 CPU 사본 (행 우선 RGBA8). 준비 전이면 nullptr
	TArray<uint8>* GetSplatPixels(int32& OutWidth, int32& OutHeight);
	// 픽셀 사각형을 GPU에 올린다 (칠한 범위만)
	void UpdateSplatRegion(int32 MinX, int32 MinY, int32 MaxX, int32 MaxY) { TerrainMaterial.UploadSplatRegion(MinX, MinY, MaxX, MaxY); }
	void MarkSplatModified() { bSplatModified = true; }
	bool IsSplatModified() const { return bSplatModified; }
	// 칠한 SplatMap을 Material.SplatMap 파일(8bit RGBA PNG)에 쓴다. 고친 게 없으면 true
	bool SaveSplatMapIfModified(FString& OutError);
	const FString& GetSplatMapPath() const { return Material.SplatMap; }
	float GetSplatTravelCost(int32 Layer) const;

	// [B] Landscape 모드 Manage > New. 방금 놓은 지형에 하이트맵 경로·좌표·SplatMap을 정하고,
	// 레벨 로드(FLandscapeSubsystem::OnLevelLoad)가 하던 일(읽기 → 청크 → 충돌)을 바로 한다. 레벨에 지형이 없었으면 서브시스템에 등록한다.
	bool InitializeLandscape(const FString& InHeightmapPath, const FLandscapeCoordinates& InCoordinates, const FString& InSplatMap);

	// FLandscapeSubsystem::OnLevelUnload에서 부른다. 청크 VB/IB/SRV 해제.
	// TODO(A): 구현 필요
	void Release();

	bool LoadHeightmap();
	bool CopyHeightmapForPlay(const ALandscape& Source);
	bool CopySplatForPlay(const ALandscape& Source);
	bool HasHeightData() const;
	void PostEditChangeProperty(const FProperty& Property) override;

	bool BuildRenderResources();
	const TArray<FLandscapeChunk>& GetChunks() const { return Chunks; }
	int32 GetChunkLOD(int32 ChunkIndex) const;
	int32 GetLODCount() const { return LODCount; }	// LOD 수 = min(log2(ChunkQuads) + 1, TerrainMaxLODCount) (64쿼드면 64→8, LOD 0~3)
	FLandscapeIndexRange GetIndexRange(int32 LOD, uint32 EdgeMask) const;
	// 이 지형이 가진 GPU 버퍼 크기 합 (청크 VB들 + 공유 IB). Release 후 0이어야 한다
	uint64 GetGPUBytes() const;

	// [B] Splat 머티리얼. BuildRenderResources가 읽고 Release가 놓는다. 읽기 전이면 IsLoaded() == false
	const FLandscapeMaterial& GetTerrainMaterial() const { return TerrainMaterial; }

protected:
	UPROPERTY(EditAnywhere) FString HeightmapPath;            // 역직렬화는 경로와 Coordinates만 읽는다 (GPU 자원 생성 금지)
	UPROPERTY(EditAnywhere) FLandscapeCoordinates Coordinates;
	UPROPERTY(EditAnywhere) FLandscapeMaterialDesc Material;   // [B] 텍스처 경로 묶음. .scene에 저장된다

	// Material의 Albedo0~3과 같은 RGBA 레이어 순서
	UPROPERTY(EditAnywhere, meta=(ClampMin=1, Delta=0.05))
	float Layer0TravelCost = 1.0f;
	UPROPERTY(EditAnywhere, meta=(ClampMin=1, Delta=0.05))
	float Layer1TravelCost = 1.0f;
	UPROPERTY(EditAnywhere, meta=(ClampMin=1, Delta=0.05))
	float Layer2TravelCost = 1.0f;
	UPROPERTY(EditAnywhere, meta=(ClampMin=1, Delta=0.05))
	float Layer3TravelCost = 1.0f;

	// LOD0 거리 = 청크 한 변 길이 x LODDistanceScale
	UPROPERTY(EditAnywhere) float LODDistanceScale = 1.0f;
	// LOD 모핑: 전환 거리 직전 구간에서 사라질 정점을 다음 LOD 모양으로 미리 옮겨 팝핑을 없앤다 (UE Landscape 방식)
	UPROPERTY(EditAnywhere) bool bEnableMorphing = true;
	// 전환 거리의 마지막 몇 %에서 모핑할지. 0.3이면 기준 거리의 70%~100% 구간
	UPROPERTY(EditAnywhere, meta=(ClampMin=0.05, ClampMax=1, Delta=0.05)) float LODMorphRange = 0.3f;
	// 청크가 그림자를 드리우는지. 청크 컴포넌트는 디테일에 숨겨져 있어서 액터에서 고치고 청크마다 복사한다
	UPROPERTY(EditAnywhere) bool bCastShadow = true;

	// 청크마다 하나. 저장 안 함(RF_Transient), 디테일 트리에 숨김. [ChunkY * CountX + ChunkX]
	TArray<ULandscapeComponent*> ChunkComponents;

	TArray<uint8> ChunkLODs;
	bool bViewLODsValid = false;
	int32 LODViewIndex = -1;
	uint64 LODViewKey = 0;
	FVector LODCameraPosition = FVector::ZeroVector;

	TArray<uint8> ChunkVisible;      // 0 = 이번 프레임에 안 그림, 1 = 그림
	int32 VisibleChunkCount = 0;

	FLandscapeMaterial TerrainMaterial;                          // [B] GPU 쪽 (저장하지 않는다)
	TArray<uint16> Heights;
	ULandscapeCollisionComponent* CollisionComponent = nullptr;
	FBox LocalBounds{};

	bool bHeightsModified = false;   // [B] 저장 안 된 Landscape 편집이 있다
	bool bSplatModified = false;     // [B] 저장 안 된 Landscape Paint가 있다

	TUniquePtr<FIndexBuffer> SharedIndexBuffer;
	TArray<FLandscapeIndexRange> IndexRanges;
	int32 LODCount = 0;
	TArray<FLandscapeChunk> Chunks;

	void CreateChunkComponents();
	void UpdateLocalBoundsFromHeights();
	void DestroyChunkComponents();
	void UpdateChunkSharedProperties();
	void UpdateChunkLODs(const FVector& CameraPosition);
	void BuildChunk(int32 ChunkX, int32 ChunkY, FLandscapeChunk& OutChunk);
};
