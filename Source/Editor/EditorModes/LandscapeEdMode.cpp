#include "EnginePCH.h"
#include "Editor/EditorModes/LandscapeEdMode.h"

#include "Editor/EditorModes/LandscapeModePanel.h"
#include "Editor/HitoriEd/EditorEngine.h"
#include "Editor/HitoriEd/EditorUndo.h"
#include "Collision/Ray.h"
#include "Debug/DrawDebugHelpers.h"
#include "Engine/World.h"
#include "Math/EngineMath.h"
#include "Terrain/Terrain.h"
#include "Terrain/TerrainSubsystem.h"
#include "AI/Navigation/NavigationSubsystem.h"
#include "UObject/UObjectIterator.h"

#include <algorithm>
#include <cmath>

namespace
{
	enum ESculptTool : int { Sculpt = 0, Smooth = 2, Flatten = 3 };

	// 브러시 중심에서의 거리 비율(0 = 중심, 1 = 가장자리)에 대한 세기 (0~1).
	// FalloffFraction만큼 바깥 띠에서 줄어들고, 그 안쪽은 1이다. UE 브러시 감쇠 모양 4가지.
	float BrushWeight(float Distance01, float FalloffFraction, int FalloffType)
	{
		if (Distance01 >= 1.0f)
			return 0.0f;
		const float Inner = 1.0f - std::clamp(FalloffFraction, 0.0f, 1.0f);
		if (Distance01 <= Inner || FalloffFraction <= 0.0f)
			return 1.0f;
		const float T = std::clamp((Distance01 - Inner) / (1.0f - Inner), 0.0f, 1.0f);   // 0 = 감쇠 시작, 1 = 가장자리
		switch (FalloffType)
		{
		case 1: return 1.0f - T;                                    // Linear
		case 2: return std::sqrt(std::max(0.0f, 1.0f - T * T));     // Spherical (둥근 어깨)
		case 3: return 1.0f - std::sqrt(std::max(0.0f, 1.0f - (1.0f - T) * (1.0f - T)));   // Tip (뾰족)
		default: return 1.0f - T * T * (3.0f - 2.0f * T);          // Smooth (smoothstep)
		}
	}

	const FVector4 BrushOuterColor(0.25f, 0.6f, 1.0f, 1.0f);
	const FVector4 BrushInnerColor(1.0f, 1.0f, 1.0f, 0.6f);

	// 브러시 획 하나의 실행 취소. 바뀐 사각형 범위의 전/후 높이만 들고 있다 (지형 전체가 아니라).
	// 지형은 이름으로 다시 찾는다 (다른 편집의 실행 취소로 액터가 다시 만들어져도 안전하게)
	class FLandscapeHeightUndoCommand : public IEditorUndoCommand
	{
	public:
		FLandscapeHeightUndoCommand(FName InActorName, int32 InMinX, int32 InMinY, int32 InMaxX, int32 InMaxY,
			TArray<uint16> InBefore, TArray<uint16> InAfter, const char* InDescription)
			: ActorName(InActorName), MinX(InMinX), MinY(InMinY), MaxX(InMaxX), MaxY(InMaxY)
			, Before(std::move(InBefore)), After(std::move(InAfter)), Description(InDescription) {}

		const char* GetDescription() const override { return Description; }
		void Undo(UEditorEngine& Editor) override { Apply(Editor, Before); }
		void Redo(UEditorEngine& Editor) override { Apply(Editor, After); }

	private:
		void Apply(UEditorEngine& Editor, const TArray<uint16>& Region) const
		{
			ATerrain* Terrain = Cast<ATerrain>(EditorUndoUtils::FindActorByName(Editor.GetEditorWorld(), ActorName));
			if (!Terrain || !Terrain->HasHeightData())
				return;
			const FTerrainCoordinates Coords = Terrain->GetCoordinates();
			if (MaxX >= Coords.SizeX || MaxY >= Coords.SizeY)
				return;   // 그 사이에 지형 크기가 바뀌었다
			TArray<uint16>& Heights = Terrain->GetMutableHeights();
			const int32 Width = MaxX - MinX + 1;
			for (int32 Y = MinY; Y <= MaxY; ++Y)
				for (int32 X = MinX; X <= MaxX; ++X)
					Heights[Coords.SampleIndex(X, Y)] = Region[(Y - MinY) * Width + (X - MinX)];
			Terrain->RebuildChunksInRegion(MinX, MinY, MaxX, MaxY);
			Terrain->OnHeightEditFinished();
			Terrain->MarkHeightsModified();
			FLandscapeEdMode::RequestNavigationRebuild(*Terrain, MinX, MinY, MaxX, MaxY);
		}

