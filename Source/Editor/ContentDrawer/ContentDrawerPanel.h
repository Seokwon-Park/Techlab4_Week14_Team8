#pragma once

#include "Editor/EditorUI/EditorPanel.h"
#include "Editor/BlendSpaceEditor/BlendSpaceAssetCreator.h"
#include "Editor/AnimBlueprintEditor/AnimBlueprintAssetCreator.h"
#include "Editor/ContentDrawer/MeshThumbnailRenderer.h"

#include <filesystem>

#include "Core/Misc/Paths.h"
#include <functional>
#include <vector>

namespace fs = std::filesystem;

enum class EFbxImportMode : uint32;

// UE5 Content Browser 모양의 콘텐츠 드로어.
// 왼쪽: Favorites / Content 폴더 트리, 오른쪽 위: Add·Import·Save All, 뒤로/앞으로, 경로, Dock 버튼,
// 그 아래: 필터·검색·정렬, 가운데: 에셋 카드 그리드, 맨 아래: 항목 수.
class FContentDrawerPanel : public IEditorPanel
{
public:
	bool Init() override;
	void Tick(float DeltaTime) override;
	void OnRender() override;
	const char* GetPanelName() const override { return "Content Drawer"; }

	// UE5처럼 상태 표시줄 위로 올라오는 드로어로 쓴다. "Dock in Layout"을 누르면 일반 도킹 창이 된다.
	void ToggleDrawer();
	// 드로어를 열고 파일이 있는 폴더로 이동해 그 파일을 선택 표시한다. 파일이 없으면 false.
	bool BrowseToFile(const fs::path& FilePath);
	bool IsDrawerOpen() const { return bDrawerOpen; }
	// 드로어를 연다 (이미 열려 있으면 그대로 둔다). 레이아웃에 붙어 있으면 그 창으로 포커스를 옮긴다.
	void OpenDrawer();
	void CloseDrawer() { bDrawerOpen = false; }
	// 드로어를 열고 지금 폴더에 새 Blueprint를 만드는 "Pick Parent Class" 창을 띄운다 (레벨 에디터 툴바 Blueprints 메뉴).
	void OpenCreateBlueprintDialog();
	bool IsDocked() const { return bDocked; }
	// 드로어가 덮을 영역 (레벨 에디터 탭이 매 프레임 넘긴다).
	void SetDrawerRect(const ImVec2& Pos, const ImVec2& Size, ImGuiID ViewportId);

	// 대기 중인 3D 메시/머티리얼 썸네일을 프레임당 1개씩 렌더한다.
	void RenderPendingThumbnails(UEditorEngine& Engine, FRenderer* Renderer)
	{
		MeshThumbnails.RenderPending(Engine, Renderer);
	}
	void ReleaseThumbnails() { MeshThumbnails.Release(); }

	// .widget 파일을 더블클릭하면 불린다 (UI 에디터가 연다).
	void SetOpenWidgetCallback(std::function<void(const FString&)> InCallback) { OnOpenWidget = std::move(InCallback); }
	void SetCreateWidgetCallback(std::function<void(const FString&)> InCallback) { OnCreateWidget = std::move(InCallback); }
	// OBJ 또는 베이크된 FBX 메시를 더블클릭하면 Viewer를 엽니다.
	void SetOpenMeshCallback(std::function<void(const FString&)> InCallback) { OnOpenMesh = std::move(InCallback); }
	// .scene 파일을 더블클릭하면 불린다 (레벨 에디터가 연다)
	void SetOpenLevelCallback(std::function<void(const FString&)> InCallback) { OnOpenLevel = std::move(InCallback); }
	// 툴바 Import / Save All 버튼이 부른다.
	void SetImportCallback(std::function<void(EFbxImportMode)> InCallback) { OnImportFbx = std::move(InCallback); }
	void SetSaveAllCallback(std::function<void()> InCallback) { OnSaveAll = std::move(InCallback); }
	void SetBlendSpaceCreatedCallback(std::function<void(const FString&)> InCallback)
	{
		BlendSpaceCreator.SetCreatedCallback(std::move(InCallback));
	}

