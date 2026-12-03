#include "EnginePCH.h"
#include "AnimBlueprintEditorTab.h"
#include "AnimBlueprintEditor.h"
#include "Core/Misc/Paths.h"

#include <cstdio>

#include "Editor/EditorUI/EditorIcons.h"
#include "Editor/SkeletalPreviewEditor/SkeletalPreviewViewportPanel.h"
#include "Panels/AnimBlueprintGraphPanel.h"
#include "Panels/AnimBlueprintDetailsPanel.h"

namespace
{
    // UE5 My Blueprint / Details의 섹션 머리줄 (어두운 막대에 접기 화살표)
    bool SectionHeader(const char* Label, ImGuiTreeNodeFlags Flags = ImGuiTreeNodeFlags_DefaultOpen)
    {
        ImGui::PushStyleColor(ImGuiCol_Header, ImGui::GetStyleColorVec4(ImGuiCol_TableHeaderBg));
        ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
        ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
        const bool bOpen = ImGui::CollapsingHeader(Label, Flags);
        ImGui::PopStyleColor(3);
        return bOpen;
    }

    // 머리줄 오른쪽 [+] 버튼. 머리줄은 AllowOverlap으로 그려야 한다.
    bool HeaderAddButton(const char* Id, const char* Tooltip)
    {
        const float S = EditorIcons::GetScale();
        const ImVec2 HeaderMin = ImGui::GetItemRectMin();
        const ImVec2 HeaderMax = ImGui::GetItemRectMax();
        const float Size = HeaderMax.y - HeaderMin.y;
        const ImVec2 Restore = ImGui::GetCursorScreenPos();
        ImGui::SetCursorScreenPos(ImVec2(HeaderMax.x - Size - 4.0f * S, HeaderMin.y));
        ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
        const bool bPressed = ImGui::Button(Id, ImVec2(Size, Size));
        ImGui::PopStyleColor();
        const ImVec2 Center((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f, (HeaderMin.y + HeaderMax.y) * 0.5f);
        const float Half = Size * 0.22f;
        ImDrawList* DL = ImGui::GetWindowDrawList();
        const ImU32 Green = IM_COL32(110, 200, 90, 255);
        DL->AddLine(ImVec2(Center.x - Half, Center.y), ImVec2(Center.x + Half, Center.y), Green, 2.0f * S);
        DL->AddLine(ImVec2(Center.x, Center.y - Half), ImVec2(Center.x, Center.y + Half), Green, 2.0f * S);
        ImGui::SetItemTooltip("%s", Tooltip);
        ImGui::SetCursorScreenPos(Restore);
        return bPressed;
    }

    // UE 변수 타입 색: Boolean 어두운 빨강, Float 연두
    ImU32 GetVariableTypeColor(EAnimBlueprintVariableType Type)
    {
        return Type == EAnimBlueprintVariableType::Float ? IM_COL32(160, 250, 68, 255) : IM_COL32(146, 0, 0, 255);
    }

    const char* GetVariableTypeName(EAnimBlueprintVariableType Type)
    {
        return Type == EAnimBlueprintVariableType::Float ? "Float" : "Boolean";
    }

    // 왼쪽 아래: UE5 My Blueprint. ANIMATION GRAPHS(AnimGraph와 상태 머신·상태 그래프), VARIABLES([+]로 추가)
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
            EditorIcons::SearchBox("##MyBlueprintSearch", Search, sizeof(Search), "Search");
            ImGui::Spacing();

            if (SectionHeader("ANIMATION GRAPHS"))
            {
                if (const FAnimBlueprintGraph* Root = Editor.FindGraph(Editor.GetBlueprintData().RootGraphId))
                {
                    if (GraphMatches(*Root))
                        DrawGraph(*Root, Editor.GetCurrentGraph(), true);
                }
            }

            DrawVariables();
        }

