#include "EnginePCH.h"

#include <algorithm>
#include <cmath>

#include "Landscape/Landscape.h"
#include "Landscape/LandscapeComponent.h"
#include "Landscape/HeightmapImporter.h"
#include "Landscape/HeightmapExporter.h"
#include "Components/LandscapeCollisionComponent.h"
#include "Render/RenderDevice.h"
#include "Render/RenderPacket.h"
#include "Landscape/LandscapeSubsystem.h"
#include "AI/Navigation/NavigationSubsystem.h"
#include "Engine/World.h"
#include "Collision/Ray.h"
#include "Math/Frustum.h"
#include "Core/Misc/Paths.h"

#include <filesystem>
#include <format>

ALandscape::ALandscape()
{
	CollisionComponent = CreateDefaultSubobject<ULandscapeCollisionComponent>("CollisionComponent");
	CollisionComponent->SetupAttachment(GetRootComponent());
}

ALandscape::~ALandscape()
{
	if (UWorld* World = GetWorld())
	{
		if (FLandscapeSubsystem* Subsystem = World->GetSubsystem<FLandscapeSubsystem>())
			Subsystem->OnTerrainDestroyed(this);
	}
}

void ALandscape::CreateChunkComponents()
{
	ChunkComponents.Reserve(Chunks.Num());
	for (int32 ChunkIndex = 0; ChunkIndex < Chunks.Num(); ++ChunkIndex)
	{
		const FLandscapeChunk& Chunk = Chunks[ChunkIndex];
		const FString Name = std::format("TerrainChunk_{}_{}", Chunk.ChunkX, Chunk.ChunkY);
		ULandscapeComponent* Component = Cast<ULandscapeComponent>(AddComponent(ULandscapeComponent::StaticClass(), FName(Name)));
		ChunkComponents.Add(Component);   // 실패해도 번호가 밀리지 않게 null도 넣는다
		if (!Component)
			continue;

		Component->SetFlags(EObjectFlags::RF_Transient);// .scene에 저장하지 않는다 (로드할 때 하이트맵에서 다시 만든다)
		Component->SetHiddenInDetails(true);            // 디테일 트리에 청크 수만큼 늘어서지 않게
		Component->SetChunkIndex(ChunkIndex);
		Component->OnTransformDirty();                  // 등록할 땐 번호가 없어 바운드가 비어 있었다 → 청크 AABB로 다시
	}
	UpdateChunkSharedProperties();
}

void ALandscape::UpdateChunkSharedProperties()
{
	for (ULandscapeComponent* Component : ChunkComponents)
	{
		if (!Component || Component->bCastShadow == bCastShadow)
			continue;
		Component->SetCastShadow(bCastShadow);
		Component->MarkRenderStateDirty();
	}
}

void ALandscape::DestroyChunkComponents()
{
	// ChunkComponents만 보지 않고 소유 컴포넌트를 전부 훑는다.
	// PIE 복제본과 예전 .scene에 저장된 "TerrainComponent"도 ULandscapeComponent라 같이 지워진다
	TArray<ULandscapeComponent*> ToDestroy;
	for (UActorComponent* Component : GetComponents())
	{
		if (ULandscapeComponent* ChunkComponent = Cast<ULandscapeComponent>(Component))
			ToDestroy.Add(ChunkComponent);
	}
	for (ULandscapeComponent* ChunkComponent : ToDestroy)
		DestroyComponent(ChunkComponent);   // Components 배열을 바꾸므로 복사본으로 돈다

	ChunkComponents.Empty();
}

void ALandscape::GetLOD0Geometry(TArray<FVector>& OutVertices, TArray<uint32>& OutIndices) const
{
	const FLandscapeCoordinates Coords = GetCoordinates();
	GetLOD0GeometryInRegion(0, 0, Coords.SizeX - 1, Coords.SizeY - 1, OutVertices, OutIndices);
}

void ALandscape::GetLOD0GeometryInRegion(int32 MinX, int32 MinY, int32 MaxX, int32 MaxY,
	TArray<FVector>& OutVertices, TArray<uint32>& OutIndices) const
{
	OutVertices.Empty();
	OutIndices.Empty();
	if (!HasHeightData())
		return;

	// 멤버 Coordinates가 아니라 GetCoordinates()를 쓴다. Origin이 현재 액터 위치로 채워진 사본이다.
	const FLandscapeCoordinates Coords = GetCoordinates();
	MinX = std::max(MinX, 0);
	MinY = std::max(MinY, 0);
	MaxX = std::min(MaxX, Coords.SizeX - 1);
	MaxY = std::min(MaxY, Coords.SizeY - 1);
	if (MaxX <= MinX || MaxY <= MinY)
		return;

	// 정점: 범위 안 샘플마다 하나. 정점 번호는 범위 안에서 행 우선 (전체 범위면 SampleIndex와 같다).
	const int32 Width = MaxX - MinX + 1;
	const int32 Height = MaxY - MinY + 1;
	const auto Local = [Width, MinX, MinY](int32 X, int32 Y) { return static_cast<uint32>((Y - MinY) * Width + (X - MinX)); };
	OutVertices.SetNum(Width * Height);
	for (int32 Y = MinY; Y <= MaxY; ++Y)
	{
		for (int32 X = MinX; X <= MaxX; ++X)
		{
			OutVertices[Local(X, Y)] = Coords.GridToWorld(X, Y, Heights[Coords.SampleIndex(X, Y)]);
		}
	}

	OutIndices.Reserve(static_cast<uint32>((Width - 1) * (Height - 1) * 6));
	for (int32 Y = MinY; Y < MaxY; ++Y)
	{
		for (int32 X = MinX; X < MaxX; ++X)
		{
			AppendTerrainQuadIndices(OutIndices,
				Local(X, Y),            // LeftDown
				Local(X + 1, Y),        // RightDown
				Local(X, Y + 1),        // LeftUp
				Local(X + 1, Y + 1));   // RightUp
		}
	}
}

