#include "EnginePCH.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include "Core/Misc/Paths.h"
#include "AnimBlueprintGraphPanel.h"
#include "Editor/AnimBlueprintEditor/AnimBlueprintEditor.h"
#include <cstring>

namespace NodeEditor = ax::NodeEditor;

namespace
{
    const ImVec4 PoseColor(0.45f, 0.76f, 0.98f, 1.0f);
    const ImVec4 StateColor(0.59f, 0.65f, 0.73f, 1.0f);
    const ImVec4 ActiveColor(0.44f, 0.88f, 0.67f, 1.0f);
    const ImVec4 PoseNodePadding(13, 10, 13, 11);
    constexpr float PoseNodeMinWidth = 150.0f;
    constexpr float PoseNodeFontScale = 1.15f;
    constexpr float PoseNodeHeaderGap = 6.0f;

    constexpr float StateHeight = 36.0f;

    float StateWidth(const FAnimBlueprintNode& Node)
    {
        return (std::max)(84.0f, ImGui::CalcTextSize(Node.Name.c_str()).x + 38.0f);
    }

    NodeEditor::PinId StateLinkPin(int32 LinkId, bool bOutput)
    {
        return NodeEditor::PinId(~((static_cast<uintptr_t>(LinkId) << 1) | static_cast<uintptr_t>(bOutput)));
    }

    ImVec2 StateCenter(const FAnimBlueprintNode& Node)
    {
        const ImVec2 Position = NodeEditor::GetNodePosition(NodeEditor::NodeId(Node.Id));
        return ImVec2(Position.x + StateWidth(Node) * 0.5f, Position.y + StateHeight * 0.5f);
    }

    ImVec2 StateLinkAnchor(const FAnimBlueprintNode& Node, const FAnimBlueprintNode& Other, bool bOutput, bool bPaired)
    {
        const ImVec2 Center = StateCenter(Node);
        const ImVec2 Target = StateCenter(Other);
        const ImVec2 Delta(Target.x - Center.x, Target.y - Center.y);
        const float Length = std::sqrt(Delta.x * Delta.x + Delta.y * Delta.y);
        const ImVec2 Direction = Length > 0.001f
            ? ImVec2(Delta.x / Length, Delta.y / Length) : ImVec2(bOutput ? 1.0f : -1.0f, 0.0f);
        const float Lane = bPaired ? (bOutput ? 8.0f : -8.0f) : 0.0f;
        const ImVec2 Offset(-Direction.y * Lane, Direction.x * Lane);
        const float HalfWidth = StateWidth(Node) * 0.5f;
        const float HalfHeight = StateHeight * 0.5f;
        const float ToSide = (HalfWidth - (Direction.x > 0 ? Offset.x : -Offset.x)) / (std::max)(0.0001f, std::abs(Direction.x));
        const float ToTop = (HalfHeight - (Direction.y > 0 ? Offset.y : -Offset.y)) / (std::max)(0.0001f, std::abs(Direction.y));
        const float Distance = (std::min)(ToSide, ToTop);
        return ImVec2(Center.x + Offset.x + Direction.x * Distance, Center.y + Offset.y + Direction.y * Distance);
    }

    void DrawStateLinkPin(int32 LinkId, bool bOutput, ImVec2 Anchor)
    {
        NodeEditor::PushStyleVar(NodeEditor::StyleVar_LinkStrength, 0.0f);
        NodeEditor::PushStyleVar(NodeEditor::StyleVar_PinArrowSize, bOutput ? 0.0f : 8.0f);
        NodeEditor::PushStyleVar(NodeEditor::StyleVar_PinArrowWidth, bOutput ? 0.0f : 8.0f);
        NodeEditor::BeginPin(StateLinkPin(LinkId, bOutput), bOutput ? NodeEditor::PinKind::Output : NodeEditor::PinKind::Input);
        NodeEditor::PinRect(Anchor, Anchor);
        NodeEditor::PinPivotRect(Anchor, Anchor);
        NodeEditor::EndPin();
        NodeEditor::PopStyleVar(3);
    }

