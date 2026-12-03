#pragma once

#include "Editor/AssetEditor/AssetEditorPanel.h"
#include "Editor/AnimSequenceEditor/AnimSequenceEditor.h"
#include "Containers/Array.h"

// Unreal 애니메이션 뷰어의 Skeleton Tree. 스켈레탈 메시 에디터의 Bone Hierarchy와 같은 트리를 그린다.
// 본을 고르면 뷰포트에서 강조되고, 뷰포트에서 본을 클릭하면 여기서도 선택된다(FSkeletalPreviewEditor가 선택을 공유).
class FAnimSkeletonTreePanel : public TAssetEditorPanel<FAnimSequenceEditor>
{
public:
    explicit FAnimSkeletonTreePanel(FAnimSequenceEditor& InEditor)
        : TAssetEditorPanel<FAnimSequenceEditor>(InEditor, "Skeleton Tree", "AnimSequencePanel")
    {
    }

protected:
    void DrawContent() override;
};

struct FAnimAssetEntry
{
    FString FullPath;
    FString DisplayName;
    FString DisplayPath;
    FString SizeText;
};

// PreviewMeshPath 메시와 스켈레톤이 같거나 그 메시로 임포트한 .anim.bin을 모아 보여 주는 공용 뷰.
// 애니메이션 에디터와 스켈레탈 메시 에디터의 Asset Browser가 함께 쓴다.
struct FAnimAssetBrowserView
{
    // Content 폴더를 다시 훑는다. 처음 그릴 때, 메시가 바뀔 때, Refresh를 누를 때만 부른다.
    void Refresh(const FString& PreviewMeshPath);
    // 행을 더블클릭하면 그 경로를 OutOpenedPath에 채우고 true를 반환한다.
    bool Draw(const FString& PreviewMeshPath, const FString& CurrentAnimPath, bool bShowDirtyNotice, FString& OutOpenedPath);

    TArray<FAnimAssetEntry> Entries;
    FString SelectedPath;
    FString LastPreviewMeshPath;
    const class USkeleton* LastSkeleton = nullptr;
    bool bScanned = false;
    char SearchBuffer[128] = {};
};

// Unreal 애니메이션 뷰어의 Asset Browser.
// 지금 미리보기 메시가 쓸 수 있는 애니메이션만 보여 주고, 더블클릭하면 이 뷰어에서 그 애니메이션으로 바꾼다.
class FAnimAssetBrowserPanel : public TAssetEditorPanel<FAnimSequenceEditor>
{
public:
    explicit FAnimAssetBrowserPanel(FAnimSequenceEditor& InEditor)
        : TAssetEditorPanel<FAnimSequenceEditor>(InEditor, "Asset Browser", "AnimSequencePanel")
    {
    }

protected:
    void DrawContent() override;

private:
    FAnimAssetBrowserView BrowserView;
};
