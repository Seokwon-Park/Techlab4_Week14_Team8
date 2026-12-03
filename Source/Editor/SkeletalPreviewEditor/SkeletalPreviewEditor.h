#pragma once

#include "Editor/AssetEditor/AssetEditor.h"
#include "Editor/UnrealWidgetFwd.h"
#include "Camera/ViewportCameraMovement.h"
#include <imgui.h>

class USkeletalMesh;                                 
class USkeletalMeshComponent;
class FLineBatcher;

struct FEditorBoneItem
{
	int32 BoneIndex;
	FString Name;

	// 자식 Bone Index 배열. 계층 구조 그릴 때 사용
	TArray<int32> ChildBoneIndices;

	// BindPose 행렬의 역행렬. Gizmo 그릴 때 사용
	FMatrix InverseBindPose;
};

struct FViewportPointerInput
{
	// 이미지 크기에 대한 비율로 저장하여 분리 창과 렌더 타깃의 좌표를 일치시킵니다.
	FVector2 MouseUV = FVector2(0.0f, 0.0f);
	bool bHovered = false;
	bool bFocused = false;
	bool bMousePressed = false;
	bool bMouseDown = false;
	bool bCancel = false;
	bool bRightMousePressed = false;
	bool bRightMouseDown = false;
	bool bCtrlDown = false;
	bool bShiftDown = false;
};

// UE5 페르소나 툴바 오른쪽 끝의 에디터 전환 버튼 (같은 메시를 쓰는 에디터들 사이를 오간다)
enum class ESkeletalEditorMode : uint8
{
	Skeleton,
	Mesh,
	Animation,
	Blueprint,
	Physics,
	Count
};

class FSkeletalPreviewEditor : public FAssetEditor
{
public:
	using FAssetEditor::FAssetEditor;

	// 툴바 줄의 남은 자리 오른쪽 끝에 Skeleton / Mesh / Animation / Blueprint / Physics 버튼을 그린다.
	// ActiveMode가 이 에디터, bActiveDirty면 그 버튼에 저장 안 됨 표시(*)를 붙인다.
	void DrawEditorModeBar(ESkeletalEditorMode ActiveMode, bool bActiveDirty = false);
	static float CalcEditorModeBarWidth();
	// 같은 메시의 다른 에디터를 연다. 이미 열려 있으면 그 탭으로 옮긴다
	void OpenEditorMode(ESkeletalEditorMode Mode);
	bool CanOpenEditorMode(ESkeletalEditorMode Mode) const;

	// 에디터 전환에 쓰는 프리뷰 메시 애셋 경로
	virtual FString GetPreviewMeshAssetPath() const { return FString(); }
	// Animation 버튼이 먼저 열 애니메이션. 비우면 메시 폴더의 첫 애니메이션을 연다
	virtual FString GetPreferredAnimationPath() const { return FString(); }

	void Tick(float DeltaTime) final;        // 순서 고정: 카메라, TickBeforeWorld, 월드 틱, TickAfterWorld, 입력 비우기
	void OnRenderPreview() override;
	void OnRenderLine(FLineBatcher& LineBatcher) override;

	void FocusMesh();
	void SetCameraSpeed(float Speed) { CameraSpeed = FMath::Clamp(Speed, 0.1f, 150.0f); }
	void SelectBone(int32 BoneIndex);        // 선택만 바꾸고 OnBoneSelected() 호출
	void SetBoneVisualizerVisible(bool bVisible) { bShowBoneVisualizer = bVisible; }
	void SetBoneVisualizerColor(const FVector4& Color) { BoneVisualizerColor = Color; }
	void SetViewportState(uint32 Width, uint32 Height, const FViewportCameraInput& Input, const FViewportPointerInput& InPointer = {});

	virtual UE::Widget::EWidgetMode GetGizmoMode() const { return UE::Widget::WM_None; }
	virtual void SetGizmoMode(UE::Widget::EWidgetMode Mode) {}
	virtual bool IsGizmoDragging() const { return false; }
	virtual bool IsViewportInteractionBusy() const { return false; }
	// 뷰포트 이미지를 그린 직후 불린다. 에디터별 통계 글자 등을 덮어 그린다
	virtual void DrawViewportOverlay(const ImVec2& ViewMin, const ImVec2& ViewMax) {}

	USkeletalMesh* GetMesh() const { return Mesh; }
	USkeletalMeshComponent* GetMeshComponent() const { return MeshComponent; }
	float GetCameraSpeed() const { return CameraSpeed; }
	float* GetMutableCameraSpeed() { return &CameraSpeed; }
	const TArray<int32>& GetRootBoneIndices() const { return RootBoneIndices; }
	const TArray<FEditorBoneItem>& GetBoneItems() const { return BoneItems; }
	int32 GetSelectedBoneIndex() const { return SelectedBoneIndex; }
	bool IsBoneVisualizerVisible() const { return bShowBoneVisualizer; }
	const FVector4& GetBoneVisualizerColor() const { return BoneVisualizerColor; }

	void SetWeightHeatmap(bool bEnable);
	bool IsWeightHeatmapEnabled() const { return bShowWeightHeatmap; }

protected:
	bool InitializePreview();                // Mesh 검증, 프리뷰 씬 생성, 컴포넌트·본 목록·포커스
	// 이미 만든 프리뷰 씬에 메시를 띄운다. 다른 메시가 있으면 바꾼다. 그릴 수 없는 메시면 그대로 두고 false
	bool ShowPreviewMesh(USkeletalMesh* InMesh);
	void ShutdownResources() override;       // 선택·컴포넌트·Mesh 정리 후 FAssetEditor::ShutdownResources

	virtual void TickBeforeWorld(float DeltaTime) {}
	virtual void TickAfterWorld(float DeltaTime) { UpdateBonePicking(); }
	virtual void OnBoneSelected() {}
	virtual void CancelViewportInteraction() {}   // FocusMesh 첫 줄에서 호출. 메시 에디터는 BoneGizmo.EndDrag()

	bool CanProcessViewportInput() const;
	// BindAABB를 컴포넌트 월드 행렬로 옮긴 박스. PreviewScale이 반영된 월드 크기다
	FBox GetPreviewBounds() const;
	void UpdateBonePicking();
	int32 PickBone(const FVector2& MousePosition) const;

	void RefreshHeatmap();
	bool bShowWeightHeatmap = false;

	USkeletalMesh* Mesh = nullptr;
	USkeletalMeshComponent* MeshComponent = nullptr;
	// InitializePreview에서 MeshComponent의 상대 스케일로 쓴다
	float PreviewScale = 1.0f;

	FViewportCameraInput CameraInput;
	FViewportPointerInput PointerInput;
	float CameraSpeed = 5.0f;
	uint32 ViewportWidth = 0;
	uint32 ViewportHeight = 0;
	bool bViewportVisible = false;
	bool bInitialFocusPending = true;

	TArray<FEditorBoneItem> BoneItems;
	TArray<int32> RootBoneIndices;
	int32 SelectedBoneIndex = -1;

	float BoneSphereSize = 0.0f;
	FVector4 BoneVisualizerColor = FVector4(0.0f, 0.0f, 0.0f, 1.0f);
	bool bShowBoneVisualizer = true;

private:
	void BuildBoneItems();
};