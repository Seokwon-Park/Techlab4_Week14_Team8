// Source/Editor/EditorModes/LandscapeEdMode.h
// Landscape 모드의 실제 동작 (UE FEdModeLandscape 자리). 패널(FLandscapeModePanel)은 값만 들고, 여기서 지형을 고친다.
//
// 흐름 (매 프레임, 레벨 뷰포트 위에서 Landscape 모드일 때 UEditorEngine::UpdateGizmoAndPicking이 부른다)
//   1) 마우스 레이로 지형을 찾는다 (A의 ALandscape::LineTraceLocal)
//   2) 그 자리에 브러시 원을 그린다 (바깥 원 = 브러시 크기, 안쪽 원 = 감쇠 시작)
//   3) 왼쪽 버튼을 누르고 있으면 도구를 적용한다: Sculpt(Shift = 내리기) / Smooth / Flatten
//      높이는 획 동안 float 사본에 쌓고 uint16으로 되돌려 쓴다 (프레임당 변화가 1단위보다 작아도 사라지지 않게)
//   4) 바뀐 범위의 청크만 다시 만들고, 버튼을 놓으면 충돌(PxHeightField)을 다시 만든다
//   5) 획 하나 = 실행 취소 한 단계 (바뀐 범위의 전/후 높이). 높이를 고친 지형은 레벨을 저장할 때 하이트맵 파일에 쓴다
//   6) Paint 탭이면 높이 대신 SplatMap 가중치(RGBA = 레이어 4개)를 칠한다. CPU 사본을 고치고 칠한 픽셀 범위만 GPU 텍스처에 올린다.
//      레벨을 저장할 때 Material.SplatMap 파일(8bit RGBA PNG)에 쓴다
//   7) Sculpt Noise·Erosion(열 침식)·Hydro(물 침식)도 같은 획 규칙을 쓴다. Mirror는 브러시가 아니라 패널의 Apply 버튼 한 번이다
//   8) Ramp: 뷰포트에서 두 점을 찍고 패널의 Add Ramp로 두 점 사이를 곧은 비탈로 만든다 (폭·옆 감쇠)
//   9) 브러시 모양: Circle, Alpha(텍스처 도장, 획 방향으로 돈다), Pattern(월드에 깔린 텍스처). 텍스처 밝기를 세기에 곱한다
// 아직 없는 것: Erase(편집 레이어), Visibility, Copy, Region Select, Component 브러시
#pragma once

#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "Math/Vector.h"

class ALandscape;
class UWorld;
class FEditorUndoHistory;
class FLandscapeModePanel;
struct FRay;
struct FLandscapeCoordinates;

class FLandscapeEdMode
{
public:
	// true면 이번 프레임 마우스를 이 모드가 썼다 (피킹·기즈모를 건너뛴다)
	bool Tick(UWorld* World, const FRay& Ray, bool bLeftDown, bool bShiftDown, float DeltaTime, const FLandscapeModePanel& Panel);

	// 모드를 끄거나 월드가 바뀔 때. 진행 중인 획을 끝내고 실행 취소 단계로 남긴다
	void EndStroke();

	// 획을 실행 취소 단계로 쌓을 곳 (에디터 엔진의 UndoHistory)
	void SetUndoHistory(FEditorUndoHistory* InHistory) { UndoHistory = InHistory; }

	// 지형 샘플 사각형 [MinX..MaxX] x [MinY..MaxY]의 높이가 바뀌었으니 그 범위의 NavMesh 타일을 다시 만들어 달라
	// (획 끝, 실행 취소/다시 실행). 요청이 여러 번 오면 범위를 합친다.
	static void RequestNavigationRebuild(const ALandscape& Terrain, int32 MinX, int32 MinY, int32 MaxX, int32 MaxY);
	// 매 프레임. 요청이 있고 획이 없는 채로 잠깐 지나면 합친 범위에 걸친 타일만 다시 만든다
	// (UE의 Update Navigation Automatically + dirty area. 전체를 다시 만들지 않아서 획마다 멈추지 않는다)
	void TickNavigationRebuild(UWorld* World, float DeltaTime);

