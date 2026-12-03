#pragma once

#include "Core/EngineString.h"

#include <filesystem>
#include <functional>

class FBlendSpaceAssetCreator
{
public:
    void DrawContextMenu(const FString& AssetPath, const std::filesystem::path& Directory);
    void DrawMenuItems(const FString& AssetPath, const std::filesystem::path& Directory);
    void ProcessCreateRequest();
    void SetCreatedCallback(std::function<void(const FString&)> InCallback)
    {
        OnCreated = std::move(InCallback);
    }

private:
    bool CreateAsset(const std::filesystem::path& Target);

    std::function<void(const FString&)> OnCreated;

    FString PreviewMeshPath;
    std::filesystem::path CreateDirectory;
    bool bOpenDialog = false;
    bool bCreate2D = false;   // Create BlendSpace 2D로 열었다 (.blendspace2d)
    bool bCreateAimOffset = false;   // Create Aim Offset으로 열었다 (.aimoffset)
};
