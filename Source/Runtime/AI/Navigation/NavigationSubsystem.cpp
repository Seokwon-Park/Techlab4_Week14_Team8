#include "EnginePCH.h"
#include "AI/Navigation/NavigationSubsystem.h"
#include "AI/Navigation/NavMeshDebugGeometry.h"

#include "Recast.h"
#include "DetourNavMeshQuery.h"
#include "DetourNavMesh.h"
#include "DetourNavMeshBuilder.h"
#include "DetourAlloc.h"

#include "Terrain/Terrain.h"
#include "Terrain/TerrainSubsystem.h"

#include "Components/StaticMeshComponent.h"
#include "Components/PathFollowingComponent.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Render/Mesh.h"

namespace
{
	rcConfig MakeRecastConfig(const float* Vertices, int VertexCount)
	{
		const FNavAgentProperties& Agent = GetDefaultNavAgent();
		const FNavMeshResolution& Resolution = GetDefaultNavResolution();

		rcConfig Config{};
		Config.cs = Resolution.CellSize * CmToWorld;
		Config.ch = Resolution.CellHeight * CmToWorld;
		Config.walkableHeight = FMath::Max(3, static_cast<int>(std::ceil(Agent.AgentHeight * CmToWorld / Config.ch)));
		//Config.walkableRadius = static_cast<int>(std::ceil(Agent.AgentRadius * CmToWorld / Config.cs));
		constexpr float NavClearanceCm = 16.0f;
		const float BuildRadiusWorld = (Agent.AgentRadius + NavClearanceCm) * CmToWorld;
		Config.walkableRadius = static_cast<int>(std::ceil(BuildRadiusWorld / Config.cs));
		Config.walkableClimb = static_cast<int>(std::floor(Agent.AgentStepHeight * CmToWorld / Config.ch));
		Config.walkableSlopeAngle = Agent.AgentMaxSlope;

		Config.maxEdgeLen = static_cast<int>(12.0f / Config.cs);
		Config.maxSimplificationError = 1.3f;
		Config.minRegionArea = 8 * 8;
		Config.mergeRegionArea = 20 * 20;
		Config.maxVertsPerPoly = DT_VERTS_PER_POLYGON;
		Config.detailSampleDist = Config.cs * 6.0f;
		Config.detailSampleMaxError = Config.ch;

		rcCalcBounds(Vertices, VertexCount, Config.bmin, Config.bmax);
		Config.bmin[1] -= Config.ch;
		Config.bmax[1] += (Config.walkableHeight + 1) * Config.ch;
		
		constexpr double MaxGridAxis = 8192.0;
		constexpr int64 MaxGridCells = 8'000'000;

		const double GridWidth = (static_cast<double>(Config.bmax[0]) - Config.bmin[0]) / Config.cs;
		const double GridHeight = (static_cast<double>(Config.bmax[2]) - Config.bmin[2]) / Config.cs;

		if (!std::isfinite(GridWidth) || !std::isfinite(GridHeight) ||
			GridWidth < 0.5 || GridHeight < 0.5 || GridWidth > MaxGridAxis || GridHeight > MaxGridAxis)
		{
			HTR_LOG(Warning, "Navigation grid dimensions out of range: {} x {}", GridWidth, GridHeight);
			return Config;
		}

		Config.width = static_cast<int>(std::ceil(GridWidth));
		Config.height = static_cast<int>(std::ceil(GridHeight));

		const int64 GridCells = static_cast<int64>(Config.width) * Config.height;
		if (GridCells > MaxGridCells)
		{
			HTR_LOG(Warning, "Navigation grid exceeds cell limit: {} x {} ({} cells)", Config.width, Config.height, GridCells);
			Config.width = 0;
			Config.height = 0;
		}

		return Config;
	}

