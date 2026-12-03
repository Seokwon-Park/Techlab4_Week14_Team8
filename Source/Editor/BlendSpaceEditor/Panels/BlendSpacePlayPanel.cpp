#include "EnginePCH.h"
#include "BlendSpacePlayPanel.h"

#include <cmath>
#include <cstdio>
#include "Core/Misc/Paths.h"
#include <algorithm>
#include <filesystem>
#include <limits>
#include "Asset/AssetUtils.h"
#include "Editor/HitoriEd/EditorDragDrop.h"

#include "Editor/BlendSpaceEditor/BlendSpaceEditor.h"
#include "Components/SkeletalMeshComponent.h"

#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/BlendSpace1D.h"
#include "Animation/AnimSequenceFile.h"

#include "Asset/AssetManager.h"
#include "Render/SkeletalMesh.h"
#include "Editor/EditorUI/EditorStyle.h"

void FBlendSpacePlayPanel::DrawContent()
{
    if (ImGui::Button("Save"))
        Editor.Save();

    const FString& Message = Editor.GetMessage();
    if (!Message.empty())
        ImGui::TextWrapped("%s", Message.c_str());

    if (ImGui::CollapsingHeader("Samples", ImGuiTreeNodeFlags_DefaultOpen))
        DrawSamples();

    if (ImGui::CollapsingHeader("Preview", ImGuiTreeNodeFlags_DefaultOpen))
        DrawPlayback();
}

void FBlendSpacePlayPanel::DrawPlayback()
{

    USkeletalMeshComponent* Component = Editor.GetMeshComponent();
    if (!Component)
    {
        ImGui::TextUnformatted("No preview mesh.");
        return;
    }

    UAnimSingleNodeInstance* Instance = Component->GetSingleNodeInstance();
    if (!Instance)
    {
        ImGui::TextUnformatted("No animation instance.");
        return;
    }

    if (EditorStyle::Checkbox("Loop", &bLoop))
        Instance->SetLooping(bLoop);

   /* if (ImGui::Button("Play / Resume"))
        Component->Play(bLoop);
    ImGui::SameLine();
    if (ImGui::Button("Stop"))
        Component->Stop();*/

    float Rate = Instance->GetPlayRate();
    if (ImGui::SliderFloat("Play rate", &Rate, -2.0f, 2.0f))
        Instance->SetPlayRate(Rate);
    if (ImGui::DragFloat("Blend input X", &Component->BlendSpaceInput))
        Component->RefreshAnimationPose();

    const float Length = Instance->GetLength();
    float Time = Instance->GetCurrentTime();
    if (Length > 0.0f && ImGui::SliderFloat("Time", &Time, 0.0f, Length))
    {
        Component->Stop();
        Instance->SetPosition(Time);
        Component->RefreshAnimationPose();
    }

    ImGui::Text("%s | %.3f / %.3f seconds",
        Component->IsPlaying() ? "Playing" : "Stopped",
        Instance->GetCurrentTime(), Instance->GetLength());

}

