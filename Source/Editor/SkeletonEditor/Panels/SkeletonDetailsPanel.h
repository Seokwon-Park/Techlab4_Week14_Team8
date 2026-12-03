#pragma once

#include "Editor/AssetEditor/AssetEditorPanel.h"
#include "Editor/SkeletonEditor/SkeletonEditor.h"

// 고른 본의 정보와 리타게팅 방식, 스켈레톤 정보, 이 스켈레톤을 쓰는 메시 목록
class FSkeletonDetailsPanel : public TAssetEditorPanel<FSkeletonEditor>
{
public:
	explicit FSkeletonDetailsPanel(FSkeletonEditor& InEditor)
		: TAssetEditorPanel<FSkeletonEditor>(InEditor, "Details", "SkeletonPanel")
	{
	}

protected:
	void DrawContent() override;

private:
	void DrawBone(int32 BoneIndex);
	void DrawSkeleton();
	void DrawMeshes();
};
