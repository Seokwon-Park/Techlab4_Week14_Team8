#pragma once

#include "Editor/AssetEditor/AssetEditorTab.h"
#include "Editor/EditorUI/EditorPanel.h"
#include "Core/EngineString.h"
#include "Containers/Array.h"

class FBlueprintEditor;

// Blueprint 에디터 패널의 공통 부분 (창 이름, 도킹 클래스, 분리 여부). StaticMesh 에디터 패널과 같은 방식이다.
class FBlueprintEditorPanel : public IEditorPanel
{
public:
	// InIdName: 창을 가리는 고정 이름. 비우면 InName을 쓴다. 함수 그래프 탭은 함수 Id를 넣어
	// 함수 이름을 바꿔도 같은 창(도킹 위치)이 유지된다.
	FBlueprintEditorPanel(FBlueprintEditor& InEditor, const char* InName, const char* InIdName = nullptr);

	bool Init() override { return true; }
	void Tick(float DeltaTime) override {}
	void OnRender() override;

	const char* GetPanelName() const override { return PanelName.c_str(); }
	const char* GetWindowName() const { return WindowName.c_str(); }
	void SetDockClass(ImGuiID InClassId) { DockClassId = InClassId; }
	bool IsDetached(ImGuiID DockSpaceId) const;
	// 탭에 보이는 이름만 바꾼다 (창 Id는 그대로).
	void SetDisplayName(const FString& InName);
	// 다음에 그릴 때 이 도킹 노드에 넣는다 (새로 만든 함수 탭을 EventGraph 옆에 붙인다).
	void DockOnNextRender(ImGuiID InDockId) { PendingDockId = InDockId; }

protected:
	virtual void DrawContent() = 0;
	FBlueprintEditor& Editor;

private:
	FString PanelName;
	FString IdName;
	FString WindowName;
	ImGuiID DockClassId = 0;
	ImGuiID PendingDockId = 0;
};

// 왼쪽 위: 컴포넌트 트리와 [+ Add]
class FBlueprintComponentsPanel : public FBlueprintEditorPanel
{
public:
	explicit FBlueprintComponentsPanel(FBlueprintEditor& InEditor) : FBlueprintEditorPanel(InEditor, "Components") {}

protected:
	void DrawContent() override;

private:
	void DrawSceneNode(class USceneComponent* Component, class USceneComponent* Root);
	void DrawRowLabel(class UActorComponent* Component, const ImVec2& Min, const ImVec2& Max);
	// 검색어가 있을 때 이 컴포넌트나 그 아래 어딘가가 맞는지
	bool SubtreeMatches(class USceneComponent* Component) const;

	char AddSearch[128] = {};
	char TreeSearch[128] = {};
	class UActorComponent* PendingDelete = nullptr;
	class UActorComponent* RenamingComponent = nullptr;
	char RenameBuffer[256] = {};
	bool bFocusRename = false;
};

// 가운데: 미리보기 뷰포트
class FBlueprintViewportPanel : public FBlueprintEditorPanel
{
public:
	explicit FBlueprintViewportPanel(FBlueprintEditor& InEditor) : FBlueprintEditorPanel(InEditor, "Viewport") {}

protected:
	void DrawContent() override;
};

// 왼쪽 아래: UE5 My Blueprint. GRAPHS(EventGraph와 이벤트), FUNCTIONS(Construction Script와 BP 함수 [+]),
// VARIABLES(컴포넌트), LOCAL VARIABLES(포커스된 함수 그래프의 지역 변수 [+]).
class FBlueprintMyBlueprintPanel : public FBlueprintEditorPanel
{
public:
	explicit FBlueprintMyBlueprintPanel(FBlueprintEditor& InEditor) : FBlueprintEditorPanel(InEditor, "My Blueprint") {}

protected:
	void DrawContent() override;

private:
	void DrawFunctions();
	void DrawLocalVariables();

	char Search[128] = {};
	// 더블클릭 / 우클릭 Rename으로 이름을 바꾸는 중인 함수·지역 변수
	int32 RenamingFunctionId = 0;
	int32 RenamingLocalIndex = -1;
	char RenameBuffer[128] = {};
	bool bFocusRename = false;
	// 지우기 확인 창
	int32 PendingDeleteFunctionId = 0;
};

// 오른쪽: 고른 컴포넌트, 액터 자신(Class Defaults), 또는 Class Settings
class FBlueprintDetailsPanel : public FBlueprintEditorPanel
{
public:
	explicit FBlueprintDetailsPanel(FBlueprintEditor& InEditor) : FBlueprintEditorPanel(InEditor, "Details") {}

protected:
	void DrawContent() override;

private:
	void DrawVariableSection(class UActorComponent* Component);
	void DrawClassSettings();
	// BP 함수: 이름, Pure, Inputs / Outputs (이름·타입·기본값)
	void DrawFunctionDetails(int32 FunctionId);
	// 지역 변수: 이름, 타입, 기본값
	void DrawLocalVariableDetails(int32 FunctionId, int32 Index);

	char Search[128] = {};
	char NameBuffer[256] = {};
	class UActorComponent* NameBufferOwner = nullptr;
};

class FBlueprintEditorTab : public FAssetEditorTab
{
public:
	explicit FBlueprintEditorTab(FBlueprintEditor& InEditor);
	~FBlueprintEditorTab();   // FBlueprintGraphPanel이 완전한 타입인 cpp에서 지운다

	void DrawMenuBar() override;
	void OnRender(bool bActive) override;

private:
	void BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size);
	// BP 함수마다 그래프 탭을 하나씩 둔다. 새 함수는 탭을 만들어 EventGraph 옆에 붙이고, 지운 함수의 탭은 없앤다.
	void SyncFunctionPanels();
	// UE5 Blueprint 에디터 위쪽 툴바: Save | Class Settings, Class Defaults | Focus
	void DrawToolbar();

	FBlueprintEditor& BlueprintEditor;
	TArray<TUniquePtr<FBlueprintEditorPanel>> Panels;
	TArray<TUniquePtr<class FBlueprintGraphPanel>> FunctionPanels;
	ImGuiID DockSpaceId = 0;
	ImGuiID PanelClassId = 0;
	bool bLayoutInitialized = false;
};