    void DrawStateHandle(int32 PinId, bool bOutput, ImVec2 Position)
    {
        if (PinId == INDEX_NONE)
            return;

        const ImVec2 Min(Position.x - 7.0f, Position.y - 9.0f);
        const ImVec2 Max(Position.x + 7.0f, Position.y + 9.0f);
        const NodeEditor::PinId Id(PinId);
        NodeEditor::BeginPin(Id, bOutput ? NodeEditor::PinKind::Output : NodeEditor::PinKind::Input);
        NodeEditor::PinRect(Min, Max);
        NodeEditor::PinPivotRect(Position, Position);
        NodeEditor::EndPin();
        const bool bHovered = NodeEditor::GetHoveredPin() == Id;
        if (bHovered)
        {
            NodeEditor::Suspend();
            ImGui::SetTooltip("%s", bOutput ? "Drag from this edge to the left edge of another state" : "Drop a transition here");
            NodeEditor::Resume();
        }
    }

    void DrawPort(int32 Id, bool bOutput, const char* Label, bool bLinked)
    {
        NodeEditor::BeginPin(NodeEditor::PinId(Id), bOutput ? NodeEditor::PinKind::Output : NodeEditor::PinKind::Input);
        const ImVec2 Start = ImGui::GetCursorScreenPos();
        const ImVec2 Size = ImGui::CalcTextSize(Label);
        const float Height = ImGui::GetTextLineHeight();
        const float PinX = Start.x + (bOutput ? Size.x + 7.0f : 7.0f);
        const float PinY = Start.y + Height * 0.5f;
        ImGui::Dummy(ImVec2(Size.x + 14.0f, Height));

        ImDrawList* Draw = ImGui::GetWindowDrawList();
        const float Radius = Height * 0.33f;
        const ImVec2 Points[] = {
            {PinX - Radius, PinY - Radius}, {PinX, PinY - Radius},
            {PinX + Radius, PinY}, {PinX, PinY + Radius}, {PinX - Radius, PinY + Radius}
        };
        const ImU32 Color = ImGui::GetColorU32(ImGuiCol_Text);
        if (bLinked)
            Draw->AddConvexPolyFilled(Points, 5, Color);
        else
            Draw->AddPolyline(Points, 5, Color, ImDrawFlags_Closed, 1.45f);

        if (*Label)
            Draw->AddText(ImVec2(Start.x + (bOutput ? 0.0f : 14.0f), Start.y), Color, Label);

        const ImVec2 Pivot(bOutput ? Start.x + Size.x + 14.0f + PoseNodePadding.z : Start.x - PoseNodePadding.x, PinY);
        NodeEditor::PinPivotRect(Pivot, Pivot);
        NodeEditor::EndPin();
    }
}

FAnimBlueprintGraphPanel::FAnimBlueprintGraphPanel(FAnimBlueprintEditor& InEditor)
    : TAssetEditorPanel<FAnimBlueprintEditor>(InEditor, "AnimGraph", "AnimSequencePanel")
{
}

FAnimBlueprintGraphPanel::~FAnimBlueprintGraphPanel()
{
    for (auto& Pair : GraphViews)
    {
        if (Pair.second.Context)
        {
            NodeEditor::DestroyEditor(Pair.second.Context);
        }
    }
}

bool FAnimBlueprintGraphPanel::Init()
{
    return true;
}

void FAnimBlueprintGraphPanel::DrawGraphPath()
{
    const TArray<int32> Path = Editor.GetGraphPath();

    for (int32 Index = 0; Index < Path.Num(); ++Index)
    {
        FAnimBlueprintGraph* Graph = Editor.FindGraph(Path[Index]);

        if (!Graph)
        {
            continue;
        }

        if (Index > 0)
        {
            ImGui::SameLine();
            ImGui::TextUnformatted(">");
            ImGui::SameLine();
        }

        ImGui::PushID(Graph->Id);
        const bool bNavigate = ImGui::SmallButton(Graph->Name.c_str());
        ImGui::PopID();

        if (bNavigate)
        {
            Editor.NavigateToGraph(Graph->Id);
            break;
        }
    }
}

void FAnimBlueprintGraphPanel::RemoveDeletedGraphViews()
{
    TArray<int32> RemovedIds;

    for (auto& Pair : GraphViews)
    {
        if (!Editor.FindGraph(Pair.first))
        {
            NodeEditor::DestroyEditor(Pair.second.Context);
            RemovedIds.Add(Pair.first);
        }
    }

    for (int32 Id : RemovedIds)
    {
        GraphViews.Remove(Id);
    }
}