		FName ActorName;
		int32 MinX, MinY, MaxX, MaxY;
		TArray<uint16> Before;
		TArray<uint16> After;
		const char* Description;
	};

	const char* StrokeDescription(int32 Tool)
	{
		switch (Tool)
		{
		case Smooth: return "Landscape Smooth";
		case Flatten: return "Landscape Flatten";
		default: return "Landscape Sculpt";
		}
	}
}

ATerrain* FLandscapeEdMode::FindTerrain(UWorld* World)
{
	if (!World)
		return nullptr;
	// 레벨을 읽을 때 등록된 지형을 먼저 쓰고, 그 뒤에 놓은 지형은 월드에서 찾는다
	if (FTerrainSubsystem* Subsystem = World->GetSubsystem<FTerrainSubsystem>())
		if (ATerrain* Terrain = Subsystem->GetTerrain(); Terrain && Terrain->HasHeightData())
			return Terrain;
	for (TObjectIterator<ATerrain> It; It; ++It)
		if (It->GetWorld() == World && It->HasHeightData())
			return *It;
	return nullptr;
}

bool FLandscapeEdMode::TraceTerrain(const ATerrain& Terrain, const FRay& Ray, FVector& OutHit)
{
	// 지형은 이동만 있고 회전·스케일이 없다 (계약 1 규칙 2). 로컬 레이 = 시작점에서 액터 위치를 뺀 것
	const FVector Origin = Terrain.GetActorLocation();
	FRay LocalRay;
	LocalRay.Origin = Ray.Origin - Origin;
	LocalRay.Direction = Ray.Direction;
	float T = FLT_MAX;
	if (!Terrain.LineTraceLocal(LocalRay, T))
		return false;
	OutHit = Ray.Origin + Ray.Direction * T;
	return true;
}

bool FLandscapeEdMode::SampleHeight(const ATerrain& Terrain, float X, float Y, float& OutZ)
{
	const FTerrainCoordinates Coords = Terrain.GetCoordinates();
	const FVector2 Grid = Coords.WorldToGrid(FVector(X, Y, 0.0f));
	if (!Coords.IsInside(Grid))
		return false;
	const TArray<uint16>& Heights = Terrain.GetHeights();
	const int32 X0 = std::min(static_cast<int32>(Grid.X), Coords.SizeX - 2);
	const int32 Y0 = std::min(static_cast<int32>(Grid.Y), Coords.SizeY - 2);
	const float FX = Grid.X - X0;
	const float FY = Grid.Y - Y0;
	auto H = [&](int32 SX, int32 SY) { return Coords.DecodeHeight(Heights[Coords.SampleIndex(SX, SY)]); };
	const float Bottom = H(X0, Y0) + (H(X0 + 1, Y0) - H(X0, Y0)) * FX;
	const float Top = H(X0, Y0 + 1) + (H(X0 + 1, Y0 + 1) - H(X0, Y0 + 1)) * FX;
	OutZ = Bottom + (Top - Bottom) * FY;
	return true;
}

void FLandscapeEdMode::DrawBrush(UWorld* World, const ATerrain& Terrain, const FVector& Center, float Radius, float FalloffRadius) const
{
	// 지형 표면을 따라가는 원. 지형에 묻히지 않게 살짝 띄운다
	constexpr int32 Segments = 64;
	const float Lift = 0.05f;
	auto DrawRing = [&](float R, const FVector4& Color)
	{
		if (R <= 0.0f)
			return;
		FVector Prev;
		bool bHasPrev = false;
		for (int32 I = 0; I <= Segments; ++I)
		{
			const float Angle = 2.0f * 3.14159265f * static_cast<float>(I) / Segments;
			const float X = Center.X + std::cos(Angle) * R;
			const float Y = Center.Y + std::sin(Angle) * R;
			float Z = 0.0f;
			if (!SampleHeight(Terrain, X, Y, Z))
			{
				bHasPrev = false;
				continue;
			}
			const FVector Point(X, Y, Z + Lift);
			if (bHasPrev)
				DrawDebugLine(World, Prev, Point, Color);
			Prev = Point;
			bHasPrev = true;
		}
	};
	DrawRing(Radius, BrushOuterColor);
	if (FalloffRadius < Radius - 1e-3f)
		DrawRing(FalloffRadius, BrushInnerColor);
	DrawDebugLine(World, Center + FVector(0.0f, 0.0f, Lift), Center + FVector(0.0f, 0.0f, Lift + Radius * 0.15f), BrushOuterColor);
}