void ALandscape::RebuildChunksInRegion(int32 MinX, int32 MinY, int32 MaxX, int32 MaxY)
{
	if (!HasHeightData() || Chunks.IsEmpty() || !FRenderDevice::Get())
		return;

	const int32 Quads = Coordinates.ChunkQuads;
	const int32 CountX = Coordinates.GetChunkCountX();
	const int32 CountY = Coordinates.GetChunkCountY();
	if (Quads <= 0 || CountX * CountY != Chunks.Num())
		return;

	// 노멀은 이웃 샘플로 계산하므로 1칸 넓힌다. 청크 경계의 샘플은 양쪽 청크가 같이 쓴다.
	MinX = std::max(MinX - 1, 0);
	MinY = std::max(MinY - 1, 0);
	MaxX = std::min(MaxX + 1, Coordinates.SizeX - 1);
	MaxY = std::min(MaxY + 1, Coordinates.SizeY - 1);
	const int32 ChunkMinX = std::max(0, (MinX - 1) / Quads);
	const int32 ChunkMinY = std::max(0, (MinY - 1) / Quads);
	const int32 ChunkMaxX = std::min(CountX - 1, MaxX / Quads);
	const int32 ChunkMaxY = std::min(CountY - 1, MaxY / Quads);

	for (int32 ChunkY = ChunkMinY; ChunkY <= ChunkMaxY; ++ChunkY)
	{
		for (int32 ChunkX = ChunkMinX; ChunkX <= ChunkMaxX; ++ChunkX)
		{
			const int32 ChunkIndex = ChunkY * CountX + ChunkX;
			BuildChunk(ChunkX, ChunkY, Chunks[ChunkIndex]);
			// 바뀐 청크만 BVH 바운드를 갱신한다
			if (ChunkIndex < ChunkComponents.Num() && ChunkComponents[ChunkIndex])
				ChunkComponents[ChunkIndex]->OnTransformDirty();
		}
	}

	// 지형 전체 바운드의 높이도 청크 바운드에서 다시 모은다 (컬링·선택이 쓴다)
	const float PrevMinZ = LocalBounds.Min.Z;
	const float PrevMaxZ = LocalBounds.Max.Z;
	float MinZ = FLT_MAX;
	float MaxZ = -FLT_MAX;
	for (const FLandscapeChunk& Chunk : Chunks)
	{
		MinZ = std::min(MinZ, Chunk.Bounds.Min.Z);
		MaxZ = std::max(MaxZ, Chunk.Bounds.Max.Z);
	}
	LocalBounds.Min.Z = MinZ;
	LocalBounds.Max.Z = MaxZ;
	bViewLODsValid = false;   // 박스 높이가 바뀌면 LOD 거리도 바뀐다

	// 그림자는 캐시된다 (r.Shadow.CacheWholeSceneShadows). 고친 범위를 알려 주지 않으면 옛 지형 모양의 그림자가 남아
	// 솟은 자리가 통째로 그늘져 보인다. 높이는 고치기 전·후를 모두 덮게 잡는다.
	if (UWorld* World = GetWorld())
	{
		const FVector Location = GetActorLocation();
		const float Cell = Coordinates.GetWorldCellSize();
		const FVector BoxMin(Location.X + MinX * Cell, Location.Y + MinY * Cell, Location.Z + std::min(PrevMinZ, MinZ));
		const FVector BoxMax(Location.X + MaxX * Cell, Location.Y + MaxY * Cell, Location.Z + std::max(PrevMaxZ, MaxZ));
		World->GetScene().InvalidateShadowsInBounds(FAABB{ (BoxMin + BoxMax) * 0.5f, (BoxMax - BoxMin) * 0.5f });
	}
}

void ALandscape::OnHeightEditFinished()
{
	if (CollisionComponent)
		CollisionComponent->RecreatePhysicsState();
}

bool ALandscape::SaveHeightmapIfModified(FString& OutError)
{
	if (!bHeightsModified || !HasHeightData())
		return true;
	if (!FHeightmapExporter::Export(HeightmapPath, Coordinates.SizeX, Coordinates.SizeY, Heights, OutError))
		return false;
	bHeightsModified = false;
	HTR_LOG(Info, "[Terrain] {}: saved heightmap '{}'", GetName(), HeightmapPath);
	return true;
}

bool ALandscape::InitializeLandscape(const FString& InHeightmapPath, const FLandscapeCoordinates& InCoordinates, const FString& InSplatMap)
{
	HeightmapPath = InHeightmapPath;
	Coordinates = InCoordinates;
	Material.SplatMap = InSplatMap;
	if (!LoadHeightmap())
		return false;
	BuildRenderResources();   // 서브시스템 등록도 여기서 한다
	if (CollisionComponent)
		CollisionComponent->RecreatePhysicsState();
	return true;
}

