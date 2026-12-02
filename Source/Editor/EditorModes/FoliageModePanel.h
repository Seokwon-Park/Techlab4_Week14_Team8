// Source/Editor/EditorModes/FoliageModePanel.h
// UE5 Foliage 모드 툴킷 패널 (Shift+3). Foliage 타입 목록은 레벨의 AInstancedFoliageActor에 있고(.scene에 저장) 이 패널은 그것을 보여 주고 고친다.
// 도구 동작은 FFoliageEdMode가 한다. Move만 할 일이 없다 (레벨이 하나다).
// 도구 중 Select·Lasso·Paint·Reapply·Single·Fill·Erase는 고른 상태로 남는 도구이고,
// All·Deselect·Invalid·Remove·Move는 누르는 순간 한 번 실행되는 동작이다 (UE와 같다).
#pragma once

#include "Editor/EditorModes/ModeToolkitUI.h"
#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "Foliage/FoliageType.h"

class AInstancedFoliageActor;

class FFoliageModePanel : public ModeToolkitUI::FModePanelBase
{
public:
	FFoliageModePanel() : FModePanelBase(EEditorModeID::Foliage) {}
	const char* GetPanelName() const override { return "Foliage"; }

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

protected:
	void DrawContents() override;

private:
	void DrawToolOptions();
	void DrawFoliageList();
	void DrawFoliageTypeDetails(FFoliageType& Entry);
	void DrawAddFoliagePopup();
	void RunAction(int ActionIndex);

	int Tool = 5;   // Paint
	FBrushOptions Brush;
	int SelectedType = -1;
	// 레벨의 Foliage 액터 (매 프레임 찾는다. 레벨 실행 취소가 월드를 다시 읽으면 바뀐다). bCreate면 없을 때 만든다
	static AInstancedFoliageActor* GetFoliageActor(bool bCreate);
	char Search[128] = {};
	char AddSearch[128] = {};
	bool bShowTypeDetails = true;
	FString LastActionMessage;
};