void FAnimBlueprintGraphPanel::DrawContent()
{
    DrawGraphPath();
    FAnimBlueprintGraph* Graph = Editor.GetCurrentGraph();

    if (!Graph)
    {
        ImGui::TextUnformatted("Graph is not available.");
        return;
    }

    // Save / Compile(Apply Preview)는 탭 툴바에 있다. 여기에는 경로 옆 Fit Graph만 둔다
    ImGui::SameLine();
    ImGui::SetCursorPosX(ImMax(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize("Fit Graph").x - ImGui::GetStyle().FramePadding.x * 2.0f));
    const bool bFitGraph = ImGui::SmallButton("Fit Graph");

    const FString& PreviewMessage = Editor.GetPreviewMessage();
    const FString& SaveMessage = Editor.GetSaveMessage();

    if (!SaveMessage.empty())
    {
        ImGui::TextWrapped("%s", SaveMessage.c_str());
    }

    if (!PreviewMessage.empty())
    {
        ImGui::TextWrapped("%s", PreviewMessage.c_str());
    }

    ImGui::Separator();
    const ImVec2 AvailableSize = ImGui::GetContentRegionAvail();

    if (AvailableSize.x < 1.0f || AvailableSize.y < 1.0f)
    {
        return;
    }

    CurrentView = &GraphViews.FindOrAdd(Graph->Id);

    if (!CurrentView->Context)
    {
        NodeEditor::Config Config;
        Config.SettingsFile = nullptr;
        CurrentView->Owner = &Editor;
        CurrentView->GraphId = Graph->Id;
        CurrentView->bInitialViewApplied = !Graph->EditorSettings.empty();
        Config.UserPointer = CurrentView;
        Config.SaveSettings = &FAnimBlueprintGraphPanel::SaveViewSettings;
        Config.LoadSettings = &FAnimBlueprintGraphPanel::LoadViewSettings;
        CurrentView->Context = NodeEditor::CreateEditor(&Config);
    }

    NodeEditorContext = CurrentView->Context;

    if (!NodeEditorContext)
    {
        ImGui::TextUnformatted("Failed to create the graph view.");
        return;
    }

    NodeEditor::EditorContext* PreviousContext = NodeEditor::GetCurrentEditor();
    NodeEditor::SetCurrentEditor(NodeEditorContext);
    NodeEditor::PushStyleColor(NodeEditor::StyleColor_Bg, ImVec4(0.18f, 0.18f, 0.20f, 1.0f));
    NodeEditor::PushStyleColor(NodeEditor::StyleColor_Grid, ImVec4(0.62f, 0.70f, 0.80f, 0.09f));
    NodeEditor::Begin("AnimBlueprintCanvas");

    DrawNodes(*Graph);
    DrawLinks(*Graph);
    HandleLinkCreation();
    HandleDeletion();
    DrawCreationMenu();

    const NodeEditor::NodeId DoubleClickedNode = NodeEditor::GetDoubleClickedNode();
    NodeEditor::End();
    NodeEditor::PopStyleColor(2);

    if (bFitGraph || !CurrentView->bInitialViewApplied)
    {
        NodeEditor::NavigateToContent(0.0f);
        CurrentView->bInitialViewApplied = true;
    }

    // Creating or deleting child graphs can move the graph array.
    Graph = Editor.GetCurrentGraph();

    if (Graph)
    {
        UpdateNodePositions(*Graph);
        // My Blueprint에서 변수를 고르거나 툴바 Class Defaults를 누르면 노드 선택을 푼다
        if (Editor.ConsumeClearGraphSelection())
        {
            NodeEditor::ClearSelection();
        }
        UpdateSelection();
    }

    NodeEditor::SetCurrentEditor(PreviousContext);
    CurrentView = nullptr;
    NodeEditorContext = nullptr;
    RemoveDeletedGraphViews();

    if (DoubleClickedNode)
    {
        Editor.ActivateGraphNode(static_cast<int32>(DoubleClickedNode.Get()));
    }
}

