#include "EnginePCH.h"
#include "AnimBlueprintDetailsPanel.h"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <filesystem>

#include "Editor/AnimBlueprintEditor/AnimBlueprintEditor.h"
#include "Editor/Asset/SkeletonAssetUtils.h"
#include "Animation/AnimSequenceFile.h"
#include "Animation/BlendSpaceFile.h"
#include "Asset/AssetUtils.h"
#include "Editor/EditorUI/EditorStyle.h"

namespace
{
    void DrawFieldLabel(const char* Label)
    {
        const float Left = ImGui::GetCursorPosX();
        ImGui::AlignTextToFramePadding();
        const float LabelWidth = ImGui::GetContentRegionAvail().x * 0.43f;
        ImGui::TextUnformatted(Label);
        if (ImGui::GetItemRectSize().x + ImGui::GetStyle().ItemSpacing.x < LabelWidth)
        {
            ImGui::SameLine();
            ImGui::SetCursorPosX(Left + LabelWidth);
        }
        ImGui::SetNextItemWidth(-FLT_MIN);
    }
}

FAnimBlueprintDetailsPanel::FAnimBlueprintDetailsPanel(FAnimBlueprintEditor& InEditor)
    : TAssetEditorPanel<FAnimBlueprintEditor>(InEditor, "Details", "AnimSequencePanel")
{
}

void FAnimBlueprintDetailsPanel::DrawContent()
{
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 7.0f));

    // UE5처럼 Details는 지금 고른 것 하나만 보인다: 그래프 노드/트랜지션 > My Blueprint 변수 > Class Defaults
    FAnimBlueprintVariable* SelectedVariable = nullptr;
    for (FAnimBlueprintVariable& Variable : Editor.GetVariables())
    {
        if (Variable.Name == Editor.GetSelectedVariable())
        {
            SelectedVariable = &Variable;
            break;
        }
    }

    if (Editor.GetSelectedNode() || Editor.GetSelectedTransition())
    {
        if (ImGui::CollapsingHeader("Selection", ImGuiTreeNodeFlags_DefaultOpen))
        {
            DrawSelection();
        }
    }
    else if (SelectedVariable)
    {
        DrawVariableDetails(*SelectedVariable);
    }
    else
    {
        DrawClassDefaults();
    }

    ImGui::PopStyleVar(2);
}

