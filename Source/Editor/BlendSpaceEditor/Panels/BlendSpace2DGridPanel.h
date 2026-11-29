#pragma once

#include "Editor/AssetEditor/AssetEditorPanel.h"
#include "Editor/BlendSpaceEditor/BlendSpace2DEditor.h"

// UE5 Blend Space 에디터 아래쪽 격자.
//   - 가로축 = X 입력, 세로축 = Y 입력. 격자 칸은 축 설정의 Grid Divisions다.
//   - 흰 마름모 = 샘플 (고르면 주황). 끌어서 옮긴다 (Snap to Grid면 격자점에 붙는다).
//   - 초록 점 = 미리보기 입력. 빈 곳을 누르고 끌거나, Shift를 누른 채 마우스를 움직이면 따라간다 (UE와 같다).
//   - 얇은 선 = 들로네 삼각형. 미리보기 점이 든 삼각형의 세 샘플이 섞이고, 샘플 옆에 가중치(%)가 보인다.
//   - 빈 곳 우클릭: 그 자리에 샘플 더하기 / 샘플 우클릭: 애니메이션 바꾸기, 지우기. Delete: 고른 샘플 지우기.
class FBlendSpace2DGridPanel : public TAssetEditorPanel<FBlendSpace2DEditor>
{
public:
	explicit FBlendSpace2DGridPanel(FBlendSpace2DEditor& InEditor)
		: TAssetEditorPanel<FBlendSpace2DEditor>(InEditor, "Blend Space", "BlendSpace2DPanel")
	{
	}

protected:
	void DrawContent() override;
	ImGuiWindowFlags GetWindowFlags() const override { return ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse; }

private:
	void DrawContextMenus();

	int32 DraggingSample = -1;
	FVector2 DragValue;            // 끄는 중인 샘플의 (붙인) 자리
	bool bDraggingPreview = false;
	FVector2 ContextValue;         // 우클릭한 자리 (샘플 더하기)
	int32 ContextSample = -1;
	FString ContextMessage;
};