bool ALandscape::BeginSplatEdit(FString& OutError)
{
	if (!HasHeightData() || !TerrainMaterial.IsLoaded())
	{
		OutError = "terrain material is not loaded";
		return false;
	}
	if (TerrainMaterial.IsSplatEditable())
		return true;

	if (Material.SplatMap.empty())
	{
		// 하이트맵 옆에 "<하이트맵 이름>_Splat.png". 이미 있으면 _1, _2 ... (다른 지형의 파일을 덮어쓰지 않게)
		const std::filesystem::path HeightPath = FPaths::FromUtf8(HeightmapPath);
		const std::filesystem::path Folder = HeightPath.parent_path();
		const FString Stem = FPaths::ToUtf8(HeightPath.stem());
		FString Candidate;
		for (int32 Suffix = 0; Suffix < 100; ++Suffix)
		{
			const FString Name = Suffix == 0 ? std::format("{}_Splat.png", Stem) : std::format("{}_Splat_{}.png", Stem, Suffix);
			FString Path = FPaths::ToUtf8(Folder / FPaths::FromUtf8(Name));
			std::replace(Path.begin(), Path.end(), '\\', '/');
			if (!std::filesystem::exists(FPaths::FromUtf8(FPaths::ResolveEngineResourcePath(Path))))
			{
				Candidate = Path;
				break;
			}
		}
		if (Candidate.empty())
		{
			OutError = "cannot choose a SplatMap file name";
			return false;
		}

		// 흰색 = 네 레이어 같은 비율. 셰이더가 가중치 합으로 나누므로 지금까지(SplatMap 없음)와 같은 모습에서 시작한다
		TArray<uint8> White;
		White.SetNum(Coordinates.SizeX * Coordinates.SizeY * 4);
		std::fill(White.begin(), White.end(), static_cast<uint8>(255));
		if (!FHeightmapExporter::ExportRGBA8Png(FPaths::ResolveEngineResourcePath(Candidate), Coordinates.SizeX, Coordinates.SizeY, White, OutError))
			return false;
		Material.SplatMap = Candidate;
		TerrainMaterial.Load(Material);
		HTR_LOG(Info, "[Terrain] {}: created SplatMap '{}' (save the scene to keep the reference)", GetName(), Candidate);
	}

	return TerrainMaterial.BeginSplatEdit(Material.SplatMap, OutError);
}

TArray<uint8>* ALandscape::GetSplatPixels(int32& OutWidth, int32& OutHeight)
{
	if (!TerrainMaterial.IsSplatEditable())
		return nullptr;
	OutWidth = TerrainMaterial.GetSplatWidth();
	OutHeight = TerrainMaterial.GetSplatHeight();
	return &TerrainMaterial.GetSplatPixels();
}

float ALandscape::GetSplatTravelCost(int32 Layer) const
{
	if (Layer < 0 || Layer >= TerrainShaderSlot::LayerCount)
	{
		return 1.0f;
	}

	const float Costs[TerrainShaderSlot::LayerCount] = { Layer0TravelCost, Layer1TravelCost, Layer2TravelCost, Layer3TravelCost };
	const float Cost = Costs[Layer];
	return std::isfinite(Cost) && Cost >= 1.0f ? Cost : 1.0f;
}

bool ALandscape::SaveSplatMapIfModified(FString& OutError)
{
	if (!bSplatModified)
		return true;
	if (!TerrainMaterial.IsSplatEditable())
	{
		// 그 사이 SplatMap 경로를 바꿔 칠한 내용을 들고 있지 않다
		bSplatModified = false;
		return true;
	}
	if (!FHeightmapExporter::ExportRGBA8Png(FPaths::ResolveEngineResourcePath(Material.SplatMap),
		TerrainMaterial.GetSplatWidth(), TerrainMaterial.GetSplatHeight(), TerrainMaterial.GetSplatPixels(), OutError))
		return false;
	bSplatModified = false;
	HTR_LOG(Info, "[Terrain] {}: saved SplatMap '{}'", GetName(), Material.SplatMap);
	return true;
}