void FAnimBlueprintGraphPanel::DrawNodes(FAnimBlueprintGraph& Graph)
{
    for (const FAnimBlueprintNode& Node : Graph.Nodes)
    {
        if (CurrentView->PositionedNodeIds.insert(Node.Id).second)
            NodeEditor::SetNodePosition(NodeEditor::NodeId(Node.Id), ImVec2(Node.Position.X, Node.Position.Y));
    }

    for (const FAnimBlueprintNode& Node : Graph.Nodes)
    {
        const NodeEditor::NodeId NodeId(Node.Id);
        const bool bState = Node.Type == EAnimBlueprintNodeType::State;
        const bool bActive = bState && Editor.IsPreviewStateActive(Node.Id);
        bool bInitial = false;
        if (bState)
        {
            for (const FAnimBlueprintLink& Link : Graph.Links)
                bInitial |= Link.ToNodeId == Node.Id;
        }

        if (Graph.Type == EAnimBlueprintGraphType::StateMachine)
        {
            const ImVec4 Fill = bActive ? ImVec4(0.16f, 0.29f, 0.25f, 1.0f) : ImVec4(0.16f, 0.18f, 0.22f, 1.0f);
            NodeEditor::PushStyleColor(NodeEditor::StyleColor_NodeBg, Fill);
            NodeEditor::PushStyleColor(NodeEditor::StyleColor_NodeBorder, bActive || bInitial ? ActiveColor : ImVec4(0.36f, 0.40f, 0.47f, 1.0f));
            NodeEditor::PushStyleVar(NodeEditor::StyleVar_NodePadding, ImVec4(0, 0, 0, 0));
            NodeEditor::PushStyleVar(NodeEditor::StyleVar_HighlightConnectedLinks, 1.0f);
            NodeEditor::BeginNode(NodeId);
            const ImVec2 Min = ImGui::GetCursorScreenPos();
            const float Width = StateWidth(Node);
            DrawStateHandle(Node.TransitionInputPinId, false, ImVec2(Min.x + 7.0f, Min.y + StateHeight * 0.5f));
            ImGui::SetCursorScreenPos(Min);
            DrawStateHandle(Node.TransitionOutputPinId, true, ImVec2(Min.x + Width - 7.0f, Min.y + StateHeight * 0.5f));
            const auto AddEndpoint = [&](int32 LinkId, int32 FromId, int32 ToId, bool bPaired)
            {
                const bool bOutput = FromId == Node.Id;
                if (!bOutput && ToId != Node.Id)
                    return;

                const int32 OtherId = bOutput ? ToId : FromId;
                const auto Other = std::find_if(Graph.Nodes.begin(), Graph.Nodes.end(),
                    [OtherId](const FAnimBlueprintNode& Candidate) { return Candidate.Id == OtherId; });
                if (Other != Graph.Nodes.end())
                {
                    ImGui::SetCursorScreenPos(Min);
                    DrawStateLinkPin(LinkId, bOutput, StateLinkAnchor(Node, *Other, bOutput, bPaired));
                }
            };

            for (const FAnimBlueprintLink& Link : Graph.Links)
                AddEndpoint(Link.Id, Link.FromNodeId, Link.ToNodeId, false);

            for (const FAnimBlueprintTransition& Transition : Graph.Transitions)
            {
                if (Transition.FromStateId != Node.Id && Transition.ToStateId != Node.Id)
                    continue;

                const bool bPaired = std::any_of(Graph.Transitions.begin(), Graph.Transitions.end(),
                    [&Transition](const FAnimBlueprintTransition& Reverse)
                    {
                        return Reverse.FromStateId == Transition.ToStateId && Reverse.ToStateId == Transition.FromStateId;
                    });
                AddEndpoint(Transition.Id, Transition.FromStateId, Transition.ToStateId, bPaired);
            }

            // Empty pin groups must not contribute rows to the measured node size.
            ImGui::SetCursorScreenPos(Min);
            ImGui::Dummy(ImVec2(Width, StateHeight));
            NodeEditor::EndNode();
            if (ImDrawList* Label = NodeEditor::GetNodeBackgroundDrawList(NodeId))
            {
                const ImVec2 Position = NodeEditor::GetNodePosition(NodeId);
                const ImVec2 Size = NodeEditor::GetNodeSize(NodeId);
                const ImVec2 TextSize = ImGui::CalcTextSize(Node.Name.c_str());
                Label->AddText(ImVec2(Position.x + (Size.x - TextSize.x) * 0.5f,
                    Position.y + (Size.y - TextSize.y) * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), Node.Name.c_str());
            }
            NodeEditor::PopStyleVar(2);
            NodeEditor::PopStyleColor(2);
            continue;
        }

        const auto IsLinked = [&Graph](int32 PinId)
        {
            return std::any_of(Graph.Links.begin(), Graph.Links.end(), [PinId](const FAnimBlueprintLink& Link)
            {
                return Link.FromPinId == PinId || Link.ToPinId == PinId;
            });
        };
        NodeEditor::PushStyleColor(NodeEditor::StyleColor_NodeBg, ImVec4(0.13f, 0.13f, 0.14f, 1.0f));
        NodeEditor::PushStyleColor(NodeEditor::StyleColor_NodeBorder, ImVec4(0.51f, 0.51f, 0.54f, 0.85f));
        NodeEditor::PushStyleVar(NodeEditor::StyleVar_NodePadding, PoseNodePadding);
        NodeEditor::PushStyleVar(NodeEditor::StyleVar_HighlightConnectedLinks, 1.0f);
        NodeEditor::BeginNode(NodeId);
        ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * PoseNodeFontScale);
        const float Left = ImGui::GetCursorPosX();
        const float Width = (std::max)(PoseNodeMinWidth, ImGui::CalcTextSize(Node.Name.c_str()).x);
        ImGui::TextUnformatted(Node.Name.c_str());
        const float HeaderBottom = ImGui::GetItemRectMax().y + PoseNodeHeaderGap;
        ImGui::Dummy(ImVec2(Width, PoseNodeHeaderGap));
        const int32 Input = Node.InputPosePinId;
        const int32 Output = Node.OutputPosePinId;
        if (Input != INDEX_NONE)
        {
            const char* Label = Node.Type == EAnimBlueprintNodeType::TwoWayBlend ? "Pose A"
                : Node.Type == EAnimBlueprintNodeType::AimOffset ? "Base Pose" : "Pose";
            DrawPort(Input, false, Label, IsLinked(Input));
        }

        if (Output != INDEX_NONE)
        {
            if (Input != INDEX_NONE)
                ImGui::SameLine();
            ImGui::SetCursorPosX(Left + Width - 14.0f);
            DrawPort(Output, true, "", IsLinked(Output));
        }

        if (Node.SecondInputPosePinId != INDEX_NONE)
            DrawPort(Node.SecondInputPosePinId, false, "Pose B", IsLinked(Node.SecondInputPosePinId));

        if (Node.Type == EAnimBlueprintNodeType::SequencePlayer || Node.Type == EAnimBlueprintNodeType::BlendSpacePlayer
            || Node.Type == EAnimBlueprintNodeType::AimOffset)
        {
            const FString& Path = Node.Type == EAnimBlueprintNodeType::SequencePlayer ? Node.SequencePath : Node.BlendSpacePath;
            const FString AssetName = Path.empty() ? "No asset assigned" : FPaths::ToUtf8(FPaths::FromUtf8(Path).filename());
                        const ImVec2 Row = ImGui::GetCursorScreenPos();
            ImGui::Dummy(ImVec2(Width, ImGui::GetTextLineHeight()));
            ImDrawList* Draw = ImGui::GetWindowDrawList();
            Draw->PushClipRect(Row, ImVec2(Row.x + Width, Row.y + ImGui::GetTextLineHeight()), true);
            Draw->AddText(Row, ImGui::GetColorU32(ImGuiCol_TextDisabled), AssetName.c_str());
            Draw->PopClipRect();
            if (ImGui::IsItemHovered())
                ImGui::SetTooltip("%s", AssetName.c_str());
        }

        ImGui::PopFont();
        NodeEditor::EndNode();
        if (ImDrawList* Header = NodeEditor::GetNodeBackgroundDrawList(NodeId))
        {
            const ImVec2 Min = NodeEditor::GetNodePosition(NodeId);
            const ImVec2 Size = NodeEditor::GetNodeSize(NodeId);
            const ImU32 HeaderColor = IM_COL32(140, 24, 24, 230);
            Header->AddRectFilled(ImVec2(Min.x + 1.0f, Min.y + 1.0f),
                ImVec2(Min.x + Size.x - 1.0f, HeaderBottom), HeaderColor, 5.0f, ImDrawFlags_RoundCornersTop);
        }
        NodeEditor::PopStyleVar(2);
        NodeEditor::PopStyleColor(2);
    }
}

