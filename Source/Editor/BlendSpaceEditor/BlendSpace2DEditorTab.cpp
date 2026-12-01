#include "EnginePCH.h"
#include "BlendSpace2DEditorTab.h"
#include "BlendSpace2DEditor.h"
#include "Editor/SkeletalPreviewEditor/SkeletalPreviewViewportPanel.h"
#include "Panels/BlendSpace2DGridPanel.h"
#include "Panels/BlendSpace2DDetailsPanel.h"
#include "Panels/BlendSpacePlayPanel.h"

FBlendSpace2DEditorTab::FBlendSpace2DEditorTab(FBlendSpace2DEditor& InEditor)
	: FDockedAssetEditorTab(InEditor, "BlendSpace2DWorkspace", "BlendSpace2DPanelClass")
	, BlendSpaceEditor(InEditor)
{
	RegisterPanel(MakeUnique<FSkeletalPreviewViewportPanel>(InEditor));
	RegisterPanel(MakeUnique<FBlendSpace2DGridPanel>(InEditor));
	RegisterPanel(MakeUnique<FBlendSpace2DDetailsPanel>(InEditor));
	RegisterPanel(MakeUnique<FBlendSpaceAssetBrowserPanel>(InEditor));
}

void FBlendSpace2DEditorTab::OnRender(bool bActive)
{
	// Ctrl+S: 이 탭이 앞에 있을 때 저장
	if (bActive && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false) && BlendSpaceEditor.IsDirty())
		BlendSpaceEditor.Save();
	FDockedAssetEditorTab::OnRender(bActive);
}

void FBlendSpace2DEditorTab::BeforeRender()
{
	// 패널이 그려지지 않은 프레임에는 프리뷰 입력을 비운다.
	BlendSpaceEditor.SetViewportState(0, 0, {});
}

void FBlendSpace2DEditorTab::BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size)
{

	ImGui::DockBuilderAddNode(InDockSpaceId, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(InDockSpaceId, Size);

	ImGuiID ViewportId = InDockSpaceId;
	const ImGuiID DetailsId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Left, 0.24f, nullptr, &ViewportId);
	const ImGuiID BrowserId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Right, 0.27f, nullptr, &ViewportId);
	const ImGuiID GridId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Down, 0.40f, nullptr, &ViewportId);

	ImGui::DockBuilderDockWindow(Panels[0]->GetWindowName(), ViewportId);
	ImGui::DockBuilderDockWindow(Panels[1]->GetWindowName(), GridId);
	ImGui::DockBuilderDockWindow(Panels[2]->GetWindowName(), DetailsId);
	ImGui::DockBuilderDockWindow(Panels[3]->GetWindowName(), BrowserId);
	ImGui::DockBuilderFinish(InDockSpaceId);
}