	// Manage > New Landscape 한 번에 필요한 값 (UE New Landscape 패널과 같은 단위: cm)
	struct FNewLandscapeDesc
	{
		bool bImport = false;        // false = 평평한 새 하이트맵을 만든다, true = HeightmapPath 파일을 쓴다
		FString HeightmapPath;       // bImport일 때
		FString SplatMapPath;        // bImport일 때 (비워도 된다)
		FVector LocationCm = FVector::ZeroVector;
		float CellSizeCm = 100.0f;   // UE Scale X/Y
		float ZScale = 100.0f;       // UE Scale Z
		int32 ChunkQuads = 64;       // Section Size
		int32 ChunksX = 8;           // Number of Components
		int32 ChunksY = 8;
	};
	// 지형 액터를 놓고 바로 그릴 수 있게 만든다. 새로 만들면 Content/Terrain/Landscape[_N]/Height.png를 쓴다.
	// 레벨에 이미 지형이 있으면 만들지 않는다 (공유 계약: 레벨당 지형 하나). 실패하면 nullptr과 OutError
	static ALandscape* CreateLandscape(UWorld* World, const FNewLandscapeDesc& Desc, FString& OutError);

	// Sculpt > Mirror의 Apply. 기준선(월드 cm) 한쪽 높이를 반대쪽에 거울처럼 복사한다 (UE Mirror Tool).
	// Op: 0 -X to +X, 1 +X to -X, 2 -Y to +Y, 3 +Y to -Y. 실행 취소 한 단계로 남긴다. 결과 한 줄을 OutMessage에
	static bool ApplyMirror(UWorld* World, float PointXCm, float PointYCm, int32 Op, FEditorUndoHistory* History, FString& OutMessage);
	// 레벨 지형의 가운데 (월드 cm). 지형이 없으면 false (Mirror > Recenter)
	static bool GetLandscapeCenterCm(UWorld* World, float& OutXCm, float& OutYCm);

	// Sculpt > Ramp. 뷰포트에서 찍은 점 수 (0~2). 세 번째로 찍으면 처음부터 다시
	int32 GetRampPointCount() const { return RampPointCount; }
	void ResetRamp() { RampPointCount = 0; }
	// 두 점 사이를 곧은 비탈로 (폭 WidthCm, 양옆 SideFalloff 비율만큼 감쇠). 실행 취소 한 단계
	bool ApplyRamp(UWorld* World, float WidthCm, float SideFalloff, FString& OutMessage);

private:
	void DrawRamp(UWorld* World, const FLandscapeModePanel& Panel) const;

	// Alpha·Pattern 브러시 텍스처 (패널에서 고른 경로가 바뀌면 다시 읽는다). 쓸 수 있으면 true
	bool UpdateBrushAlpha(const FLandscapeModePanel& Panel);
	float SampleBrushAlpha(float U, float V, bool bWrap) const;
	// 브러시 중심에서 (DX, DY) 떨어진 점의 세기 (0~1). 모양(Circle·Alpha·Pattern)과 감쇠를 함께 본다. World는 그 점의 월드 XY
	float BrushWeightAt(float DX, float DY, float WorldX, float WorldY, float Radius, const FLandscapeModePanel& Panel) const;
	// 브러시가 덮는 반지름 배수 (Alpha는 돌아간 정사각형이라 √2)
	float BrushExtent(const FLandscapeModePanel& Panel) const;

	// Erosion·Hydro: 브러시 사각형 [MinX..MaxX]×[MinY..MaxY]를 작은 사본에서 시뮬레이션하고, 결과를 브러시 세기로 섞어 WorkHeights에 쓴다
	void ApplyErosion(const FLandscapeCoordinates& Coords, int32 MinX, int32 MinY, int32 MaxX, int32 MaxY, const TArray<float>& BrushWeights,
		float Blend, const FLandscapeModePanel& Panel);
	void ApplyHydroErosion(const FLandscapeCoordinates& Coords, int32 MinX, int32 MinY, int32 MaxX, int32 MaxY, const TArray<float>& BrushWeights,
		float Blend, const FLandscapeModePanel& Panel);

