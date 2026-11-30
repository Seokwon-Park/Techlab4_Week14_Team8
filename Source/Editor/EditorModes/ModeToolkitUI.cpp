#include "EnginePCH.h"
#include "Editor/EditorModes/ModeToolkitUI.h"

#include <algorithm>

namespace ModeToolkitUI
{
	bool SegmentedTabs(const char* Id, std::span<const char* const> Labels, int& InOutSelected)
	{
		const float S = EditorIcons::GetScale();
		const float PadX = 14.0f * S;
		const float H = 26.0f * S;
		const float Inset = 2.0f * S;

		float TotalW = Inset * 2.0f;
		for (const char* Label : Labels)
			TotalW += ImGui::CalcTextSize(Label).x + PadX * 2.0f;

		// 가운데 정렬
		const float AvailW = ImGui::GetContentRegionAvail().x;
		if (AvailW > TotalW)
			ImGui::SetCursorPosX(ImGui::GetCursorPosX() + (AvailW - TotalW) * 0.5f);

		ImGui::PushID(Id);
		const ImVec2 Min = ImGui::GetCursorScreenPos();
		ImDrawList* DL = ImGui::GetWindowDrawList();
		DL->AddRectFilled(Min, ImVec2(Min.x + TotalW, Min.y + H), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * S);

		bool bChanged = false;
		float X = Min.x + Inset;
		for (int I = 0; I < static_cast<int>(Labels.size()); ++I)
		{
			const float W = ImGui::CalcTextSize(Labels[I]).x + PadX * 2.0f;
			ImGui::SetCursorScreenPos(ImVec2(X, Min.y + Inset));
			ImGui::PushID(I);
			if (ImGui::InvisibleButton("##Seg", ImVec2(W, H - Inset * 2.0f)) && InOutSelected != I)
			{
				InOutSelected = I;
				bChanged = true;
			}
			const bool bHovered = ImGui::IsItemHovered();
			ImGui::PopID();

			const ImVec2 BMin(X, Min.y + Inset);
			const ImVec2 BMax(X + W, Min.y + H - Inset);
			if (InOutSelected == I)
				DL->AddRectFilled(BMin, BMax, ImGui::GetColorU32(ImGuiCol_ButtonActive), 3.0f * S);
			else if (bHovered)
				DL->AddRectFilled(BMin, BMax, ImGui::GetColorU32(ImGuiCol_ButtonHovered), 3.0f * S);
			const ImVec2 TextSize = ImGui::CalcTextSize(Labels[I]);
			DL->AddText(ImVec2(X + (W - TextSize.x) * 0.5f, Min.y + (H - TextSize.y) * 0.5f),
				ImGui::GetColorU32(ImGuiCol_Text, InOutSelected == I ? 1.0f : 0.75f), Labels[I]);
			X += W;
		}
		ImGui::SetCursorScreenPos(Min);
		ImGui::Dummy(ImVec2(TotalW, H));
		ImGui::PopID();
		return bChanged;
	}

