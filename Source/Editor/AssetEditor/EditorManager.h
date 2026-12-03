#pragma once

#include <functional>

#include "Containers/Array.h"
#include "Editor/AssetEditor/AssetEditor.h"
#include "Editor/EditorUI/EditorTabContainer.h"
#include "Editor/LevelEditor/LevelEditorTab.h"

struct FUnsavedAssetItem;

class FEditorManager
{
public:
	explicit FEditorManager(class UEditorEngine& InEditorEngine);
	~FEditorManager();

	// 애셋을 살펴볼 수 있는 새로운 에디터를 요청합니다. 
	void OpenEditor(const FString& AssetPath);
	
	// 에디터 전체의 Tick을 수행합니다.
	void Tick(float DeltaTime);

	// 애셋 에디터의 프리뷰 장면을 렌더링합니다.
	void RenderPreview();

	// 지연된 요청을 처리합니다. UI 렌더링이 종료된 이후에 실행합니다.
	void LateTick();

	// 매니저를 정리합니다.
	void Shutdown();

	// 탭의 소유권은 호출자가 유지한다.
	void AddEditorTab(IEditorTab* Tab) { TabContainer.AddTab(Tab); }
	void RemoveEditorTab(IEditorTab* Tab) { TabContainer.RemoveTab(Tab); }
	void ActivateEditorTab(IEditorTab* Tab) { TabContainer.ActivateTab(Tab); }
	void RequestCloseEditorTab(IEditorTab* Tab) { TabContainer.RequestCloseTab(Tab); }

	IEditorTab* GetMainSelectedTab() const { return TabContainer.GetMainSelectedTab(); }
	IEditorTab* GetFocusedTab() const { return TabContainer.GetFocusedTab(); }

	// 에디터 탭과 패널 UI를 그립니다.
	void DrawEditorUI();

	FLevelEditorTab& GetLevelEditorTab() { return *LevelEditorTab; }

	int32 GetEditorCount() const { return Editors.Num(); }

	void OpenAnimBlueprintPreview(const FString& PreviewMeshPath);

	void OpenPhysicsAssetEditor(const FString& MeshPath, class USkeletalMesh* Mesh);

	// 스켈레톤 에디터를 PreviewMesh를 띄운 채로 연다. 이미 열려 있으면 그 탭의 메시를 바꾼다
	void OpenSkeletonEditor(const FString& SkeletonPath, class USkeletalMesh* PreviewMesh);

	// 이 에디터를 닫기 전에 저장할지 묻는다. 취소가 아니면 에디터를 닫는다.
	void PromptSaveBeforeClose(FAssetEditor& Editor);

	// 저장하지 않은 레벨, 시퀀스, 열린 에셋을 한 창에 모아 묻는다. 취소가 아니면(또는 저장할 것이 없으면) OnProceed를 부른다.
	// 에디터 종료와 프로젝트 전환은 UEditorEngine::RequestCloseEditor를 거쳐 여기로 온다.
	void PromptSaveAll(std::function<void()> OnProceed);

	// 이 경로를 연 에디터. 없으면 nullptr.
	FAssetEditor* FindEditor(const FString& Path) const;

private:
	bool HasEditor(const FAssetEditor* Editor) const;
	FUnsavedAssetItem MakeUnsavedItem(FAssetEditor& Editor) const;

	// 에디터를 생성합니다. 이미 열려 있는 에디터가 있으면 활성화합니다.
	void CreateEditor(const FString& AssetPath);

	UEditorEngine& EditorEngine;
	FEditorTabContainer TabContainer;
	TUniquePtr<FLevelEditorTab> LevelEditorTab;
	// 탭 줄 맨 왼쪽의 Home 탭 (닫을 수 없다)
	TUniquePtr<class FHomeTab> HomeTab;

	TArray<TUniquePtr<FAssetEditor>> Editors;
	TArray<FString> PendingOpens;
	bool bShuttingDown = false;

	void CreateAnimBlueprintPreview(const FString& PreviewMeshPath);
	TArray<FString> PendingAnimBlueprintPreviews;

	struct FPendingPhysicsAssetOpen
	{
		FString MeshPath;
		class USkeletalMesh* Mesh = nullptr;
		// 메시에 연결된 에셋이 아닌 파일을 열 때 편집할 에셋과 그 경로
		class UPhysicsAsset* Asset = nullptr;
		FString AssetPath;
	};
	void CreatePhysicsAssetEditor(const FPendingPhysicsAssetOpen& Request);
	void OpenPhysicsAssetFile(const FString& AssetPath);
	TArray<FPendingPhysicsAssetOpen> PendingPhysicsAssetOpens;

	struct FPendingSkeletonOpen
	{
		FString SkeletonPath;
		class USkeletalMesh* PreviewMesh = nullptr;
	};
	void CreateSkeletonEditor(const FPendingSkeletonOpen& Request);
	TArray<FPendingSkeletonOpen> PendingSkeletonOpens;
};