	static ALandscape* FindTerrain(UWorld* World);
	static bool TraceTerrain(const ALandscape& Terrain, const FRay& Ray, FVector& OutHit);
	// 조각 획 동안 쓰는 트레이스: 지금 높이가 아니라 획을 시작할 때의 높이(StartHeights)에 레이를 쏜다.
	// 지금 높이에 쏘면 솟은 지형에 레이가 먼저 닿아 브러시가 카메라 쪽으로 끌려온다 (UE는 처음 자리에서 계속 위로 솟는다)
	bool TraceStrokeStart(const FLandscapeCoordinates& Coords, const FRay& Ray, FVector& OutHit) const;
	float StartHeightAt(const FLandscapeCoordinates& Coords, float GridX, float GridY) const;
	// 월드 XY의 지형 높이 (그리드 사이는 쌍선형). 지형 밖이면 false
	static bool SampleHeight(const ALandscape& Terrain, float X, float Y, float& OutZ);

	// bSquare면 Angle(라디안)만큼 돌린 정사각형 (Alpha 브러시)
	void DrawBrush(UWorld* World, const ALandscape& Terrain, const FVector& Center, float Radius, float FalloffRadius, bool bSquare, float Angle) const;
	// 획 시작. Paint 탭인데 SplatMap을 칠할 수 없으면 false
	bool BeginStroke(ALandscape& Terrain, const FVector& Hit, const FLandscapeModePanel& Panel);
	void ApplyStroke(ALandscape& Terrain, const FVector& Hit, bool bInvert, float DeltaTime, const FLandscapeModePanel& Panel);
	// Paint 탭: SplatMap 가중치를 칠한다 (Paint = 고른 레이어 올리기 / Shift 내리기, Smooth, Flatten)
	void ApplyPaintStroke(ALandscape& Terrain, const FVector& Hit, bool bInvert, float DeltaTime, const FLandscapeModePanel& Panel);
	void EndPaintStroke();

	ALandscape* StrokeTerrain = nullptr;
	bool bStroking = false;
	TArray<float> WorkHeights;     // 획 동안의 높이 (원본 uint16 단위, 소수 포함)
	float FlattenTargetRaw = 0.0f; // Flatten 목표 높이 (원본 단위)
	FVector LastHit = FVector::ZeroVector;

	// 실행 취소용: 획 시작 때의 높이와, 획 동안 바뀐 그리드 범위
	TArray<uint16> StartHeights;
	float StartMinZ = 0.0f, StartMaxZ = 0.0f;   // StartHeights의 월드 높이 범위 (TraceStrokeStart가 레이를 자르는 데 쓴다)
	bool bTouched = false;
	int32 TouchedMinX = 0, TouchedMinY = 0, TouchedMaxX = 0, TouchedMaxY = 0;
	int32 StrokeTool = 0;

	// Paint 획 (bPaintStroke일 때 Touched*는 SplatMap 픽셀 범위)
	bool bPaintStroke = false;
	bool bStrokeRejected = false;   // 칠할 수 없는 지형을 누른 채다. 버튼을 놓을 때까지 다시 시도·경고하지 않는다
	int32 PaintLayer = 0;
	TArray<float> WorkWeights;      // 픽셀마다 레이어 4개 가중치 (합 1). 프레임당 변화가 1/255보다 작아도 쌓이게 float로
	TArray<uint8> StartSplat;       // 획 시작 때 픽셀 (실행 취소용)
	float FlattenWeights[4] = {};   // Paint Flatten 목표 = 획을 시작한 자리의 가중치

	// 획을 연달아 칠하는 동안 매번 다시 만들지 않게, 마지막 요청 뒤 이만큼 조용하면 한 번 만든다
	static constexpr float NavRebuildIdleSeconds = 0.5f;
	static inline float NavRebuildDelay = -1.0f;   // < 0 이면 요청 없음
	static inline FVector NavDirtyMin = FVector::ZeroVector;   // 아직 다시 만들지 않은 범위 (월드 XY, 요청을 합친 것)
	static inline FVector NavDirtyMax = FVector::ZeroVector;
	FEditorUndoHistory* UndoHistory = nullptr;

	bool bWasLeftDown = false;
	FVector RampPoints[2] = { FVector::ZeroVector, FVector::ZeroVector };
	int32 RampPointCount = 0;

	struct FBrushAlpha
	{
		FString Path;
		int32 Channel = -1;
		int32 Width = 0, Height = 0;
		TArray<float> Values;   // 0~1, 위 행부터
	};
	FBrushAlpha BrushAlpha;
	float StrokeAngle = 0.0f;   // Alpha Auto-Rotate: 마지막으로 끈 방향 (라디안)
	FVector RotateAnchor = FVector::ZeroVector;   // 방향을 잰 마지막 자리
};