void FLandscapeEdMode::BeginStroke(ATerrain& Terrain, const FVector& Hit, const FLandscapeModePanel& Panel)
{
	StrokeTerrain = &Terrain;
	bStroking = true;
	LastHit = Hit;

	const TArray<uint16>& Heights = Terrain.GetHeights();
	StartHeights = Heights;
	bTouched = false;
	StrokeTool = Panel.GetSculptTool();
	WorkHeights.SetNum(Heights.Num());
	for (int32 I = 0; I < Heights.Num(); ++I)
		WorkHeights[I] = static_cast<float>(Heights[I]);

	// Flatten 목표: 고정 높이를 켰으면 그 값(cm), 아니면 획을 시작한 자리의 높이
	const FTerrainCoordinates Coords = Terrain.GetCoordinates();
	const float TargetWorldZ = Panel.UsesFlattenTarget() ? Panel.GetFlattenTargetHeight() * CmToWorld : Hit.Z;
	FlattenTargetRaw = (TargetWorldZ - Coords.Origin.Z) / Coords.GetWorldHeightScale() + TERRAIN_HEIGHT_MID;
}

void FLandscapeEdMode::EndStroke()
{
	if (bStroking && StrokeTerrain && bTouched)
	{
		StrokeTerrain->OnHeightEditFinished();   // 충돌을 새 높이로
		// NavMesh도 새 높이로 (잠깐 뒤에, 이번 획이 바꾼 범위의 타일만)
		RequestNavigationRebuild(*StrokeTerrain, TouchedMinX, TouchedMinY, TouchedMaxX, TouchedMaxY);

		// 바뀐 범위의 전/후 높이를 실행 취소 한 단계로 쌓는다
		if (UndoHistory && UndoHistory->CanRecord())
		{
			const FTerrainCoordinates Coords = StrokeTerrain->GetCoordinates();
			const TArray<uint16>& Now = StrokeTerrain->GetHeights();
			TArray<uint16> Before, After;
			const int32 Count = (TouchedMaxX - TouchedMinX + 1) * (TouchedMaxY - TouchedMinY + 1);
			Before.Reserve(Count);
			After.Reserve(Count);
			for (int32 Y = TouchedMinY; Y <= TouchedMaxY; ++Y)
				for (int32 X = TouchedMinX; X <= TouchedMaxX; ++X)
				{
					Before.Add(StartHeights[Coords.SampleIndex(X, Y)]);
					After.Add(Now[Coords.SampleIndex(X, Y)]);
				}
			UndoHistory->Push(MakeUnique<FLandscapeHeightUndoCommand>(FName(StrokeTerrain->GetName()),
				TouchedMinX, TouchedMinY, TouchedMaxX, TouchedMaxY, std::move(Before), std::move(After), StrokeDescription(StrokeTool)));
		}
	}
	bStroking = false;
	bTouched = false;
	StrokeTerrain = nullptr;
	WorkHeights.Empty();
	StartHeights.Empty();
}

