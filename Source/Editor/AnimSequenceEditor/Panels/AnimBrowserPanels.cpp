#include "EnginePCH.h"
#include "AnimBrowserPanels.h"
#include "Editor/SkeletalMeshEditor/Panels/BoneHierarchyPanel.h"
#include "Editor/EditorUI/EditorIcons.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceFile.h"
#include "Asset/AssetManager.h"
#include "Asset/AssetUtils.h"
#include "Core/Misc/Paths.h"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>

namespace
{
    // 미리보기 메시 경로는 표기가 달라도 같은 파일이면 같게 본다.
    FString ResolveMeshPath(const FString& Path)
    {
        const FString Resolved = FAssetUtils::ResolveAssetFilePath(Path);
        return Resolved.empty() ? Path : Resolved;
    }

    FString FormatAssetDisplayName(const std::filesystem::path& FilePath)
    {
        FString Name = FPaths::ToUtf8(FilePath.filename());
        constexpr const char* AnimExt = ".anim.bin";
        const size_t ExtLen = std::strlen(AnimExt);
        if (Name.size() > ExtLen && Name.compare(Name.size() - ExtLen, ExtLen, AnimExt) == 0)
        {
            Name.resize(Name.size() - ExtLen);
            return Name;
        }
        return FPaths::ToUtf8(FilePath.stem());
    }

    FString FormatFileSizeText(uintmax_t Bytes)
    {
        char Buffer[32];
        if (Bytes >= 1024ull * 1024ull)
        {
            std::snprintf(Buffer, sizeof(Buffer), "%.2f MiB", static_cast<double>(Bytes) / (1024.0 * 1024.0));
        }
        else if (Bytes >= 1024ull)
        {
            std::snprintf(Buffer, sizeof(Buffer), "%.2f KiB", static_cast<double>(Bytes) / 1024.0);
        }
        else
        {
            std::snprintf(Buffer, sizeof(Buffer), "%llu B", static_cast<unsigned long long>(Bytes));
        }
        return Buffer;
    }
}

void FAnimSkeletonTreePanel::DrawContent()
{
    FBoneHierarchyPanel::DrawTree(Editor);
}

void FAnimAssetBrowserView::Refresh(const FString& PreviewMeshPath)
{
    namespace fs = std::filesystem;

    bScanned = true;
    LastPreviewMeshPath = PreviewMeshPath;
    Entries.Empty();

    if (PreviewMeshPath.empty())
    {
        return;
    }
    const FString CurrentMesh = ResolveMeshPath(PreviewMeshPath);

    // 같은 미리보기 메시로 임포트한 애니메이션 = Unreal의 "같은 스켈레톤" 필터
    std::error_code Ec;
    const fs::path ContentRoot = FPaths::ProjectContentDir();
    for (fs::recursive_directory_iterator It(ContentRoot, fs::directory_options::skip_permission_denied, Ec), End;
        !Ec && It != End; It.increment(Ec))
    {
        if (!It->is_regular_file(Ec))
        {
            continue;
        }
        const FString Path = FPaths::ToUtf8(It->path());
        if (!AnimSequenceFile::IsAnimSequencePath(Path))
        {
            continue;
        }
        const UAnimSequence* Sequence = UAssetManager::LoadAnimSequence(Path);
        if (!Sequence || ResolveMeshPath(Sequence->GetPreviewMeshPath()) != CurrentMesh)
        {
            continue;
        }

        FString RelPath = FPaths::ToUtf8(It->path().lexically_relative(ContentRoot));
        std::replace(RelPath.begin(), RelPath.end(), '\\', '/');
        std::error_code SizeEc;
        const uintmax_t FileSize = It->file_size(SizeEc);

        Entries.Add(FAnimAssetEntry{
            .FullPath = Path,
            .DisplayName = FormatAssetDisplayName(It->path()),
            .DisplayPath = "/Content/" + RelPath,
            .SizeText = SizeEc ? FString("-") : FormatFileSizeText(FileSize)
        });
    }

    std::sort(Entries.begin(), Entries.end(), [](const FAnimAssetEntry& A, const FAnimAssetEntry& B)
    {
        if (A.DisplayName != B.DisplayName)
        {
            return A.DisplayName < B.DisplayName;
        }
        return A.DisplayPath < B.DisplayPath;
    });
}