	bool ToolPalette(const char* Id, std::span<const FModeToolEntry> Tools, int& InOutSelected, int* OutActionIndex)
	{
		const float S = EditorIcons::GetScale();
		const float CellW = 56.0f * S;
		const float CellH = 52.0f * S;
		const float Gap = 2.0f * S;
		const float IconSize = 22.0f * S;

		// 팔레트 배경 (UE5는 설정 표보다 조금 어둡다)
		const float AvailW = ImGui::GetContentRegionAvail().x;
		const int PerRow = std::max(1, static_cast<int>((AvailW - Gap * 2.0f + Gap) / (CellW + Gap)));
		const int Rows = (static_cast<int>(Tools.size()) + PerRow - 1) / PerRow;
		const float GridW = PerRow * CellW + (PerRow - 1) * Gap;
		const float OffsetX = std::max(0.0f, (AvailW - GridW) * 0.5f);

		ImGui::PushID(Id);
		const ImVec2 Origin = ImGui::GetCursorScreenPos();
		ImDrawList* DL = ImGui::GetWindowDrawList();
		const float BgH = Rows * CellH + (Rows - 1) * Gap + Gap * 4.0f;
		DL->AddRectFilled(Origin, ImVec2(Origin.x + AvailW, Origin.y + BgH), ImGui::GetColorU32(ImGuiCol_WindowBg, 0.6f));

		bool bPressedAny = false;
		for (int I = 0; I < static_cast<int>(Tools.size()); ++I)
		{
			const FModeToolEntry& Tool = Tools[I];
			const int Col = I % PerRow;
			const int Row = I / PerRow;
			const ImVec2 Min(Origin.x + OffsetX + Col * (CellW + Gap), Origin.y + Gap * 2.0f + Row * (CellH + Gap));
			const ImVec2 Max(Min.x + CellW, Min.y + CellH);

			ImGui::SetCursorScreenPos(Min);
			ImGui::PushID(I);
			const bool bPressed = ImGui::InvisibleButton("##Tool", ImVec2(CellW, CellH));
			const bool bHovered = ImGui::IsItemHovered();
			const bool bHeld = ImGui::IsItemActive();
			if (bHovered && Tool.Tooltip)
				ImGui::SetTooltip("%s", Tool.Tooltip);
			ImGui::PopID();

			const bool bSelected = !Tool.bAction && InOutSelected == I;
			if (bSelected)
				DL->AddRectFilled(Min, Max, AccentColor(), 4.0f * S);
			else if (bHeld || bHovered)
				DL->AddRectFilled(Min, Max, ImGui::GetColorU32(bHeld ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered), 4.0f * S);

			const ImU32 Color = ImGui::GetColorU32(ImGuiCol_Text, bSelected || bHovered ? 1.0f : 0.85f);
			EditorIcons::Draw(DL, Tool.Icon, ImVec2((Min.x + Max.x) * 0.5f, Min.y + 6.0f * S + IconSize * 0.5f), IconSize, Color);

			// 이름이 칸보다 길면 잘라서 "…"를 붙인다 (UE도 좁으면 자른다)
			const ImVec2 TextSize = ImGui::CalcTextSize(Tool.Label);
			const float TextY = Max.y - 6.0f * S - TextSize.y;
			if (TextSize.x <= CellW - 4.0f * S)
				DL->AddText(ImVec2(Min.x + (CellW - TextSize.x) * 0.5f, TextY), Color, Tool.Label);
			else
				ImGui::RenderTextEllipsis(DL, ImVec2(Min.x + 2.0f * S, TextY), ImVec2(Max.x - 2.0f * S, TextY + TextSize.y),
					Max.x - 2.0f * S, Tool.Label, nullptr, &TextSize);

			if (bPressed)
			{
				bPressedAny = true;
				if (Tool.bAction)
				{
					if (OutActionIndex) *OutActionIndex = I;
				}
				else
				{
					InOutSelected = I;
				}
			}
		}
		ImGui::SetCursorScreenPos(Origin);
		ImGui::Dummy(ImVec2(AvailW, BgH));
		ImGui::PopID();
		return bPressedAny;
	}

	bool SectionHeader(const char* Label, bool bDefaultOpen)
	{
		ImGui::PushStyleColor(ImGuiCol_Header, ImGui::GetStyleColorVec4(ImGuiCol_TableHeaderBg));
		ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
		ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
		const bool bOpen = ImGui::CollapsingHeader(Label, bDefaultOpen ? ImGuiTreeNodeFlags_DefaultOpen : 0);
		ImGui::PopStyleColor(3);
		return bOpen;
	}

	void SubHeading(const char* Label)
	{
		const float S = EditorIcons::GetScale();
		ImGui::Dummy(ImVec2(0.0f, 2.0f * S));
		const ImVec2 Pos = ImGui::GetCursorScreenPos();
		const float LineY = Pos.y + ImGui::GetTextLineHeight() * 0.5f;
		const float LeadW = 14.0f * S;
		const ImVec2 TextSize = ImGui::CalcTextSize(Label);
		const float RightEnd = Pos.x + ImGui::GetContentRegionAvail().x;
		ImDrawList* DL = ImGui::GetWindowDrawList();
		const ImU32 LineColor = ImGui::GetColorU32(ImGuiCol_Separator);
		DL->AddLine(ImVec2(Pos.x, LineY), ImVec2(Pos.x + LeadW, LineY), LineColor);
		DL->AddText(ImVec2(Pos.x + LeadW + 6.0f * S, Pos.y), ImGui::GetColorU32(ImGuiCol_Text, 0.8f), Label);
		DL->AddLine(ImVec2(Pos.x + LeadW + 12.0f * S + TextSize.x, LineY), ImVec2(RightEnd, LineY), LineColor);
		ImGui::Dummy(ImVec2(0.0f, TextSize.y));
	}