bool ALandscape::LineTraceChunkLocal(int32 ChunkIndex, const FRay& LocalRay, float& InOutNearestT) const
{
	if (!HasHeightData() || ChunkIndex < 0 || ChunkIndex >= Chunks.Num())
		return false;

	// 정점 위치는 BuildChunk와 똑같이 멤버 Coordinates(Origin 0)로 만든다 = 액터 로컬
	const FLandscapeCoordinates& Coords = Coordinates;
	const int32 Quads = Coords.ChunkQuads;
	const FLandscapeChunk& Chunk = Chunks[ChunkIndex];

	// 평평한 청크는 Z 두께가 0이라 살짝 늘려서 박스 판정이 빠지지 않게 한다
	FVector BoxMin = Chunk.Bounds.Min;
	FVector BoxMax = Chunk.Bounds.Max;
	BoxMin.Z -= 0.01f;
	BoxMax.Z += 0.01f;

	float BoxT = 0.0f;
	if (!RayIntersectsAABB(FPreparedRay(LocalRay), BoxMin, BoxMax, BoxT) || BoxT >= InOutNearestT)
		return false;

	const int32 BaseX = Chunk.ChunkX * Quads;
	const int32 BaseY = Chunk.ChunkY * Quads;
	auto Vertex = [&](int32 X, int32 Y)
	{
		return Coords.GridToWorld(X, Y, Heights[Coords.SampleIndex(X, Y)]);
	};

	// [B] 청크의 모든 쿼드(64×64×2 삼각형)를 보지 않고, 레이가 이 청크 박스 안에서 지나가는 XY 범위의 쿼드만 본다.
	// 위에서 아래로 쏘는 레이(Foliage 배치·브러시, 법선 샘플)는 쿼드 1개만 보면 된다.
	int32 MinX = BaseX, MaxX = BaseX + Quads - 1;
	int32 MinY = BaseY, MaxY = BaseY + Quads - 1;
	{
		const float O[3] = { LocalRay.Origin.X, LocalRay.Origin.Y, LocalRay.Origin.Z };
		const float D[3] = { LocalRay.Direction.X, LocalRay.Direction.Y, LocalRay.Direction.Z };
		const float BMin[3] = { BoxMin.X, BoxMin.Y, BoxMin.Z };
		const float BMax[3] = { BoxMax.X, BoxMax.Y, BoxMax.Z };
		float TEnter = 0.0f, TExit = InOutNearestT;
		bool bInside = true;
		for (int32 Axis = 0; Axis < 3 && bInside; ++Axis)
		{
			if (std::fabs(D[Axis]) < 1e-12f)
				continue;   // 이 축으로 평행하면 박스 판정(위)이 이미 걸렀다
			float T0 = (BMin[Axis] - O[Axis]) / D[Axis];
			float T1 = (BMax[Axis] - O[Axis]) / D[Axis];
			if (T0 > T1)
				std::swap(T0, T1);
			TEnter = std::max(TEnter, T0);
			TExit = std::min(TExit, T1);
			bInside = TEnter <= TExit;
		}
		if (!bInside)
			return false;
		const float Cell = Coords.GetWorldCellSize();
		const float AX = (O[0] + D[0] * TEnter - Coords.Origin.X) / Cell;
		const float AY = (O[1] + D[1] * TEnter - Coords.Origin.Y) / Cell;
		const float BX = (O[0] + D[0] * TExit - Coords.Origin.X) / Cell;
		const float BY = (O[1] + D[1] * TExit - Coords.Origin.Y) / Cell;
		// 경계에 걸친 쿼드를 놓치지 않게 한 칸씩 넓힌다
		MinX = std::max(MinX, static_cast<int32>(std::floor(std::min(AX, BX))) - 1);
		MaxX = std::min(MaxX, static_cast<int32>(std::floor(std::max(AX, BX))) + 1);
		MinY = std::max(MinY, static_cast<int32>(std::floor(std::min(AY, BY))) - 1);
		MaxY = std::min(MaxY, static_cast<int32>(std::floor(std::max(AY, BY))) + 1);
	}

	bool bHit = false;
	for (int32 Y = MinY; Y <= MaxY; ++Y)
	{
		for (int32 X = MinX; X <= MaxX; ++X)
		{
			const FVector LeftDown = Vertex(X, Y);
			const FVector RightDown = Vertex(X + 1, Y);
			const FVector LeftUp = Vertex(X, Y + 1);
			const FVector RightUp = Vertex(X + 1, Y + 1);

			// AppendTerrainQuadIndices와 같은 대각선(LeftDown–RightUp)으로 나눈다
			float T = 0.0f;
			if (RayIntersectsTriangle(LocalRay, LeftDown, RightDown, RightUp, T) && T < InOutNearestT)
			{
				InOutNearestT = T;
				bHit = true;
			}
			if (RayIntersectsTriangle(LocalRay, LeftDown, RightUp, LeftUp, T) && T < InOutNearestT)
			{
				InOutNearestT = T;
				bHit = true;
			}
		}
	}
	return bHit;
}

bool ALandscape::LineTraceLocal(const FRay& LocalRay, float& InOutNearestT) const
{
	// B의 브러시처럼 지형 전체를 대상으로 할 때. 렌더 피킹은 BVH가 맞은 청크 컴포넌트만 LineTraceChunkLocal을 부른다
	bool bHit = false;
	for (int32 ChunkIndex = 0; ChunkIndex < Chunks.Num(); ++ChunkIndex)
		bHit |= LineTraceChunkLocal(ChunkIndex, LocalRay, InOutNearestT);
	return bHit;
}

void ALandscape::Release()
{
	DestroyChunkComponents();
	Chunks.Empty();
	SharedIndexBuffer.reset();
	IndexRanges.Empty();
	LODCount = 0;
	ChunkLODs.Empty();
	bViewLODsValid = false;
	ChunkVisible.Empty();
	VisibleChunkCount = 0;
	TerrainMaterial.Release();
}

FBox ALandscape::GetWorldBounds() const
{
	const FVector Location = GetActorLocation();
	return FBox{ LocalBounds.Min + Location, LocalBounds.Max + Location };
}

FBox ALandscape::GetChunkWorldBounds(int32 ChunkIndex) const
{
	if (ChunkIndex < 0 || ChunkIndex >= Chunks.Num())
	{
		return FBox{};
	}

	const FVector Location = GetActorLocation();
	const FBox& ChunkLocalBounds = Chunks[ChunkIndex].Bounds;
	return FBox{ ChunkLocalBounds.Min + Location, ChunkLocalBounds.Max + Location };

}

