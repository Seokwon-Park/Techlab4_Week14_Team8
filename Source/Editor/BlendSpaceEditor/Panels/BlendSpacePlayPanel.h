#pragma once

#include "Editor/AssetEditor/AssetEditorPanel.h"
#include "Editor/BlendSpaceEditor/BlendSpaceEditor.h"
#include <vector>

class FBlendSpacePlayPanel : public TAssetEditorPanel<FBlendSpaceEditor>
{
public:
    explicit FBlendSpacePlayPanel(FBlendSpaceEditor& InEditor)
        : TAssetEditorPanel<FBlendSpaceEditor>(InEditor, "Blend Space Details", "AnimSequencePanel")
    {
    }

protected:
    void DrawContent() override;

private:
    void DrawSamples();
    void DrawPlayback();

    bool bLoop = true;
};

class FBlendSpace1DGraphPanel final : public TAssetEditorPanel<FBlendSpaceEditor>
{
public:
    explicit FBlendSpace1DGraphPanel(FBlendSpaceEditor& InEditor)
        : TAssetEditorPanel<FBlendSpaceEditor>(InEditor, "Blend Graph", "BlendSpacePanel")
    {
    }

private:
    void DrawContent() override;
    int32 DraggingSample = INDEX_NONE;
    float DragStartX = 0.0f;
    float DragX = 0.0f;
    bool bDraggingPreview = false;
    FString GraphMessage;
};
class FBlendSpaceAssetBrowserPanel final : public FAssetEditorPanelBase
{
public:
    explicit FBlendSpaceAssetBrowserPanel(const FAssetEditor& Editor)
        : FAssetEditorPanelBase("Animation Assets", "BlendSpaceAssets:" + Editor.GetAssetPath())
    {
    }

private:
    void DrawContent() override;
    void RefreshAssets();

    std::vector<FString> AnimationPaths;
    ImGuiTextFilter Filter;
    bool bScanned = false;
    FString ScanMessage;
};