	bool BuildNavigationTile(const rcConfig& Config, const TArray<float>& Vertices, const std::vector<int>& Indices,
		int TileX, int TileY, dtNavMesh& Mesh, FNavMeshDebugGeometry& DebugGeometry, uint64& TotalBytes, int& TotalPolygons)
	{
		const FNavAgentProperties& Agent = GetDefaultNavAgent();
		const int VertexCount = static_cast<int>(Vertices.Num() / 3);
		const int TriangleCount = static_cast<int>(Indices.size() / 3);
		rcContext Context;
		std::vector<unsigned char> TriangleAreas(TriangleCount, RC_NULL_AREA);

		const auto Fail = [TileX, TileY](const char* Stage)
		{
			HTR_LOG(Warning, "NavMesh build failed at {} for tile ({}, {})", Stage, TileX, TileY);
			return false;
		};

		std::unique_ptr<rcHeightfield, decltype(&rcFreeHeightField)> Heightfield(rcAllocHeightfield(), rcFreeHeightField);
		if (!Heightfield ||
			!rcCreateHeightfield(&Context, *Heightfield, Config.width, Config.height,
				Config.bmin, Config.bmax, Config.cs, Config.ch))
		{
			return Fail("Heightfield");
		}

		rcMarkWalkableTriangles(&Context, Config.walkableSlopeAngle, Vertices.GetData(), VertexCount, Indices.data(), TriangleCount, TriangleAreas.data());
		if (!rcRasterizeTriangles(&Context, Vertices.GetData(), VertexCount, Indices.data(), TriangleAreas.data(),
			TriangleCount, *Heightfield, Config.walkableClimb))
		{
			return Fail("Rasterization");
		}

		rcFilterLowHangingWalkableObstacles(&Context, Config.walkableClimb, *Heightfield);
		rcFilterLedgeSpans(&Context, Config.walkableHeight, Config.walkableClimb, *Heightfield);
		rcFilterWalkableLowHeightSpans(&Context, Config.walkableHeight, *Heightfield);

		std::unique_ptr<rcCompactHeightfield, decltype(&rcFreeCompactHeightfield)> Compact(rcAllocCompactHeightfield(), rcFreeCompactHeightfield);
		if (!Compact ||
			!rcBuildCompactHeightfield(&Context, Config.walkableHeight, Config.walkableClimb, *Heightfield, *Compact))
		{
			return Fail("compact Heightfield");
		}
		Heightfield.reset();

		if (Compact->spanCount == 0)
		{
			return true;
		}

		if (!rcErodeWalkableArea(&Context, Config.walkableRadius, *Compact) ||
			!rcBuildDistanceField(&Context, *Compact) ||
			!rcBuildRegions(&Context, *Compact, Config.borderSize, Config.minRegionArea, Config.mergeRegionArea))
		{
			return Fail("Erosion or Watershed Regions");
		}

		std::unique_ptr<rcContourSet, decltype(&rcFreeContourSet)> Contours(rcAllocContourSet(), rcFreeContourSet);
		if (!Contours || !rcBuildContours(&Context, *Compact, Config.maxSimplificationError, Config.maxEdgeLen, *Contours))
		{
			return Fail("Contours");
		}

		if (Contours->nconts == 0)
		{
			return true;
		}

		std::unique_ptr<rcPolyMesh, decltype(&rcFreePolyMesh)> Polygons(rcAllocPolyMesh(), rcFreePolyMesh);
		if (!Polygons || !rcBuildPolyMesh(&Context, *Contours, Config.maxVertsPerPoly, *Polygons))
		{
			return Fail("PolygonMesh");
		}

		if (Polygons->npolys == 0)
		{
			return true;
		}

		std::unique_ptr<rcPolyMeshDetail, decltype(&rcFreePolyMeshDetail)> Detail(rcAllocPolyMeshDetail(), rcFreePolyMeshDetail);
		if (!Detail ||
			!rcBuildPolyMeshDetail(&Context, *Polygons, *Compact, Config.detailSampleDist, Config.detailSampleMaxError, *Detail))
		{
			return Fail("DetailMesh");
		}

		constexpr unsigned char GroundArea = 0;
		constexpr unsigned short WalkFlag = 1;

		for (int Index = 0; Index < Polygons->npolys; ++Index)
		{
			Polygons->areas[Index] = GroundArea;
			Polygons->flags[Index] = WalkFlag;
		}

		dtNavMeshCreateParams Params{};
		Params.verts = Polygons->verts;
		Params.vertCount = Polygons->nverts;
		Params.polys = Polygons->polys;
		Params.polyAreas = Polygons->areas;
		Params.polyFlags = Polygons->flags;
		Params.polyCount = Polygons->npolys;
		Params.nvp = Polygons->nvp;
		Params.detailMeshes = Detail->meshes;
		Params.detailVerts = Detail->verts;
		Params.detailVertsCount = Detail->nverts;
		Params.detailTris = Detail->tris;
		Params.detailTriCount = Detail->ntris;
		Params.walkableHeight = Agent.AgentHeight * CmToWorld;
		Params.walkableRadius = Agent.AgentRadius * CmToWorld;
		Params.walkableClimb = Agent.AgentStepHeight * CmToWorld;
		Params.cs = Config.cs;
		Params.ch = Config.ch;
		Params.tileX = TileX;
		Params.tileY = TileY;
		Params.buildBvTree = true;
		rcVcopy(Params.bmin, Polygons->bmin);
		rcVcopy(Params.bmax, Polygons->bmax);

		unsigned char* Data = nullptr;
		int DataSize = 0;
		if (!dtCreateNavMeshData(&Params, &Data, &DataSize))
		{
			return Fail("Detour mesh data");
		}

		if (dtStatusFailed(Mesh.addTile(Data, DataSize, DT_TILE_FREE_DATA, 0, nullptr)))
		{
			dtFree(Data);
			return Fail("Detour tile registration");
		}

		const uint32 VertexBase = static_cast<uint32>(DebugGeometry.Vertices.Num());
		for (int Index = 0; Index < Polygons->nverts; ++Index)
		{
			const unsigned short* Vertex = &Polygons->verts[Index * 3];
			const float Position[] = {
				Polygons->bmin[0] + Vertex[0] * Polygons->cs,
				Polygons->bmin[1] + Vertex[1] * Polygons->ch,
				Polygons->bmin[2] + Vertex[2] * Polygons->cs,
			};
			DebugGeometry.Vertices.Add(Recast2UnrealPoint(Position));
		}

		for (int PolyIndex = 0; PolyIndex < Polygons->npolys; ++PolyIndex)
		{
			const unsigned short* Polygon = &Polygons->polys[PolyIndex * Polygons->nvp * 2];
			const unsigned short* Neighbors = Polygon + Polygons->nvp;
			int PolyVertexCount = 0;
			while (PolyVertexCount < Polygons->nvp && Polygon[PolyVertexCount] != RC_MESH_NULL_IDX)
			{
				++PolyVertexCount;
			}

			for (int Index = 1; Index + 1 < PolyVertexCount; ++Index)
			{
				DebugGeometry.TriangleIndices.Add(VertexBase + Polygon[0]);
				DebugGeometry.TriangleIndices.Add(VertexBase + Polygon[Index + 1]);
				DebugGeometry.TriangleIndices.Add(VertexBase + Polygon[Index]);
			}

			for (int EdgeIndex = 0; EdgeIndex < PolyVertexCount; ++EdgeIndex)
			{
				const unsigned short Neighbor = Neighbors[EdgeIndex];
				const bool bBoundary = Neighbor == RC_MESH_NULL_IDX;
				const bool bPortal = !bBoundary && (Neighbor & 0x8000) != 0;
				if (!bBoundary && !bPortal && Neighbor < PolyIndex)
				{
					continue; // 공유 경계는 한쪽 폴리곤에서만 추가
				}

				TArray<FVector>& Edges = bPortal ? DebugGeometry.TilePortalEdges :
					(bBoundary ? DebugGeometry.BoundaryEdges : DebugGeometry.PolyEdges);
				Edges.Add(DebugGeometry.Vertices[VertexBase + Polygon[EdgeIndex]]);
				Edges.Add(DebugGeometry.Vertices[VertexBase + Polygon[(EdgeIndex + 1) % PolyVertexCount]]);
			}
		}

		TotalBytes += static_cast<uint64>(DataSize);
		TotalPolygons += Polygons->npolys;
		return true;
	}

