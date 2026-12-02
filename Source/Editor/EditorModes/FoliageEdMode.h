// Source/Editor/EditorModes/FoliageEdMode.h
// Foliage 모드의 실제 동작 (UE FEdModeFoliage 자리). 패널(FFoliageModePanel)은 값만 들고, 여기서 인스턴스를 놓고 지운다.
//
// 흐름 (매 프레임, 레벨 뷰포트 위에서 Foliage 모드일 때 UEditorEngine::UpdateGizmoAndPicking이 부른다)
//   1) 마우스 레이로 표면(지형 / 스태틱 메시, 패널 Filters에 따라)을 찾고 브러시 원을 그린다
//   2) 왼쪽 버튼으로 도구를 쓴다
//      Paint  : 누르고 있는 동안 브러시 안을 체크된 타입마다 Density × Paint Density까지 채운다 (Shift = 지우기)
//      Erase  : 브러시 안의 체크된 타입을 Density × Erase Density만 남기고 지운다
//      Single : 누를 때마다 한 개 (Single Instance Mode의 All Selected / Cycle Through / Random)
//      Fill   : 누른 표면(지형 전체 또는 그 메시)을 Density만큼 채운다
//   3) 놓을 자리는 위에서 아래로 레이를 쏴서 찾고, 타입의 높이·경사 범위와 최소 간격(Radius)을 지키는 곳에만 놓는다.
//      크기는 Scale Min~Max, 회전은 Random Yaw와 Align to Normal을 따른다
//   4) 버튼을 놓으면 그 획 전체가 레벨 실행 취소 한 단계("Level Edit")가 된다 (인스턴스는 .scene에 저장되는 값이라 스냅샷에 들어간다)
//   5) 인스턴스 선택 (UE와 같은 도구): Select = 클릭(Ctrl 추가·빼기), Lasso = 브러시로 칠해 고르기(Shift 빼기).
//      All·Deselect·Invalid·Remove는 패널 버튼이 부르는 동작이다. 선택은 에디터에만 있고 저장하지 않는다. 고른 인스턴스는 주황 상자로 보인다
//   6) Reapply: 브러시 안 인스턴스에 지금 타입 설정을 다시 적용한다 (표면에 다시 붙이기, Scale 범위, Align to Normal, 높이·경사 규칙에 안 맞으면 지운다)
// 아직 없는 것: Move(레벨이 하나라 할 일이 없다), 고른 인스턴스를 기즈모로 옮기기
#pragma once

#include "Containers/Array.h"
#include "Math/Vector.h"
#include "Math/Vector4.h"

#include <random>

class AInstancedFoliageActor;
class FFoliageModePanel;
class UPrimitiveComponent;
class UWorld;
struct FRay;

class FFoliageEdMode
{
public:
	// true면 이번 프레임 마우스를 이 모드가 썼다 (피킹·기즈모를 건너뛴다)
	bool Tick(UWorld* World, const FRay& Ray, bool bLeftDown, bool bShiftDown, float DeltaTime, const FFoliageModePanel& Panel);
	// 모드를 끄거나 뷰포트 밖으로 나갈 때. 바뀐 것이 있으면 레벨 실행 취소 한 단계로 남긴다
	void EndStroke();

	// ---- 인스턴스 선택 (패널 버튼이 부른다). 돌려주는 값 = 영향받은 인스턴스 수 ----
	int32 SelectAllOfCheckedTypes(AInstancedFoliageActor& Foliage);
	void ClearSelection();
	// 아래 표면에서 떠 있거나 묻힌 인스턴스 (UE Select Invalid)
	int32 SelectInvalid(UWorld* World, AInstancedFoliageActor& Foliage);
	// 고른 인스턴스를 지운다. 호출한 쪽이 레벨 실행 취소 단계를 남긴다
	int32 RemoveSelected(AInstancedFoliageActor& Foliage);
	int32 GetSelectedCount() const;

private:
	struct FSurfaceHit
	{
		FVector Point = FVector::ZeroVector;
		FVector Normal = FVector(0.0f, 0.0f, 1.0f);
		UPrimitiveComponent* Component = nullptr;
	};

	// 레이가 처음 닿는 표면. 패널 Filters가 허용하지 않는 표면이면 false
	static bool TraceSurface(UWorld* World, const FRay& Ray, const FFoliageModePanel& Panel, FSurfaceHit& OutHit);
	// (X, Y) 위 TopZ에서 아래로. 법선은 옆 두 점을 더 쏴서 구한다 (메시 트레이스는 법선을 주지 않는다)
	static bool TraceDown(UWorld* World, float X, float Y, float TopZ, const FFoliageModePanel& Panel, FSurfaceHit& OutHit);

	void DrawBrush(UWorld* World, const FVector& Center, float Radius, const FVector4& Color) const;

	// 체크된 타입마다 브러시 안을 목표 개수까지 채운다. 놓은 수
	int32 PaintInBrush(UWorld* World, AInstancedFoliageActor& Foliage, const FVector& Center, float Radius, const FFoliageModePanel& Panel);
	// 체크된 타입마다 브러시 안을 KeepFraction × 목표 개수만 남긴다. 지운 수
	int32 EraseInBrush(AInstancedFoliageActor& Foliage, const FVector& Center, float Radius, float KeepFraction);
	int32 PlaceSingle(AInstancedFoliageActor& Foliage, const FSurfaceHit& Hit, const FFoliageModePanel& Panel);
	int32 FillSurface(UWorld* World, AInstancedFoliageActor& Foliage, const FSurfaceHit& Hit, const FFoliageModePanel& Panel);

	// 선택 배열을 Foliage의 인스턴스 수에 맞춘다 (다른 액터 = 실행 취소로 월드가 바뀜 → 비운다)
	void SyncSelection(const AInstancedFoliageActor* Foliage);
	// Mask가 1인 인스턴스를 지우고, 선택·Reapply 표시도 같이 당긴다
	int32 RemoveMasked(AInstancedFoliageActor& Foliage, const TArray<uint8>& Mask);
	// 레이에 처음 닿는 인스턴스 (메시 경계 구 기준). 없으면 -1
	static int32 PickInstance(const AInstancedFoliageActor& Foliage, const FRay& Ray);
	void SelectInBrush(const AInstancedFoliageActor& Foliage, const FVector& Center, float Radius, bool bSelect);
	int32 ReapplyInBrush(UWorld* World, AInstancedFoliageActor& Foliage, const FVector& Center, float Radius, const FFoliageModePanel& Panel);
	void DrawSelection(UWorld* World, const AInstancedFoliageActor& Foliage) const;

	// 타입 규칙(높이·경사)을 보고 놓는다. Nearby가 있으면 같은 타입 최소 간격도 지킨다 (놓으면 Nearby에 더한다)
	bool TryPlace(AInstancedFoliageActor& Foliage, int32 TypeIndex, const FSurfaceHit& Hit, TArray<FVector>* Nearby);

	bool bStroking = false;
	bool bChanged = false;
	bool bWasDown = false;
	int32 CycleIndex = 0;
	const AInstancedFoliageActor* SelectionOwner = nullptr;
	TArray<uint8> Selection;      // 인스턴스 번호마다 1 = 고름
	TArray<uint8> Reapplied;      // 이번 Reapply 획에서 이미 다시 적용한 인스턴스 (누르고 있어도 크기·위치가 계속 바뀌지 않게)
	std::mt19937 Rng{ 1234567u };
};