bool ALandscape::BuildRenderResources()
{
	Release();
	if (!HasHeightData())
	{
		return (false);
	}

	FRenderDevice* Device = FRenderDevice::Get();
	if (!Device)
	{
		return (false);
	}

	const int32 Quads = Coordinates.ChunkQuads;

	// LOD 수: 64 → 32 → 16 → 8 쿼드 (ChunkQuads는 2^n, 계약). 과제 요구에 맞춰 TerrainMaxLODCount개까지만 만든다
	LODCount = 0;
	for (int32 Q = Quads; Q >= 1 && LODCount < TerrainMaxLODCount; Q >>= 1)
		++LODCount;
	const int32 MaxLOD = LODCount - 1;

	// 공유 IB. 모든 (LOD, 이웃 마스크) 패턴을 [LOD][Mask] 순서로 이어 붙인다.
	// 청크 로컬 번호(LY * VertsPerSide + LX) 기준이라 모든 청크가 같이 쓴다.
	TArray<uint32> Indices;
	IndexRanges.SetNum(LODCount * static_cast<int32>(TerrainEdgeMaskCount));
	for (int32 LOD = 0; LOD < LODCount; ++LOD)
	{
		const int32 Step = 1 << LOD;          // 이 LOD가 건너뛰는 정점 간격
		const int32 CoarseStep = Step * 2;    // 한 단계 거친 이웃의 간격

		for (uint32 Mask = 0; Mask < TerrainEdgeMaskCount; ++Mask)
		{
			// 가장 거친 LOD는 더 거친 이웃이 없다. 스냅하면 모서리 정점이 망가지므로 마스크를 무시한다.
			const uint32 EdgeMask = (LOD == MaxLOD) ? 0u : Mask;

			// Stitching: 거친 이웃 쪽 모서리의 홀수 정점을 바로 앞(작은 좌표) 짝수 정점으로 스냅한다.
			// 그 정점을 쓰던 삼각형 하나는 넓이 0이 되고 옆 삼각형이 늘어나 자리를 덮는다.
			// 대각선이 LeftDown-RightUp(AppendTerrainQuadIndices)일 때 네 모서리 모두 틈 없이 덮인다.
			auto Vertex = [&](int32 X, int32 Y) -> uint32
			{
				if (Y == 0     && (EdgeMask & TerrainEdge_South) && X % CoarseStep != 0) X -= Step;
				if (Y == Quads && (EdgeMask & TerrainEdge_North) && X % CoarseStep != 0) X -= Step;
				if (X == 0     && (EdgeMask & TerrainEdge_West)  && Y % CoarseStep != 0) Y -= Step;
				if (X == Quads && (EdgeMask & TerrainEdge_East)  && Y % CoarseStep != 0) Y -= Step;
				return static_cast<uint32>(Coordinates.ChunkVertexIndex(X, Y));
			};

			FLandscapeIndexRange& Range = IndexRanges[LOD * static_cast<int32>(TerrainEdgeMaskCount) + static_cast<int32>(Mask)];
			Range.Start = static_cast<uint32>(Indices.Num());
			for (int32 Y = 0; Y < Quads; Y += Step)
			{
				for (int32 X = 0; X < Quads; X += Step)
				{
					AppendTerrainQuadIndices(Indices,
						Vertex(X, Y),                 // LeftDown
						Vertex(X + Step, Y),          // RightDown
						Vertex(X, Y + Step),          // LeftUp
						Vertex(X + Step, Y + Step));  // RightUp
				}
			}
			Range.Count = static_cast<uint32>(Indices.Num()) - Range.Start;
		}
	}
	SharedIndexBuffer = Device->CreateStaticIndexBuffer(Indices.GetData(), Indices.Num());
	
	const int32 ChunkCountX = Coordinates.GetChunkCountX();
	const int32 ChunkCountY = Coordinates.GetChunkCountY();
	Chunks.Reserve(static_cast<uint32>(ChunkCountX * ChunkCountY));
	for (int32 ChunkY = 0; ChunkY < ChunkCountY; ++ChunkY)
	{
		for (int32 ChunkX = 0; ChunkX < ChunkCountX; ++ChunkX)
		{
			BuildChunk(ChunkX, ChunkY, Chunks.AddDefaulted_GetRef());
		}
	}

	ChunkVisible.SetNum(Chunks.Num());
	ResetChunkVisibility();
	CreateChunkComponents();

	// [B] 청크와 같은 수명으로 Splat 머티리얼을 읽는다. 실패해도 지형은 DefaultMaterial로 그려진다
	TerrainMaterial.Load(Material);

	// 서브시스템에 등록한다. 레벨 로드, Landscape 모드 New, 디테일 창에서 하이트맵 지정이 모두 여기를 지난다.
	// 등록이 없으면 Chunk Bounds·Stat·NavMesh·충돌이 이 지형을 찾지 못한다. 이미 다른 지형이 있으면 바꾸지 않는다
	if (UWorld* World = GetWorld())
		if (FLandscapeSubsystem* Subsystem = World->GetSubsystem<FLandscapeSubsystem>())
			Subsystem->RegisterTerrain(this);

	HTR_LOG(Info, "[Terrain] {}: built {} chunk(s), {} indices", GetName(), Chunks.Num(), Indices.Num());
	return true;
}

