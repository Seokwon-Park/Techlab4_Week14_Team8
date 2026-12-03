#pragma once

#include "SkeletalMeshEditorPanel.h"

// UE5 Asset Details처럼 머티리얼 슬롯, LOD, 섹션, 메시 통계, Physics Asset을 분류별로 표시합니다.
class FSkeletalMeshInfoPanel : public FSkeletalMeshEditorPanel
{
public:
	explicit FSkeletalMeshInfoPanel(FSkeletalMeshEditor& InEditor);

protected:
	void DrawContent() override;

private:
	// 연결된 스켈레톤과 교체 목록
	void DrawSkeleton(class USkeletalMesh& Mesh);

	struct FSkeletonChoice
	{
		FString Path;
		FString Reason;   // 비어 있으면 고를 수 있다
	};
	TArray<FSkeletonChoice> SkeletonChoices;   // 콤보를 열 때마다 다시 훑는다
	FString SkeletonMessage;
	char SearchBuffer[128] = {};
};
