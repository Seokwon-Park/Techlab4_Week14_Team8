#pragma once

#include "Editor/AssetEditor/AssetEditorPanel.h"
#include "Editor/BlendSpaceEditor/BlendSpace2DEditor.h"

// 오른쪽 Asset Details: 저장, 축 설정(Horizontal / Vertical Axis), 샘플 목록과 고른 샘플 편집,
// 미리보기 입력과 가중치, 재생.
class FBlendSpace2DDetailsPanel : public TAssetEditorPanel<FBlendSpace2DEditor>
{
public:
	explicit FBlendSpace2DDetailsPanel(FBlendSpace2DEditor& InEditor)
		: TAssetEditorPanel<FBlendSpace2DEditor>(InEditor, "Asset Details", "BlendSpace2DPanel")
	{
	}

protected:
	void DrawContent() override;

private:
	void DrawAxis(int32 Axis);
	void DrawSamples();
	void DrawPreview();
	// Aim Offset 전용: 기준 포즈와 미리보기 포즈
	void DrawAimOffset();
	// 시퀀스 하나를 고르는 콤보. 바뀌면 true이고 OutAnimation에 고른 것이 들어간다 (None이면 nullptr)
	bool DrawPoseSelector(const char* Label, const char* NoneLabel, class UAnimSequence* Current, class UAnimSequence*& OutAnimation);
	FString SampleMessage;
	bool bLoop = true;
};