    void SetAnimBlueprintCreatedCallback(std::function<void(const FString&)> InCallback)
    {
        AnimBlueprintCreator.SetCreatedCallback(std::move(InCallback));
    }

private:
	bool BeginWindow();
	void RenderContents();

	void DrawSidebar();
	void DrawFolderTree(const fs::path& Path);
	void DrawFolderSearchResults(const fs::path& Path);
	bool DrawSidebarSection(const char* Label, bool& bOpen, bool* bSearchToggle);
	void DrawToolbar();
	void DrawSearchRow();
	void DrawAssetGrid();
	void DrawCreatePopups();
	// UE5 콘텐츠 브라우저의 Add / 빈 곳 우클릭 메뉴 (검색, GET, CREATE, 주요 에셋, 종류별 하위 메뉴).
	// 열린 팝업 안에서 부른다
	void DrawCreateMenu();

	// 폴더 이동. 뒤로/앞으로 기록을 남긴다.
	void NavigateTo(const fs::path& Path);
	void NavigateBack();
	void NavigateForward();
	bool IsFavorite(const fs::path& Path) const;
	void ToggleFavorite(const fs::path& Path);

	bool bDocked = false;
	bool bDrawerOpen = false;
	bool bJustOpened = false;
	bool bPendingDock = false;
	ImVec2 DrawerPos = ImVec2(0.0f, 0.0f);
	ImVec2 DrawerSize = ImVec2(0.0f, 0.0f);
	ImGuiID DrawerViewportId = 0;

	std::function<void(const FString&)> OnOpenWidget;
	std::function<void(const FString&)> OnCreateWidget;
	std::function<void(const FString&)> OnOpenMesh;
	std::function<void(const FString&)> OnOpenLevel;
	std::function<void(EFbxImportMode)> OnImportFbx;
	std::function<void()> OnSaveAll;

	// 만들기 창 (메뉴 팝업 안에서 바로 다른 팝업을 열 수 없어 다음 프레임에 창 기준으로 연다)
	char NewAssetName[64] = "NewWidget";
	bool bOpenCreateWidget = false;
	bool bOpenCreateParticle = false;
	bool bOpenCreateInputAction = false;
	bool bOpenCreateInputContext = false;
	bool bOpenCreateLevel = false;
	char CreateMenuSearch[64] = {};
	bool bOpenNewFolder = false;
	bool bOpenCreateBlueprint = false;

	// Blueprint Class 만들기 창 (UE5 "Pick Parent Class"): ALL CLASSES 트리에서 고른 클래스와 검색 칸
	FString BlueprintParentClass = "AActor";
	char BlueprintClassSearch[64] = {};
	void DrawCreateBlueprintPopup();
	// ALL CLASSES 트리 한 단계. 더블클릭하면 OutPicked에 그 클래스를 넣는다.
	void DrawBlueprintClassTree(UClass* Class, const TArray<UClass*>& Classes, UClass*& OutPicked);
	// 지금 폴더에 파일로도, 클래스 이름으로도 겹치지 않는 "BP_NewBlueprint", "BP_NewBlueprint1" ...
	void MakeUniqueBlueprintName();
	// NewAssetName 이름으로 ParentClass를 부모로 하는 .bp를 만들고 Blueprint 에디터로 연다.
	void CreateBlueprintAsset(UClass* ParentClass);

	fs::path AssetRootPath = FPaths::ProjectContentDir();
	fs::path CurrentPath = FPaths::ProjectContentDir();
	std::vector<fs::path> BackHistory;
	std::vector<fs::path> ForwardHistory;
	std::vector<fs::path> FavoritePaths;   // 이번 실행 동안만 기억한다
	bool bRevealCurrentFolder = true;      // 이동한 직후 한 번, 트리에서 지금 폴더의 조상 노드를 연다

