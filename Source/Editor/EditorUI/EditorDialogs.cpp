#include "EnginePCH.h"
#include "Editor/EditorUI/EditorDialogs.h"

#include <algorithm>
#include <vector>

#include "Editor/EditorUI/EditorStyle.h"
#include "imgui.h"
#include "imgui_internal.h"

namespace
{
	enum class EDialogResult : uint8
	{
		None,
		Accept,     // OK, 확인, 저장
		DontSave,
		Cancel
	};

	struct FDialog
	{
		FString PopupName;   // 제목 + 창마다 다른 ID
		FString Message;
		FString AcceptLabel;
		EEditorDialogType Type = EEditorDialogType::Info;
		bool bCanCancel = false;
		bool bUnsavedAssets = false;
		bool bOnMainWindow = false;
		TArray<FUnsavedAssetItem> Items;
		TArray<FString> Choices;
		int32 Choice = 0;
		std::function<void(int32)> OnChoice;
		std::function<void()> OnAccept;

		ImGuiID ViewportId = 0;
		EDialogResult Result = EDialogResult::None;
	};

	// 맨 뒤가 지금 보이는 창이다. 저장하다 실패하면 오류 알림이 저장 확인 창 위에 먼저 뜬다
	std::vector<FDialog> GDialogs;
	uint64 GNextDialogId = 1;

	FDialog& AddDialog(EEditorDialogType Type, const FString& Title, const FString& Message)
	{
		FDialog Dialog;
		Dialog.PopupName = Title + "###EditorDialog" + std::to_string(GNextDialogId++);
		Dialog.Message = Message;
		Dialog.Type = Type;
		GDialogs.push_back(std::move(Dialog));
		return GDialogs.back();
	}

	ImU32 GetTypeColor(EEditorDialogType Type)
	{
		switch (Type)
		{
		case EEditorDialogType::Error:   return EditorColor::GPalette.Error;
		case EEditorDialogType::Warning: return EditorColor::GPalette.Warning;
		default:                         return EditorColor::GPalette.Accent;
		}
	}

	// 글자 왼쪽의 동그란 표시 (! 또는 ? 또는 i)
	void DrawTypeBadge(EEditorDialogType Type)
	{
		const float Size = ImGui::GetTextLineHeight() * 1.8f;
		const ImVec2 Min = ImGui::GetCursorScreenPos();
		const ImVec2 Center(Min.x + Size * 0.5f, Min.y + Size * 0.5f);
		ImDrawList* DrawList = ImGui::GetWindowDrawList();
		DrawList->AddCircleFilled(Center, Size * 0.5f, GetTypeColor(Type));
		const char* Mark = Type == EEditorDialogType::Question ? "?" : Type == EEditorDialogType::Info ? "i" : "!";
		const ImVec2 TextSize = ImGui::CalcTextSize(Mark);
		DrawList->AddText(ImVec2(Center.x - TextSize.x * 0.5f, Center.y - TextSize.y * 0.5f), EditorColor::GPalette.Ink, Mark);
		ImGui::Dummy(ImVec2(Size, Size));
	}

	void DrawUnsavedItems(FDialog& Dialog)
	{
		// 하나뿐이면 고를 것이 없으므로 체크박스를 숨긴다
		const bool bSelectable = Dialog.Items.Num() > 1;
		const float RowHeight = ImGui::GetFrameHeightWithSpacing();
		const int32 VisibleRows = std::min(Dialog.Items.Num(), 10);
		const float Width = ImGui::GetFontSize() * 34.0f;
		const ImGuiTableFlags Flags = ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersOuter | ImGuiTableFlags_ScrollY | ImGuiTableFlags_SizingStretchProp;
		if (!ImGui::BeginTable("##UnsavedAssets", 3, Flags, ImVec2(Width, RowHeight * (VisibleRows + 1) + 8.0f)))
			return;

		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("##Check", ImGuiTableColumnFlags_WidthFixed, bSelectable ? ImGui::GetFrameHeight() : 1.0f);
		ImGui::TableSetupColumn("Asset", ImGuiTableColumnFlags_WidthStretch, 2.2f);
		ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableHeadersRow();

		for (int32 Index = 0; Index < Dialog.Items.Num(); ++Index)
		{
			FUnsavedAssetItem& Item = Dialog.Items[Index];
			ImGui::PushID(Index);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			if (bSelectable)
				EditorStyle::Checkbox("##Save", &Item.bSelected);

			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			if (Item.bSaveFailed)
				ImGui::TextColored(EditorColor::ToVec4(EditorColor::GPalette.Error), "%s (not saved)", Item.Name.c_str());
			else
				ImGui::TextUnformatted(Item.Name.c_str());
			if (!Item.Path.empty())
				ImGui::SetItemTooltip("%s", Item.Path.c_str());

			ImGui::TableNextColumn();
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("%s", Item.TypeName.c_str());
			ImGui::PopID();
		}
		ImGui::EndTable();
	}