        // 검색어가 있으면 이 그래프나 그 아래 어딘가의 이름이 맞을 때만 보인다
        bool GraphMatches(const FAnimBlueprintGraph& Graph) const
        {
            if (EditorIcons::MatchesFilter(Graph.Name.c_str(), Search))
                return true;

            for (const FAnimBlueprintNode& Node : Graph.Nodes)
            {
                const FAnimBlueprintGraph* Child = Editor.FindGraph(Node.ChildGraphId);
                if (Child && Child->ParentGraphId == Graph.Id && Child->OwnerNodeId == Node.Id && GraphMatches(*Child))
                    return true;
            }
            return false;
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
            if (bRoot || Graph.Type == EAnimBlueprintGraphType::StateMachine || Search[0] != '\0')
                Flags |= ImGuiTreeNodeFlags_DefaultOpen;

            const bool bOpen = ImGui::TreeNodeEx("Graph", Flags, "%s", Graph.Name.c_str());
            if (&Graph != CurrentGraph && ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
                Editor.NavigateToGraph(Graph.Id);

            if (bOpen)
            {
                for (const FAnimBlueprintNode& Node : Graph.Nodes)
                {
                    const FAnimBlueprintGraph* Child = Editor.FindGraph(Node.ChildGraphId);
                    if (Child && Child->ParentGraphId == Graph.Id && Child->OwnerNodeId == Node.Id && GraphMatches(*Child))
                        DrawGraph(*Child, CurrentGraph, false);
                }
                ImGui::TreePop();
            }
            ImGui::PopID();
        }

        // UE처럼 [+]를 누르면 NewVar 이름으로 바로 만들고 골라 둔다. 타입은 이후에 바꿀 수 없어 메뉴에서 고른다
        void AddVariable(EAnimBlueprintVariableType Type)
        {
            char Name[64] = "NewVar";
            for (int32 Index = 0; ; ++Index)
            {
                if (Index > 0)
                    std::snprintf(Name, sizeof(Name), "NewVar_%d", Index);

                bool bTaken = false;
                for (const FAnimBlueprintVariable& Variable : Editor.GetVariables())
                    bTaken |= Variable.Name == Name;
                if (!bTaken)
                    break;
            }

            if (Editor.AddVariable(Name, Type))
                Editor.SelectVariable(Name);
        }

        void DrawVariables()
        {
            const bool bOpen = SectionHeader("VARIABLES", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
            if (HeaderAddButton("##AddVariable", "Add a new variable"))
                ImGui::OpenPopup("##AddVariableMenu");

            if (ImGui::BeginPopup("##AddVariableMenu"))
            {
                if (ImGui::MenuItem("Boolean"))
                    AddVariable(EAnimBlueprintVariableType::Bool);
                if (ImGui::MenuItem("Float"))
                    AddVariable(EAnimBlueprintVariableType::Float);
                ImGui::EndPopup();
            }

            if (!bOpen)
                return;

            const float S = EditorIcons::GetScale();
            ImDrawList* DL = ImGui::GetWindowDrawList();
            FString RemoveName;

            for (const FAnimBlueprintVariable& Variable : Editor.GetVariables())
            {
                if (!EditorIcons::MatchesFilter(Variable.Name.c_str(), Search))
                    continue;

                ImGui::PushID(Variable.Name.c_str());
                const float H = ImGui::GetTextLineHeight() + 4.0f * S;
                const ImVec2 Min = ImGui::GetCursorScreenPos();
                const bool bSelected = Editor.GetSelectedVariable() == Variable.Name;
                if (ImGui::Selectable("##Var", bSelected, 0, ImVec2(0.0f, H)))
                    Editor.SelectVariable(Variable.Name);
                ImGui::SetItemTooltip("%s (%s)", Variable.Name.c_str(), GetVariableTypeName(Variable.Type));

                if (ImGui::BeginPopupContextItem())
                {
                    if (ImGui::MenuItem("Delete", "Del"))
                        RemoveName = Variable.Name;
                    ImGui::EndPopup();
                }

                // 타입 색 알약 + 이름 (UE My Blueprint 변수 줄)
                const float MidY = Min.y + H * 0.5f;
                const float PillX = Min.x + 12.0f * S;
                DL->AddRectFilled(ImVec2(PillX, MidY - 3.0f * S), ImVec2(PillX + 16.0f * S, MidY + 3.0f * S),
                    GetVariableTypeColor(Variable.Type), 3.0f * S);
                DL->AddText(ImVec2(PillX + 24.0f * S, Min.y + (H - ImGui::GetFontSize()) * 0.5f),
                    ImGui::GetColorU32(ImGuiCol_Text), Variable.Name.c_str());
                ImGui::PopID();
            }

            if (Editor.GetVariables().IsEmpty())
                ImGui::TextDisabled("  No variables. Press + to add one.");

            // Delete: 이 패널에 포커스가 있을 때 고른 변수를 지운다
            if (RemoveName.empty() && !Editor.GetSelectedVariable().empty() &&
                ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) &&
                !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
            {
                RemoveName = Editor.GetSelectedVariable();
            }

            if (!RemoveName.empty())
                Editor.RemoveVariable(RemoveName);
        }

        char Search[128] = {};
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
    RegisterPanel(MakeUnique<FAnimBlueprintPreviewEditorPanel>(InEditor));
}

void FAnimBlueprintEditorTab::BeforeRender()
{
    Editor.SetViewportState(0, 0, {});
}

void FAnimBlueprintEditorTab::BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size)
{
    // UE5 AnimBP 에디터: 왼쪽 위 Viewport, 왼쪽 아래 My Blueprint, 가운데 AnimGraph,
    // 오른쪽 위 Details, 오른쪽 아래 Anim Preview Editor
    ImGui::DockBuilderAddNode(InDockSpaceId, ImGuiDockNodeFlags_DockSpace);
    ImGui::DockBuilderSetNodeSize(InDockSpaceId, Size);

    ImGuiID GraphId = InDockSpaceId;

    ImGuiID DetailsId = ImGui::DockBuilderSplitNode(GraphId, ImGuiDir_Right, 0.2f, nullptr, &GraphId);
    const ImGuiID PreviewEditorId = ImGui::DockBuilderSplitNode(DetailsId, ImGuiDir_Down, 0.48f, nullptr, &DetailsId);
    ImGuiID ViewportId = ImGui::DockBuilderSplitNode(GraphId, ImGuiDir_Left, 0.32f, nullptr, &GraphId);
    const ImGuiID NavigationId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Down, 0.52f, nullptr, &ViewportId);