	// 선택(테두리) 표시할 항목들. 그리드 항목 경로와 같은 형식("Content/Scenes/A.scene").
	// HighlightPath는 마지막으로 고른 항목 (Shift 범위 선택의 기준, 스크롤 대상).
	std::vector<FString> SelectedPaths;
	FString HighlightPath;
	bool bScrollToHighlight = false;
	FString PendingSelectOnly;          // 이미 선택된 항목을 눌렀을 때, 끌지 않고 놓으면 그것만 남긴다
	int32 SelectedVisibleCount = 0;

	bool IsSelected(const FString& Path) const;
	void SelectOnly(const FString& Path);
	void ToggleSelected(const FString& Path);
	void ClearSelection();

	// 이름 변경 / 삭제 (우클릭 메뉴, F2, Delete). 다음 프레임에 창 기준으로 모달을 연다.
	fs::path RenameTarget;
	char RenameBuffer[128] = {};
	FString RenameExtension;            // 파일은 확장자를 빼고 이름만 고친다 (".fbx.bin" 같은 겹확장자 포함)
	bool bOpenRename = false;
	std::vector<fs::path> DeleteTargets;
	bool bOpenDelete = false;
	void BeginRename(const fs::path& Path);
	void BeginDelete(const std::vector<fs::path>& Paths);
	void DrawRenameDeletePopups();
	// 지금 선택된 항목들 (화면 순서와 무관)
	std::vector<fs::path> GetSelectedFsPaths() const;
	void DrawItemContextMenu(const fs::path& Path, bool bDirectory, bool bSkeletalMesh, const FString& PathString);

	// 끌어다 놓아 옮기기. 끌기 시작할 때 옮길 항목을 담아 두고, 폴더에 놓으면 프레임 끝에 옮긴다.
	std::vector<fs::path> DragPaths;
	std::vector<fs::path> PendingMovePaths;
	fs::path PendingMoveTarget;
	// 폴더(그리드 카드나 트리 노드) 위에 놓기를 받는다. 마지막 아이템에 붙는다.
	void AcceptMoveDrop(const fs::path& TargetFolder);
	bool CanMoveInto(const fs::path& Source, const fs::path& TargetFolder) const;
	void ProcessPendingMove();
	// 파일/폴더가 옮겨지거나 이름이 바뀐 뒤 경로를 따라가야 하는 상태(현재 폴더, 즐겨찾기, 선택, 에셋 등록)를 고친다.
	void OnPathMoved(const fs::path& OldPath, const fs::path& NewPath);

	// 옮긴 (이전, 새) 경로. 프레임 끝에 한 번에 씬·에셋·설정 파일 안의 경로 문자열을 새 경로로 바꾼다.
	struct FMovedPath { fs::path Old; fs::path New; bool bDirectory = false; };
	std::vector<FMovedPath> PendingReferenceFixups;
	void ProcessReferenceFixups();

	// 끌기 미리보기에 "어디로 옮기는지"를 보이기 위한 값. 놓기 대상 위에 있는 프레임에 채워지고 다음 프레임에 읽는다.
	FString DragHoverTargetName;
	bool bDragHoverValid = false;
	FString PrevDragHoverTargetName;
	bool bPrevDragHoverValid = false;

	// 보기 설정
	enum class ESortMode : uint8 { NameAscending, NameDescending, Type };
	char SearchBuffer[128] = {};
	char FolderSearchBuffer[128] = {};
	bool bShowFolderSearch = false;
	bool bFavoritesOpen = true;
	bool bContentOpen = true;
	bool bShowFolders = true;
	uint32 TypeFilterMask = 0;          // 0이면 모든 종류
	ESortMode SortMode = ESortMode::NameAscending;
	float SidebarWidth = 220.0f;        // DPI 배율 1 기준
	float ThumbnailSize = 88.0f;        // DPI 배율 1 기준
	int32 VisibleItemCount = 0;
	bool bSelectionVisible = false;

	FBlendSpaceAssetCreator BlendSpaceCreator;
    FAnimBlueprintAssetCreator AnimBlueprintCreator;
	FMeshThumbnailRenderer MeshThumbnails;
};