void FAnimBlueprintGraphPanel::DrawLinks(const FAnimBlueprintGraph& Graph)
{
    for (const FAnimBlueprintLink& Link : Graph.Links)
    {
        if (Graph.Type == EAnimBlueprintGraphType::StateMachine)
        {
            NodeEditor::Link(NodeEditor::LinkId(Link.Id), StateLinkPin(Link.Id, true), StateLinkPin(Link.Id, false), ActiveColor, 1.6f);
            continue;
        }
        NodeEditor::Link(NodeEditor::LinkId(Link.Id), NodeEditor::PinId(Link.FromPinId), NodeEditor::PinId(Link.ToPinId), PoseColor, 2.0f);
    }

    for (const FAnimBlueprintTransition& Transition : Graph.Transitions)
    {
        const NodeEditor::LinkId LinkId(Transition.Id);
        const bool bHighlighted = NodeEditor::GetHoveredLink() == LinkId || NodeEditor::IsLinkSelected(LinkId);
        const ImVec4 Color = bHighlighted ? ImVec4(0.98f, 0.74f, 0.47f, 1.0f)
            : Transition.Rule == EAnimBlueprintTransitionRule::Disabled ? ImVec4(0.38f, 0.42f, 0.47f, 1.0f) : StateColor;
        const float Thickness = bHighlighted ? 2.8f : 1.6f;
        NodeEditor::Link(LinkId, StateLinkPin(Transition.Id, true), StateLinkPin(Transition.Id, false), Color, Thickness);
    }
}