void FAnimBlueprintDetailsPanel::DrawSelection()
{
    FAnimBlueprintNode* Node = Editor.GetSelectedNode();

    if (Node)
    {
        ImGui::PushID(Node->Id);
        ImGui::TextWrapped("%s", Node->Name.c_str());
        ImGui::Separator();

        switch (Node->Type)
        {
        case EAnimBlueprintNodeType::SequencePlayer:
            DrawAssetSelector(Node->SequencePath, EAssetKind::Sequence);
            break;

        case EAnimBlueprintNodeType::BlendSpacePlayer:
            DrawAssetSelector(Node->BlendSpacePath, EAssetKind::BlendSpace);
            DrawFloatInput("Blend Input X", Node->FloatInput, false);
            break;

        case EAnimBlueprintNodeType::AimOffset:
            DrawAssetSelector(Node->BlendSpacePath, EAssetKind::AimOffset);
            DrawFloatInput("Yaw", Node->FloatInput, false);
            DrawFloatInput("Pitch", Node->PitchInput, false);
            DrawFloatInput("Alpha", Node->AlphaInput, true);
            ImGui::TextWrapped("Float variables named AimYaw and AimPitch are filled automatically for the player's pawn.");
            break;

        case EAnimBlueprintNodeType::TwoWayBlend:
            DrawFloatInput("Alpha", Node->FloatInput, true);
            break;

        case EAnimBlueprintNodeType::StateMachine:
        case EAnimBlueprintNodeType::State:
            if (Node->Type == EAnimBlueprintNodeType::State)
            {
                EditorStyle::Checkbox("Reset On Entry", &Node->bResetOnEntry);
            }

            if (NamingNodeId != Node->Id)
            {
                NamingNodeId = Node->Id;
                std::snprintf(NodeNameBuffer, sizeof(NodeNameBuffer), "%s", Node->Name.c_str());
            }

            DrawFieldLabel("Name");
            if (ImGui::InputText("##Name", NodeNameBuffer, sizeof(NodeNameBuffer), ImGuiInputTextFlags_EnterReturnsTrue))
            {
                Editor.RenameNode(Node->Id, NodeNameBuffer);
            }

            ImGui::TextDisabled("Enter to rename");

            if (ImGui::Button("Open Graph"))
            {
                Editor.OpenNodeGraph(Node->Id);
            }

            ImGui::TextWrapped(Node->Type == EAnimBlueprintNodeType::State ? "Drag from the right edge of a state to the left edge of another state to create a transition." : "Double-click this node to edit states and transitions.");

            if (Node->Type == EAnimBlueprintNodeType::State)
            {
                DrawStateEvent("On Enter", Node->OnEnter);
                DrawStateEvent("On Exit", Node->OnExit);
            }
            break;

        case EAnimBlueprintNodeType::Entry:
            ImGui::TextWrapped("Drag from the right edge of Entry to the left edge of the initial state.");
            break;

        case EAnimBlueprintNodeType::AnyState:
            ImGui::TextWrapped("Drag from the right edge of Any State to the left edge of the destination state.");
            break;

        default:
            ImGui::TextUnformatted("Connect a pose to this output.");
            break;
        }

        if (Node->Type == EAnimBlueprintNodeType::SequencePlayer || Node->Type == EAnimBlueprintNodeType::BlendSpacePlayer)
        {
            ImGui::SeparatorText("Playback");
            EditorStyle::Checkbox("Loop", &Node->bLooping);
            DrawFieldLabel("Play Rate");
            ImGui::DragFloat("##Play Rate", &Node->PlayRate, 0.01f, 0.0f, 5.0f, "%.2f", ImGuiSliderFlags_AlwaysClamp);
        }

        ImGui::TextWrapped("Apply Preview updates node settings and restarts playback.");
        ImGui::PopID();
    }
    else
    {
        NamingNodeId = INDEX_NONE;
        FAnimBlueprintTransition* Transition = Editor.GetSelectedTransition();

        if (Transition)
        {
            const FAnimBlueprintNode* From = Editor.FindNode(Transition->FromStateId);
            const FAnimBlueprintNode* To = Editor.FindNode(Transition->ToStateId);
            ImGui::TextUnformatted("State Transition");
            ImGui::TextWrapped("%s -> %s", From ? From->Name.c_str() : "Missing State", To ? To->Name.c_str() : "Missing State");
            DrawTransitionDetails(*Transition);
            ImGui::TextWrapped("Select the transition and press Delete to remove it. Each direction is a separate transition.");
        }
    }
}

