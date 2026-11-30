// Source/Editor/EditorModes/ModeToolkitUI.h
// 에디터 모드 툴킷 패널(Landscape, Foliage)이 같이 쓰는 UE5 모양 위젯.
// UE의 모드 툴킷은 "도구 팔레트(아이콘 위 + 이름 아래 버튼 격자)" + "Details식 설정 표"로 되어 있다. 그 두 가지를 여기 모았다.
#pragma once

#include "Editor/EditorModeManager.h"
#include "Editor/EditorUI/EditorIcons.h"
#include "Editor/EditorUI/EditorPanel.h"

#include <span>

// 도구 팔레트 한 칸
struct FModeToolEntry
{
	EEditorIcon Icon;
	const char* Label;
	const char* Tooltip;
	// true면 누르는 순간 한 번 실행되는 동작(UE Foliage의 All, Deselect, Remove ...)이라 선택 상태가 남지 않는다
	bool bAction = false;
};

namespace ModeToolkitUI
{
	// 선택 표시 색 (도구 팔레트, 대상 레이어, 강조 버튼). UE5는 파랑이고, 여기서는 에디터 테마의 강조색을 따른다.
	inline ImU32 AccentColor() { return ImGui::GetColorU32(ImGuiCol_ButtonActive); }

	// [Manage | Sculpt | Paint]처럼 가운데 놓인 알약 모양 탭. 바뀌면 true.
	bool SegmentedTabs(const char* Id, std::span<const char* const> Labels, int& InOutSelected);

	// 아이콘 위 + 이름 아래 버튼 격자. 칸 폭에 맞춰 줄을 바꾼다.
	// 선택형 칸을 누르면 InOutSelected가 바뀌고, 동작형 칸(bAction)을 누르면 OutActionIndex에 그 번호를 넣는다.
	// 둘 중 하나라도 눌리면 true.
	bool ToolPalette(const char* Id, std::span<const FModeToolEntry> Tools, int& InOutSelected, int* OutActionIndex = nullptr);

	// Details 패널과 같은 회색 분류 머리줄. 펼쳐져 있으면 true.
	bool SectionHeader(const char* Label, bool bDefaultOpen = true);

	// UE Foliage 패널의 "── Brush Options ──────" 같은 가는 줄 소제목
	void SubHeading(const char* Label);

	// [이름 | 값] 두 칸 표. 이름 칸은 패널 폭의 40%.
	bool BeginRows(const char* Id);
	void EndRows();
	// 한 줄을 시작하고 이름을 쓴 뒤, 값 칸으로 옮겨 가로를 꽉 채우게 해 둔다.
	void RowLabel(const char* Label, const char* Tooltip = nullptr);

	// 붙어 있는 아이콘 버튼 묶음 (UE Brush Type / Brush Falloff). 하나만 고른다. 바뀌면 true.
	bool IconChoice(const char* Id, std::span<const EEditorIcon> Icons, std::span<const char* const> Tooltips, int& InOutSelected);

	// 값만큼 칸이 차는 숫자 입력 (UE5 Details의 슬라이더 숫자 칸). 끌거나 Ctrl+클릭으로 입력한다. 바뀌면 true.
	bool SliderValue(const char* Id, float& InOutValue, float Min, float Max, const char* Format = "%.1f", bool bLogarithmic = false);

	// 모드 툴킷 패널의 공통 부분: 모드를 켜면 탭이 열리고, 탭을 닫거나 Window 메뉴에서 끄면 Selection 모드로 돌아간다.
	// 처음 열릴 때는 Details 탭 옆에 붙는다.
	class FModePanelBase : public IEditorPanel
	{
	public:
		explicit FModePanelBase(EEditorModeID InMode) : Mode(InMode) {}

		bool Init() override;
		void Tick(float DeltaTime) override;
		void OnRender() final;

	protected:
		virtual void DrawContents() = 0;

	private:
		EEditorModeID Mode;
		bool bLastOpen = false;
		bool bFocusRequested = false;
	};

	// Shift+1/2/3으로 Selection / Landscape / Foliage 모드를 바꾼다. 글자 입력 중이면 무시한다. 레벨 에디터 툴바가 매 프레임 부른다.
	void HandleModeShortcuts(FEditorModeTools& ModeTools);
}
