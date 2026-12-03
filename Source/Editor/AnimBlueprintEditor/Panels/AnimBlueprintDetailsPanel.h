#pragma once

#include "Editor/AssetEditor/AssetEditorPanel.h"
#include "Math/MathUtility.h"
#include "Animation/AnimBlueprintData.h"
#include <vector>

class FAnimBlueprintEditor;
struct FAnimBlueprintNode;
struct FAnimBlueprintFloatInput;

class FAnimBlueprintDetailsPanel : public TAssetEditorPanel<FAnimBlueprintEditor>
{
public:
    explicit FAnimBlueprintDetailsPanel(FAnimBlueprintEditor& InEditor);

protected:
    void DrawContent() override;

private:
    enum class EAssetKind : uint8 { Sequence, BlendSpace, AimOffset };
    void DrawAssetSelector(FString& AssetPath, EAssetKind Kind);
    void RefreshAssetList(EAssetKind Kind);
    void DrawFloatInput(const char* Label, FAnimBlueprintFloatInput& Input, bool bAlpha);
    void DrawSelection();
    void DrawClassDefaults();
    // My Blueprint에서 고른 변수: 이름, 타입, 기본값
    void DrawVariableDetails(FAnimBlueprintVariable& Variable);
    void DrawTransitionDetails(FAnimBlueprintTransition& Transition);
    void DrawVariableSelector(const char* Label, FString& Name, EAnimBlueprintVariableType Type);
    // State OnEnter/OnExit: 이벤트 이름 + 변수 대입 목록
    void DrawStateEvent(const char* Label, FAnimBlueprintStateEvent& Event);

    std::vector<FString> AssetPaths;
    FString AssetListMessage;
    FString RenamingVariable;
    char RenameBuffer[128] = {};
    int32 NamingNodeId = INDEX_NONE;
    char NodeNameBuffer[128] = {};
};

// UE5 Anim Preview Editor: 미리보기 인스턴스의 변수 값을 바로 바꾼다 (기본값은 그대로)
class FAnimBlueprintPreviewEditorPanel : public TAssetEditorPanel<FAnimBlueprintEditor>
{
public:
    explicit FAnimBlueprintPreviewEditorPanel(FAnimBlueprintEditor& InEditor);

protected:
    void DrawContent() override;
};