void FAnimBlueprintDetailsPanel::DrawAssetSelector(FString& AssetPath, EAssetKind Kind)
{
    const FString SelectedName = AssetPath.empty() ? "None" : std::filesystem::path(AssetPath).filename().generic_string();
    DrawFieldLabel(Kind == EAssetKind::AimOffset ? "Aim Offset" : Kind == EAssetKind::BlendSpace ? "Blend Space" : "Sequence");
    const bool bOpen = ImGui::BeginCombo("##AnimationAsset", SelectedName.c_str());

    if (ImGui::IsItemHovered() && !AssetPath.empty())
    {
        ImGui::SetTooltip("%s", AssetPath.c_str());
    }

    if (!bOpen)
    {
        return;
    }

    if (ImGui::IsWindowAppearing())
    {
        RefreshAssetList(Kind);
    }

    if (ImGui::Selectable("None", AssetPath.empty()))
    {
        AssetPath.clear();
    }

    for (const FString& Path : AssetPaths)
    {
        const FString Name = std::filesystem::path(Path).filename().generic_string();
        const bool bSelected = AssetPath == Path;
        ImGui::PushID(Path.c_str());

        if (ImGui::Selectable(Name.c_str(), bSelected))
        {
            AssetPath = Path;
        }

        if (bSelected)
        {
            ImGui::SetItemDefaultFocus();
        }

        if (ImGui::IsItemHovered())
        {
            ImGui::SetTooltip("%s", Path.c_str());
        }

        ImGui::PopID();
    }

    if (!AssetListMessage.empty())
    {
        ImGui::TextWrapped("%s", AssetListMessage.c_str());
    }
    else if (AssetPaths.empty())
    {
        ImGui::TextUnformatted(Kind == EAssetKind::AimOffset ? "No .aimoffset files in the preview mesh folder."
            : Kind == EAssetKind::BlendSpace ? "No .blendspace files in the preview mesh folder." : "No animations for the preview mesh.");
    }

    ImGui::EndCombo();
}

void FAnimBlueprintDetailsPanel::RefreshAssetList(EAssetKind Kind)
{
    AssetPaths.clear();
    AssetListMessage.clear();

    // 시퀀스는 스켈레톤이 같으면 다른 폴더의 것도 고를 수 있다
    if (const USkeletalMesh* Mesh = Editor.GetMesh(); Mesh && Kind == EAssetKind::Sequence)
    {
        for (const FString& Path : SkeletonAssetUtils::FindAnimationsForMesh(*Mesh))
        {
            AssetPaths.push_back(Path);
        }
        return;
    }

    const FString& PreviewMeshPath = Editor.GetBlueprintData().PreviewMeshPath;
    FString FilePath = FAssetUtils::ResolveAssetFilePath(PreviewMeshPath);

    if (FilePath.empty())
    {
        FilePath = PreviewMeshPath;
    }

    const std::filesystem::path Directory = std::filesystem::path(FilePath).parent_path();

    if (Directory.empty())
    {
        AssetListMessage = "Preview mesh folder is not available.";
        return;
    }

    std::error_code Error;
    std::filesystem::directory_iterator It(Directory, Error);
    const std::filesystem::directory_iterator End;

    while (!Error && It != End)
    {
        if (It->is_regular_file(Error))
        {
            const FString Path = It->path().generic_string();
            const bool bMatches = Kind == EAssetKind::AimOffset ? BlendSpaceFile::IsAimOffsetPath(Path)
                : Kind == EAssetKind::BlendSpace ? BlendSpaceFile::IsBlendSpacePath(Path) : AnimSequenceFile::IsAnimSequencePath(Path);

            if (bMatches)
            {
                const FString AssetPath = FAssetUtils::GetAssetKey(Path);

                if (!AssetPath.empty())
                {
                    AssetPaths.push_back(AssetPath);
                }
            }
        }

        if (!Error)
        {
            It.increment(Error);
        }
    }

    std::sort(AssetPaths.begin(), AssetPaths.end());

    if (Error)
    {
        AssetListMessage = "Cannot read asset folder: " + Error.message();
    }
}

