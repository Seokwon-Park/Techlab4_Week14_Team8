#pragma once

#include "Editor/AssetEditor/DockedAssetEditorTab.h"

class FBlendSpace2DEditor;

class FBlendSpace2DEditorTab : public FDockedAssetEditorTab
{
public:
	explicit FBlendSpace2DEditorTab(FBlendSpace2DEditor& InEditor);

	void OnRender(bool bActive) override;

private:
	void BeforeRender() override;
	void BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size) override;

	FBlendSpace2DEditor& BlendSpaceEditor;
};