    ImGui::DockBuilderDockWindow(Panels[0]->GetWindowName(), ViewportId);
    ImGui::DockBuilderDockWindow(Panels[1]->GetWindowName(), GraphId);
    ImGui::DockBuilderDockWindow(Panels[2]->GetWindowName(), DetailsId);
    ImGui::DockBuilderDockWindow(Panels[3]->GetWindowName(), NavigationId);
    ImGui::DockBuilderDockWindow(Panels[4]->GetWindowName(), PreviewEditorId);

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

void FAnimBlueprintEditorTab::DrawToolbar()
{
    // UE5 AnimBP 에디터 위쪽 툴바: Save | Compile | Class Defaults
    const float S = EditorIcons::GetScale();
    const float ButtonHeight = 28.0f * S;
    const float BarHeight = ButtonHeight + 10.0f * S;
    const ImU32 IconGray = ImGui::GetColorU32(ImGuiCol_Text, 0.78f);

    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f * S, 0.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f * S, 4.0f * S));
    if (ImGui::BeginChild("##AnimBlueprintToolbar", ImVec2(0.0f, BarHeight), ImGuiChildFlags_AlwaysUseWindowPadding,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
    {
        ImGui::SetCursorPosY((BarHeight - ButtonHeight) * 0.5f);
        auto Gap = [S]()
        {
            ImGui::SameLine(0.0f, 8.0f * S);
            const ImVec2 P = ImGui::GetCursorScreenPos();
            ImGui::GetWindowDrawList()->AddLine(ImVec2(P.x, P.y + 4.0f * S), ImVec2(P.x, P.y + 24.0f * S),
                ImGui::GetColorU32(ImGuiCol_Separator));
            ImGui::Dummy(ImVec2(1.0f, 0.0f));
            ImGui::SameLine(0.0f, 8.0f * S);
        };

        if (EditorIcons::Button("##AnimBPSave", EEditorIcon::Save, IconGray, nullptr, false, false, ButtonHeight))
            Editor.RequestSave();
        ImGui::SetItemTooltip("Save (Ctrl+S)");

        // Compile: 그래프를 미리보기 인스턴스에 적용한다 (Apply Preview)
        Gap();
        if (EditorIcons::Button("##AnimBPCompile", EEditorIcon::Check, IM_COL32(110, 200, 90, 255), "Compile", false, false, ButtonHeight))
            Editor.RequestApplyPreview();
        ImGui::SetItemTooltip("Compile the graph and restart the preview");

        Gap();
        if (EditorIcons::Button("##AnimBPClassDefaults", EEditorIcon::Details, IconGray, "Class Defaults", false,
            Editor.IsShowingClassDefaults(), ButtonHeight))
            Editor.ShowClassDefaults();
        ImGui::SetItemTooltip("Edit the default values of this animation blueprint");

        // 오른쪽 끝: 같은 메시의 Skeleton / Mesh / Animation / Blueprint / Physics 에디터로 옮겨 간다
        Editor.DrawEditorModeBar(ESkeletalEditorMode::Blueprint, Editor.HasUnsavedChanges());
    }
    ImGui::EndChild();
    ImGui::PopStyleVar(2);
}

void FAnimBlueprintEditorTab::OnRender(bool bActive)
{
    if (bActive && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false))
    {
        Editor.RequestSave();
    }

    if (bActive)
    {
        DrawToolbar();
    }

    FDockedAssetEditorTab::OnRender(bActive);
}

void FAnimBlueprintEditorTab::OnCloseRequested()
{
    Editor.HandleTabClose(*this);
}