static FVector4 ComputeMorphTarget(const FLandscapeCoordinates& Coords, const TArray<uint16>& Heights,
	int32 X, int32 Y, float PositionZ)
{
	const uint32 Bits = static_cast<uint32>(X | Y);
	if (Bits == 0)
		return FVector4(0.0f, 0.0f, 0.0f, 0.0f);   // 원점 모서리는 어느 LOD에서도 남는다
	int32 Step = 1;
	while ((Bits & static_cast<uint32>(Step)) == 0)
		Step <<= 1;                                  // Step = 2^L

	const int32 DX = ((X / Step) & 1) ? Step : 0;   // 둘 다 홀수면 대각선 (-s,-s) ~ (+s,+s)
	const int32 DY = ((Y / Step) & 1) ? Step : 0;
	const int32 AX = X - DX, AY = Y - DY, BX = X + DX, BY = Y + DY;
	if (AX < 0 || AY < 0 || BX >= Coords.SizeX || BY >= Coords.SizeY)
		return FVector4(0.0f, 0.0f, 0.0f, 0.0f);

	const float ZA = Coords.GridToWorld(AX, AY, Heights[Coords.SampleIndex(AX, AY)]).Z;
	const float ZB = Coords.GridToWorld(BX, BY, Heights[Coords.SampleIndex(BX, BY)]).Z;
	const FVector N = (Coords.ComputeNormal(Heights, AX, AY) + Coords.ComputeNormal(Heights, BX, BY))
		.GetSafeNormal(SMALL_NUMBER, FVector(0.0f, 0.0f, 1.0f));
	return FVector4((ZA + ZB) * 0.5f - PositionZ, N.X, N.Y, N.Z);
}

void ALandscape::BuildChunk(int32 ChunkX, int32 ChunkY, FLandscapeChunk& OutChunk)
{
	const FLandscapeCoordinates& Coords = Coordinates;
	const int32 Quads = Coords.ChunkQuads;
	const int32 VertsPerSide = Coords.GetChunkVertsPerSide();
	const float InverseU = 1.0f / static_cast<float>(Coords.SizeX - 1);
	const float InverseV = 1.0f / static_cast<float>(Coords.SizeY - 1);

	TArray<FVertex> Vertices;
	Vertices.SetNum(static_cast<uint32>(VertsPerSide * VertsPerSide));
	float MinZ = FLT_MAX;
	float MaxZ = -FLT_MAX;

	for (int32 LocalY = 0; LocalY < VertsPerSide; ++LocalY)
	{
		for (int32 LocalX = 0; LocalX < VertsPerSide; ++LocalX)
		{
			const int32 GridX = ChunkX * Quads + LocalX;
			const int32 GridY = ChunkY * Quads + LocalY;

			FVertex& Vertex = Vertices[Coords.ChunkVertexIndex(LocalX, LocalY)];
			Vertex.Position = Coords.GridToWorld(GridX, GridY, Heights[Coords.SampleIndex(GridX, GridY)]);
			Vertex.Normal = Coords.ComputeNormal(Heights, GridX, GridY);
			Vertex.UV = FVector2(GridX * InverseU, GridY * InverseV);
			// Tangent(+X)는 FVertex 기본값. Color는 지형이 색으로 쓰지 않아 LOD 모핑 목표를 싣는다.
			// 청크 테두리 정점은 모핑하지 않는다. 이웃 청크(다른 LOD일 수 있다)도 같은 정점을 그리는데,
			// 한쪽만 옮기면 경계가 어긋나 틈이 생긴다. Stitching은 거친 쪽 경계가 원래 위치라는 전제다.
			const bool bBorder = LocalX == 0 || LocalY == 0 || LocalX == Quads || LocalY == Quads;
			Vertex.Color = bBorder ? FVector4(0.0f, 0.0f, 0.0f, 0.0f)
				: ComputeMorphTarget(Coords, Heights, GridX, GridY, Vertex.Position.Z);

			MinZ = std::min(MinZ, Vertex.Position.Z);
			MaxZ = std::max(MaxZ, Vertex.Position.Z);
		}
	}

	OutChunk.ChunkX = ChunkX;
	OutChunk.ChunkY = ChunkY;
	OutChunk.VertexBuffer = FRenderDevice::Get()->CreateStaticVertexBuffer(
		Vertices.GetData(), sizeof(FVertex) * Vertices.Num(), sizeof(FVertex));
	OutChunk.VertexFactory.Init(OutChunk.VertexBuffer.get(), SharedIndexBuffer.get());

	const float Cell = Coords.GetWorldCellSize();
	OutChunk.Bounds.Min = FVector(ChunkX * Quads * Cell, ChunkY * Quads * Cell, MinZ);
	OutChunk.Bounds.Max = FVector((ChunkX + 1) * Quads * Cell, (ChunkY + 1) * Quads * Cell, MaxZ);
}

int32 ALandscape::GetChunkLOD(int32 ChunkIndex) const
{
	// 마지막으로 그린 뷰에서 고른 LOD (B의 LOD 컬러, 그림자 패스)
	return (ChunkIndex >= 0 && ChunkIndex < ChunkLODs.Num()) ? ChunkLODs[ChunkIndex] : 0;
}