	void CollectStaticMeshGeometry(const UWorld& World, TArray<float>& OutVertices, TArray<int>& OutIndices)
	{
		for (const ULevel* Level : World.GetLevels())
		{
			if (!Level)
			{
				continue;
			}

			for (AActor* Actor : Level->GetActors())
			{
				if (!Actor || Cast<APawn>(Actor))
				{
					continue;
				}

				for (UActorComponent* Component : Actor->GetComponents())
				{
					const UStaticMeshComponent* MeshComponent = Cast<UStaticMeshComponent>(Component);
					if (!MeshComponent || MeshComponent->IsEditorIcon() || MeshComponent->bSimulatePhysics || !MeshComponent->bBlockComponent)
					{
						continue;
					}

					const UStaticMesh* Mesh = MeshComponent->GetStaticMesh();
					if (!Mesh)
					{
						continue;
					}

					const FStaticMeshData& LOD0 = Mesh->GetMeshData(0);
					if (LOD0.Vertices.Num() == 0 || LOD0.Indices.Num() == 0 || LOD0.Indices.Num() % 3 != 0)
					{
						continue;
					}

					const FMatrix WorldMatrix = MeshComponent->GetWorldMatrix();
					const float Determinant = WorldMatrix.Determinant();
					if (!std::isfinite(Determinant) || Determinant == 0.0f)
					{
						continue;
					}

					const bool bReverseWinding = Determinant > 0.0f;
					const int VertexBase = static_cast<int>(OutVertices.Num() / 3);
					const uint32 VertexCount = static_cast<uint32>(LOD0.Vertices.Num());
					const auto GetIndex = [&LOD0, VertexBase](int Index)
					{
						return VertexBase + static_cast<int>(LOD0.Indices[Index]);
					};

					const auto FirstTriangleIndex = OutIndices.Num();
					for (int Index = 0; Index < LOD0.Indices.Num(); Index += 3)
					{
						if (LOD0.Indices[Index] >= VertexCount || LOD0.Indices[Index + 1] >= VertexCount || LOD0.Indices[Index + 2] >= VertexCount)
						{
							continue;
						}

						OutIndices.Add(GetIndex(Index));
						OutIndices.Add(GetIndex(Index + (bReverseWinding ? 2 : 1)));
						OutIndices.Add(GetIndex(Index + (bReverseWinding ? 1 : 2)));
					}

					if (OutIndices.Num() == FirstTriangleIndex)
					{
						continue;
					}

					for (const FVertex& Vertex : LOD0.Vertices)
					{
						const FVector Position = Unreal2RecastPoint(WorldMatrix.TransformPosition(Vertex.Position));
						OutVertices.Add(Position.X);
						OutVertices.Add(Position.Y);
						OutVertices.Add(Position.Z);
					}
				}
			}
		}
	}

