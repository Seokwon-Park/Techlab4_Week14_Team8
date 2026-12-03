#pragma once

#include "Editor/SkeletalPreviewEditor/SkeletalPreviewEditor.h"
#include "Math/Vector2.h"

class UBlendSpace2D;
class UAimOffsetBlendSpace;

// UE5의 Blend Space (2D) 에디터.
//   가운데 위: 미리보기 뷰포트 / 가운데 아래: 블렌드 격자 (샘플 놓기·옮기기, 미리보기 점) / 오른쪽: Asset Details
// Aim Offset(.aimoffset)도 이 에디터로 연다. Details에 기준 포즈와 미리보기 포즈가 더 나온다.
// 미리보기 점(초록)이 메시 컴포넌트의 BlendSpaceInput(X), BlendSpaceInputY(Y)가 되어 뷰포트 포즈가 바로 바뀐다.
class FBlendSpace2DEditor : public FSkeletalPreviewEditor
{
public:
	FBlendSpace2DEditor(UEditorEngine& InEditorEngine, FEditorManager& InEditorManager,
		const FString& InAssetPath, UBlendSpace2D* InBlendSpace);

	const char* GetEditorTypeName() const override { return AimOffset ? "AimOffset" : "BlendSpace"; }
	bool IsDirty() const override { return bDirty; }
	bool Save() override;
	void DiscardChanges() override;
	const FString& GetMessage() const { return Message; }
	UBlendSpace2D* GetBlendSpace() const { return BlendSpace; }
	// Aim Offset을 열었을 때만 있다 (GetBlendSpace와 같은 객체)
	UAimOffsetBlendSpace* GetAimOffset() const { return AimOffset; }

	// 미리보기 입력 (축 범위 안으로 자른다)
	FVector2 GetPreviewInput() const { return PreviewInput; }
	void SetPreviewInput(const FVector2& Value);

	// 고른 샘플. 없으면 -1
	int32 GetSelectedSample() const { return SelectedSample; }
	void SelectSample(int32 Index) { SelectedSample = Index; }

	// 샘플·축을 바꾼 뒤 부른다: 저장 표시(*)와 미리보기 포즈를 갱신한다.
	void NotifyBlendSpaceChanged();

	// 이 BlendSpace 폴더의 애니메이션(.anim.bin) 목록. 샘플을 더할 때 고른다.
	const TArray<FString>& GetAnimationPaths();
	void RefreshAnimationPaths();
	// 경로의 애니메이션을 읽고 미리보기 메시의 뼈와 맞는지 본다. 안 맞으면 nullptr, 이유는 OutError.
	class UAnimSequence* LoadCompatibleAnimation(const FString& Path, FString& OutError) const;

protected:
	bool InitializeResources() override;
	void ShutdownResources() override;
	TUniquePtr<IEditorTab> CreateTab() override;

private:
	UBlendSpace2D* BlendSpace = nullptr;
	UAimOffsetBlendSpace* AimOffset = nullptr;
	FString Message;
	FVector2 PreviewInput;
	int32 SelectedSample = -1;
	bool bDirty = false;
	TArray<FString> AnimationPaths;
	bool bAnimationPathsReady = false;
};
