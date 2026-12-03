#include "EnginePCH.h"
#include "SkeletonEditorTab.h"
#include "SkeletonEditor.h"
#include "Panels/SkeletonDetailsPanel.h"
#include "Panels/SkeletonTreePanel.h"

#include "Asset/AssetManager.h"
#include "Core/Misc/Paths.h"
#include "Editor/AnimSequenceEditor/Panels/AnimBrowserPanels.h"
#include "Editor/EditorUI/EditorIcons.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Editor/SkeletalPreviewEditor/SkeletalPreviewViewportPanel.h"

namespace
{
	// 이 스켈레톤으로 재생할 수 있는 애니메이션. 클릭하면 화면의 메시에 재생하고, 더블클릭하면 애니메이션 에디터를 연다.
	class FSkeletonAssetBrowserPanel final : public TAssetEditorPanel<FSkeletonEditor>
	{
	public:
		explicit FSkeletonAssetBrowserPanel(FSkeletonEditor& InEditor)
			: TAssetEditorPanel<FSkeletonEditor>(InEditor, "Asset Browser", "SkeletonPanel")
		{
		}

	protected:
		void DrawContent() override
		{
			if (!Editor.GetMesh())
			{
				ImGui::TextDisabled("No skeletal mesh uses this skeleton.");
				return;
			}

			// 툴바에서 기본 포즈로 돌아갔으면 목록 선택도 푼다
			if (!Editor.GetPreviewAnimation())
			{
				BrowserView.SelectedPath.clear();
			}

			const FString Previous = BrowserView.SelectedPath;
			FString OpenedPath;
			if (BrowserView.Draw(Editor.GetPreviewMeshAssetPath(), FString(), false, OpenedPath))
			{
				Editor.OpenAsset(OpenedPath);
			}
			if (BrowserView.SelectedPath != Previous)
			{
				Editor.SetPreviewAnimation(UAssetManager::LoadAnimSequence(BrowserView.SelectedPath));
			}
		}

	private:
		FAnimAssetBrowserView BrowserView;
	};
}

FSkeletonEditorTab::FSkeletonEditorTab(FSkeletonEditor& InEditor)
	: FDockedAssetEditorTab(InEditor, "SkeletonDockSpace", "SkeletonPanelClass")
	, SkeletonEditor(InEditor)
{
	RegisterPanel(MakeUnique<FSkeletalPreviewViewportPanel>(InEditor));
	RegisterPanel(MakeUnique<FSkeletonTreePanel>(InEditor));
	RegisterPanel(MakeUnique<FSkeletonDetailsPanel>(InEditor));
	RegisterPanel(MakeUnique<FSkeletonAssetBrowserPanel>(InEditor));

	SaveCommand.Label = "Save";
	SaveCommand.Tooltip = "Save this skeleton";
	SaveCommand.IconId = EEditorIcon::Save;
	SaveCommand.Shortcut = { EKeyCode::S, true, false, false };
	SaveCommand.Execute = [this] { SkeletonEditor.Save(); };
	SaveCommand.CanExecute = [this] { return SkeletonEditor.IsDirty(); };

	UndoCommand.Label = "Undo";
	UndoCommand.Shortcut = { EKeyCode::Z, true, false, false };
	UndoCommand.Execute = [this] { SkeletonEditor.Undo(); };
	UndoCommand.CanExecute = [this] { return SkeletonEditor.CanUndo(); };

	RedoCommand.Label = "Redo";
	RedoCommand.Shortcut = { EKeyCode::Y, true, false, false };
	RedoCommand.Execute = [this] { SkeletonEditor.Redo(); };
	RedoCommand.CanExecute = [this] { return SkeletonEditor.CanRedo(); };
}

void FSkeletonEditorTab::DrawMenuBar()
{
	if (ImGui::BeginMenu("Edit"))
	{
		if (ImGui::MenuItem("Undo", "Ctrl+Z", false, SkeletonEditor.CanUndo()))
		{
			SkeletonEditor.Undo();
		}
		if (ImGui::MenuItem("Redo", "Ctrl+Y", false, SkeletonEditor.CanRedo()))
		{
			SkeletonEditor.Redo();
		}
		ImGui::Separator();
		if (ImGui::MenuItem("Save", "Ctrl+S", false, SkeletonEditor.IsDirty()))
		{
			SkeletonEditor.Save();
		}
		if (ImGui::MenuItem("Revert to Saved", nullptr, false, SkeletonEditor.IsDirty()))
		{
			SkeletonEditor.DiscardChanges();
		}
		ImGui::EndMenu();
	}
	FDockedAssetEditorTab::DrawMenuBar();
}

void FSkeletonEditorTab::BeforeRender()
{
	// 패널이 그려지지 않은 프레임에는 프리뷰 입력을 비운다.
	SkeletonEditor.SetViewportState(0, 0, {});
}