	void AppendTerrainGeometry(const ATerrain& Terrain, TArray<float>& OutVertices, TArray<int>& OutIndices)
	{
		TArray<FVector> TerrainVertices;
		TArray<uint32> TerrainIndices;
		Terrain.GetLOD0Geometry(TerrainVertices, TerrainIndices);

		if (TerrainVertices.Num() == 0 || TerrainIndices.Num() == 0 || TerrainIndices.Num() % 3 != 0)
		{
			HTR_LOG(Warning, "Navigation terrain input is empty or invalid.");
			return;
		}

		const uint32 VertexCount = static_cast<uint32>(TerrainVertices.Num());
		for (uint32 Index : TerrainIndices)
		{
			if (Index >= VertexCount)
			{
				return;
			}
		}

		const int VertexBase = static_cast<int>(OutVertices.Num() / 3);
		for (const FVector& Vertex : TerrainVertices)
		{
			const FVector Position = Unreal2RecastPoint(Vertex);
			OutVertices.Add(Position.X);
			OutVertices.Add(Position.Y);
			OutVertices.Add(Position.Z);
		}

		for (int Index = 0; Index < TerrainIndices.Num(); Index += 3)
		{
			OutIndices.Add(VertexBase + static_cast<int>(TerrainIndices[Index]));
			OutIndices.Add(VertexBase + static_cast<int>(TerrainIndices[Index + 2]));
			OutIndices.Add(VertexBase + static_cast<int>(TerrainIndices[Index + 1]));
		}
	}
}