	bool BeginRows(const char* Id)
	{
		if (!ImGui::BeginTable(Id, 2, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_PadOuterX | ImGuiTableFlags_BordersInnerV))
			return false;
		ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 0.4f);
		ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.6f);
		return true;
	}

	void EndRows()
	{
		ImGui::EndTable();
	}

	void RowLabel(const char* Label, const char* Tooltip)
	{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(Label);
		if (Tooltip && ImGui::IsItemHovered())
			ImGui::SetTooltip("%s", Tooltip);
		ImGui::TableSetColumnIndex(1);
		ImGui::SetNextItemWidth(-FLT_MIN);
	}

	bool IconChoice(const char* Id, std::span<const EEditorIcon> Icons, std::span<const char* const> Tooltips, int& InOutSelected)
	{
		const float S = EditorIcons::GetScale();
		const float W = 30.0f * S;
		const float H = ImGui::GetFrameHeight() + 4.0f * S;
		const float IconSize = 18.0f * S;

		ImGui::PushID(Id);
		const ImVec2 Origin = ImGui::GetCursorScreenPos();
		ImDrawList* DL = ImGui::GetWindowDrawList();
		const float TotalW = W * Icons.size();
		DL->AddRectFilled(Origin, ImVec2(Origin.x + TotalW, Origin.y + H), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * S);

		bool bChanged = false;
		for (int I = 0; I < static_cast<int>(Icons.size()); ++I)
		{
			const ImVec2 Min(Origin.x + W * I, Origin.y);
			ImGui::SetCursorScreenPos(Min);
			ImGui::PushID(I);
			if (ImGui::InvisibleButton("##Choice", ImVec2(W, H)) && InOutSelected != I)
			{
				InOutSelected = I;
				bChanged = true;
			}
			const bool bHovered = ImGui::IsItemHovered();
			if (bHovered && I < static_cast<int>(Tooltips.size()) && Tooltips[I])
				ImGui::SetTooltip("%s", Tooltips[I]);
			ImGui::PopID();

			const ImVec2 Max(Min.x + W, Min.y + H);
			if (InOutSelected == I)
				DL->AddRectFilled(ImVec2(Min.x + 1.0f * S, Min.y + 1.0f * S), ImVec2(Max.x - 1.0f * S, Max.y - 1.0f * S),
					ImGui::GetColorU32(ImGuiCol_ButtonActive), 3.0f * S);
			else if (bHovered)
				DL->AddRectFilled(Min, Max, ImGui::GetColorU32(ImGuiCol_ButtonHovered), 3.0f * S);
			EditorIcons::Draw(DL, Icons[I], ImVec2((Min.x + Max.x) * 0.5f, (Min.y + Max.y) * 0.5f), IconSize,
				ImGui::GetColorU32(ImGuiCol_Text, InOutSelected == I ? 1.0f : 0.75f));
		}
		ImGui::SetCursorScreenPos(Origin);
		ImGui::Dummy(ImVec2(TotalW, H));
		ImGui::PopID();
		return bChanged;
	}

	bool SliderValue(const char* Id, float& InOutValue, float Min, float Max, const char* Format, bool bLogarithmic)
	{
		ImGui::PushStyleColor(ImGuiCol_SliderGrab, ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
		ImGui::PushStyleColor(ImGuiCol_SliderGrabActive, ImGui::GetStyleColorVec4(ImGuiCol_ButtonActive));
		const ImGuiSliderFlags Flags = bLogarithmic ? ImGuiSliderFlags_Logarithmic : ImGuiSliderFlags_None;
		const bool bChanged = ImGui::SliderFloat(Id, &InOutValue, Min, Max, Format, Flags);
		ImGui::PopStyleColor(2);
		return bChanged;
	}

	bool FModePanelBase::Init()
	{
		// 모드가 켜질 때만 보인다
		SetOpen(false);
		bLastOpen = false;
		return true;
	}

	void FModePanelBase::Tick(float DeltaTime)
	{
		(void)DeltaTime;
		FEditorModeTools& ModeTools = GLevelEditorModeTools();
		const bool bModeActive = ModeTools.IsModeActive(Mode);

		if (IsOpen() != bLastOpen)
		{
			// 사용자가 탭을 닫았거나(X) Window 메뉴로 열고 닫았다 → 모드를 따라 바꾼다
			if (IsOpen())
			{
				ModeTools.ActivateMode(Mode);
				bFocusRequested = true;
			}
			else if (bModeActive)
			{
				ModeTools.ActivateMode(EEditorModeID::Selection);
			}
		}
		else if (IsOpen() != bModeActive)
		{
			// 툴바 메뉴나 단축키로 모드가 바뀌었다 → 탭을 따라 열고 닫는다
			SetOpen(bModeActive);
			bFocusRequested = bModeActive;
		}
		bLastOpen = IsOpen();
	}

	void FModePanelBase::OnRender()
	{
		// 처음 열 때는 Details 탭 옆에 붙인다. 한 번 자리를 잡으면 imgui.ini가 기억한다.
		if (ImGuiWindow* Details = ImGui::FindWindowByName("Details"); Details && Details->DockId != 0)
			ImGui::SetNextWindowDockID(Details->DockId, ImGuiCond_FirstUseEver);
		if (bFocusRequested)
		{
			ImGui::SetNextWindowFocus();
			bFocusRequested = false;
		}

		if (EditorPanelUI::BeginPanel(GetPanelName(), GetOpenFlag()))
			DrawContents();
		ImGui::End();
	}

	void HandleModeShortcuts(FEditorModeTools& ModeTools)
	{
		if (ImGui::GetIO().WantTextInput)
			return;
		if (ImGui::IsKeyChordPressed(ImGuiMod_Shift | ImGuiKey_1))
			ModeTools.ActivateMode(EEditorModeID::Selection);
		else if (ImGui::IsKeyChordPressed(ImGuiMod_Shift | ImGuiKey_2))
			ModeTools.ActivateMode(EEditorModeID::Landscape);
		else if (ImGui::IsKeyChordPressed(ImGuiMod_Shift | ImGuiKey_3))
			ModeTools.ActivateMode(EEditorModeID::Foliage);
	}
}
