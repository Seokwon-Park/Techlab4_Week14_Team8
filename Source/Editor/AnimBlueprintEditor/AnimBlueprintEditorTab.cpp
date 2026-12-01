#include "EnginePCH.h"
#include "AnimBlueprintEditorTab.h"
#include "AnimBlueprintEditor.h"
#include "Core/Misc/Paths.h"

#include "Editor/SkeletalPreviewEditor/SkeletalPreviewViewportPanel.h"
#include "Panels/AnimBlueprintGraphPanel.h"
#include "Panels/AnimBlueprintDetailsPanel.h"

namespace
{
    class FAnimBlueprintNavigationPanel final : public TAssetEditorPanel<FAnimBlueprintEditor>
    {
    public:
        explicit FAnimBlueprintNavigationPanel(FAnimBlueprintEditor& InEditor)
            : TAssetEditorPanel<FAnimBlueprintEditor>(InEditor, "My Blueprint", "AnimBlueprintPanel")
        {
        }

    private:
        void DrawContent() override
        {
            if (ImGui::CollapsingHeader("Graphs", ImGuiTreeNodeFlags_DefaultOpen))
            {
                if (const FAnimBlueprintGraph* Root = Editor.FindGraph(Editor.GetBlueprintData().RootGraphId))
                    DrawGraph(*Root, Editor.GetCurrentGraph(), true);
            }
        }

        void DrawGraph(const FAnimBlueprintGraph& Graph, const FAnimBlueprintGraph* CurrentGraph, bool bRoot)
        {
            ImGui::PushID(Graph.Id);
            ImGuiTreeNodeFlags Flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow |
                ImGuiTreeNodeFlags_OpenOnDoubleClick;
            bool bHasChildren = false;
            for (const FAnimBlueprintNode& Node : Graph.Nodes)
                bHasChildren |= Node.ChildGraphId != INDEX_NONE;
            if (!bHasChildren)
                Flags |= ImGuiTreeNodeFlags_Leaf;
            if (&Graph == CurrentGraph)
                Flags |= ImGuiTreeNodeFlags_Selected;
            if (bRoot || Graph.Type == EAnimBlueprintGraphType::StateMachine)
                Flags |= ImGuiTreeNodeFlags_DefaultOpen;

            const bool bOpen = ImGui::TreeNodeEx("Graph", Flags, "%s", Graph.Name.c_str());
            if (&Graph != CurrentGraph && ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
                Editor.NavigateToGraph(Graph.Id);

            if (bOpen)
            {
                for (const FAnimBlueprintNode& Node : Graph.Nodes)
                {
                    const FAnimBlueprintGraph* Child = Editor.FindGraph(Node.ChildGraphId);
                    if (Child && Child->ParentGraphId == Graph.Id && Child->OwnerNodeId == Node.Id)
                        DrawGraph(*Child, CurrentGraph, false);
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }
    };
}

FAnimBlueprintEditorTab::FAnimBlueprintEditorTab(FAnimBlueprintEditor& InEditor)
    : FDockedAssetEditorTab(InEditor, "AnimBlueprintEditorLayout", "AnimBlueprintPanelClass")
    , Editor(InEditor)
{
    RegisterPanel(MakeUnique<FSkeletalPreviewViewportPanel>(InEditor));
    RegisterPanel(MakeUnique<FAnimBlueprintGraphPanel>(InEditor));
    RegisterPanel(MakeUnique<FAnimBlueprintDetailsPanel>(InEditor));
    RegisterPanel(MakeUnique<FAnimBlueprintNavigationPanel>(InEditor));
}

void FAnimBlueprintEditorTab::BeforeRender()
{
    Editor.SetViewportState(0, 0, {});
}

void FAnimBlueprintEditorTab::BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size)
{
    ImGui::DockBuilderAddNode(InDockSpaceId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(InDockSpaceId, Size);

    ImGuiID GraphId = InDockSpaceId;

    const ImGuiID DetailsId = ImGui::DockBuilderSplitNode(GraphId, ImGuiDir_Right, 0.25f, nullptr, &GraphId);
    ImGuiID ViewportId = ImGui::DockBuilderSplitNode(GraphId, ImGuiDir_Left, 0.26f, nullptr, &GraphId);
    const ImGuiID NavigationId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Down, 0.54f, nullptr, &ViewportId);

    ImGui::DockBuilderDockWindow(Panels[0]->GetWindowName(), ViewportId);
    ImGui::DockBuilderDockWindow(Panels[1]->GetWindowName(), GraphId);
    ImGui::DockBuilderDockWindow(Panels[2]->GetWindowName(), DetailsId);
    ImGui::DockBuilderDockWindow(Panels[3]->GetWindowName(), NavigationId);

    ImGui::DockBuilderFinish(InDockSpaceId);
}
const char* FAnimBlueprintEditorTab::GetTabName() const
{
    DisplayName = FPaths::ToUtf8(FPaths::FromUtf8(Editor.GetAssetPath()).filename());
    DisplayName += Editor.HasUnsavedChanges() ? " * (AnimBlueprint)" : " (AnimBlueprint)";
    DisplayName += "###AssetEditor:" + Editor.GetAssetPath();
    return DisplayName.c_str();
}

void FAnimBlueprintEditorTab::DrawMenuBar()
{
    if (ImGui::BeginMenu("File"))
    {
        if (ImGui::MenuItem("Save", "Ctrl+S"))
        {
            Editor.RequestSave();
        }

        ImGui::EndMenu();
    }

    FDockedAssetEditorTab::DrawMenuBar();
}

void FAnimBlueprintEditorTab::OnRender(bool bActive)
{
    if (bActive && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false))
    {
        Editor.RequestSave();
    }

    FDockedAssetEditorTab::OnRender(bActive);
}

void FAnimBlueprintEditorTab::OnCloseRequested()
{
    Editor.HandleTabClose(*this);
}