void FLandscapeEdMode::ApplyStroke(ATerrain& Terrain, const FVector& Hit, bool bInvert, float DeltaTime, const FLandscapeModePanel& Panel)
{
	const FLandscapeModePanel::FBrushSettings& Brush = Panel.GetBrush();
	const int32 Tool = Panel.GetSculptTool();
	const FTerrainCoordinates Coords = Terrain.GetCoordinates();
	const float Cell = Coords.GetWorldCellSize();
	const float Radius = std::max(Brush.BrushSize * 0.5f * CmToWorld, Cell);
	const float RawPerMeter = 1.0f / Coords.GetWorldHeightScale();

	// 브러시가 덮는 그리드 범위
	const FVector2 CenterGrid = Coords.WorldToGrid(Hit);
	const float RadiusCells = Radius / Cell;
	const int32 MinX = std::max(0, static_cast<int32>(std::floor(CenterGrid.X - RadiusCells)));
	const int32 MinY = std::max(0, static_cast<int32>(std::floor(CenterGrid.Y - RadiusCells)));
	const int32 MaxX = std::min(Coords.SizeX - 1, static_cast<int32>(std::ceil(CenterGrid.X + RadiusCells)));
	const int32 MaxY = std::min(Coords.SizeY - 1, static_cast<int32>(std::ceil(CenterGrid.Y + RadiusCells)));
	if (MinX > MaxX || MinY > MaxY)
		return;

	// Smooth는 이번 프레임 시작 값을 읽어야 앞에서 고친 칸이 뒤 칸의 평균에 섞이지 않는다
	TArray<float> Snapshot;
	const int32 Kernel = std::clamp(Panel.GetSmoothKernelRadius() / 2, 1, 8);
	if (Tool == Smooth)
		Snapshot = WorkHeights;

	// 세기: Sculpt는 초당 (Strength × 브러시 반지름) m, Smooth·Flatten은 초당 목표로 다가가는 비율
	const float Strength = std::clamp(Brush.ToolStrength, 0.0f, 1.0f);
	const float SculptRaw = Strength * Radius * RawPerMeter * DeltaTime * (bInvert ? -1.0f : 1.0f);
	const float Blend = std::clamp(Strength * DeltaTime * 8.0f, 0.0f, 1.0f);

	for (int32 Y = MinY; Y <= MaxY; ++Y)
	{
		for (int32 X = MinX; X <= MaxX; ++X)
		{
			const float DX = (X - CenterGrid.X) * Cell;
			const float DY = (Y - CenterGrid.Y) * Cell;
			const float Weight = BrushWeight(std::sqrt(DX * DX + DY * DY) / Radius, Brush.BrushFalloff, Brush.FalloffType);
			if (Weight <= 0.0f)
				continue;

			float& H = WorkHeights[Coords.SampleIndex(X, Y)];
			switch (Tool)
			{
			case Sculpt:
				H += SculptRaw * Weight;
				break;
			case Smooth:
			{
				float Sum = 0.0f;
				int32 Count = 0;
				for (int32 KY = std::max(0, Y - Kernel); KY <= std::min(Coords.SizeY - 1, Y + Kernel); ++KY)
					for (int32 KX = std::max(0, X - Kernel); KX <= std::min(Coords.SizeX - 1, X + Kernel); ++KX)
					{
						Sum += Snapshot[Coords.SampleIndex(KX, KY)];
						++Count;
					}
				H += (Sum / Count - H) * Blend * Weight;
				break;
			}
			case Flatten:
			{
				const float Diff = FlattenTargetRaw - H;
				const int32 Mode = Panel.GetFlattenMode();
				if ((Mode == 1 && Diff < 0.0f) || (Mode == 2 && Diff > 0.0f))
					break;   // Raise만 / Lower만
				H += Diff * Blend * Weight;
				break;
			}
			default:
				break;
			}
			H = std::clamp(H, 0.0f, 65535.0f);
		}
	}

	// float 사본 → uint16 원본, 바뀐 범위의 청크만 다시 만든다
	TArray<uint16>& Heights = Terrain.GetMutableHeights();
	for (int32 Y = MinY; Y <= MaxY; ++Y)
		for (int32 X = MinX; X <= MaxX; ++X)
		{
			const int32 Index = Coords.SampleIndex(X, Y);
			Heights[Index] = static_cast<uint16>(std::lround(WorkHeights[Index]));
		}
	Terrain.RebuildChunksInRegion(MinX, MinY, MaxX, MaxY);
	Terrain.MarkHeightsModified();

	// 이번 획이 바꾼 범위를 넓힌다 (실행 취소에 이 범위만 담는다)
	if (!bTouched)
	{
		TouchedMinX = MinX; TouchedMinY = MinY; TouchedMaxX = MaxX; TouchedMaxY = MaxY;
		bTouched = true;
	}
	else
	{
		TouchedMinX = std::min(TouchedMinX, MinX); TouchedMinY = std::min(TouchedMinY, MinY);
		TouchedMaxX = std::max(TouchedMaxX, MaxX); TouchedMaxY = std::max(TouchedMaxY, MaxY);
	}
}