void ALandscape::PrepareViewLODs(const FViewContext& View)
{
	// 청크 컴포넌트들이 같은 뷰에서 차례로 부른다. 처음 하나만 계산하고 나머지는 표를 읽는다
	const bool bSameView = bViewLODsValid
		&& LODViewIndex == View.ViewIndex && LODViewKey == View.ViewStateKey
		&& LODCameraPosition.X == View.CameraPosition.X
		&& LODCameraPosition.Y == View.CameraPosition.Y
		&& LODCameraPosition.Z == View.CameraPosition.Z;
	if (bSameView)
		return;

	bViewLODsValid = true;
	LODViewIndex = View.ViewIndex;
	LODViewKey = View.ViewStateKey;
	LODCameraPosition = View.CameraPosition;
	// 화면 밖 청크도 계산한다. 보이는 청크의 모서리 마스크가 이웃 LOD를 읽기 때문
	UpdateChunkLODs(View.CameraPosition);
	// 뷰가 바뀌면 그린 청크도 새로 센다 (뷰포트가 여럿이면 마지막 뷰 기준)
	ResetChunkVisibility();

	// LOD 모핑 기준: 청크 LOD를 고른 것과 같은 카메라·거리 규칙 (LOD0Distance × 2^LOD).
	// 뷰마다 수집 직후 그 뷰를 그리므로, 여기서 넣은 카메라가 이번 뷰의 그리기에 쓰인다
	const FLandscapeCoordinates Coords = GetCoordinates();
	FLandscapeMorphView Morph;
	Morph.bEnabled = bEnableMorphing && LODCount > 1;
	Morph.CameraPosition = View.CameraPosition;
	Morph.LOD0Distance = static_cast<float>(Coords.ChunkQuads) * Coords.GetWorldCellSize() * LODDistanceScale;
	Morph.Range = LODMorphRange;
	Morph.MaxLOD = std::max(LODCount - 1, 0);
	Morph.GridSizeX = Coords.SizeX - 1;
	Morph.GridSizeY = Coords.SizeY - 1;
	TerrainMaterial.SetMorphView(Morph);
}

