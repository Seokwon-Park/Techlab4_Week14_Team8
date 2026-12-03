#include "EnginePCH.h"
#include "BlendSpaceAssetCreator.h"
#include "Editor/EditorUI/EditorDialogs.h"

#include <memory>
#include <commdlg.h>
#include "Asset/AssetUtils.h"

#include "Animation/BlendSpace1D.h"
#include "Animation/BlendSpace2D.h"
#include "Animation/AimOffsetBlendSpace.h"
#include "Animation/BlendSpaceFile.h"

#include "Asset/AssetManager.h"
#include "Render/SkeletalMesh.h"
#include "imgui.h"

void FBlendSpaceAssetCreator::DrawContextMenu(const FString& AssetPath, const std::filesystem::path& Directory)
{
    URenderAsset* Loaded = UAssetManager::FindLoadedAsset(AssetPath);
    const bool bSkeletalMesh = (Loaded && Loaded->IsA<USkeletalMesh>()) ||
        UAssetManager::GetUnloadedAssetType(AssetPath) == EAssetType::SkeletalMesh;

    if (!bSkeletalMesh)
    {
        return;
    }

    if (ImGui::BeginPopupContextItem("##BlendSpaceContext"))
    {
        DrawMenuItems(AssetPath, Directory);
        ImGui::EndPopup();
    }
}


void FBlendSpaceAssetCreator::DrawMenuItems(const FString& AssetPath, const std::filesystem::path& Directory)
{
    URenderAsset* Loaded = UAssetManager::FindLoadedAsset(AssetPath);
    const bool bSkeletalMesh = (Loaded && Loaded->IsA<USkeletalMesh>()) || UAssetManager::GetUnloadedAssetType(AssetPath) == EAssetType::SkeletalMesh;

    if (bSkeletalMesh && ImGui::MenuItem("Create BlendSpace 1D"))
    {
        PreviewMeshPath = AssetPath;
        CreateDirectory = Directory;
        bCreate2D = false;
        bCreateAimOffset = false;
        bOpenDialog = true;
    }
    if (bSkeletalMesh && ImGui::MenuItem("Create BlendSpace 2D"))
    {
        PreviewMeshPath = AssetPath;
        CreateDirectory = Directory;
        bCreate2D = true;
        bCreateAimOffset = false;
        bOpenDialog = true;
    }
    if (bSkeletalMesh && ImGui::MenuItem("Create Aim Offset"))
    {
        PreviewMeshPath = AssetPath;
        CreateDirectory = Directory;
        bCreate2D = false;
        bCreateAimOffset = true;
        bOpenDialog = true;
    }
}

void FBlendSpaceAssetCreator::ProcessCreateRequest()
{
    if (!bOpenDialog)
    {
        return;
    }
    bOpenDialog = false;

    wchar_t FilePath[MAX_PATH] = {};
    wcscpy_s(FilePath, bCreateAimOffset ? L"NewAimOffset.aimoffset" : bCreate2D ? L"NewBlendSpace2D.blendspace2d" : L"NewBlendSpace.blendspace");
    const std::wstring InitialDirectory = std::filesystem::absolute(CreateDirectory).wstring();

    OPENFILENAMEW Dialog = {};
    Dialog.lStructSize = sizeof(Dialog);
    Dialog.hwndOwner = GetActiveWindow();
    Dialog.lpstrFile = FilePath;
    Dialog.nMaxFile = static_cast<DWORD>(std::size(FilePath));
    Dialog.lpstrFilter = bCreateAimOffset ? L"Aim Offset Files (*.aimoffset)\0*.aimoffset\0"
        : bCreate2D ? L"BlendSpace 2D Files (*.blendspace2d)\0*.blendspace2d\0" : L"BlendSpace Files (*.blendspace)\0*.blendspace\0";
    Dialog.lpstrDefExt = bCreateAimOffset ? L"aimoffset" : bCreate2D ? L"blendspace2d" : L"blendspace";
    Dialog.lpstrInitialDir = InitialDirectory.c_str();
    Dialog.Flags = OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;

    if (!GetSaveFileNameW(&Dialog))
    {
        return;
    }

    const std::filesystem::path Target(FilePath);
    const bool bValidExtension = bCreateAimOffset ? BlendSpaceFile::IsAimOffsetPath(Target.generic_string())
        : bCreate2D ? BlendSpaceFile::IsBlendSpace2DPath(Target.generic_string())
        : BlendSpaceFile::IsBlendSpacePath(Target.generic_string());
    if (!bValidExtension)
    {
        EditorDialogs::ShowMessage(EEditorDialogType::Error, bCreateAimOffset ? "Create Aim Offset" : "Create BlendSpace",
            bCreateAimOffset ? "Use the .aimoffset extension." : bCreate2D ? "Use the .blendspace2d extension." : "Use the .blendspace extension.");
        return;
    }
    CreateAsset(Target);
}

bool FBlendSpaceAssetCreator::CreateAsset(const std::filesystem::path& Target)
{
    if (bCreateAimOffset)
    {
        auto AimOffset = std::unique_ptr<UAimOffsetBlendSpace>(NewObject<UAimOffsetBlendSpace>());
        AimOffset->SetPreviewMeshPath(PreviewMeshPath);
        FString Error;
        if (!BlendSpaceFile::Write(Target, *AimOffset, Error))
        {
            HTR_LOG(Warning, "Failed to create Aim Offset: {}", Error);
            EditorDialogs::ShowMessage(EEditorDialogType::Error, "Create Aim Offset", "Failed to save Aim Offset. See Output Log.");
            return false;
        }
        if (OnCreated)
            OnCreated(FAssetUtils::GetAssetKey(Target.generic_string()));
        return true;
    }

    if (bCreate2D)
    {
        auto BlendSpace2D = std::unique_ptr<UBlendSpace2D>(NewObject<UBlendSpace2D>());
        BlendSpace2D->SetPreviewMeshPath(PreviewMeshPath);
        FString Error;
        if (!BlendSpaceFile::Write(Target, *BlendSpace2D, Error))
        {
            HTR_LOG(Warning, "Failed to create BlendSpace 2D: {}", Error);
            EditorDialogs::ShowMessage(EEditorDialogType::Error, "Create BlendSpace", "Failed to save BlendSpace 2D. See Output Log.");
            return false;
        }
        if (OnCreated)
            OnCreated(FAssetUtils::GetAssetKey(Target.generic_string()));
        return true;
    }

    auto BlendSpace = std::unique_ptr<UBlendSpace1D>(NewObject<UBlendSpace1D>());
    BlendSpace->SetPreviewMeshPath(PreviewMeshPath);
    FString ErrorMessage;
    if (!BlendSpaceFile::Write(Target, *BlendSpace, ErrorMessage))
    {
        HTR_LOG(Warning, "Failed to create BlendSpace: {}", ErrorMessage);
        EditorDialogs::ShowMessage(EEditorDialogType::Error, "Create BlendSpace", "Failed to save BlendSpace. See Output Log.");
        return false;
    }
    if (OnCreated)
        OnCreated(FAssetUtils::GetAssetKey(Target.generic_string()));
    return true;
}