void FAnimBlueprintDetailsPanel::DrawFloatInput(const char* Label, FAnimBlueprintFloatInput& Input, bool bAlpha)
{
    ImGui::PushID(Label);
    ImGui::SeparatorText(Label);
    EditorStyle::Checkbox("Use Float Variable", &Input.bUseVariable);

    if (Input.bUseVariable)
    {
        DrawVariableSelector("Variable", Input.Variable, EAnimBlueprintVariableType::Float);
    }
    else if (bAlpha)
    {
        DrawFieldLabel("Constant");
        ImGui::SliderFloat("##Constant", &Input.Constant, 0.0f, 1.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    }
    else
    {
        DrawFieldLabel("Constant");
        ImGui::DragFloat("##Constant", &Input.Constant, 1.0f);
    }

    ImGui::PopID();
}

void FAnimBlueprintDetailsPanel::DrawClassDefaults()
{
    // Unreal: AnimBP 에디터 툴바 Class Defaults > Details > Root Motion > Root Motion Mode
    if (!ImGui::CollapsingHeader("Root Motion", ImGuiTreeNodeFlags_DefaultOpen))
    {
        return;
    }

    static const char* const ModeNames[] = { "No Root Motion Extraction", "Ignore Root Motion", "Root Motion From Everything" };
    int Mode = static_cast<int>(Editor.GetRootMotionMode());
    DrawFieldLabel("Root Motion Mode");
    if (ImGui::Combo("##Root Motion Mode", &Mode, ModeNames, IM_ARRAYSIZE(ModeNames)))
    {
        Editor.SetRootMotionMode(static_cast<ERootMotionMode>(Mode));
        Editor.RequestApplyPreview();
    }
}

void FAnimBlueprintDetailsPanel::DrawVariableDetails(FAnimBlueprintVariable& Variable)
{
    ImGui::PushID("VariableDetails");

    if (ImGui::CollapsingHeader("Variable", ImGuiTreeNodeFlags_DefaultOpen))
    {
        if (RenamingVariable != Variable.Name)
        {
            RenamingVariable = Variable.Name;
            std::snprintf(RenameBuffer, sizeof(RenameBuffer), "%s", Variable.Name.c_str());
        }

        DrawFieldLabel("Variable Name");
        if (ImGui::InputText("##Variable Name", RenameBuffer, sizeof(RenameBuffer), ImGuiInputTextFlags_EnterReturnsTrue))
        {
            // 이름을 바꾸면 Variable 참조가 가리키던 원소가 그대로이므로 RenamingVariable만 맞춘다
            const FString PreviousName = Variable.Name;
            if (Editor.RenameVariable(PreviousName, RenameBuffer))
            {
                RenamingVariable = RenameBuffer;
            }
        }
        ImGui::SetItemTooltip("Press Enter to rename");

        DrawFieldLabel("Variable Type");
        ImGui::BeginDisabled();
        int Type = Variable.Type == EAnimBlueprintVariableType::Float ? 0 : 1;
        ImGui::Combo("##Variable Type", &Type, "Float\0Boolean\0");
        ImGui::EndDisabled();

        const FString& Message = Editor.GetVariableMessage();
        if (!Message.empty())
        {
            ImGui::TextWrapped("%s", Message.c_str());
        }
    }

    if (ImGui::CollapsingHeader("Default Value", ImGuiTreeNodeFlags_DefaultOpen))
    {
        DrawFieldLabel(Variable.Name.c_str());
        if (Variable.Type == EAnimBlueprintVariableType::Float)
        {
            ImGui::DragFloat("##Default", &Variable.DefaultFloat, 0.1f);
        }
        else
        {
            EditorStyle::Checkbox("##Default", &Variable.bDefaultBool);
        }
        ImGui::TextDisabled("Takes effect on Compile.");
    }

    ImGui::PopID();
}

FAnimBlueprintPreviewEditorPanel::FAnimBlueprintPreviewEditorPanel(FAnimBlueprintEditor& InEditor)
    : TAssetEditorPanel<FAnimBlueprintEditor>(InEditor, "Anim Preview Editor", "AnimBlueprintPanel")
{
}

void FAnimBlueprintPreviewEditorPanel::DrawContent()
{
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(7.0f, 4.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8.0f, 7.0f));

    // Root Motion은 미리보기에도 그대로 반영되므로 Class Defaults와 같은 값을 여기서도 보인다 (UE5 Anim Preview Editor)
    if (ImGui::CollapsingHeader("Root Motion", ImGuiTreeNodeFlags_DefaultOpen))
    {
        static const char* const ModeNames[] = { "No Root Motion Extraction", "Ignore Root Motion", "Root Motion From Everything" };
        int Mode = static_cast<int>(Editor.GetRootMotionMode());
        DrawFieldLabel("Root Motion Mode");
        if (ImGui::Combo("##Root Motion Mode", &Mode, ModeNames, IM_ARRAYSIZE(ModeNames)))
        {
            Editor.SetRootMotionMode(static_cast<ERootMotionMode>(Mode));
            Editor.RequestApplyPreview();
        }
    }

    if (ImGui::CollapsingHeader("Variables", ImGuiTreeNodeFlags_DefaultOpen))
    {
        const TArray<FAnimBlueprintVariable>& Variables = Editor.GetAppliedVariables();

        if (Variables.IsEmpty())
        {
            ImGui::TextDisabled("Compile to edit preview values.");
        }
        else
        {
            for (const FAnimBlueprintVariable& Variable : Variables)
            {
                ImGui::PushID(Variable.Name.c_str());
                DrawFieldLabel(Variable.Name.c_str());

                if (Variable.Type == EAnimBlueprintVariableType::Float)
                {
                    float Value = Editor.GetPreviewFloat(Variable.Name);
                    if (ImGui::DragFloat("##PreviewValue", &Value, 0.1f))
                    {
                        Editor.SetPreviewFloat(Variable.Name, Value);
                    }
                }
                else
                {
                    bool bValue = Editor.GetPreviewBool(Variable.Name);
                    if (EditorStyle::Checkbox("##PreviewValue", &bValue))
                    {
                        Editor.SetPreviewBool(Variable.Name, bValue);
                    }
                }

                ImGui::PopID();
            }

            ImGui::TextDisabled("Changes here affect the preview only, not the defaults.");
        }
    }

    ImGui::PopStyleVar(2);
}