void FAnimBlueprintGraphPanel::HandleLinkCreation()
{
    if (NodeEditor::BeginCreate())
    {
        NodeEditor::PinId FirstPin;
        NodeEditor::PinId SecondPin;

        if (NodeEditor::QueryNewLink(&FirstPin, &SecondPin))
        {
            if (FirstPin && SecondPin && FirstPin.Get() <= 0x7fffffff && SecondPin.Get() <= 0x7fffffff)
            {
                const int32 FirstPinId = static_cast<int32>(FirstPin.Get());
                const int32 SecondPinId = static_cast<int32>(SecondPin.Get());

                if (Editor.CanConnectPins(FirstPinId, SecondPinId))
                {
                    if (NodeEditor::AcceptNewItem())
                    {
                        Editor.ConnectPins(FirstPinId, SecondPinId);
                    }
                }
                else
                {
                    NodeEditor::RejectNewItem();
                }
            }
        }
    }

    NodeEditor::EndCreate();
}

void FAnimBlueprintGraphPanel::HandleDeletion()
{
    if (NodeEditor::BeginDelete())
    {
        NodeEditor::LinkId LinkId;

        while (NodeEditor::QueryDeletedLink(&LinkId))
        {
            if (NodeEditor::AcceptDeletedItem())
            {
                Editor.RemoveLink(static_cast<int32>(LinkId.Get()));
            }
        }

        NodeEditor::NodeId NodeId;

        while (NodeEditor::QueryDeletedNode(&NodeId))
        {
            const int32 Id = static_cast<int32>(NodeId.Get());

            if (Editor.CanRemoveNode(Id))
            {
                if (NodeEditor::AcceptDeletedItem())
                {
                    Editor.RemoveNode(Id);
                    CurrentView->PositionedNodeIds.erase(Id);
                }
            }
            else
            {
                NodeEditor::RejectDeletedItem();
            }
        }
    }

    NodeEditor::EndDelete();
}

