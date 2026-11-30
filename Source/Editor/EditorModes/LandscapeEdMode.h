// Source/Editor/EditorModes/LandscapeEdMode.h
// Landscape 모드의 실제 동작 (UE FEdModeLandscape 자리). 패널(FLandscapeModePanel)은 값만 들고, 여기서 지형을 고친다.
//
// 흐름 (매 프레임, 레벨 뷰포트 위에서 Landscape 모드일 때 UEditorEngine::UpdateGizmoAndPicking이 부른다)
//   1) 마우스 레이로 지형을 찾는다 (A의 ATerrain::LineTraceLocal)
//   2) 그 자리에 브러시 원을 그린다 (바깥 원 = 브러시 크기, 안쪽 원 = 감쇠 시작)
//   3) 왼쪽 버튼을 누르고 있으면 도구를 적용한다: Sculpt(Shift = 내리기) / Smooth / Flatten
//      높이는 획 동안 float 사본에 쌓고 uint16으로 되돌려 쓴다 (프레임당 변화가 1단위보다 작아도 사라지지 않게)
//   4) 바뀐 범위의 청크만 다시 만들고, 버튼을 놓으면 충돌(PxHeightField)을 다시 만든다
// 아직 없는 것: 저장(하이트맵 파일 쓰기), 실행 취소, Paint 탭, 나머지 Sculpt 도구, Alpha/Pattern 브러시
#pragma once

#include "Containers/Array.h"
#include "Math/Vector.h"

class ATerrain;
class UWorld;
class FLandscapeModePanel;
struct FRay;

class FLandscapeEdMode
{
public:
	// true면 이번 프레임 마우스를 이 모드가 썼다 (피킹·기즈모를 건너뛴다)
	bool Tick(UWorld* World, const FRay& Ray, bool bLeftDown, bool bShiftDown, float DeltaTime, const FLandscapeModePanel& Panel);

	// 모드를 끄거나 월드가 바뀔 때. 진행 중인 획을 끝낸다
	void EndStroke();

private:
	static ATerrain* FindTerrain(UWorld* World);
	static bool TraceTerrain(const ATerrain& Terrain, const FRay& Ray, FVector& OutHit);
	// 월드 XY의 지형 높이 (그리드 사이는 쌍선형). 지형 밖이면 false
	static bool SampleHeight(const ATerrain& Terrain, float X, float Y, float& OutZ);

	void DrawBrush(UWorld* World, const ATerrain& Terrain, const FVector& Center, float Radius, float FalloffRadius) const;
	void BeginStroke(ATerrain& Terrain, const FVector& Hit, const FLandscapeModePanel& Panel);
	void ApplyStroke(ATerrain& Terrain, const FVector& Hit, bool bInvert, float DeltaTime, const FLandscapeModePanel& Panel);

	ATerrain* StrokeTerrain = nullptr;
	bool bStroking = false;
	TArray<float> WorkHeights;     // 획 동안의 높이 (원본 uint16 단위, 소수 포함)
	float FlattenTargetRaw = 0.0f; // Flatten 목표 높이 (원본 단위)
	FVector LastHit = FVector::ZeroVector;
};