void FSkeletonEditorTab::OnRender(bool bActive)
{
	// 독스페이스가 남은 영역을 쓰므로 툴바를 먼저 그린다
	if (bActive && !SkeletonEditor.IsCloseRequested())
	{
		DrawToolbar();
	}
	FDockedAssetEditorTab::OnRender(bActive);
}

void FSkeletonEditorTab::DrawToolbar()
{
	const ImU32 IconColor = EditorColor::TextPrimary;
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + EditorStyle::Scale(4.0f));
	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + EditorStyle::Scale(2.0f));

	EditorCommandUI::ToolbarButton("SkeletonSave", SaveCommand);
	ImGui::SameLine();

	const bool bReferencePose = !SkeletonEditor.GetPreviewAnimation();
	if (EditorIcons::Button("SkeletonRefPose", EEditorIcon::Reset, IconColor, "Reference Pose", false, bReferencePose))
	{
		SkeletonEditor.SetPreviewAnimation(nullptr);
	}
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Stop the preview animation and show the reference pose");
	ImGui::SameLine();
	if (EditorIcons::Button("SkeletonFocus", EEditorIcon::ZoomFit, IconColor, "Focus"))
	{
		SkeletonEditor.FocusMesh();
	}
	if (ImGui::IsItemHovered()) ImGui::SetTooltip("Frame the mesh in the viewport (F)");
	const float ButtonHeight = ImGui::GetItemRectSize().y;
	ImGui::SameLine();

	// 미리보기 메시: 이 스켈레톤을 쓰는 메시 중에서 고른다
	const FString Current = SkeletonEditor.GetPreviewMeshAssetPath();
	const auto FileName = [](const FString& Path) { return FPaths::ToUtf8(FPaths::FromUtf8(Path).filename()); };
	const float ComboY = ImGui::GetCursorPosY() + (ButtonHeight - ImGui::GetFrameHeight()) * 0.5f;   // 옆 버튼과 가운데를 맞춘다
	ImGui::SetCursorPosY(ComboY);
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted("Preview Mesh");
	ImGui::SameLine();
	ImGui::SetCursorPosY(ComboY);
	ImGui::SetNextItemWidth(EditorStyle::Scale(220.0f));
	ImGui::BeginDisabled(SkeletonEditor.GetMeshPaths().IsEmpty());
	if (ImGui::BeginCombo("##PreviewMesh", Current.empty() ? "None" : FileName(Current).c_str()))
	{
		for (const FString& Path : SkeletonEditor.GetMeshPaths())
		{
			ImGui::PushID(Path.c_str());
			if (ImGui::Selectable(FileName(Path).c_str(), Path == Current))
			{
				SkeletonEditor.SetPreviewMesh(Path);
			}
			ImGui::SetItemTooltip("%s", Path.c_str());
			ImGui::PopID();
		}
		ImGui::EndCombo();
	}
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::SetCursorPosY(ComboY - (ButtonHeight - ImGui::GetFrameHeight()) * 0.5f);
	ImGui::Dummy(ImVec2(0.0f, ButtonHeight));

	SkeletonEditor.DrawEditorModeBar(ESkeletalEditorMode::Skeleton, SkeletonEditor.IsDirty());

	ImGui::SetCursorPosY(ImGui::GetCursorPosY() + EditorStyle::Scale(2.0f));
	ImGui::Separator();

	const ImGuiFocusedFlags FocusFlags = ImGuiFocusedFlags_RootAndChildWindows | ImGuiFocusedFlags_DockHierarchy;
	if (ImGui::IsWindowFocused(FocusFlags) && !ImGui::GetIO().WantTextInput)
	{
		for (const FEditorCommand* Command : { &SaveCommand, &UndoCommand, &RedoCommand })
		{
			if (Command->Shortcut.IsPressedThisFrame())
			{
				Command->TryExecute();
			}
		}
	}
}

void FSkeletonEditorTab::BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size)
{
	ImGui::DockBuilderAddNode(InDockSpaceId, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(InDockSpaceId, Size);

	// UE5 스켈레톤 에디터 배치: 왼쪽 Skeleton Tree, 가운데 뷰포트, 오른쪽 위 Details, 오른쪽 아래 Asset Browser
	ImGuiID ViewportId = InDockSpaceId;
	const ImGuiID TreeId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Left, 0.28f, nullptr, &ViewportId);
	ImGuiID DetailsId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Right, 0.34f, nullptr, &ViewportId);
	const ImGuiID BrowserId = ImGui::DockBuilderSplitNode(DetailsId, ImGuiDir_Down, 0.42f, nullptr, &DetailsId);

	ImGui::DockBuilderDockWindow(Panels[0]->GetWindowName(), ViewportId);
	ImGui::DockBuilderDockWindow(Panels[1]->GetWindowName(), TreeId);
	ImGui::DockBuilderDockWindow(Panels[2]->GetWindowName(), DetailsId);
	ImGui::DockBuilderDockWindow(Panels[3]->GetWindowName(), BrowserId);
	ImGui::DockBuilderFinish(InDockSpaceId);
}
