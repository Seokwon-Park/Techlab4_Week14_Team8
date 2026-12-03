#pragma once

#include "Editor/SkeletalPreviewEditor/SkeletalPreviewEditor.h"

class UBlendSpace1D;

class FBlendSpaceEditor : public FSkeletalPreviewEditor
{
public:
    FBlendSpaceEditor(UEditorEngine& InEditorEngine, FEditorManager& InEditorManager,
        const FString& InAssetPath, UBlendSpace1D* InBlendSpace);

    const char* GetEditorTypeName() const override { return "BlendSpace"; }
    bool IsDirty() const override { return bDirty; }
    // 샘플을 더하거나 옮기거나 지운 뒤 부른다
    void MarkDirty() { bDirty = true; }
    bool Save() override;
    void DiscardChanges() override;
    const FString& GetMessage() const { return Message; }
    UBlendSpace1D* GetBlendSpace() const { return BlendSpace; }

protected:
    bool InitializeResources() override;
    void ShutdownResources() override;
    TUniquePtr<IEditorTab> CreateTab() override;

private:
    UBlendSpace1D* BlendSpace = nullptr;
    FString Message;
    bool bDirty = false;
};