void FNavigationSubsystem::OnLevelLoad(const FLevelLoadContext& Context)
{
	if (Context.bHasNavBounds)
	{
		BuildNavigation();
	}
}

void FNavigationSubsystem::OnLevelUnload()
{
	if (const UWorld* World = GetWorld())
	{
		for (const ULevel* Level : World->GetLevels())
		{
			if (!Level)
			{
				continue;
			}

			for (AActor* Actor : Level->GetActors())
			{
				if (!Actor)
				{
					continue;
				}

				for (UActorComponent* Component : Actor->GetComponents())
				{
					if (auto* PathFollowing = Cast<UPathFollowingComponent>(Component))
					{
						PathFollowing->AbortMove();
					}
				}
			}
		}
	}

	ClearNavigation();
}

void FNavigationSubsystem::GetStats(FWorldSubsystemStats& Out) const
{
	Out.NavMeshBytes += NavMeshDataBytes;
}

void FNavigationSubsystem::BuildNavigation()
{
	ClearNavigation();

	const UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	TArray<float> Vertices;
	TArray<int> Indices;
	CollectStaticMeshGeometry(*World, Vertices, Indices);

	if (const FTerrainSubsystem* TerrainSubsystem = World->GetSubsystem<FTerrainSubsystem>())
	{
		if (const ATerrain* Terrain = TerrainSubsystem->GetTerrain())
		{
			AppendTerrainGeometry(*Terrain, Vertices, Indices);
		}
	}

	if (Indices.Num() == 0)
	{
		HTR_LOG(Info, "Navigation build skipped. No input triangles.");
		return;
	}

	const int VertexCount = static_cast<int>(Vertices.Num() / 3);
	const int TriangleCount = static_cast<int>(Indices.Num() / 3);
	const rcConfig Config = MakeRecastConfig(Vertices.GetData(), VertexCount);

	if (Config.width <= 0 || Config.height <= 0)
	{
		return;
	}

	HTR_LOG(Info, "Navigation input: {} vertices, {} triangles, grid {} x {}", VertexCount, TriangleCount, Config.width, Config.height);

	constexpr int TileCells = 64;
	const int TilesX = (Config.width + TileCells - 1) / TileCells;
	const int TilesY = (Config.height + TileCells - 1) / TileCells;
	const float TileSize = TileCells * Config.cs;
	const int BorderCells = Config.walkableRadius + 3;
	const float Border = BorderCells * Config.cs;
	const int TileCount = TilesX * TilesY;

	dtNavMeshParams MeshParams{};
	rcVcopy(MeshParams.orig, Config.bmin);
	MeshParams.tileWidth = TileSize;
	MeshParams.tileHeight = TileSize;
	MeshParams.maxTiles = TileCount;

	int TileBits = 0;
	for (int Capacity = 1; Capacity < TileCount; Capacity *= 2)
	{
		++TileBits;
	}
	MeshParams.maxPolys = 1 << (22 - TileBits);
	std::unique_ptr<dtNavMesh, decltype(&dtFreeNavMesh)> Mesh(dtAllocNavMesh(), dtFreeNavMesh);
	if (!Mesh || dtStatusFailed(Mesh->init(&MeshParams)))
	{
		HTR_LOG(Warning, "NavMesh build failed at Detour mesh initialization");
		return;
	}

	std::vector<std::vector<int>> TileTriangles(TileCount);
	for (int Index = 0; Index < Indices.Num(); Index += 3)
	{
		const float* A = &Vertices[Indices[Index] * 3];
		const float* B = &Vertices[Indices[Index + 1] * 3];
		const float* C = &Vertices[Indices[Index + 2] * 3];
		const float MinX = FMath::Min(A[0], FMath::Min(B[0], C[0]));
		const float MinZ = FMath::Min(A[2], FMath::Min(B[2], C[2]));
		const float MaxX = FMath::Max(A[0], FMath::Max(B[0], C[0]));
		const float MaxZ = FMath::Max(A[2], FMath::Max(B[2], C[2]));

		const int FirstX = FMath::Max(0, static_cast<int>(std::ceil((MinX - Config.bmin[0] - Border) / TileSize)) - 1);
		const int FirstY = FMath::Max(0, static_cast<int>(std::ceil((MinZ - Config.bmin[2] - Border) / TileSize)) - 1);
		const int LastX = FMath::Min(TilesX - 1, static_cast<int>(std::floor((MaxX - Config.bmin[0] + Border) / TileSize)));
		const int LastY = FMath::Min(TilesY - 1, static_cast<int>(std::floor((MaxZ - Config.bmin[2] + Border) / TileSize)));
		for (int Y = FirstY; Y <= LastY; ++Y)
		{
			for (int X = FirstX; X <= LastX; ++X)
			{
				std::vector<int>& Bucket = TileTriangles[Y * TilesX + X];
				Bucket.push_back(Indices[Index]);
				Bucket.push_back(Indices[Index + 1]);
				Bucket.push_back(Indices[Index + 2]);
			}
		}
	}

	FNavMeshDebugGeometry Geometry;
	Geometry.Revision = DebugGeometry.Revision;
	uint64 TotalBytes = 0;
	int TotalPolygons = 0;
	int BuiltTiles = 0;
	for (int Y = 0; Y < TilesY; ++Y)
	{
		for (int X = 0; X < TilesX; ++X)
		{
			const std::vector<int>& Bucket = TileTriangles[Y * TilesX + X];
			if (Bucket.empty())
			{
				continue;
			}

			rcConfig TileConfig = Config;
			TileConfig.tileSize = TileCells;
			TileConfig.borderSize = BorderCells;
			TileConfig.width = TileCells + 2 * BorderCells;
			TileConfig.height = TileConfig.width;
			TileConfig.bmin[0] = Config.bmin[0] + X * TileSize - Border;
			TileConfig.bmin[2] = Config.bmin[2] + Y * TileSize - Border;
			TileConfig.bmax[0] = Config.bmin[0] + (X + 1) * TileSize + Border;
			TileConfig.bmax[2] = Config.bmin[2] + (Y + 1) * TileSize + Border;
			const int PreviousPolygons = TotalPolygons;
			if (!BuildNavigationTile(TileConfig, Vertices, Bucket, X, Y, *Mesh, Geometry, TotalBytes, TotalPolygons))
			{
				return;
			}
			if (TotalPolygons > PreviousPolygons)
			{
				++BuiltTiles;
			}
		}
	}

	if (BuiltTiles == 0)
	{
		HTR_LOG(Info, "Navigation build skipped. No walkable polygons.");
		return;
	}

	std::unique_ptr<dtNavMeshQuery, decltype(&dtFreeNavMeshQuery)> Query(dtAllocNavMeshQuery(), dtFreeNavMeshQuery);
	if (!Query || dtStatusFailed(Query->init(Mesh.get(), 2048)))
	{
		HTR_LOG(Warning, "NavMesh build failed at Detour query initialization");
		return;
	}

	NavMesh.reset(Mesh.release());
	NavQuery.reset(Query.release());
	NavMeshDataBytes = TotalBytes;
	DebugGeometry = std::move(Geometry);
	HTR_LOG(Info, "Built tiled NavMesh: {}/{} tiles, {} polygons, {} bytes", BuiltTiles, TileCount, TotalPolygons, TotalBytes);
}