void ALandscape::UpdateChunkLODs(const FVector& CameraPosition)
{
	const int32 ChunkCount = Chunks.Num();
	const FLandscapeCoordinates Coords = GetCoordinates();
	const int32 CountX = Coords.GetChunkCountX();
	const int32 CountY = Coords.GetChunkCountY();
	const int32 MaxLOD = std::max(LODCount - 1, 0);
	const float LOD0Distance = static_cast<float>(Coords.ChunkQuads) * Coords.GetWorldCellSize() * LODDistanceScale;

	ChunkLODs.SetNum(ChunkCount);

	// 1) 카메라에서 청크 AABB까지 가장 가까운 거리로 LOD를 고른다.
	//    중심 거리를 쓰면 카메라 바로 밑의 큰 청크가 멀다고 판정돼 거칠어진다.
	for (int32 ChunkIndex = 0; ChunkIndex < ChunkCount; ++ChunkIndex)
	{
		const FBox Box = GetChunkWorldBounds(ChunkIndex);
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

uint32 ALandscape::ComputeEdgeMask(int32 ChunkIndex) const
{
	const int32 CountX = Coordinates.GetChunkCountX();
	const int32 CountY = Coordinates.GetChunkCountY();
	if (CountX <= 0 || CountX * CountY != ChunkLODs.Num() || ChunkIndex < 0 || ChunkIndex >= ChunkLODs.Num())
		return 0;   // LOD 표가 없으면(메인 뷰가 아직 안 그림) 모서리 처리 없음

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
	if (IsCoarser(ChunkX, ChunkY + 1)) Mask |= TerrainEdge_North;
	if (IsCoarser(ChunkX + 1, ChunkY)) Mask |= TerrainEdge_East;
	if (IsCoarser(ChunkX, ChunkY - 1)) Mask |= TerrainEdge_South;
	if (IsCoarser(ChunkX - 1, ChunkY)) Mask |= TerrainEdge_West;
	return Mask;
}

void ALandscape::MarkChunkVisible(int32 ChunkIndex)
{
	// 같은 뷰에서 두 번 불려도 한 번만 센다
	if (ChunkIndex >= 0 && ChunkIndex < ChunkVisible.Num() && !ChunkVisible[ChunkIndex])
	{
		ChunkVisible[ChunkIndex] = 1;
		++VisibleChunkCount;
	}
}

bool ALandscape::IsChunkVisible(int32 ChunkIndex) const
{
	return ChunkIndex >= 0 && ChunkIndex < ChunkVisible.Num() && ChunkVisible[ChunkIndex] != 0;
}

void ALandscape::ResetChunkVisibility()
{
	VisibleChunkCount = 0;
	for (int32 ChunkIndex = 0; ChunkIndex < ChunkVisible.Num(); ++ChunkIndex)
		ChunkVisible[ChunkIndex] = 0;
}

bool ALandscape::HasHeightData() const
{
	return Heights.Num() > 0 && Heights.Num() == Coordinates.SizeX * Coordinates.SizeY;
}

bool ALandscape::LoadHeightmap()
{
	Heights.Empty();
	bHeightsModified = false;   // 파일에서 다시 읽으면 저장 안 된 편집은 버려진다

	FHeightmapImportData Data;
	FString Error;
	if (!FHeightmapImporter::Import(HeightmapPath, Coordinates.SizeX, Coordinates.SizeY, Data, Error))
	{
		HTR_LOG(Error, "[Terrain] {}: failed to load '{}': {}", GetName(), HeightmapPath, Error);
		return false;
	}

	if (!FHeightmapImporter::ValidateSize(Data.SizeX, Data.SizeY, Coordinates.ChunkQuads, Error))
	{
		HTR_LOG(Error, "[Terrain] {}: invalid heightmap '{}': {}", GetName(), HeightmapPath, Error);
		return false;
	}

	if (Data.SizeX != Coordinates.SizeX || Data.SizeY != Coordinates.SizeY)
	{
		HTR_LOG(Warning, "[Terrain] {}: size {}x{} -> {}x{} (taken from file)",
			GetName(), Coordinates.SizeX, Coordinates.SizeY, Data.SizeX, Data.SizeY);
		Coordinates.SizeX = Data.SizeX;
		Coordinates.SizeY = Data.SizeY;
	}

	Heights = std::move(Data.Heights);
	UpdateLocalBoundsFromHeights();
	HTR_LOG(Info, "[Terrain] {}: loaded '{}' ({}x{})", GetName(), HeightmapPath, Coordinates.SizeX, Coordinates.SizeY);
	return true;
}

bool ALandscape::CopyHeightmapForPlay(const ALandscape& Source)
{
	if (!Source.HasHeightData() || HeightmapPath != Source.HeightmapPath ||
		Coordinates.SizeX != Source.Coordinates.SizeX || Coordinates.SizeY != Source.Coordinates.SizeY)
	{
		return false;
	}

	Heights = Source.Heights;
	UpdateLocalBoundsFromHeights();
	return true;
}

bool ALandscape::CopySplatForPlay(const ALandscape& Source)
{
	return Material.SplatMap == Source.Material.SplatMap && TerrainMaterial.CopySplatForPlay(Source.TerrainMaterial, Material.SplatMap);
}

void ALandscape::UpdateLocalBoundsFromHeights()
{
	uint16 MinRaw = UINT16_MAX;
	uint16 MaxRaw = 0;

	for (uint16 Raw : Heights)
	{
		MinRaw = std::min(MinRaw, Raw);
		MaxRaw = std::max(MaxRaw, Raw);
	}

	const float Cell = Coordinates.GetWorldCellSize();
	LocalBounds.Min = FVector(0.0f, 0.0f, Coordinates.DecodeHeight(MinRaw));
	LocalBounds.Max = FVector((Coordinates.SizeX - 1) * Cell, (Coordinates.SizeY - 1) * Cell, Coordinates.DecodeHeight(MaxRaw));
}

void ALandscape::PostEditChangeProperty(const FProperty& Property)
{
	Super::PostEditChangeProperty(Property);
	// LODDistanceScale·Coordinates 등 무엇이 바뀌든 LOD 표는 다음 Submit에서 다시 계산한다
	// (카메라가 그대로면 PrepareViewLODs의 캐시 키가 같아 계산을 건너뛰기 때문)
	bViewLODsValid = false;

	if (Property.Name == "bCastShadow")
		UpdateChunkSharedProperties();

	if (Property.Name == "HeightmapPath" || Property.Name == "Coordinates")
	{
		if (LoadHeightmap())
		{
			BuildRenderResources();
		}
		else
		{
			Release();
		}
		if (CollisionComponent)
			CollisionComponent->RecreatePhysicsState();

		// [B] 높이맵이나 크기가 통째로 바뀌었으니 NavMesh도 다시 만든다. 지형 범위가 바뀔 수 있어 타일 일부가 아니라 전체를 다시 빌드한다.
		// 이미 NavMesh가 있는 레벨만 (한 번도 빌드하지 않은 레벨은 Build Navigation을 누를 때까지 둔다. 조각 후 타일 재빌드와 같은 규칙)
		UWorld* World = GetWorld();
		FNavigationSubsystem* Navigation = World ? World->GetSubsystem<FNavigationSubsystem>() : nullptr;
		if (Navigation && Navigation->GetDebugGeometry())
			Navigation->BuildNavigation();
	}
	// [B] 텍스처 경로만 바뀌었으면 청크는 그대로 두고 머티리얼만 다시 읽는다
	else if (Property.Name == "Material" && HasHeightData())
	{
		TerrainMaterial.Load(Material);
	}
}

FLandscapeIndexRange ALandscape::GetIndexRange(int32 LOD, uint32 EdgeMask) const
{
	const int32 Index = LOD * static_cast<int32>(TerrainEdgeMaskCount) + static_cast<int32>(EdgeMask);

	if (LOD < 0 || LOD >= LODCount || EdgeMask >= TerrainEdgeMaskCount)
	{
		return IndexRanges.Num() > 0 ? IndexRanges[0] : FLandscapeIndexRange{};
	}

	return IndexRanges[Index];
}

uint64 ALandscape::GetGPUBytes() const
{
	uint64 Bytes = 0;
	for (const FLandscapeChunk& Chunk : Chunks)
	{
		if (Chunk.VertexBuffer)
			Bytes += Chunk.VertexBuffer->GetBufferSize();
	}
	if (SharedIndexBuffer)
		Bytes += SharedIndexBuffer->GetBufferSize();
	// [B] Splat 머티리얼의 상수 버퍼. 텍스처는 에셋 매니저 소유라 세지 않는다
	Bytes += TerrainMaterial.GetGPUBytes();
	return Bytes;
}