	bool DialogButton(const char* Label, bool bPrimary)
	{
		const float Width = std::max(ImGui::GetFontSize() * 7.0f, ImGui::CalcTextSize(Label).x + ImGui::GetStyle().FramePadding.x * 4.0f);
		if (bPrimary)
		{
			ImGui::PushStyleColor(ImGuiCol_Button, EditorColor::GPalette.Accent);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, EditorColor::GPalette.AccentHover);
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, EditorColor::GPalette.AccentActive);
			ImGui::PushStyleColor(ImGuiCol_Text, EditorColor::GPalette.Ink);
		}
		const bool bPressed = ImGui::Button(Label, ImVec2(Width, 0.0f));
		if (bPrimary)
		{
			ImGui::PopStyleColor(4);
			ImGui::SetItemDefaultFocus();
		}
		return bPressed;
	}

	void DrawButtons(FDialog& Dialog)
	{
		bool bCanAccept = true;
		if (Dialog.bUnsavedAssets)
		{
			bCanAccept = false;
			for (const FUnsavedAssetItem& Item : Dialog.Items)
				bCanAccept |= Item.bSelected;
		}

		ImGui::BeginDisabled(!bCanAccept);
		if (DialogButton(Dialog.AcceptLabel.c_str(), true))
			Dialog.Result = EDialogResult::Accept;
		ImGui::EndDisabled();

		if (Dialog.bUnsavedAssets)
		{
			ImGui::SameLine();
			if (DialogButton("Don't Save", false))
				Dialog.Result = EDialogResult::DontSave;
		}
		if (Dialog.bCanCancel)
		{
			ImGui::SameLine();
			if (DialogButton("Cancel", false))
				Dialog.Result = EDialogResult::Cancel;
		}

		if (Dialog.Result != EDialogResult::None || ImGui::IsWindowAppearing())
			return;
		// 키보드로 버튼을 옮겨 다니는 중이면 Enter는 ImGui가 그 버튼에 준다
		const bool bEnter = ImGui::IsKeyPressed(ImGuiKey_Enter, false) || ImGui::IsKeyPressed(ImGuiKey_KeypadEnter, false);
		if (bEnter && bCanAccept && !ImGui::GetCurrentContext()->NavCursorVisible)
			Dialog.Result = EDialogResult::Accept;
		else if (ImGui::IsKeyPressed(ImGuiKey_Escape, false))
			Dialog.Result = Dialog.bCanCancel ? EDialogResult::Cancel : EDialogResult::Accept;
	}

	// 고른 것을 모두 저장한다. 하나라도 실패하면 실패한 줄만 남기고 false
	bool SaveSelectedItems(FDialog& Dialog)
	{
		TArray<FUnsavedAssetItem> Remaining;
		bool bAllSaved = true;
		for (FUnsavedAssetItem& Item : Dialog.Items)
		{
			if (Item.bSelected)
			{
				if (Item.Save && Item.Save())
					continue;
				Item.bSaveFailed = true;
				bAllSaved = false;
			}
			Remaining.Add(std::move(Item));
		}
		Dialog.Items = std::move(Remaining);
		return bAllSaved;
	}
}

void EditorDialogs::ShowMessage(EEditorDialogType Type, const FString& Title, const FString& Message)
{
	FDialog& Dialog = AddDialog(Type, Title, Message);
	Dialog.AcceptLabel = "OK";
}

void EditorDialogs::ShowConfirm(EEditorDialogType Type, const FString& Title, const FString& Message,
	const FString& ConfirmLabel, std::function<void()> OnConfirm)
{
	FDialog& Dialog = AddDialog(Type, Title, Message);
	Dialog.AcceptLabel = ConfirmLabel;
	Dialog.bCanCancel = true;
	Dialog.OnAccept = std::move(OnConfirm);
}

void EditorDialogs::ShowChoice(const FString& Title, const FString& Message, TArray<FString> Choices,
	const FString& ConfirmLabel, std::function<void(int32)> OnConfirm)
{
	FDialog& Dialog = AddDialog(EEditorDialogType::Question, Title, Message);
	Dialog.AcceptLabel = ConfirmLabel;
	Dialog.bCanCancel = true;
	Dialog.Choices = std::move(Choices);
	Dialog.OnChoice = std::move(OnConfirm);
}