void FAnimBlueprintGraphPanel::DrawCreationMenu()
{
    const bool bOpenMenu = NodeEditor::ShowBackgroundContextMenu();

    // Restore screen-space mouse coordinates before converting to canvas space.
    NodeEditor::Suspend();

    if (bOpenMenu)
    {
        const ImVec2 Position = NodeEditor::ScreenToCanvas(ImGui::GetMousePos());
        CreationPosition.X = Position.x;
        CreationPosition.Y = Position.y;
    }

    if (bOpenMenu)
    {
        ImGui::OpenPopup("CreateAnimBlueprintNode");
    }

    if (ImGui::BeginPopup("CreateAnimBlueprintNode"))
    {
        const FAnimBlueprintGraph* Graph = Editor.GetCurrentGraph();
        const bool bStateMachine = Graph && Graph->Type == EAnimBlueprintGraphType::StateMachine;

        if (bStateMachine)
        {
            bool bHasAnyState = false;

            for (const FAnimBlueprintNode& Node : Graph->Nodes)
            {
                if (Node.Type == EAnimBlueprintNodeType::AnyState)
                {
                    bHasAnyState = true;
                    break;
                }
            }

            if (ImGui::MenuItem("State"))
            {
                Editor.AddState(CreationPosition);
            }

            if (ImGui::MenuItem("Any State", nullptr, false, !bHasAnyState))
            {
                Editor.AddAnyState(CreationPosition);
            }
        }
        else
        {
            if (ImGui::MenuItem("Sequence Player"))
            {
                Editor.AddSequencePlayer(CreationPosition);
            }

            if (ImGui::MenuItem("BlendSpace Player"))
            {
                Editor.AddPoseNode(EAnimBlueprintNodeType::BlendSpacePlayer, CreationPosition);
            }

            if (ImGui::MenuItem("Aim Offset"))
            {
                Editor.AddPoseNode(EAnimBlueprintNodeType::AimOffset, CreationPosition);
            }

            if (ImGui::MenuItem("Two Way Blend"))
            {
                Editor.AddPoseNode(EAnimBlueprintNodeType::TwoWayBlend, CreationPosition);
            }

            if (ImGui::MenuItem("State Machine"))
            {
                Editor.AddPoseNode(EAnimBlueprintNodeType::StateMachine, CreationPosition);
            }
        }

        ImGui::EndPopup();
    }

    NodeEditor::Resume();
}

void FAnimBlueprintGraphPanel::UpdateNodePositions(FAnimBlueprintGraph& Graph)
{
    for (FAnimBlueprintNode& Node : Graph.Nodes)
    {
        if (CurrentView->PositionedNodeIds.find(Node.Id) == CurrentView->PositionedNodeIds.end())
        {
            continue;
        }

        const ImVec2 Position = NodeEditor::GetNodePosition(NodeEditor::NodeId(Node.Id));
        Node.Position.X = Position.x;
        Node.Position.Y = Position.y;
    }
}

void FAnimBlueprintGraphPanel::UpdateSelection()
{
    NodeEditor::NodeId SelectedNodes[1];
    const int32 SelectedCount = NodeEditor::GetSelectedNodes(SelectedNodes, 1);

    if (SelectedCount > 0)
    {
        Editor.SelectNode(static_cast<int32>(SelectedNodes[0].Get()));
        return;
    }

    NodeEditor::LinkId SelectedLinks[1];

    if (NodeEditor::GetSelectedLinks(SelectedLinks, 1) > 0)
    {
        Editor.SelectLink(static_cast<int32>(SelectedLinks[0].Get()));
    }
    else
    {
        Editor.SelectNode(INDEX_NONE);
    }
}

bool FAnimBlueprintGraphPanel::SaveViewSettings(const char* Data, size_t Size, NodeEditor::SaveReasonFlags Reason, void* UserPointer)
{
    FGraphView* View = static_cast<FGraphView*>(UserPointer);
    FAnimBlueprintGraph* Graph = View->Owner->FindGraph(View->GraphId);

    if (!Graph)
    {
        return true;
    }

    const json Settings = json::parse(FString(Data, Size), nullptr, false);

    if (Settings.is_discarded() || !Settings.contains("view"))
    {
        return false;
    }

    // Positions belong to our nodes. Keep only navigation, without transient selection.
    Graph->EditorSettings = json({ { "view", Settings.at("view") } }).dump();
    return true;
}

size_t FAnimBlueprintGraphPanel::LoadViewSettings(char* Data, void* UserPointer)
{
    FGraphView* View = static_cast<FGraphView*>(UserPointer);
    const FAnimBlueprintGraph* Graph = View->Owner->FindGraph(View->GraphId);

    if (!Graph)
    {
        return 0;
    }

    if (Data && !Graph->EditorSettings.empty())
    {
        std::memcpy(Data, Graph->EditorSettings.data(), Graph->EditorSettings.size());
    }

    return Graph->EditorSettings.size();
}
