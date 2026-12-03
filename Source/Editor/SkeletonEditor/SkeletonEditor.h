#pragma once

#include "Animation/Skeleton.h"
#include "Editor/SkeletalPreviewEditor/SkeletalPreviewEditor.h"

class UAnimSequence;

// .skeleton 에셋 에디터 (UE5 Skeleton Editor).
// 스켈레톤에 들어 있는 모든 본과 본마다의 이동값 리타게팅 방식을 보여 주고 고친다.
// 화면에는 이 스켈레톤을 쓰는 메시 하나를 띄운다. 쓰는 메시가 없어도 본 목록은 편집할 수 있다.
//
// 스켈레톤의 본 순서는 메시의 본 순서와 다르다. 이 에디터의 선택은 스켈레톤 인덱스이고,
// 뷰포트 선택(FSkeletalPreviewEditor)은 메시 인덱스라서 이름으로 짝지어 맞춘다.
class FSkeletonEditor : public FSkeletalPreviewEditor
{
public:
	// InPreviewMesh: 처음 띄울 메시. 이 스켈레톤을 쓰지 않거나 nullptr이면 목록의 첫 메시를 띄운다
	FSkeletonEditor(UEditorEngine& InEditorEngine, FEditorManager& InEditorManager, const FString& InAssetPath,
		USkeleton& InSkeleton, USkeletalMesh* InPreviewMesh);

	const char* GetEditorTypeName() const override { return "Skeleton"; }
	FString GetPreviewMeshAssetPath() const override;
	FString GetPreferredAnimationPath() const override;
	void DrawViewportOverlay(const ImVec2& ViewMin, const ImVec2& ViewMax) override;

	// 변경 여부는 스켈레톤이 갖는다. 스켈레탈 메시 에디터에서 고친 것도 함께 보인다
	bool IsDirty() const override { return Skeleton.IsDirty(); }
	bool Save() override;
	void DiscardChanges() override;

	const USkeleton& GetSkeleton() const { return Skeleton; }

	// 스켈레톤 본 인덱스. 없으면 -1
	int32 GetSelectedSkeletonBone() const { return SelectedSkeletonBone; }
	void SelectSkeletonBone(int32 SkeletonBone);
	// 지금 띄운 메시에 이 본이 있는지. 띄운 메시가 없으면 true
	bool IsBoneInPreviewMesh(int32 SkeletonBone) const;

	// 리타게팅 방식 편집 (실행 취소 가능)
	void SetRetargetingMode(int32 SkeletonBone, EBoneTranslationRetargetingMode Mode, bool bChildrenToo);
	bool CanUndo() const { return !UndoStack.IsEmpty(); }
	bool CanRedo() const { return !RedoStack.IsEmpty(); }
	void Undo() { RestoreModes(UndoStack, RedoStack); }
	void Redo() { RestoreModes(RedoStack, UndoStack); }

	// 이 스켈레톤을 쓰는 메시 (Content 기준 경로)
	const TArray<FString>& GetMeshPaths() const { return MeshPaths; }
	void RefreshMeshPaths();
	void SetPreviewMesh(USkeletalMesh* InMesh);
	void SetPreviewMesh(const FString& MeshPath);

	// 화면의 메시에 재생할 애니메이션. nullptr이면 기본 포즈
	void SetPreviewAnimation(UAnimSequence* InAnimation);
	const UAnimSequence* GetPreviewAnimation() const { return PreviewAnimation; }

	// 다른 에셋을 그 에셋의 에디터로 연다
	void OpenAsset(const FString& Path);

protected:
	bool InitializeResources() override;
	void ShutdownResources() override;
	TUniquePtr<IEditorTab> CreateTab() override;
	void OnBoneSelected() override;          // 뷰포트에서 고른 메시 본을 스켈레톤 본으로 옮긴다

private:
	using FModes = TArray<EBoneTranslationRetargetingMode>;
	FModes CaptureModes() const;
	void RestoreModes(TArray<FModes>& From, TArray<FModes>& To);
	void RefreshPreviewPose();

	USkeleton& Skeleton;
	USkeletalMesh* InitialMesh = nullptr;
	TArray<FString> MeshPaths;
	UAnimSequence* PreviewAnimation = nullptr;
	int32 SelectedSkeletonBone = -1;

	TArray<FModes> UndoStack;
	TArray<FModes> RedoStack;
};