bool FAnimAssetBrowserView::Draw(const FString& PreviewMeshPath, const FString& CurrentAnimPath, bool bShowDirtyNotice, FString& OutOpenedPath)
{
    if (!bScanned || LastPreviewMeshPath != PreviewMeshPath)
    {
        Refresh(PreviewMeshPath);
    }

    const ImGuiStyle& Style = ImGui::GetStyle();
    const char* RefreshLabel = "Refresh";
    const float RefreshWidth = ImGui::CalcTextSize(RefreshLabel).x + Style.FramePadding.x * 2.0f;
    const bool bHasSearch = SearchBuffer[0] != '\0';
    const float ClearWidth = bHasSearch ? ImGui::GetFrameHeight() : 0.0f;
    const float SearchWidth = std::max(40.0f, ImGui::GetContentRegionAvail().x - RefreshWidth - Style.ItemSpacing.x
        - (bHasSearch ? ClearWidth + Style.ItemSpacing.x : 0.0f));

    EditorIcons::SearchBox("##AnimSearch", SearchBuffer, sizeof(SearchBuffer), "Search Assets...", SearchWidth);

    if (bHasSearch)
    {
        ImGui::SameLine();
        if (ImGui::Button("X##ClearAnimSearch", ImVec2(ClearWidth, ImGui::GetFrameHeight())))
        {
            SearchBuffer[0] = '\0';
        }
        ImGui::SetItemTooltip("Clear search");
    }

    ImGui::SameLine();
    if (ImGui::Button(RefreshLabel))
    {
        Refresh(PreviewMeshPath);
    }

    if (bShowDirtyNotice)
    {
        ImGui::TextDisabled("Save or revert to open another animation.");
    }

    if (Entries.IsEmpty())
    {
        ImGui::TextDisabled("No animations for this skeletal mesh.");
        return false;
    }

    bool bOpened = false;

    ImGui::PushStyleColor(ImGuiCol_TableRowBg, EditorColor::BgElevated);
    ImGui::PushStyleColor(ImGuiCol_TableRowBgAlt, EditorColor::BgElevatedAlt);
    const ImGuiTableFlags TableFlags =
        ImGuiTableFlags_RowBg |
        ImGuiTableFlags_BordersInnerV |
        ImGuiTableFlags_Resizable |
        ImGuiTableFlags_ScrollY |
        ImGuiTableFlags_SizingStretchProp |
        ImGuiTableFlags_PadOuterX;

    ImGui::PushStyleVar(ImGuiStyleVar_CellPadding, ImVec2(EditorStyle::Scale(6.0f), EditorStyle::Scale(3.0f)));
    const bool bTableOpen = ImGui::BeginTable("##AnimAssetTable", 3, TableFlags);
    ImGui::PopStyleVar();

    if (bTableOpen)
    {
        ImGui::TableSetupScrollFreeze(0, 1);
        ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 0.40f);
        ImGui::TableSetupColumn("Path", ImGuiTableColumnFlags_WidthStretch, 0.42f);
        ImGui::TableSetupColumn("Disk Size", ImGuiTableColumnFlags_WidthStretch, 0.18f);
        ImGui::TableHeadersRow();

        int32 ShownCount = 0;
        for (const FAnimAssetEntry& Entry : Entries)
        {
            if (!EditorStyle::ContainsIgnoreCase(Entry.DisplayName.c_str(), SearchBuffer) &&
                !EditorStyle::ContainsIgnoreCase(Entry.DisplayPath.c_str(), SearchBuffer))
            {
                continue;
            }
            ++ShownCount;

            const bool bCurrent = !CurrentAnimPath.empty() && Entry.FullPath == CurrentAnimPath;
            const bool bSelected = bCurrent || Entry.FullPath == SelectedPath;

            ImGui::TableNextRow();
            if (bCurrent)
            {
                ImGui::TableSetBgColor(ImGuiTableBgTarget_RowBg0, EditorColor::WithAlpha(EditorColor::Accent, 180));
            }

            ImGui::TableNextColumn();
            ImGui::PushID(Entry.FullPath.c_str());

            const float IconSide = EditorStyle::Scale(12.0f);
            const float TextIndent = IconSide + EditorStyle::Scale(6.0f);
            const ImVec2 RowStart = ImGui::GetCursorScreenPos();
            const float RowH = ImGui::GetTextLineHeight();

            if (ImGui::Selectable("##AnimRow", bSelected,
                ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.0f, RowH)))
            {
                SelectedPath = Entry.FullPath;
                if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
                {
                    OutOpenedPath = Entry.FullPath;
                    bOpened = true;
                }
            }
            if (ImGui::IsItemHovered())
            {
                ImGui::SetTooltip("%s\n%s (%s)\nDouble-click to open",
                    Entry.DisplayName.c_str(), Entry.DisplayPath.c_str(), Entry.SizeText.c_str());
            }

            ImDrawList* DL = ImGui::GetWindowDrawList();
            const ImVec2 ItemMin = ImGui::GetItemRectMin();
            const ImVec2 ItemMax = ImGui::GetItemRectMax();
            const float CenterY = (ItemMin.y + ItemMax.y) * 0.5f;
            EditorIcons::Draw(DL, EEditorIcon::Animation, ImVec2(RowStart.x + IconSide * 0.5f, CenterY), IconSide,
                IM_COL32(108, 176, 86, 255));

            // Selectable이 모든 열에 걸쳐 있어 이름은 1열 폭으로 잘라 그린다.
            const float Col1Right = RowStart.x + ImGui::GetColumnWidth();
            const float TextX = RowStart.x + TextIndent;
            DL->PushClipRect(ImVec2(TextX, ItemMin.y), ImVec2(std::max(TextX + 1.0f, Col1Right), ItemMax.y), true);
            DL->AddText(ImVec2(TextX, CenterY - RowH * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), Entry.DisplayName.c_str());
            DL->PopClipRect();

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Entry.DisplayPath.c_str());

            ImGui::TableNextColumn();
            ImGui::TextUnformatted(Entry.SizeText.c_str());

            ImGui::PopID();
        }

        if (ShownCount == 0)
        {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::TextDisabled("No matching animations.");
        }

        ImGui::EndTable();
    }
    ImGui::PopStyleColor(2);

    return bOpened;
}

void FAnimAssetBrowserPanel::DrawContent()
{
    const UAnimSequence* Current = Editor.GetSequence();
    const FString PreviewMesh = Current ? Current->GetPreviewMeshPath() : FString();
    FString OpenedPath;
    if (BrowserView.Draw(PreviewMesh, Editor.GetAssetPath(), Editor.IsDirty(), OpenedPath))
    {
        Editor.OpenFromAssetBrowser(OpenedPath);
    }
}
