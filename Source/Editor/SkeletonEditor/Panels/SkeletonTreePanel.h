#pragma once

#include "Containers/Array.h"
#include "Editor/AssetEditor/AssetEditorPanel.h"
#include "Editor/SkeletonEditor/SkeletonEditor.h"

// 스켈레톤의 모든 본과 본마다의 이동값 리타게팅 방식 (UE5 Skeleton Tree의 Translation Retargeting 열).
// 화면의 메시에 없는 본은 흐리게 그린다.
class FSkeletonTreePanel : public TAssetEditorPanel<FSkeletonEditor>
{
public:
	explicit FSkeletonTreePanel(FSkeletonEditor& InEditor)
		: TAssetEditorPanel<FSkeletonEditor>(InEditor, "Skeleton Tree", "SkeletonPanel")
	{
	}

protected:
	void DrawContent() override;

private:
	void RebuildChildren();
	void DrawBone(int32 BoneIndex, bool bFiltering, const TArray<uint8>& Visible, const TArray<uint8>& Reveal);
	void DrawContextMenu(int32 BoneIndex);

	TArray<TArray<int32>> Children;
	TArray<int32> Roots;
	int32 LastSelected = -1;      // 뷰포트에서 고른 본으로 스크롤하기 위해 기억한다
	bool bScrollToSelected = false;
	char SearchBuffer[128] = {};
};