void FBlendSpacePlayPanel::DrawSamples()
{
    UBlendSpace1D* BlendSpace = Editor.GetBlendSpace();
    USkeletalMeshComponent* Component = Editor.GetMeshComponent();
    if (!BlendSpace || !Component)
    {
        return;
    }

    const auto& Samples = BlendSpace->GetSampleData();
    ImGui::SeparatorText("Blend Samples");
    int32 RemoveIndex = -1;
    if (ImGui::BeginTable("BlendSamples", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH))
    {
        ImGui::TableSetupColumn("Animation", ImGuiTableColumnFlags_WidthStretch);
        ImGui::TableSetupColumn("X", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableSetupColumn("##Actions", ImGuiTableColumnFlags_WidthFixed);
        ImGui::TableHeadersRow();
        for (int32 Index = 0; Index < Samples.Num(); ++Index)
        {
            const FBlendSample& Sample = Samples[Index];
            const FString Path = Sample.Animation ? Sample.Animation->GetAssetPath() : FString{};
            const FString Name = Path.empty() ? "(missing)" : FPaths::ToUtf8(FPaths::FromUtf8(Path).filename());
            ImGui::PushID(Index);
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Name.c_str());
            if (!Path.empty())
                ImGui::SetItemTooltip("%s", Path.c_str());
            ImGui::TableNextColumn();
            ImGui::Text("%.2f", Sample.SampleValue.X);
            ImGui::TableNextColumn();
            if (ImGui::SmallButton("x"))
                RemoveIndex = Index;
            ImGui::SetItemTooltip("Remove sample");
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    if (RemoveIndex >= 0)
    {
        if (BlendSpace->RemoveSample(RemoveIndex))
            Editor.MarkDirty();
        Component->RefreshAnimationPose();
    }
}

void FBlendSpace1DGraphPanel::DrawContent()
{
    UBlendSpace1D* BlendSpace = Editor.GetBlendSpace();
    USkeletalMeshComponent* Component = Editor.GetMeshComponent();
    if (!BlendSpace || !Component)
        return;

    float Minimum = 0.0f;
    float Maximum = 100.0f;
    const auto& Samples = BlendSpace->GetSampleData();
    if (!Samples.IsEmpty())
    {
        // Samples are sorted by X. Leave room to move the outermost samples.
        const double First = Samples[0].SampleValue.X;
        const double Last = Samples[Samples.Num() - 1].SampleValue.X;
        const double Padding = (std::max)(1.0, (Last - First) * 0.15);
        const double Limit = (std::numeric_limits<float>::max)();
        Minimum = static_cast<float>((std::max)(-Limit, First - Padding));
        Maximum = static_cast<float>((std::min)(Limit, Last + Padding));
        if (Minimum >= Maximum)
        {
            Minimum = std::nextafter(Minimum, -static_cast<float>(Limit));
            Maximum = std::nextafter(Maximum, static_cast<float>(Limit));
        }
        if (Samples.Num() == 1 && First >= -100.0 && First <= 100.0)
        {
            Minimum = (std::min)(Minimum, 0.0f);
            Maximum = (std::max)(Maximum, 100.0f);
        }
    }

    ImGui::TextDisabled("Drag a sample to move it, or drag empty space to preview");
    ImGui::SameLine();
    ImGui::Text("X %.2f", Component->BlendSpaceInput);
    if (!GraphMessage.empty())
        ImGui::TextWrapped("%s", GraphMessage.c_str());

    const ImVec2 Origin = ImGui::GetCursorScreenPos();
    const ImVec2 Available = ImGui::GetContentRegionAvail();
    const float LineHeight = ImGui::GetTextLineHeight();
    if (Available.x < 90.0f || Available.y < LineHeight * 3.0f)
        return;

    const ImVec2 Min(Origin.x + 22.0f, Origin.y);
    const ImVec2 Max(Origin.x + Available.x - 22.0f, Origin.y + Available.y - LineHeight - 6.0f);
    const float Width = Max.x - Min.x;
    const float CenterY = (Min.y + Max.y) * 0.5f;
    const auto ToScreen = [&](float Value)
    {
        const double Fraction = (static_cast<double>(Value) - Minimum) / (static_cast<double>(Maximum) - Minimum);
        return Min.x + static_cast<float>(std::clamp(Fraction, 0.0, 1.0)) * Width;
    };

    ImGui::InvisibleButton("##BlendGraph", ImVec2(Available.x, Max.y - Min.y));
    const bool bHovered = ImGui::IsItemHovered();
    const ImVec2 Mouse = ImGui::GetMousePos();
    const float MouseX = std::lerp(Minimum, Maximum, std::clamp((Mouse.x - Min.x) / Width, 0.0f, 1.0f));

    int32 HoveredSample = INDEX_NONE;
    if (bHovered && std::abs(Mouse.y - CenterY) < 10.0f)
    {
        float Nearest = 9.0f;
        for (int32 Index = 0; Index < Samples.Num(); ++Index)
        {
            const float Distance = std::abs(Mouse.x - ToScreen(Samples[Index].SampleValue.X));
            if (Distance < Nearest)
            {
                Nearest = Distance;
                HoveredSample = Index;
            }
        }
    }

    if (bHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
    {
        GraphMessage.clear();
        DraggingSample = HoveredSample;
        bDraggingPreview = HoveredSample == INDEX_NONE;
        if (DraggingSample != INDEX_NONE)
        {
            DragStartX = Samples[DraggingSample].SampleValue.X;
            DragX = DragStartX;
        }
    }

    if (DraggingSample != INDEX_NONE)
    {
        if (DraggingSample >= Samples.Num() || Samples[DraggingSample].SampleValue.X != DragStartX)
            DraggingSample = INDEX_NONE;
        else if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
        {
            if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
                DragX = MouseX;
        }
        else
        {
            if (!BlendSpace->SetSampleValue(DraggingSample, DragX))
                GraphMessage = "A sample already exists at that position.";
            else
            {
                // 클릭만 하고 옮기지 않았으면 변경이 아니다
                if (DragX != DragStartX)
                    Editor.MarkDirty();
                Component->RefreshAnimationPose();
            }
            DraggingSample = INDEX_NONE;
            HoveredSample = INDEX_NONE;
        }
    }

    if (bDraggingPreview)
    {
        bDraggingPreview = ImGui::IsMouseDown(ImGuiMouseButton_Left);
        if (bDraggingPreview)
        {
            Component->BlendSpaceInput = MouseX;
            Component->RefreshAnimationPose();
        }
    }

    bool bDropPreview = false;
    if (ImGui::BeginDragDropTarget())
    {
        if (const ImGuiPayload* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::AnimationSequence, ImGuiDragDropFlags_AcceptBeforeDelivery))
        {
            bDropPreview = Payload->IsPreview();
            if (Payload->IsDelivery())
            {
                const FString Path(static_cast<const char*>(Payload->Data), Payload->DataSize - 1);
                UAnimSequence* Sequence = UAssetManager::LoadAnimSequence(Path);
                GraphMessage.clear();
                if (!Sequence || !Sequence->GetDataModel())
                    GraphMessage = "Failed to load animation.";
                else
                {
                    for (const FBoneAnimationTrack& Track : Sequence->GetDataModel()->GetBoneAnimationTracks())
                    {
                        if (Component->FindBoneIndex(Track.Name) < 0)
                        {
                            GraphMessage = "Animation bones do not match the preview mesh.";
                            break;
                        }
                    }
                    if (GraphMessage.empty())
                    {
                        if (BlendSpace->AddSample(Sequence, FVector(MouseX, 0.0f, 0.0f)))
                        {
                            Editor.MarkDirty();
                            Component->RefreshAnimationPose();
                        }
                        else
                            GraphMessage = "A sample already exists at that position.";
                    }
                }
            }
        }
        ImGui::EndDragDropTarget();
    }

    ImDrawList* Draw = ImGui::GetWindowDrawList();
    const ImU32 Muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);
    const ImU32 Preview = IM_COL32(101, 217, 164, 255);
    Draw->AddRectFilled(Min, Max, ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f);
    Draw->AddRect(Min, Max, ImGui::GetColorU32(ImGuiCol_Border), 4.0f);
    Draw->AddLine(ImVec2(Min.x, CenterY), ImVec2(Max.x, CenterY), Muted);

    const int32 Divisions = std::clamp(static_cast<int32>(Width / 95.0f), 1, 8);
    for (int32 Index = 0; Index <= Divisions; ++Index)
    {
        const float Fraction = static_cast<float>(Index) / Divisions;
        const float X = Min.x + Fraction * Width;
        Draw->AddLine(ImVec2(X, Min.y), ImVec2(X, Max.y), IM_COL32(127, 127, 127, 52));
        char Label[32];
        std::snprintf(Label, sizeof(Label), "%.4g", std::lerp(Minimum, Maximum, Fraction));
        const float LabelWidth = ImGui::CalcTextSize(Label).x;
        const float LabelX = std::clamp(X - LabelWidth * 0.5f, Origin.x, (std::max)(Origin.x, Origin.x + Available.x - LabelWidth));
        Draw->AddText(ImVec2(LabelX, Max.y + 3.0f), Muted, Label);
    }

    FBlendSample A, B;
    float Alpha = 0.0f;
    const bool bHasWeights = BlendSpace->GetSamples(Component->BlendSpaceInput, A, B, Alpha);
    for (int32 Index = 0; Index < Samples.Num(); ++Index)
    {
        const FBlendSample& Sample = Samples[Index];
        const float X = ToScreen(Index == DraggingSample ? DragX : Sample.SampleValue.X);
        const ImVec2 Diamond[] = { {X, CenterY - 5.0f}, {X + 5.0f, CenterY}, {X, CenterY + 5.0f}, {X - 5.0f, CenterY} };
        Draw->AddConvexPolyFilled(Diamond, 4, Index == DraggingSample ? IM_COL32(255, 190, 90, 255) : ImGui::GetColorU32(ImGuiCol_Text));
        if (Index == HoveredSample && DraggingSample == INDEX_NONE && !bDropPreview)
        {
            const FString Name = Sample.Animation ? FPaths::ToUtf8(FPaths::FromUtf8(Sample.Animation->GetAssetPath()).filename()) : "(missing)";
            float Weight = 0.0f;
            if (bHasWeights && Sample.SampleValue.X == A.SampleValue.X)
                Weight += 1.0f - Alpha;
            if (bHasWeights && Sample.SampleValue.X == B.SampleValue.X)
                Weight += Alpha;
            ImGui::SetTooltip("%s\nX %.2f  |  Weight %.0f%%", Name.c_str(), Sample.SampleValue.X, Weight * 100.0f);
        }
    }

    if (bDropPreview)
        Draw->AddCircleFilled(ImVec2(ToScreen(MouseX), CenterY), 5.0f, IM_COL32(255, 190, 90, 255));

    if (DraggingSample != INDEX_NONE)
        ImGui::SetTooltip("X %.2f", DragX);

    const float PreviewX = ToScreen(Component->BlendSpaceInput);
    Draw->AddLine(ImVec2(PreviewX, Min.y + 3.0f), ImVec2(PreviewX, Max.y - 3.0f), Preview, 1.5f);
    Draw->AddCircle(ImVec2(PreviewX, CenterY), 8.0f, Preview, 0, 2.0f);
}
void FBlendSpaceAssetBrowserPanel::RefreshAssets()
{
    bScanned = true;
    AnimationPaths.clear();
    ScanMessage.clear();
    std::error_code Error;
    const auto Options = std::filesystem::directory_options::skip_permission_denied;
    for (std::filesystem::recursive_directory_iterator It(FPaths::ProjectContentDir(), Options, Error), End;
        !Error && It != End; It.increment(Error))
    {
        std::error_code FileError;
        if (It->is_regular_file(FileError))
        {
            const FString Path = FPaths::ToUtf8(It->path());
            if (AnimSequenceFile::IsAnimSequencePath(Path))
                AnimationPaths.push_back(FAssetUtils::GetAssetKey(Path));
        }
    }
    std::sort(AnimationPaths.begin(), AnimationPaths.end());
    if (Error)
        ScanMessage = "Could not scan all animation assets: " + Error.message();
}

void FBlendSpaceAssetBrowserPanel::DrawContent()
{
    if (!bScanned)
        RefreshAssets();

    if (ImGui::Button("Refresh"))
        RefreshAssets();
    ImGui::SameLine();
    Filter.Draw("##SearchAnimations", -1.0f);
    ImGui::TextDisabled("Drag an animation onto the graph");
    if (!ScanMessage.empty())
        ImGui::TextWrapped("%s", ScanMessage.c_str());
    if (AnimationPaths.empty())
        ImGui::TextDisabled("No animation assets found.");

    if (ImGui::BeginChild("AnimationAssetRows"))
    {
        for (const FString& Path : AnimationPaths)
        {
            if (!Filter.PassFilter(Path.c_str()))
                continue;

            const FString Name = FPaths::ToUtf8(FPaths::FromUtf8(Path).filename());
            ImGui::PushID(Path.c_str());
            ImGui::Selectable(Name.c_str());
            if (ImGui::BeginDragDropSource())
            {
                ImGui::SetDragDropPayload(EditorDragDrop::AnimationSequence, Path.c_str(), Path.size() + 1);
                ImGui::TextUnformatted(Name.c_str());
                ImGui::EndDragDropSource();
            }
            else
                ImGui::SetItemTooltip("%s", Path.c_str());
            ImGui::PopID();
        }
    }
    ImGui::EndChild();
}