void FAnimBlueprintDetailsPanel::DrawVariableSelector(const char* Label, FString& Name, EAnimBlueprintVariableType Type)
{
    const char* Selected = Name.empty() ? "Select variable" : Name.c_str();

    ImGui::PushID(Label);
    DrawFieldLabel(Label);
    if (ImGui::BeginCombo("##Value", Selected))
    {
        for (const FAnimBlueprintVariable& Variable : Editor.GetBlueprintData().Variables)
        {
            if (Variable.Type != Type)
            {
                continue;
            }

            if (ImGui::Selectable(Variable.Name.c_str(), Name == Variable.Name))
            {
                Name = Variable.Name;
            }
        }

        ImGui::EndCombo();
    }
    ImGui::PopID();
}

void FAnimBlueprintDetailsPanel::DrawStateEvent(const char* Label, FAnimBlueprintStateEvent& Event)
{
    ImGui::PushID(Label);
    ImGui::SeparatorText(Label);

    char EventBuffer[128] = {};
    std::snprintf(EventBuffer, sizeof(EventBuffer), "%s", Event.EventName.c_str());

    DrawFieldLabel("Event Name");
    if (ImGui::InputText("##Event Name", EventBuffer, sizeof(EventBuffer)))
    {
        Event.EventName = EventBuffer;
    }

    if (ImGui::IsItemHovered())
    {
        ImGui::SetTooltip("Sent as a named notify. Bind it with BindNotify (Lua) or override HandleNamedNotify (C++).");
    }

    const TArray<FAnimBlueprintVariable>& Variables = Editor.GetBlueprintData().Variables;
    int32 RemoveIndex = INDEX_NONE;

    for (int32 Index = 0; Index < Event.Assignments.Num(); ++Index)
    {
        FAnimBlueprintVariableAssignment& Assignment = Event.Assignments[Index];
        ImGui::PushID(Index);

        const FAnimBlueprintVariable* Variable = nullptr;
        for (const FAnimBlueprintVariable& Candidate : Variables)
        {
            if (Candidate.Name == Assignment.Variable)
            {
                Variable = &Candidate;
                break;
            }
        }

        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.45f);
        if (ImGui::BeginCombo("##Variable", Assignment.Variable.empty() ? "Select variable" : Assignment.Variable.c_str()))
        {
            for (const FAnimBlueprintVariable& Candidate : Variables)
            {
                const FString ItemLabel = Candidate.Name + (Candidate.Type == EAnimBlueprintVariableType::Float ? " (Float)" : " (Bool)");

                if (ImGui::Selectable(ItemLabel.c_str(), Assignment.Variable == Candidate.Name))
                {
                    Assignment.Variable = Candidate.Name;
                }
            }

            ImGui::EndCombo();
        }

        ImGui::SameLine();
        ImGui::TextUnformatted("=");
        ImGui::SameLine();
        ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 30.0f);

        if (!Variable)
        {
            ImGui::TextDisabled("-");
        }
        else if (Variable->Type == EAnimBlueprintVariableType::Bool)
        {
            EditorStyle::Checkbox("##Value", &Assignment.bBoolValue);
        }
        else
        {
            ImGui::DragFloat("##Value", &Assignment.FloatValue, 0.1f);
        }

        ImGui::SameLine();

        if (ImGui::SmallButton("X"))
        {
            RemoveIndex = Index;
        }

        ImGui::PopID();
    }

    if (RemoveIndex != INDEX_NONE)
    {
        Event.Assignments.RemoveAt(RemoveIndex);
    }

    if (ImGui::SmallButton("+ Set Variable"))
    {
        Event.Assignments.Add(FAnimBlueprintVariableAssignment());
    }

    ImGui::PopID();
}

