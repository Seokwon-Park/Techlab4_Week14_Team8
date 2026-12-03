#pragma once

#include "Editor/AssetEditor/DockedAssetEditorTab.h"
#include "Editor/EditorUI/EditorCommand.h"

class FSkeletonEditor;

class FSkeletonEditorTab : public FDockedAssetEditorTab
{
public:
	explicit FSkeletonEditorTab(FSkeletonEditor& InEditor);

	void DrawMenuBar() override;
	void OnRender(bool bActive) override;

private:
	void BeforeRender() override;
	void BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size) override;
	// 저장, 기본 포즈, 포커스, 미리보기 메시, 오른쪽 끝 에디터 전환 버튼
	void DrawToolbar();

	FSkeletonEditor& SkeletonEditor;
	FEditorCommand SaveCommand;
	FEditorCommand UndoCommand;
	FEditorCommand RedoCommand;
};
