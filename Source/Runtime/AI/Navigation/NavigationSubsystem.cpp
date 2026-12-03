#include "EnginePCH.h"
#include "AI/Navigation/NavigationSubsystem.h"
#include "AI/Navigation/NavMeshDebugGeometry.h"

#include "Recast.h"
#include "DetourNavMeshQuery.h"
#include "DetourNavMesh.h"
#include "DetourNavMeshBuilder.h"
#include "DetourAlloc.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <utility>

#include "Landscape/Landscape.h"
#include "Landscape/LandscapeSubsystem.h"

#include "Components/StaticMeshComponent.h"
#include "Components/PathFollowingComponent.h"
#include "Core/Misc/Paths.h"
#include "Engine/Level.h"
#include "Engine/World.h"
#include "GameFramework/Pawn.h"
#include "Render/ImageLoader.h"
#include "Render/Mesh.h"

namespace
{
	constexpr unsigned char FirstSplatArea = 1;
	constexpr unsigned char DefaultDetourArea = 0;

	struct FTileTriangles
	{
		std::vector<int> Indices;
		std::vector<unsigned char> Areas;
	};

	// 에이전트·해상도에서 나오는 값만 채운 설정 (범위와 격자 크기는 비어 있다)
	rcConfig MakeBaseRecastConfig()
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
		return Config;
	}

	rcConfig MakeRecastConfig(const float* Vertices, int VertexCount)
	{
		rcConfig Config = MakeBaseRecastConfig();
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

	struct FBuiltNavigationTile
	{
		std::unique_ptr<unsigned char, decltype(&dtFree)> Data{ nullptr, dtFree };
		int DataSize = 0;
		int PolygonCount = 0;
		FNavMeshDebugGeometry DebugGeometry;
	};

	bool RegisterNavigationTile(dtNavMesh& Mesh, FBuiltNavigationTile& Tile)
	{
		if (dtStatusFailed(Mesh.addTile(Tile.Data.get(), Tile.DataSize, DT_TILE_FREE_DATA, 0, nullptr)))
		{
			return false;
		}
		Tile.Data.release();
		return true;
	}

	// Splat 영역 조각 중 너무 작은 것을 둘레에서 가장 많이 맞닿은 영역으로 바꾼다.
	// Recast는 영역이 다른 구역끼리 합치지 않는다. 그래서 풀밭 속 1m² 흙 점 같은 조각이 따로 남고,
	// 윤곽 단순화에서 폴리곤이 못 되고 버려져 NavMesh에 구멍(삼각형)이 생긴다.
	// MaxSpans 미만 조각만 바꾼다. 타일 테두리(Border)에 닿은 조각은 이웃 타일까지 이어질 수 있어 그대로 둔다.
	void AbsorbSmallAreaPatches(rcCompactHeightfield& Chf, int MaxSpans, int BorderSize)
	{
		const int Width = Chf.width;
		const int Height = Chf.height;
		std::vector<int> SpanX(Chf.spanCount);
		std::vector<int> SpanY(Chf.spanCount);
		for (int Y = 0; Y < Height; ++Y)
		{
			for (int X = 0; X < Width; ++X)
			{
				const rcCompactCell& Cell = Chf.cells[X + Y * Width];
				for (unsigned int Index = Cell.index; Index < Cell.index + Cell.count; ++Index)
				{
					SpanX[Index] = X;
					SpanY[Index] = Y;
				}
			}
		}

		std::vector<unsigned char> Visited(Chf.spanCount, 0);
		std::vector<int> Patch;
		std::vector<int> Stack;
		for (int Start = 0; Start < Chf.spanCount; ++Start)
		{
			const unsigned char Area = Chf.areas[Start];
			if (Visited[Start] || Area == RC_NULL_AREA)
			{
				continue;
			}

			int NeighborCount[RC_WALKABLE_AREA + 1] = {};
			bool bTouchesBorder = false;
			Patch.clear();
			Stack.clear();
			Stack.push_back(Start);
			Visited[Start] = 1;
			while (!Stack.empty())
			{
				const int Index = Stack.back();
				Stack.pop_back();
				Patch.push_back(Index);

				const int X = SpanX[Index];
				const int Y = SpanY[Index];
				if (X <= BorderSize || Y <= BorderSize || X >= Width - 1 - BorderSize || Y >= Height - 1 - BorderSize)
				{
					bTouchesBorder = true;
				}

				const rcCompactSpan& Span = Chf.spans[Index];
				for (int Dir = 0; Dir < 4; ++Dir)
				{
					if (rcGetCon(Span, Dir) == RC_NOT_CONNECTED)
					{
						continue;
					}
					const int NX = X + rcGetDirOffsetX(Dir);
					const int NY = Y + rcGetDirOffsetY(Dir);
					const int Neighbor = static_cast<int>(Chf.cells[NX + NY * Width].index) + rcGetCon(Span, Dir);
					const unsigned char NeighborArea = Chf.areas[Neighbor];
					if (NeighborArea == Area)
					{
						if (!Visited[Neighbor])
						{
							Visited[Neighbor] = 1;
							Stack.push_back(Neighbor);
						}
					}
					else if (NeighborArea != RC_NULL_AREA)
					{
						++NeighborCount[NeighborArea];
					}
				}
			}

			if (bTouchesBorder || static_cast<int>(Patch.size()) >= MaxSpans)
			{
				continue;
			}

			const int* Best = std::max_element(std::begin(NeighborCount), std::end(NeighborCount));
			if (*Best == 0)
			{
				continue; // 다른 걸을 수 있는 영역과 닿지 않은 섬은 그대로 둔다
			}
			const unsigned char NewArea = static_cast<unsigned char>(Best - std::begin(NeighborCount));
			for (const int Index : Patch)
			{
				Chf.areas[Index] = NewArea;
			}
		}
	}

	bool BuildNavigationTile(const rcConfig& Config, const TArray<float>& Vertices, const FTileTriangles& Triangles,
		int TileX, int TileY, FBuiltNavigationTile& Tile)
	{
		const std::vector<int>& Indices = Triangles.Indices;
		FNavMeshDebugGeometry& DebugGeometry = Tile.DebugGeometry;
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
		for (int Index = 0; Index < TriangleCount; ++Index)
		{
			if (TriangleAreas[Index] == RC_WALKABLE_AREA)
			{
				TriangleAreas[Index] = Triangles.Areas[Index];
			}
		}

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

		if (!rcErodeWalkableArea(&Context, Config.walkableRadius, *Compact))
		{
			return Fail("Erosion or Watershed Regions");
		}

		// 같은 영역끼리면 Recast가 mergeRegionArea 미만 구역을 이웃에 합친다. 영역이 다르면 못 합치므로 여기서 먼저 맞춘다.
		AbsorbSmallAreaPatches(*Compact, Config.mergeRegionArea, Config.borderSize);

		if (!rcBuildDistanceField(&Context, *Compact) ||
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

		constexpr unsigned short WalkFlag = 1;

		for (int Index = 0; Index < Polygons->npolys; ++Index)
		{
			if (Polygons->areas[Index] == RC_WALKABLE_AREA)
			{
				Polygons->areas[Index] = DefaultDetourArea;
			}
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

		Tile.Data.reset(Data);
		Tile.DataSize = DataSize;
		Tile.PolygonCount = Polygons->npolys;

		// 오버레이는 DetailMesh로 만든다 (UE FRecastDebugGeometry와 같다).
		// PolyMesh 폴리곤은 한 변이 maxEdgeLen(12m)까지 평평하게 이어져서, 언덕 위에서는 지형 속에 묻힌다.
		// DetailMesh는 detailSampleDist(cs × 6)마다 높이를 다시 재고 오차를 detailSampleMaxError(ch) 안으로 맞춰 지형을 따라간다.
		// 서브메시 i: meshes[i*4] = { 정점 시작, 정점 수, 삼각형 시작, 삼각형 수 }. 정점은 Recast 월드 좌표이고,
		// 앞쪽 PolyVertexCount개가 폴리곤 꼭짓점(순서 같음), 그 뒤가 변 샘플과 안쪽 샘플이다.
		for (int PolyIndex = 0; PolyIndex < Polygons->npolys; ++PolyIndex)
		{
			const unsigned short* Polygon = &Polygons->polys[PolyIndex * Polygons->nvp * 2];
			const unsigned short* Neighbors = Polygon + Polygons->nvp;
			int PolyVertexCount = 0;
			while (PolyVertexCount < Polygons->nvp && Polygon[PolyVertexCount] != RC_MESH_NULL_IDX)
			{
				++PolyVertexCount;
			}

			const unsigned int* SubMesh = &Detail->meshes[PolyIndex * 4];
			const int DetailVertBase = static_cast<int>(SubMesh[0]);
			const int DetailVertCount = static_cast<int>(SubMesh[1]);
			const int DetailTriBase = static_cast<int>(SubMesh[2]);
			const int DetailTriCount = static_cast<int>(SubMesh[3]);
			if (DetailVertCount < PolyVertexCount)
			{
				continue; // 있을 수 없지만, 오버레이 때문에 범위를 벗어나 읽지 않는다
			}

			const float* DetailVerts = &Detail->verts[DetailVertBase * 3];
			const uint32 VertexBase = static_cast<uint32>(DebugGeometry.Vertices.Num());
			for (int Index = 0; Index < DetailVertCount; ++Index)
			{
				DebugGeometry.Vertices.Add(Recast2UnrealPoint(&DetailVerts[Index * 3]));
			}

			for (int TriIndex = 0; TriIndex < DetailTriCount; ++TriIndex)
			{
				const unsigned char* Tri = &Detail->tris[(DetailTriBase + TriIndex) * 4];
				if (Tri[0] >= DetailVertCount || Tri[1] >= DetailVertCount || Tri[2] >= DetailVertCount)
				{
					continue;
				}
				// 좌표계를 바꾸면서 감기 방향이 뒤집히므로 1, 2를 바꾼다 (PolyMesh 때와 같은 방향)
				DebugGeometry.TriangleIndices.Add(VertexBase + Tri[0]);
				DebugGeometry.TriangleIndices.Add(VertexBase + Tri[2]);
				DebugGeometry.TriangleIndices.Add(VertexBase + Tri[1]);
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

				// 폴리곤 변 위에 놓인 Detail 정점(변 샘플)을 이어서, 변도 지형 굴곡을 따라 긋는다.
				// Recast는 공유 변을 같은 방향으로 샘플링하므로 이웃 폴리곤 쪽과 같은 선이 된다.
				const int NextIndex = (EdgeIndex + 1) % PolyVertexCount;
				const float* A = &DetailVerts[EdgeIndex * 3];
				const float* B = &DetailVerts[NextIndex * 3];
				const float EdgeX = B[0] - A[0];
				const float EdgeZ = B[2] - A[2];
				const float EdgeLengthSq = EdgeX * EdgeX + EdgeZ * EdgeZ;

				TArray<std::pair<float, int>> OnEdge;
				OnEdge.Add({ 0.0f, EdgeIndex });
				OnEdge.Add({ 1.0f, NextIndex });
				if (EdgeLengthSq > 1e-12f)
				{
					const float Tolerance = Polygons->cs * 0.01f;
					for (int Index = PolyVertexCount; Index < DetailVertCount; ++Index)
					{
						const float* P = &DetailVerts[Index * 3];
						const float T = ((P[0] - A[0]) * EdgeX + (P[2] - A[2]) * EdgeZ) / EdgeLengthSq;
						if (T <= 0.0f || T >= 1.0f)
						{
							continue;
						}
						const float DX = A[0] + EdgeX * T - P[0];
						const float DZ = A[2] + EdgeZ * T - P[2];
						if (DX * DX + DZ * DZ <= Tolerance * Tolerance)
						{
							OnEdge.Add({ T, Index });
						}
					}
				}
				std::sort(OnEdge.begin(), OnEdge.end(),
					[](const std::pair<float, int>& L, const std::pair<float, int>& R) { return L.first < R.first; });

				TArray<FVector>& Edges = bPortal ? DebugGeometry.TilePortalEdges :
					(bBoundary ? DebugGeometry.BoundaryEdges : DebugGeometry.PolyEdges);
				for (int Index = 0; Index + 1 < OnEdge.Num(); ++Index)
				{
					Edges.Add(DebugGeometry.Vertices[VertexBase + OnEdge[Index].second]);
					Edges.Add(DebugGeometry.Vertices[VertexBase + OnEdge[Index + 1].second]);
				}
			}
		}

		return true;
	}

	// 월드 XY 범위 두 개가 겹치는지 (Z는 보지 않는다)
	bool OverlapsXY(const FBox& A, const FBox& B)
	{
		return A.Min.X <= B.Max.X && A.Max.X >= B.Min.X && A.Min.Y <= B.Max.Y && A.Max.Y >= B.Min.Y;
	}

	// Filter가 있으면 월드 AABB가 그 XY 범위와 겹치는 메시만 모은다 (부분 재빌드)
	void CollectStaticMeshGeometry(const UWorld& World, TArray<float>& OutVertices, TArray<int>& OutIndices, const FBox* Filter = nullptr)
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

					if (Filter && !OverlapsXY(MeshComponent->CalcBounds(), *Filter))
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

	unsigned char SampleSplatArea(const FVector2& Grid, const FLandscapeCoordinates& Coords, const uint8* Pixels, int32 Width, int32 Height)
	{
		const int32 X = std::clamp(static_cast<int32>(Grid.X * Width / (Coords.SizeX - 1)), 0, Width - 1);
		const int32 Y = std::clamp(static_cast<int32>(Grid.Y * Height / (Coords.SizeY - 1)), 0, Height - 1);
		const uint8* Weights = Pixels + (static_cast<size_t>(Y) * Width + X) * 4;

		const uint8* ChannelEnd = Weights + TerrainShaderSlot::LayerCount;
		const uint8* Strongest = std::max_element(Weights, ChannelEnd);
		if (std::count(Weights, ChannelEnd, *Strongest) > 1)
		{
			return RC_WALKABLE_AREA;
		}

		return static_cast<unsigned char>(FirstSplatArea + (Strongest - Weights));
	}

	// Filter가 있으면 그 월드 XY 범위에 걸친 샘플만 넣는다 (부분 재빌드)
	void AppendTerrainGeometry(ALandscape& Terrain, TArray<float>& OutVertices, TArray<int>& OutIndices,
		std::vector<unsigned char>& OutAreas, const FBox* Filter = nullptr)
	{
		TArray<FVector> TerrainVertices;
		TArray<uint32> TerrainIndices;
		if (Filter)
		{
			const FLandscapeCoordinates Coords = Terrain.GetCoordinates();
			const FVector2 GridMin = Coords.WorldToGrid(Filter->Min);
			const FVector2 GridMax = Coords.WorldToGrid(Filter->Max);
			const int32 MinX = static_cast<int32>(std::floor(FMath::Min(GridMin.X, GridMax.X))) - 1;
			const int32 MinY = static_cast<int32>(std::floor(FMath::Min(GridMin.Y, GridMax.Y))) - 1;
			const int32 MaxX = static_cast<int32>(std::ceil(FMath::Max(GridMin.X, GridMax.X))) + 1;
			const int32 MaxY = static_cast<int32>(std::ceil(FMath::Max(GridMin.Y, GridMax.Y))) + 1;
			if (MaxX < 0 || MaxY < 0 || MinX >= Coords.SizeX || MinY >= Coords.SizeY)
			{
				return;   // 범위가 지형 밖
			}
			Terrain.GetLOD0GeometryInRegion(MinX, MinY, MaxX, MaxY, TerrainVertices, TerrainIndices);
			if (TerrainIndices.Num() == 0)
			{
				return;
			}
		}
		else
		{
			Terrain.GetLOD0Geometry(TerrainVertices, TerrainIndices);
		}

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

		const FLandscapeCoordinates Coords = Terrain.GetCoordinates();
		int32 SplatWidth = 0;
		int32 SplatHeight = 0;
		const TArray<uint8>* SplatPixels = Terrain.GetSplatPixels(SplatWidth, SplatHeight);

		FImageData SavedSplat;
		if (!SplatPixels && !Terrain.GetSplatMapPath().empty())
		{
			SavedSplat = ImageLoader::Load(FPaths::ResolveEngineResourcePath(Terrain.GetSplatMapPath()));
			if (SavedSplat.IsValid())
			{
				SplatPixels = &SavedSplat.Pixels;
				SplatWidth = static_cast<int32>(SavedSplat.Width);
				SplatHeight = static_cast<int32>(SavedSplat.Height);
			}
			else
			{
				HTR_LOG(Warning, "NavMesh could not read splat map '{}'; using the default area", Terrain.GetSplatMapPath());
			}
		}

		const bool bHasSplat = SplatPixels && SplatWidth > 0 && SplatHeight > 0;
		for (int Index = 0; Index < TerrainIndices.Num(); Index += 3)
		{
			const uint32 A = TerrainIndices[Index];
			const uint32 B = TerrainIndices[Index + 1];
			const uint32 C = TerrainIndices[Index + 2];
			OutIndices.Add(VertexBase + static_cast<int>(A));
			OutIndices.Add(VertexBase + static_cast<int>(C));
			OutIndices.Add(VertexBase + static_cast<int>(B));

			unsigned char Area = RC_WALKABLE_AREA;
			if (bHasSplat)
			{
				const FVector Center = (TerrainVertices[A] + TerrainVertices[B] + TerrainVertices[C]) / 3.0f;
				Area = SampleSplatArea(Coords.WorldToGrid(Center), Coords, SplatPixels->GetData(), SplatWidth, SplatHeight);
			}
			OutAreas.push_back(Area);
		}
	}

	using FTileLayout = FNavigationSubsystem::FTileLayout;

	// 타일 (X, Y) 하나를 빌드할 설정. 타일 칸 + 양쪽 Border만큼 넓힌 범위를 래스터화한다.
	rcConfig MakeTileConfig(const rcConfig& Base, const FTileLayout& Layout, int X, int Y)
	{
		rcConfig TileConfig = Base;
		TileConfig.tileSize = Layout.TileCells;
		TileConfig.borderSize = Layout.BorderCells;
		TileConfig.width = Layout.TileCells + 2 * Layout.BorderCells;
		TileConfig.height = TileConfig.width;
		TileConfig.bmin[0] = Layout.OriginX + X * Layout.TileSize - Layout.Border;
		TileConfig.bmin[1] = Layout.MinY;
		TileConfig.bmin[2] = Layout.OriginZ + Y * Layout.TileSize - Layout.Border;
		TileConfig.bmax[0] = Layout.OriginX + (X + 1) * Layout.TileSize + Layout.Border;
		TileConfig.bmax[1] = Layout.MaxY;
		TileConfig.bmax[2] = Layout.OriginZ + (Y + 1) * Layout.TileSize + Layout.Border;
		return TileConfig;
	}

	// 삼각형마다 그것이 걸치는 타일(Border 포함)에 넣는다. [FirstTileX..LastTileX] x [FirstTileY..LastTileY] 밖의 타일은 건너뛴다.
	void BucketTriangles(const TArray<float>& Vertices, const TArray<int>& Indices, const std::vector<unsigned char>& Areas,
		const FTileLayout& Layout, int FirstTileX, int FirstTileY, int LastTileX, int LastTileY,
		std::vector<FTileTriangles>& OutTileTriangles)
	{
		OutTileTriangles.assign(static_cast<size_t>(Layout.TilesX) * Layout.TilesY, {});
		for (int Index = 0; Index < Indices.Num(); Index += 3)
		{
			const float* A = &Vertices[Indices[Index] * 3];
			const float* B = &Vertices[Indices[Index + 1] * 3];
			const float* C = &Vertices[Indices[Index + 2] * 3];
			const float MinX = FMath::Min(A[0], FMath::Min(B[0], C[0]));
			const float MinZ = FMath::Min(A[2], FMath::Min(B[2], C[2]));
			const float MaxX = FMath::Max(A[0], FMath::Max(B[0], C[0]));
			const float MaxZ = FMath::Max(A[2], FMath::Max(B[2], C[2]));

			const int FirstX = FMath::Max(FirstTileX, static_cast<int>(std::ceil((MinX - Layout.OriginX - Layout.Border) / Layout.TileSize)) - 1);
			const int FirstY = FMath::Max(FirstTileY, static_cast<int>(std::ceil((MinZ - Layout.OriginZ - Layout.Border) / Layout.TileSize)) - 1);
			const int LastX = FMath::Min(LastTileX, static_cast<int>(std::floor((MaxX - Layout.OriginX + Layout.Border) / Layout.TileSize)));
			const int LastY = FMath::Min(LastTileY, static_cast<int>(std::floor((MaxZ - Layout.OriginZ + Layout.Border) / Layout.TileSize)));
			for (int Y = FirstY; Y <= LastY; ++Y)
			{
				for (int X = FirstX; X <= LastX; ++X)
				{
					FTileTriangles& Bucket = OutTileTriangles[static_cast<size_t>(Y) * Layout.TilesX + X];
					Bucket.Indices.push_back(Indices[Index]);
					Bucket.Indices.push_back(Indices[Index + 1]);
					Bucket.Indices.push_back(Indices[Index + 2]);
					Bucket.Areas.push_back(Areas[Index / 3]);
				}
			}
		}
	}
}

void FNavigationSubsystem::OnLevelLoad(const FLevelLoadContext& Context)
{
	if (!Context.bHasNavBounds)
	{
		return;
	}

	if (Context.PIESourceWorld)
	{
		const auto* SourceNavigation = Context.PIESourceWorld->GetSubsystem<FNavigationSubsystem>();
		const auto* SourceTerrainSubsystem = Context.PIESourceWorld->GetSubsystem<FLandscapeSubsystem>();
		const ALandscape* SourceTerrain = SourceTerrainSubsystem ? SourceTerrainSubsystem->GetTerrain() : nullptr;

		// 에디터의 타일 갱신이 대기 중일 수 있으므로 미저장 편집은 PIE 데이터로 다시 빌드한다.
		const bool bUnsavedTerrain = SourceTerrain && (SourceTerrain->AreHeightsModified() || SourceTerrain->IsSplatModified());
		if (SourceNavigation && !bUnsavedTerrain && CopyBuiltNavigationFrom(*SourceNavigation))
		{
			return;
		}
	}

	BuildNavigation();
}

bool FNavigationSubsystem::CopyBuiltNavigationFrom(const FNavigationSubsystem& Source)
{
	const dtNavMesh* SourceMesh = Source.NavMesh.get();
	if (!SourceMesh || !Source.Layout.IsValid())
	{
		return false;
	}

	std::unique_ptr<dtNavMesh, decltype(&dtFreeNavMesh)> Mesh(dtAllocNavMesh(), dtFreeNavMesh);
	if (!Mesh || dtStatusFailed(Mesh->init(SourceMesh->getParams())))
	{
		return false;
	}

	int CopiedTiles = 0;
	for (int Index = 0; Index < SourceMesh->getMaxTiles(); ++Index)
	{
		const dtMeshTile* Tile = SourceMesh->getTile(Index);
		if (!Tile->header)
		{
			continue;
		}

		auto* Data = static_cast<unsigned char*>(dtAlloc(Tile->dataSize, DT_ALLOC_PERM));
		if (!Data)
		{
			return false;
		}

		std::memcpy(Data, Tile->data, Tile->dataSize);
		if (dtStatusFailed(Mesh->addTile(Data, Tile->dataSize, DT_TILE_FREE_DATA, 0, nullptr)))
		{
			dtFree(Data);
			return false;
		}
		++CopiedTiles;
	}

	std::unique_ptr<dtNavMeshQuery, decltype(&dtFreeNavMeshQuery)> Query(dtAllocNavMeshQuery(), dtFreeNavMeshQuery);
	if (!Query || dtStatusFailed(Query->init(Mesh.get(), 2048)))
	{
		return false;
	}

	NavQuery.reset(Query.release());
	NavMesh.reset(Mesh.release());
	Layout = Source.Layout;
	TileDebug = Source.TileDebug;
	TileBytes = Source.TileBytes;
	MergeTileDebugGeometry();
	return true;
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
	const UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}

	TArray<float> Vertices;
	TArray<int> Indices;
	CollectStaticMeshGeometry(*World, Vertices, Indices);
	std::vector<unsigned char> Areas(Indices.Num() / 3, RC_WALKABLE_AREA);

	if (const FLandscapeSubsystem* TerrainSubsystem = World->GetSubsystem<FLandscapeSubsystem>())
	{
		if (ALandscape* Terrain = TerrainSubsystem->GetTerrain())
		{
			AppendTerrainGeometry(*Terrain, Vertices, Indices, Areas);
		}
	}

	if (Indices.Num() == 0)
	{
		ClearNavigation();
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

	FTileLayout NewLayout;
	NewLayout.OriginX = Config.bmin[0];
	NewLayout.OriginZ = Config.bmin[2];
	NewLayout.MinY = Config.bmin[1];
	NewLayout.MaxY = Config.bmax[1];
	NewLayout.TileCells = 64;
	NewLayout.TilesX = (Config.width + NewLayout.TileCells - 1) / NewLayout.TileCells;
	NewLayout.TilesY = (Config.height + NewLayout.TileCells - 1) / NewLayout.TileCells;
	NewLayout.TileSize = NewLayout.TileCells * Config.cs;
	NewLayout.BorderCells = Config.walkableRadius + 3;
	NewLayout.Border = NewLayout.BorderCells * Config.cs;
	const int TilesX = NewLayout.TilesX;
	const int TilesY = NewLayout.TilesY;
	const int TileCount = TilesX * TilesY;

	dtNavMeshParams MeshParams{};
	rcVcopy(MeshParams.orig, Config.bmin);
	MeshParams.tileWidth = NewLayout.TileSize;
	MeshParams.tileHeight = NewLayout.TileSize;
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

	std::vector<FTileTriangles> TileTriangles;
	BucketTriangles(Vertices, Indices, Areas, NewLayout, 0, 0, TilesX - 1, TilesY - 1, TileTriangles);

	// 타일별로 따로 담아 둔다. 나중에 일부 타일만 다시 만들 때 그 타일 몫만 바꿔 끼운다.
	TArray<FNavMeshDebugGeometry> NewTileDebug;
	TArray<uint64> NewTileBytes;
	NewTileDebug.SetNum(TileCount);
	NewTileBytes.SetNum(TileCount);
	int TotalPolygons = 0;
	int BuiltTiles = 0;
	for (int Y = 0; Y < TilesY; ++Y)
	{
		for (int X = 0; X < TilesX; ++X)
		{
			const int TileIndex = Y * TilesX + X;
			const FTileTriangles& Bucket = TileTriangles[TileIndex];
			if (Bucket.Indices.empty())
			{
				continue;
			}

			FBuiltNavigationTile Tile;
			if (!BuildNavigationTile(MakeTileConfig(Config, NewLayout, X, Y), Vertices, Bucket, X, Y, Tile))
			{
				return;
			}
			if (!Tile.Data)
			{
				continue;
			}

			if (!RegisterNavigationTile(*Mesh, Tile))
			{
				HTR_LOG(Warning, "NavMesh tile registration failed at ({}, {})", X, Y);
				return;
			}
			NewTileDebug[TileIndex] = std::move(Tile.DebugGeometry);
			NewTileBytes[TileIndex] = Tile.DataSize;
			TotalPolygons += Tile.PolygonCount;
			++BuiltTiles;
		}
	}

	if (BuiltTiles == 0)
	{
		ClearNavigation();
		HTR_LOG(Info, "Navigation build skipped. No walkable polygons.");
		return;
	}

	std::unique_ptr<dtNavMeshQuery, decltype(&dtFreeNavMeshQuery)> Query(dtAllocNavMeshQuery(), dtFreeNavMeshQuery);
	if (!Query || dtStatusFailed(Query->init(Mesh.get(), 2048)))
	{
		HTR_LOG(Warning, "NavMesh build failed at Detour query initialization");
		return;
	}

	NavQuery.reset(Query.release());
	NavMesh.reset(Mesh.release());
	Layout = NewLayout;
	TileDebug = std::move(NewTileDebug);
	TileBytes = std::move(NewTileBytes);
	MergeTileDebugGeometry();
	HTR_LOG(Info, "Built tiled NavMesh: {}/{} tiles, {} polygons, {} bytes", BuiltTiles, TileCount, TotalPolygons, NavMeshDataBytes);
}

bool FNavigationSubsystem::RebuildTilesInBounds(const FBox& WorldBounds)
{
	const UWorld* World = GetWorld();
	if (!World || !NavMesh || !Layout.IsValid())
	{
		return false;
	}

	const auto StartTime = std::chrono::steady_clock::now();

	// 월드 → Recast는 X, Y 부호가 뒤집혀서(X = -X, Z = -Y) 두 모서리의 min/max를 다시 고른다
	const FVector CornerA = Unreal2RecastPoint(WorldBounds.Min);
	const FVector CornerB = Unreal2RecastPoint(WorldBounds.Max);
	const float MinX = FMath::Min(CornerA.X, CornerB.X);
	const float MaxX = FMath::Max(CornerA.X, CornerB.X);
	const float MinZ = FMath::Min(CornerA.Z, CornerB.Z);
	const float MaxZ = FMath::Max(CornerA.Z, CornerB.Z);

	// 바뀐 삼각형은 자기를 Border 안에 품는 타일 모두에 들어간다. 그 타일들이 다시 만들 대상이다.
	const int FirstTileX = FMath::Max(0, static_cast<int>(std::floor((MinX - Layout.Border - Layout.OriginX) / Layout.TileSize)));
	const int FirstTileY = FMath::Max(0, static_cast<int>(std::floor((MinZ - Layout.Border - Layout.OriginZ) / Layout.TileSize)));
	const int LastTileX = FMath::Min(Layout.TilesX - 1, static_cast<int>(std::floor((MaxX + Layout.Border - Layout.OriginX) / Layout.TileSize)));
	const int LastTileY = FMath::Min(Layout.TilesY - 1, static_cast<int>(std::floor((MaxZ + Layout.Border - Layout.OriginZ) / Layout.TileSize)));
	if (FirstTileX > LastTileX || FirstTileY > LastTileY)
	{
		return true;   // 처음 빌드한 격자 밖
	}

	// 다시 만들 타일들이 래스터화하는 범위(Border 포함)에 걸친 입력만 모은다. Recast → 월드로 되돌린 XY 사각형
	const float RegionMinX = Layout.OriginX + FirstTileX * Layout.TileSize - Layout.Border;
	const float RegionMaxX = Layout.OriginX + (LastTileX + 1) * Layout.TileSize + Layout.Border;
	const float RegionMinZ = Layout.OriginZ + FirstTileY * Layout.TileSize - Layout.Border;
	const float RegionMaxZ = Layout.OriginZ + (LastTileY + 1) * Layout.TileSize + Layout.Border;
	const FBox Filter{ FVector(-RegionMaxX, -RegionMaxZ, -FLT_MAX), FVector(-RegionMinX, -RegionMinZ, FLT_MAX) };

	TArray<float> Vertices;
	TArray<int> Indices;
	CollectStaticMeshGeometry(*World, Vertices, Indices, &Filter);
	std::vector<unsigned char> Areas(Indices.Num() / 3, RC_WALKABLE_AREA);
	if (const FLandscapeSubsystem* TerrainSubsystem = World->GetSubsystem<FLandscapeSubsystem>())
	{
		if (ALandscape* Terrain = TerrainSubsystem->GetTerrain())
		{
			AppendTerrainGeometry(*Terrain, Vertices, Indices, Areas, &Filter);
		}
	}

	// 지형을 처음 빌드 때보다 높이거나 낮췄으면 높이 범위를 넓힌다 (넘은 부분이 잘리지 않게)
	const rcConfig Base = MakeBaseRecastConfig();
	FTileLayout NewLayout = Layout;
	if (Vertices.Num() >= 3)
	{
		float Bmin[3];
		float Bmax[3];
		rcCalcBounds(Vertices.GetData(), static_cast<int>(Vertices.Num() / 3), Bmin, Bmax);
		NewLayout.MinY = FMath::Min(Layout.MinY, Bmin[1] - Base.ch);
		NewLayout.MaxY = FMath::Max(Layout.MaxY, Bmax[1] + (Base.walkableHeight + 1) * Base.ch);
	}

	std::vector<FTileTriangles> TileTriangles;
	BucketTriangles(Vertices, Indices, Areas, Layout, FirstTileX, FirstTileY, LastTileX, LastTileY, TileTriangles);

	int RebuiltTiles = 0;
	int Polygons = 0;
	bool bChanged = false;
	bool bSucceeded = true;
	for (int Y = FirstTileY; Y <= LastTileY; ++Y)
	{
		for (int X = FirstTileX; X <= LastTileX; ++X)
		{
			const int TileIndex = Y * Layout.TilesX + X;
			const FTileTriangles& Bucket = TileTriangles[TileIndex];
			FBuiltNavigationTile Tile;
			if (!Bucket.Indices.empty() &&
				!BuildNavigationTile(MakeTileConfig(Base, NewLayout, X, Y), Vertices, Bucket, X, Y, Tile))
			{
				bSucceeded = false;
				continue;
			}

			const dtTileRef OldRef = NavMesh->getTileRefAt(X, Y, 0);
			if (!OldRef && !Tile.Data)
			{
				continue;
			}

			std::unique_ptr<unsigned char, decltype(&dtFree)> OldData(nullptr, dtFree);
			int OldSize = 0;
			if (OldRef)
			{
				if (Tile.Data)
				{
					const dtMeshTile* OldTile = NavMesh->getTileByRef(OldRef);
					OldSize = OldTile->dataSize;
					OldData.reset(static_cast<unsigned char*>(dtAlloc(OldSize, DT_ALLOC_PERM)));
					if (!OldData)
					{
						HTR_LOG(Warning, "NavMesh could not back up tile ({}, {})", X, Y);
						bSucceeded = false;
						continue;
					}
					std::memcpy(OldData.get(), OldTile->data, OldSize);
				}
				if (dtStatusFailed(NavMesh->removeTile(OldRef, nullptr, nullptr)))
				{
					HTR_LOG(Warning, "NavMesh could not remove tile ({}, {})", X, Y);
					bSucceeded = false;
					continue;
				}
			}

			if (Tile.Data && !RegisterNavigationTile(*NavMesh, Tile))
			{
				HTR_LOG(Warning, "NavMesh tile registration failed at ({}, {})", X, Y);
				bSucceeded = false;
				if (!OldData)
				{
					continue;
				}

				if (dtStatusSucceed(NavMesh->addTile(OldData.get(), OldSize, DT_TILE_FREE_DATA, OldRef, nullptr)))
				{
					OldData.release();
					continue;
				}
				HTR_LOG(Error, "NavMesh could not restore tile ({}, {})", X, Y);
				Tile = FBuiltNavigationTile{};
			}

			TileDebug[TileIndex] = std::move(Tile.DebugGeometry);
			TileBytes[TileIndex] = Tile.DataSize;
			Polygons += Tile.PolygonCount;
			RebuiltTiles += Tile.PolygonCount > 0 ? 1 : 0;
			bChanged = true;
		}
	}

	if (bChanged)
	{
		Layout = NewLayout;
		MergeTileDebugGeometry();
	}

	const double Milliseconds = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - StartTime).count();
	HTR_LOG(Info, "Rebuilt NavMesh tiles ({}..{}, {}..{}): {} tiles, {} polygons, {:.1f} ms",
		FirstTileX, LastTileX, FirstTileY, LastTileY, RebuiltTiles, Polygons, Milliseconds);
	return bSucceeded;
}

void FNavigationSubsystem::MergeTileDebugGeometry()
{
	FNavMeshDebugGeometry Merged;
	Merged.Revision = DebugGeometry.Revision + 1;   // B 오버레이가 바뀐 것을 알고 다시 굽는다
	uint64 Bytes = 0;
	for (int32 TileIndex = 0; TileIndex < TileDebug.Num(); ++TileIndex)
	{
		const FNavMeshDebugGeometry& Tile = TileDebug[TileIndex];
		const uint32 VertexBase = static_cast<uint32>(Merged.Vertices.Num());
		Merged.Vertices.Append(Tile.Vertices);
		for (const uint32 Index : Tile.TriangleIndices)
		{
			Merged.TriangleIndices.Add(VertexBase + Index);
		}
		Merged.PolyEdges.Append(Tile.PolyEdges);
		Merged.BoundaryEdges.Append(Tile.BoundaryEdges);
		Merged.TilePortalEdges.Append(Tile.TilePortalEdges);
		Bytes += TileBytes[TileIndex];
	}
	DebugGeometry = std::move(Merged);
	NavMeshDataBytes = Bytes;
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

	const UWorld* World = GetWorld();
	const auto* TerrainSubsystem = World ? World->GetSubsystem<FLandscapeSubsystem>() : nullptr;
	const ALandscape* Terrain = TerrainSubsystem ? TerrainSubsystem->GetTerrain() : nullptr;
	if (Terrain)
	{
		for (int Layer = 0; Layer < TerrainShaderSlot::LayerCount; ++Layer)
		{
			Filter.setAreaCost(FirstSplatArea + Layer, Terrain->GetSplatTravelCost(Layer));
		}
	}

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
	Layout = {};
	TileDebug.Empty();
	TileBytes.Empty();

	const uint32 NextRevision = DebugGeometry.Revision + 1;
	DebugGeometry = {};
	DebugGeometry.Revision = NextRevision;
}

REGISTER_WORLD_SUBSYSTEM(FNavigationSubsystem);