void EditorDialogs::ShowUnsavedAssets(const FString& Title, const FString& Message, TArray<FUnsavedAssetItem> Items,
	std::function<void()> OnProceed, bool bOnMainWindow)
{
	FDialog& Dialog = AddDialog(EEditorDialogType::Question, Title, Message);
	Dialog.AcceptLabel = Items.Num() > 1 ? "Save Selected" : "Save";
	Dialog.bCanCancel = true;
	Dialog.bUnsavedAssets = true;
	Dialog.bOnMainWindow = bOnMainWindow;
	Dialog.Items = std::move(Items);
	Dialog.OnAccept = std::move(OnProceed);
}

bool EditorDialogs::IsOpen()
{
	return !GDialogs.empty();
}

void EditorDialogs::Draw()
{
	if (GDialogs.empty())
		return;

	FDialog& Dialog = GDialogs.back();
	const char* PopupName = Dialog.PopupName.c_str();
	// 다른 팝업이 열리면서 닫혔더라도 답을 받을 때까지 다시 연다
	if (!ImGui::IsPopupOpen(PopupName))
	{
		// 떼어 낸 탭 창에서 요청했으면 그 창 위에 띄운다. 메인 창에 띄우면 가려서 안 보일 수 있다
		const ImGuiWindow* Focused = ImGui::GetCurrentContext()->NavWindow;
		Dialog.ViewportId = (!Dialog.bOnMainWindow && Focused && Focused->Viewport) ? Focused->Viewport->ID : ImGui::GetMainViewport()->ID;
		ImGui::OpenPopup(PopupName);
	}

	const ImGuiViewport* Viewport = ImGui::FindViewportByID(Dialog.ViewportId);
	if (!Viewport)
		Viewport = ImGui::GetMainViewport();
	ImGui::SetNextWindowViewport(Viewport->ID);
	ImGui::SetNextWindowPos(Viewport->GetCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(ImGui::GetFontSize(), ImGui::GetFontSize() * 0.8f));
	const bool bVisible = ImGui::BeginPopupModal(PopupName, nullptr,
		ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoCollapse);
	ImGui::PopStyleVar();
	if (!bVisible)
		return;

	DrawTypeBadge(Dialog.Type);
	ImGui::SameLine(0.0f, ImGui::GetFontSize() * 0.8f);
	ImGui::BeginGroup();
	ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + ImGui::GetFontSize() * 32.0f);
	ImGui::TextUnformatted(Dialog.Message.c_str());
	ImGui::PopTextWrapPos();
	ImGui::EndGroup();

	if (Dialog.bUnsavedAssets)
	{
		ImGui::Spacing();
		DrawUnsavedItems(Dialog);
	}
	if (!Dialog.Choices.IsEmpty())
	{
		ImGui::Spacing();
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 34.0f);
		if (ImGui::BeginCombo("##Choice", Dialog.Choices[Dialog.Choice].c_str()))
		{
			for (int32 Index = 0; Index < Dialog.Choices.Num(); ++Index)
			{
				ImGui::PushID(Index);
				if (ImGui::Selectable(Dialog.Choices[Index].c_str(), Index == Dialog.Choice))
					Dialog.Choice = Index;
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
	}

	ImGui::Spacing();
	ImGui::Separator();
	ImGui::Spacing();
	DrawButtons(Dialog);

	if (Dialog.Result != EDialogResult::None)
		ImGui::CloseCurrentPopup();
	ImGui::EndPopup();
}

void EditorDialogs::ProcessResults()
{
	if (GDialogs.empty() || GDialogs.back().Result == EDialogResult::None)
		return;

	// 콜백이 새 창을 띄울 수 있으므로 목록에서 먼저 뺀다
	FDialog Dialog = std::move(GDialogs.back());
	GDialogs.pop_back();
	const size_t Position = GDialogs.size();

	if (Dialog.Result == EDialogResult::Cancel)
		return;

	if (Dialog.bUnsavedAssets)
	{
		if (Dialog.Result == EDialogResult::Accept && !SaveSelectedItems(Dialog))
		{
			// 저장하지 못한 것이 있으면 닫지 않고 다시 묻는다. 저장 중에 뜬 오류 알림보다 아래에 넣는다
			Dialog.Result = EDialogResult::None;
			GDialogs.insert(GDialogs.begin() + Position, std::move(Dialog));
			return;
		}
		for (const FUnsavedAssetItem& Item : Dialog.Items)
			if (Item.Discard)
				Item.Discard();
	}

	if (Dialog.OnChoice)
		Dialog.OnChoice(Dialog.Choice);
	if (Dialog.OnAccept)
		Dialog.OnAccept();
}

void EditorDialogs::Clear()
{
	GDialogs.clear();
}