void FLandscapeEdMode::RequestNavigationRebuild(const ATerrain& Terrain, int32 MinX, int32 MinY, int32 MaxX, int32 MaxY)
{
	// 샘플 → 월드 XY. 바뀐 샘플에 닿는 삼각형까지 들어가게 한 칸씩 넓힌다
	const FTerrainCoordinates Coords = Terrain.GetCoordinates();
	const float Cell = Coords.GetWorldCellSize();
	const FVector Min(Coords.Origin.X + (MinX - 1) * Cell, Coords.Origin.Y + (MinY - 1) * Cell, 0.0f);
	const FVector Max(Coords.Origin.X + (MaxX + 1) * Cell, Coords.Origin.Y + (MaxY + 1) * Cell, 0.0f);
	if (NavRebuildDelay < 0.0f)
	{
		NavDirtyMin = Min;
		NavDirtyMax = Max;
	}
	else
	{
		NavDirtyMin = FVector(std::min(NavDirtyMin.X, Min.X), std::min(NavDirtyMin.Y, Min.Y), 0.0f);
		NavDirtyMax = FVector(std::max(NavDirtyMax.X, Max.X), std::max(NavDirtyMax.Y, Max.Y), 0.0f);
	}
	NavRebuildDelay = NavRebuildIdleSeconds;
}

void FLandscapeEdMode::TickNavigationRebuild(UWorld* World, float DeltaTime)
{
	if (NavRebuildDelay < 0.0f)
		return;
	if (bStroking)
	{
		NavRebuildDelay = NavRebuildIdleSeconds;   // 칠하는 중에는 미룬다
		return;
	}
	NavRebuildDelay -= DeltaTime;
	if (NavRebuildDelay > 0.0f)
		return;
	NavRebuildDelay = -1.0f;

	// 이미 NavMesh가 있는 레벨만 다시 만든다. 한 번도 빌드하지 않은 레벨은 사용자가 Build Navigation을 누를 때까지 둔다.
	// 다시 만들지 않으면 조각 전 높이의 NavMesh가 언덕 속에 묻혀 오버레이가 안 보이고, 경로도 옛 지형을 따른다.
	// 전체가 아니라 바뀐 범위에 걸친 타일(브러시 하나면 보통 1~4개)만 다시 만든다.
	FNavigationSubsystem* Navigation = World ? World->GetSubsystem<FNavigationSubsystem>() : nullptr;
	if (Navigation && Navigation->GetDebugGeometry())
		Navigation->RebuildTilesInBounds(FBox{ NavDirtyMin, NavDirtyMax });
}

bool FLandscapeEdMode::Tick(UWorld* World, const FRay& Ray, bool bLeftDown, bool bShiftDown, float DeltaTime, const FLandscapeModePanel& Panel)
{
	ATerrain* Terrain = FindTerrain(World);
	if (!Terrain || (bStroking && Terrain != StrokeTerrain))
	{
		EndStroke();
		return false;
	}

	FVector Hit;
	const bool bHit = TraceTerrain(*Terrain, Ray, Hit);
	const bool bSculptTab = Panel.GetTab() == FLandscapeModePanel::ETab::Sculpt;
	const int32 Tool = Panel.GetSculptTool();
	const bool bToolImplemented = bSculptTab && (Tool == Sculpt || Tool == Smooth || Tool == Flatten);

	if (bHit && bSculptTab)
	{
		const FLandscapeModePanel::FBrushSettings& Brush = Panel.GetBrush();
		const float Radius = Brush.BrushSize * 0.5f * CmToWorld;
		DrawBrush(World, *Terrain, Hit, Radius, Radius * (1.0f - std::clamp(Brush.BrushFalloff, 0.0f, 1.0f)));
	}

	if (!bLeftDown || !bToolImplemented)
	{
		EndStroke();
		return bLeftDown && bSculptTab;   // 아직 없는 도구로 누른 클릭도 선택으로 넘기지 않는다
	}

	if (!bStroking)
	{
		if (!bHit)
			return false;   // 지형 밖에서 누른 클릭은 평소처럼 선택으로
		BeginStroke(*Terrain, Hit, Panel);
	}

	if (bHit)
	{
		// Apply Without Moving이 꺼져 있으면 마우스가 움직였을 때만 칠한다
		const bool bMoved = (Hit - LastHit).Length() > 1e-3f;
		if (Panel.GetBrush().bApplyWithoutMoving || bMoved)
			ApplyStroke(*Terrain, Hit, bShiftDown, DeltaTime, Panel);
		LastHit = Hit;
	}
	return true;
}
