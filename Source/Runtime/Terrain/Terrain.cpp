#include "EnginePCH.h"
#include "Terrain/Terrain.h"
#include "Terrain/TerrainComponent.h"
#include "Terrain/HeightmapImporter.h"
#include "Terrain/HeightmapExporter.h"
#include "Components/TerrainCollisionComponent.h"
#include "Render/RenderDevice.h"
#include "Terrain/TerrainSubsystem.h"
#include "Engine/World.h"
#include "Collision/Ray.h"
#include "Math/Frustum.h"
#include "Core/Misc/Paths.h"

#include <filesystem>
#include <format>

ATerrain::ATerrain()
{
	TerrainComponent = CreateDefaultSubobject<UTerrainComponent>("TerrainComponent");
	TerrainComponent->SetupAttachment(GetRootComponent());

	CollisionComponent = CreateDefaultSubobject<UTerrainCollisionComponent>("CollisionComponent");
	CollisionComponent->SetupAttachment(GetRootComponent());
}

ATerrain::~ATerrain()
{
	if (UWorld* World = GetWorld())
	{
		if (FTerrainSubsystem* Subsystem = World->GetSubsystem<FTerrainSubsystem>())
			Subsystem->OnTerrainDestroyed(this);
	}
}

void ATerrain::GetLOD0Geometry(TArray<FVector>& OutVertices, TArray<uint32>& OutIndices) const
{
	const FTerrainCoordinates Coords = GetCoordinates();
	GetLOD0GeometryInRegion(0, 0, Coords.SizeX - 1, Coords.SizeY - 1, OutVertices, OutIndices);
}

