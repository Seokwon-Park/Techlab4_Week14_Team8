#pragma once

#include "Editor/AssetEditor/AssetEditorPanel.h"
#include "Editor/BlendSpaceEditor/BlendSpace2DEditor.h"

// 오른쪽 Asset Details: 저장, 축 설정(Horizontal / Vertical Axis), 샘플 목록과 고른 샘플 편집,
// 샘플 더하기, 미리보기 입력과 가중치, 재생.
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
	void DrawAddSample();
	void DrawPreview();

	int32 AddAnimation = -1;
	float AddValue[2] = { 0.0f, 0.0f };
	FString SampleMessage;
	bool bLoop = true;
};