void FAnimBlueprintDetailsPanel::DrawTransitionDetails(FAnimBlueprintTransition& Transition)
{
    ImGui::PushID(Transition.Id);
    int Rule = static_cast<int>(Transition.Rule);

    DrawFieldLabel("Condition");
    if (ImGui::Combo("##Condition", &Rule, "Disabled\0Bool\0Float Compare\0Sequence Finished\0"))
    {
        Transition.Rule = static_cast<EAnimBlueprintTransitionRule>(Rule);
        Transition.Variable.clear();
    }

    switch (Transition.Rule)
    {
    case EAnimBlueprintTransitionRule::Disabled:
        ImGui::TextWrapped("This transition is disabled until a condition is selected.");
        break;

    case EAnimBlueprintTransitionRule::Bool:
        DrawVariableSelector("Variable", Transition.Variable, EAnimBlueprintVariableType::Bool);
        EditorStyle::Checkbox("Expected Value", &Transition.bExpected);
        break;

    case EAnimBlueprintTransitionRule::Float:
    {
        DrawVariableSelector("Variable", Transition.Variable, EAnimBlueprintVariableType::Float);
        int Compare = static_cast<int>(Transition.Compare);

        DrawFieldLabel("Compare");
        if (ImGui::Combo("##Compare", &Compare, "<\0<=\0>\0>=\0==\0!=\0"))
        {
            Transition.Compare = static_cast<EAnimBlueprintCompare>(Compare);
        }

        DrawFieldLabel("Value");
        ImGui::DragFloat("##Value", &Transition.Value, 0.1f);
        break;
    }

    case EAnimBlueprintTransitionRule::Finished:
        ImGui::TextWrapped("The source State must output a non-looping Sequence Player directly. This condition cannot be used with Any State.");
        break;
    }

    ImGui::SeparatorText("Blend Settings");
    DrawFieldLabel("Crossfade (seconds)");
    ImGui::DragFloat("##Crossfade (seconds)", &Transition.CrossfadeDuration, 0.01f, 0.0f, 10.0f, "%.3f", ImGuiSliderFlags_AlwaysClamp);
    DrawFieldLabel("Priority");
    ImGui::InputInt("##Priority", &Transition.Priority);
    ImGui::TextWrapped("Smaller priority values are checked first. Apply Preview to update transitions.");
    ImGui::PopID();
}