void ATerrain::GetLOD0GeometryInRegion(int32 MinX, int32 MinY, int32 MaxX, int32 MaxY,
	TArray<FVector>& OutVertices, TArray<uint32>& OutIndices) const
{
	OutVertices.Empty();
	OutIndices.Empty();
	if (!HasHeightData())
		return;

	// 멤버 Coordinates가 아니라 GetCoordinates()를 쓴다. Origin이 현재 액터 위치로 채워진 사본이다.
	const FTerrainCoordinates Coords = GetCoordinates();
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

void ATerrain::RebuildChunksInRegion(int32 MinX, int32 MinY, int32 MaxX, int32 MaxY)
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
		for (int32 ChunkX = ChunkMinX; ChunkX <= ChunkMaxX; ++ChunkX)
			BuildChunk(ChunkX, ChunkY, Chunks[ChunkY * CountX + ChunkX]);

	// 지형 전체 바운드의 높이도 청크 바운드에서 다시 모은다 (컬링·선택이 쓴다)
	const float PrevMinZ = LocalBounds.Min.Z;
	const float PrevMaxZ = LocalBounds.Max.Z;
	float MinZ = FLT_MAX;
	float MaxZ = -FLT_MAX;
	for (const FTerrainChunk& Chunk : Chunks)
	{
		MinZ = std::min(MinZ, Chunk.Bounds.Min.Z);
		MaxZ = std::max(MaxZ, Chunk.Bounds.Max.Z);
	}
	LocalBounds.Min.Z = MinZ;
	LocalBounds.Max.Z = MaxZ;
	if (TerrainComponent)
		TerrainComponent->OnTransformDirty();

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

void ATerrain::OnHeightEditFinished()
{
	if (CollisionComponent)
		CollisionComponent->RecreatePhysicsState();
}

bool ATerrain::SaveHeightmapIfModified(FString& OutError)
{
	if (!bHeightsModified || !HasHeightData())
		return true;
	if (!FHeightmapExporter::Export(HeightmapPath, Coordinates.SizeX, Coordinates.SizeY, Heights, OutError))
		return false;
	bHeightsModified = false;
	HTR_LOG(Info, "[Terrain] {}: saved heightmap '{}'", GetName(), HeightmapPath);
	return true;
}

bool ATerrain::InitializeLandscape(const FString& InHeightmapPath, const FTerrainCoordinates& InCoordinates, const FString& InSplatMap)
{
	HeightmapPath = InHeightmapPath;
	Coordinates = InCoordinates;
	Material.SplatMap = InSplatMap;
	if (!LoadHeightmap())
		return false;
	BuildRenderResources();
	if (CollisionComponent)
		CollisionComponent->RecreatePhysicsState();
	if (UWorld* World = GetWorld())
		if (FTerrainSubsystem* Subsystem = World->GetSubsystem<FTerrainSubsystem>())
			Subsystem->RegisterTerrain(this);
	return true;
}

bool ATerrain::BeginSplatEdit(FString& OutError)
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

TArray<uint8>* ATerrain::GetSplatPixels(int32& OutWidth, int32& OutHeight)
{
	if (!TerrainMaterial.IsSplatEditable())
		return nullptr;
	OutWidth = TerrainMaterial.GetSplatWidth();
	OutHeight = TerrainMaterial.GetSplatHeight();
	return &TerrainMaterial.GetSplatPixels();
}

bool ATerrain::SaveSplatMapIfModified(FString& OutError)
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

bool ATerrain::LineTraceLocal(const FRay& LocalRay, float& InOutNearestT) const
{
	if (!HasHeightData())
		return false;

	// 정점 위치는 BuildChunk와 똑같이 멤버 Coordinates(Origin 0)로 만든다 = 액터 로컬
	const FTerrainCoordinates& Coords = Coordinates;
	const int32 Quads = Coords.ChunkQuads;
	const FPreparedRay PreparedRay(LocalRay);
	bool bHit = false;

	for (const FTerrainChunk& Chunk : Chunks)
	{
		// 평평한 청크는 Z 두께가 0이라 살짝 늘려서 박스 판정이 빠지지 않게 한다
		FVector BoxMin = Chunk.Bounds.Min;
		FVector BoxMax = Chunk.Bounds.Max;
		BoxMin.Z -= 0.01f;
		BoxMax.Z += 0.01f;

		float BoxT = 0.0f;
		if (!RayIntersectsAABB(PreparedRay, BoxMin, BoxMax, BoxT) || BoxT >= InOutNearestT)
			continue;

		const int32 BaseX = Chunk.ChunkX * Quads;
		const int32 BaseY = Chunk.ChunkY * Quads;
		auto Vertex = [&](int32 X, int32 Y)
		{
			return Coords.GridToWorld(X, Y, Heights[Coords.SampleIndex(X, Y)]);
		};

		for (int32 Y = BaseY; Y < BaseY + Quads; ++Y)
		{
			for (int32 X = BaseX; X < BaseX + Quads; ++X)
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
	}
	return bHit;
}

void ATerrain::Release()
{
	Chunks.Empty();
	SharedIndexBuffer.reset();
	IndexRanges.Empty();
	LODCount = 0;
	QuadLevels.Empty();
	TerrainMaterial.Release();
}

FBox ATerrain::GetWorldBounds() const
{
	const FVector Location = GetActorLocation();
	return FBox{ LocalBounds.Min + Location, LocalBounds.Max + Location };
}

FBox ATerrain::GetChunkWorldBounds(int32 ChunkIndex) const
{
	if (ChunkIndex < 0 || ChunkIndex >= Chunks.Num())
	{
		return FBox{};
	}

	const FVector Location = GetActorLocation();
	const FBox& ChunkLocalBounds = Chunks[ChunkIndex].Bounds;
	return FBox{ ChunkLocalBounds.Min + Location, ChunkLocalBounds.Max + Location };

}

// 레벨 0은 청크 Bounds 그대로, 위 레벨은 아래 2×2를 합친다.
// 청크 수가 2의 거듭제곱이 아니면(예: 12×12) 가장자리 노드는 자식이 1~3개뿐이다. 범위 밖 자식은 건너뛴다
void ATerrain::BuildQuadTree()
{
	QuadLevels.Empty();
	const int32 CountX = Coordinates.GetChunkCountX();
	const int32 CountY = Coordinates.GetChunkCountY();
	if (CountX <= 0 || CountY <= 0 || Chunks.Num() != CountX * CountY)
		return;

	FQuadLevel& Leaf = QuadLevels.AddDefaulted_GetRef();
	Leaf.CountX = CountX;
	Leaf.CountY = CountY;
	Leaf.Bounds.SetNum(Chunks.Num());
	for (int32 i = 0; i < Chunks.Num(); ++i)
		Leaf.Bounds[i] = Chunks[i].Bounds;

	while (QuadLevels.Last().CountX > 1 || QuadLevels.Last().CountY > 1)
	{
		// AddDefaulted가 배열을 다시 잡을 수 있어서 아래 레벨은 번호로 꺼낸다
		const int32 ChildLevel = QuadLevels.Num() - 1;
		FQuadLevel Parent;
		Parent.CountX = (QuadLevels[ChildLevel].CountX + 1) / 2;
		Parent.CountY = (QuadLevels[ChildLevel].CountY + 1) / 2;
		Parent.Bounds.SetNum(Parent.CountX * Parent.CountY);

		const FQuadLevel& Child = QuadLevels[ChildLevel];
		for (int32 Y = 0; Y < Parent.CountY; ++Y)
		{
			for (int32 X = 0; X < Parent.CountX; ++X)
			{
				FBox Merged{ FVector(FLT_MAX, FLT_MAX, FLT_MAX), FVector(-FLT_MAX, -FLT_MAX, -FLT_MAX) };
				for (int32 DY = 0; DY < 2; ++DY)
				{
					for (int32 DX = 0; DX < 2; ++DX)
					{
						const int32 CX = X * 2 + DX;
						const int32 CY = Y * 2 + DY;
						if (CX >= Child.CountX || CY >= Child.CountY)
							continue;
						const FBox& B = Child.Bounds[CY * Child.CountX + CX];
						Merged.Min = FVector(std::min(Merged.Min.X, B.Min.X), std::min(Merged.Min.Y, B.Min.Y), std::min(Merged.Min.Z, B.Min.Z));
						Merged.Max = FVector(std::max(Merged.Max.X, B.Max.X), std::max(Merged.Max.Y, B.Max.Y), std::max(Merged.Max.Z, B.Max.Z));
					}
				}
				Parent.Bounds[Y * Parent.CountX + X] = Merged;
			}
		}
		QuadLevels.Add(std::move(Parent));
	}
}

FBox ATerrain::GetQuadNodeWorldBounds(int32 Level, int32 X, int32 Y) const
{
	const FQuadLevel& Node = QuadLevels[Level];
	const FBox& Local = Node.Bounds[Y * Node.CountX + X];
	const FVector Location = GetActorLocation();
	return FBox{ Local.Min + Location, Local.Max + Location };
}

bool ATerrain::BuildRenderResources()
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

			FTerrainIndexRange& Range = IndexRanges[LOD * static_cast<int32>(TerrainEdgeMaskCount) + static_cast<int32>(Mask)];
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

	BuildQuadTree();

	// [B] 청크와 같은 수명으로 Splat 머티리얼을 읽는다. 실패해도 지형은 DefaultMaterial로 그려진다
	TerrainMaterial.Load(Material);

	HTR_LOG(Info, "[Terrain] {}: built {} chunk(s), {} indices", GetName(), Chunks.Num(), Indices.Num());
	return true;
}

void ATerrain::BuildChunk(int32 ChunkX, int32 ChunkY, FTerrainChunk& OutChunk)
{
	const FTerrainCoordinates& Coords = Coordinates;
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
			// Tangent(+X), Color는 FVertex 기본값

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

int32 ATerrain::GetChunkLOD(int32 ChunkIndex) const
{
	// LOD는 뷰마다 컴포넌트가 고른다. 여기서는 마지막으로 그린 뷰의 값을 돌려준다
	return TerrainComponent ? TerrainComponent->GetChunkLOD(ChunkIndex) : 0;
}

bool ATerrain::HasHeightData() const
{
	return Heights.Num() > 0 && Heights.Num() == Coordinates.SizeX * Coordinates.SizeY;
}

bool ATerrain::LoadHeightmap()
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

	//랜더 컬링용 Local AABB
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

	if (TerrainComponent)
	{
		TerrainComponent->OnTransformDirty();
	}

	HTR_LOG(Info, "[Terrain] {}: loaded '{}' ({}x{})", GetName(), HeightmapPath, Coordinates.SizeX, Coordinates.SizeY);
	return true;
}

void ATerrain::PostEditChangeProperty(const FProperty& Property)
{
	Super::PostEditChangeProperty(Property);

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
	}
	// [B] 텍스처 경로만 바뀌었으면 청크는 그대로 두고 머티리얼만 다시 읽는다
	else if (Property.Name == "Material" && HasHeightData())
	{
		TerrainMaterial.Load(Material);
	}
}

FTerrainIndexRange ATerrain::GetIndexRange(int32 LOD, uint32 EdgeMask) const
{
	const int32 Index = LOD * static_cast<int32>(TerrainEdgeMaskCount) + static_cast<int32>(EdgeMask);

	if (LOD < 0 || LOD >= LODCount || EdgeMask >= TerrainEdgeMaskCount)
	{
		return IndexRanges.Num() > 0 ? IndexRanges[0] : FTerrainIndexRange{};
	}

	return IndexRanges[Index];
}

uint64 ATerrain::GetGPUBytes() const
{
	uint64 Bytes = 0;
	for (const FTerrainChunk& Chunk : Chunks)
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