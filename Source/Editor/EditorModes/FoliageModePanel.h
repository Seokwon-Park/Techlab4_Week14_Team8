// Source/Editor/EditorModes/FoliageModePanel.h
// UE5 Foliage 모드 툴킷 패널 (Shift+3). 지금은 UI만 있다: 도구·브러시 값·Foliage 목록을 고칠 수 있지만 아직 배치하지 않는다.
// 도구 중 Select·Lasso·Paint·Reapply·Single·Fill·Erase는 고른 상태로 남는 도구이고,
// All·Deselect·Invalid·Remove·Move는 누르는 순간 한 번 실행되는 동작이다 (UE와 같다).
#pragma once

#include "Editor/EditorModes/ModeToolkitUI.h"
#include "Containers/Array.h"
#include "Core/EngineString.h"

class FFoliageModePanel : public ModeToolkitUI::FModePanelBase
{
public:
	FFoliageModePanel() : FModePanelBase(EEditorModeID::Foliage) {}
	const char* GetPanelName() const override { return "Foliage"; }

	// 이후 배치 구현이 읽을 Foliage 타입 하나 (UE UFoliageType_InstancedStaticMesh 자리)
	struct FFoliageTypeEntry
	{
		FString MeshKey;               // 스태틱 메시 에셋 키
		bool bPaint = true;            // 칠할 대상에 포함 (목록 왼쪽 체크)
		float Density = 100.0f;        // 1000x1000 cm(10m x 10m)당 개수
		float Radius = 0.0f;           // 인스턴스 사이 최소 거리 (cm)
		float ScaleMin = 1.0f;
		float ScaleMax = 1.0f;
		bool bAlignToNormal = true;
		bool bRandomYaw = true;
		float HeightMin = -262144.0f;  // 이 높이 범위 안에만 놓는다 (cm)
		float HeightMax = 262144.0f;
		float SlopeMin = 0.0f;         // 이 경사 범위 안에만 놓는다 (도)
		float SlopeMax = 45.0f;
		float CullDistance = 20000.0f; // 이 거리보다 멀면 그리지 않는다 (cm)
		int InstanceCount = 0;
	};

	struct FBrushOptions
	{
		float BrushSize = 512.0f;      // 지름 (cm)
		float PaintDensity = 0.5f;
		float EraseDensity = 0.0f;
		bool bSingleInstanceMode = false;
		int SingleInstanceType = 0;    // 0 All Selected, 1 Cycle Through, 2 Random
		bool bPlaceInCurrentLevel = false;
		// 칠할 표면 (UE Filters)
		bool bFilterLandscape = true;
		bool bFilterStaticMesh = true;
		bool bFilterBSP = true;
		bool bFilterFoliage = false;
		bool bFilterTranslucent = false;
	};

	int GetTool() const { return Tool; }
	const FBrushOptions& GetBrush() const { return Brush; }
	const TArray<FFoliageTypeEntry>& GetFoliageTypes() const { return FoliageTypes; }

protected:
	void DrawContents() override;

private:
	void DrawToolOptions();
	void DrawFoliageList();
	void DrawFoliageTypeDetails(FFoliageTypeEntry& Entry);
	void DrawAddFoliagePopup();
	void RunAction(int ActionIndex);

	int Tool = 5;   // Paint
	FBrushOptions Brush;
	TArray<FFoliageTypeEntry> FoliageTypes;
	int SelectedType = -1;
	char Search[128] = {};
	char AddSearch[128] = {};
	bool bShowTypeDetails = true;
	FString LastActionMessage;
};