FNavPathResult FNavigationSubsystem::FindPath(const FVector& Start, const FVector& End) const
{
	FNavPathResult Result;
	if (!NavQuery)
	{
		return Result; // NoNavMesh
	}

	Result.Status = ENavPathStatus::QueryFailed;

	const FVector RecastStart = Unreal2RecastPoint(Start);
	const FVector RecastEnd = Unreal2RecastPoint(End);
	const float StartPosition[] = { RecastStart.X, RecastStart.Y, RecastStart.Z };
	const float EndPosition[] = { RecastEnd.X, RecastEnd.Y, RecastEnd.Z };
	const float HalfExtents[] = { 0.50f, 0.30f, 0.50f };

	dtQueryFilter Filter;
	Filter.setIncludeFlags(1); 

	dtPolyRef StartRef = 0;
	dtPolyRef EndRef = 0;
	float NearestStart[3]{};
	float NearestEnd[3]{};

	const dtStatus StartStatus = NavQuery->findNearestPoly(StartPosition, HalfExtents, &Filter, &StartRef, NearestStart);
	if (dtStatusFailed(StartStatus))
	{
		return Result;
	}
	if (StartRef == 0)
	{
		Result.Status = ENavPathStatus::StartNotOnNavMesh;
		return Result;
	}

	const dtStatus EndStatus = NavQuery->findNearestPoly(EndPosition, HalfExtents, &Filter, &EndRef, NearestEnd);
	if (dtStatusFailed(EndStatus))
	{
		return Result;
	}
	if (EndRef == 0)
	{
		Result.Status = ENavPathStatus::GoalNotOnNavMesh;
		return Result;
	}

	constexpr int MaxPathPolygons = 256;
	dtPolyRef Corridor[MaxPathPolygons]{};
	int CorridorCount = 0;
	const dtStatus PathStatus = NavQuery->findPath(StartRef, EndRef, NearestStart, NearestEnd, &Filter, Corridor, &CorridorCount, MaxPathPolygons);

	if (dtStatusFailed(PathStatus) || dtStatusDetail(PathStatus, DT_OUT_OF_NODES) || dtStatusDetail(PathStatus, DT_BUFFER_TOO_SMALL) || CorridorCount == 0)
	{
		return Result;
	}

	const dtPolyRef LastRef = Corridor[CorridorCount - 1];
	const bool bPartial = (LastRef != EndRef) || dtStatusDetail(PathStatus, DT_PARTIAL_RESULT);
	float PathEnd[] = { NearestEnd[0], NearestEnd[1], NearestEnd[2] };
	if (bPartial && dtStatusFailed(NavQuery->closestPointOnPoly(LastRef, NearestEnd, PathEnd, nullptr)))
	{
		return Result;
	}

	constexpr int MaxStraightPoints = 256;
	float StraightPoints[MaxStraightPoints * 3]{};
	int StraightCount = 0;
	const dtStatus StraightStatus 
		= NavQuery->findStraightPath(NearestStart, PathEnd, Corridor, CorridorCount, StraightPoints, nullptr, nullptr, &StraightCount, MaxStraightPoints);

	if (dtStatusFailed(StraightStatus) || StraightCount == 0 || 
		dtStatusDetail(StraightStatus, DT_BUFFER_TOO_SMALL) ||
		dtStatusDetail(StraightStatus, DT_PARTIAL_RESULT))
	{
		return Result;
	}

	for (int Index = 0; Index < StraightCount; ++Index)
	{
		Result.Points.Add(Recast2UnrealPoint(&StraightPoints[Index * 3]));
	}

	Result.Status = bPartial ? ENavPathStatus::Partial : ENavPathStatus::Success;
	return Result;
}

const FNavMeshDebugGeometry* FNavigationSubsystem::GetDebugGeometry() const
{
	return NavMesh ? &DebugGeometry : nullptr;
}

void FNavigationSubsystem::FreeNavMesh(dtNavMesh* Mesh)
{
	dtFreeNavMesh(Mesh);
}

void FNavigationSubsystem::FreeNavQuery(dtNavMeshQuery* Query)
{
	dtFreeNavMeshQuery(Query);
}

void FNavigationSubsystem::ClearNavigation()
{
	NavQuery.reset();
	NavMesh.reset();
	NavMeshDataBytes = 0;

	const uint32 NextRevision = DebugGeometry.Revision + 1;
	DebugGeometry = {};
	DebugGeometry.Revision = NextRevision;
}

REGISTER_WORLD_SUBSYSTEM(FNavigationSubsystem);
