#include "EnginePCH.h"
#include "Editor/BlueprintEditor/BlueprintEditorTab.h"
#include "Editor/BlueprintEditor/BlueprintEditor.h"
#include "Editor/BlueprintEditor/BlueprintGraphPanel.h"

#include <functional>

#include "Components/ActorComponent.h"
#include "Components/SceneComponent.h"
#include "Core/EngineLog.h"
#include "Editor/Details/PropertyEditor.h"
#include "Editor/EditorUI/ComponentTypeInfo.h"
#include "Editor/EditorUI/EditorIcons.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Editor/Viewports/EditorViewportToolbar.h"
#include "Engine/Blueprint.h"
#include "GameFramework/Actor.h"

namespace
{
	// 선택 줄 색. 테마의 선택/강조색을 따른다.
	const ImU32& SelectionBlue = EditorColor::BgSelected;
	const ImU32& SelectionBlueHovered = EditorColor::BgSelected;

	// UE5 My Blueprint / Details의 섹션 머리줄 (어두운 막대에 접기 화살표)
	bool SectionHeader(const char* Label, ImGuiTreeNodeFlags Flags = ImGuiTreeNodeFlags_DefaultOpen)
	{
		ImGui::PushStyleColor(ImGuiCol_Header, ImGui::GetStyleColorVec4(ImGuiCol_TableHeaderBg));
		ImGui::PushStyleColor(ImGuiCol_HeaderHovered, ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
		ImGui::PushStyleColor(ImGuiCol_HeaderActive, ImGui::GetStyleColorVec4(ImGuiCol_ButtonHovered));
		const bool bOpen = ImGui::CollapsingHeader(Label, Flags);
		ImGui::PopStyleColor(3);
		return bOpen;
	}

	// 왼쪽에 이름, 오른쪽에 값 칸이 오는 Details 한 줄. 값 칸 너비를 정하고 커서를 옮긴다.
	void BeginDetailRow(const char* Label)
	{
		const float LabelWidth = ImGui::GetContentRegionAvail().x * 0.4f;
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(Label);
		ImGui::SameLine(LabelWidth);
		ImGui::SetNextItemWidth(-FLT_MIN);
	}

	// 함수 입력·출력 / 지역 변수가 가질 수 있는 타입 (Exec 제외)
	constexpr EBPPinType VariableTypes[] = { EBPPinType::Bool, EBPPinType::Float, EBPPinType::String, EBPPinType::Vector, EBPPinType::Object };

	// UE의 변수 타입 표시: 타입 색 알약
	void DrawTypePill(ImDrawList* DL, const ImVec2& Min, float Height, EBPPinType Type)
	{
		const float S = EditorIcons::GetScale();
		const float MidY = Min.y + Height * 0.5f;
		DL->AddRectFilled(ImVec2(Min.x, MidY - 3.0f * S), ImVec2(Min.x + 16.0f * S, MidY + 3.0f * S),
			ImGui::ColorConvertFloat4ToU32(GetBlueprintPinColor(Type)), 3.0f * S);
	}

	// 타입 고르기 콤보. 바뀌면 true.
	bool TypeCombo(const char* Id, EBPPinType& InOutType)
	{
		bool bChanged = false;
		if (ImGui::BeginCombo(Id, BPPinTypeName(InOutType)))
		{
			for (EBPPinType Type : VariableTypes)
			{
				ImGui::PushID(static_cast<int>(Type));
				const ImVec2 Min = ImGui::GetCursorScreenPos();
				if (ImGui::Selectable("##Type", Type == InOutType, 0, ImVec2(0.0f, ImGui::GetTextLineHeight())))
				{
					InOutType = Type;
					bChanged = true;
				}
				DrawTypePill(ImGui::GetWindowDrawList(), ImVec2(Min.x + 2.0f, Min.y), ImGui::GetTextLineHeight(), Type);
				ImGui::GetWindowDrawList()->AddText(ImVec2(Min.x + 24.0f * EditorIcons::GetScale(), Min.y),
					ImGui::GetColorU32(ImGuiCol_Text), BPPinTypeName(Type));
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		return bChanged;
	}

	// 기본값 칸. Object는 기본값이 없다 (None).
	bool ValueEditor(const char* Id, FBPValue& Value, EBPPinType Type)
	{
		ImGui::PushID(Id);
		bool bChanged = false;
		switch (Type)
		{
		case EBPPinType::Bool:
			bChanged = EditorStyle::Checkbox("##Value", &Value.Bool);
			break;
		case EBPPinType::Float:
			bChanged = ImGui::DragFloat("##Value", &Value.Float, 0.1f);
			break;
		case EBPPinType::String:
		{
			char Buffer[256];
			strncpy_s(Buffer, sizeof(Buffer), Value.String.c_str(), _TRUNCATE);
			if (ImGui::InputText("##Value", Buffer, sizeof(Buffer)))
			{
				Value.String = Buffer;
				bChanged = true;
			}
			break;
		}
		case EBPPinType::Vector:
		{
			float V[3] = { Value.Vector.X, Value.Vector.Y, Value.Vector.Z };
			if (ImGui::DragFloat3("##Value", V, 0.1f))
			{
				Value.Vector = FVector(V[0], V[1], V[2]);
				bChanged = true;
			}
			break;
		}
		default:
			ImGui::TextDisabled("None");
			break;
		}
		ImGui::PopID();
		Value.Type = Type;
		return bChanged;
	}

	// 이름 칸: 고치는 중이 아니면 지금 이름을 보이고, 다 고쳤을 때(Enter / 포커스 잃음) Commit을 부른다.
	// Commit이 false면(이름이 겹치는 등) 원래 이름으로 돌린다.
	void NameField(const char* Id, const FString& Current, const std::function<bool(const FString&)>& Commit)
	{
		static char Buffer[128];
		static ImGuiID EditingId = 0;
		const ImGuiID ThisId = ImGui::GetID(Id);
		char Local[128];
		strncpy_s(Local, sizeof(Local), Current.c_str(), _TRUNCATE);
		// 고치는 동안은 static 버퍼에, 아니면 지금 이름을 담은 지역 버퍼에 그린다.
		char* Target = EditingId == ThisId ? Buffer : Local;
		ImGui::InputText(Id, Target, sizeof(Buffer), ImGuiInputTextFlags_AutoSelectAll);
		if (ImGui::IsItemActivated() && Target == Local)
		{
			strncpy_s(Buffer, sizeof(Buffer), Local, _TRUNCATE);
			EditingId = ThisId;
		}
		if (ImGui::IsItemDeactivated() && EditingId == ThisId)
		{
			EditingId = 0;
			if (FString(Buffer) != Current)
				Commit(FString(Buffer));
		}
	}
}

// ---------------- 패널 공통 ----------------

FBlueprintEditorPanel::FBlueprintEditorPanel(FBlueprintEditor& InEditor, const char* InName, const char* InIdName)
	: Editor(InEditor)
	, PanelName(InName)
	, IdName(InIdName ? InIdName : InName)
{
	SetDisplayName(PanelName);
}

void FBlueprintEditorPanel::SetDisplayName(const FString& InName)
{
	PanelName = InName;
	// ### 뒤는 창 Id라 그대로 두고, 앞의 보이는 이름만 바뀐다.
	WindowName = PanelName + "###BlueprintPanel:" + IdName + ":" + Editor.GetAssetPath();
}

void FBlueprintEditorPanel::OnRender()
{
	if (PendingDockId != 0)
	{
		ImGui::SetNextWindowDockID(PendingDockId, ImGuiCond_Always);
		PendingDockId = 0;
	}
	// 같은 BP 에디터의 패널끼리만 도킹한다.
	ImGuiWindowClass WindowClass;
	WindowClass.ClassId = DockClassId;
	WindowClass.DockingAllowUnclassed = false;
	WindowClass.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoCloseButton;
	ImGui::SetNextWindowClass(&WindowClass);
	ImGui::SetNextWindowSize(ImVec2(480.0f, 320.0f), ImGuiCond_FirstUseEver);

	if (EditorPanelUI::BeginPanel(GetWindowName(), GetOpenFlag()))
		DrawContent();
	ImGui::End();
}

bool FBlueprintEditorPanel::IsDetached(ImGuiID InDockSpaceId) const
{
	const ImGuiWindow* Window = ImGui::FindWindowByName(GetWindowName());
	return Window && (!Window->DockNode || ImGui::DockNodeGetRootNode(Window->DockNode)->ID != InDockSpaceId);
}

// ---------------- Components ----------------

void FBlueprintComponentsPanel::DrawContent()
{
	AActor* Template = Editor.GetTemplate();
	if (!Template)
		return;

	const float S = EditorIcons::GetScale();

	// [+ Add] : Details 패널과 같은 분류·검색 메뉴
	const float AddH = ImGui::GetFrameHeight() + 2.0f * S;
	const ImVec2 AddMin = ImGui::GetCursorScreenPos();
	const float AddW = EditorIcons::CalcButtonWidth(true, "Add", false, AddH);
	ImDrawList* DL = ImGui::GetWindowDrawList();
	DL->AddRectFilled(AddMin, ImVec2(AddMin.x + AddW, AddMin.y + AddH), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * S);
	DL->AddRect(AddMin, ImVec2(AddMin.x + AddW, AddMin.y + AddH), ImGui::GetColorU32(ImGuiCol_Border), 4.0f * S);
	if (EditorIcons::Button("##AddComponent", EEditorIcon::Plus, EditorIcons::PlayGreen, "Add", false, false, AddH))
	{
		AddSearch[0] = '\0';
		ImGui::OpenPopup("BlueprintAddComponent");
	}
	ImGui::SetItemTooltip("Add a component to this blueprint");
	// UE5처럼 [+ Add] 오른쪽에 트리 검색 칸
	ImGui::SameLine(0.0f, 6.0f * S);
	ImGui::SetCursorScreenPos(ImVec2(ImGui::GetCursorScreenPos().x, AddMin.y + (AddH - ImGui::GetFrameHeight()) * 0.5f));
	EditorIcons::SearchBox("##ComponentTreeSearch", TreeSearch, sizeof(TreeSearch), "Search");
	ImGui::SetNextWindowSize(ImVec2(300.0f * S, 0.0f), ImGuiCond_Appearing);
	if (ImGui::BeginPopup("BlueprintAddComponent"))
	{
		if (UActorComponent* Added = FPropertyEditor::DrawAddComponentMenu(Template, AddSearch, sizeof(AddSearch)))
		{
			Editor.SelectComponent(Added);
			Editor.NoteEdited();
		}
		ImGui::EndPopup();
	}
	ImGui::Spacing();

	// 고른 줄은 테마 선택색(분홍)으로 칠한다.
	ImGui::PushStyleColor(ImGuiCol_Header, SelectionBlue);
	ImGui::PushStyleColor(ImGuiCol_HeaderHovered, SelectionBlueHovered);
	ImGui::PushStyleColor(ImGuiCol_HeaderActive, SelectionBlue);

	// 맨 위 줄은 액터 자신(Self). 누르면 액터 기본값(Class Defaults)을 고친다.
	{
		EEditorIcon Icon;
		ImU32 Color;
		ComponentTypeInfo::GetActorIcon(Template, Icon, Color);
		const FString Label = Editor.GetBlueprintClass()->Name + " (Self)";
		const float H = ImGui::GetTextLineHeight() + 6.0f * S;
		const ImVec2 Min = ImGui::GetCursorScreenPos();
		if (ImGui::Selectable("##Self", Editor.GetSelectedComponent() == nullptr && !Editor.IsShowingClassSettings(), 0, ImVec2(0.0f, H)))
			Editor.SelectComponent(nullptr);
		EditorIcons::Draw(DL, Icon, ImVec2(Min.x + 11.0f * S, Min.y + H * 0.5f), 14.0f * S, Color);
		DL->AddText(ImVec2(Min.x + 24.0f * S, Min.y + (H - ImGui::GetFontSize()) * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), Label.c_str());
	}

	ImGui::Indent(12.0f * S);
	if (USceneComponent* Root = Template->GetRootComponent())
		DrawSceneNode(Root, Root);

	// 위치가 없는 컴포넌트(이동 등)
	for (UActorComponent* Component : Template->GetComponents())
	{
		if (!Component || Cast<USceneComponent>(Component) || !EditorIcons::MatchesFilter(Component->GetName().c_str(), TreeSearch))
			continue;
		ImGui::PushID(Component);
		const bool bSelected = Editor.GetSelectedComponent() == Component;
		ImGui::TreeNodeEx("##Node", ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen |
			ImGuiTreeNodeFlags_SpanAvailWidth | (bSelected ? ImGuiTreeNodeFlags_Selected : 0), "%s", "");
		const ImVec2 Min = ImGui::GetItemRectMin();
		const ImVec2 Max = ImGui::GetItemRectMax();
		if (ImGui::IsItemClicked())
			Editor.SelectComponent(Component);
		if (ImGui::BeginPopupContextItem("##Context"))
		{
			if (ImGui::MenuItem("Delete"))
				PendingDelete = Component;
			ImGui::EndPopup();
		}
		DrawRowLabel(Component, Min, Max);
		ImGui::PopID();
	}
	ImGui::Unindent(12.0f * S);
	ImGui::PopStyleColor(3);

	// 그리기가 끝난 뒤 지운다.
	if (PendingDelete)
	{
		if (RenamingComponent == PendingDelete)
			RenamingComponent = nullptr;
		Editor.DeleteComponent(PendingDelete);
		PendingDelete = nullptr;
	}
}

void FBlueprintComponentsPanel::DrawRowLabel(UActorComponent* Component, const ImVec2& Min, const ImVec2& Max)
{
	const float S = EditorIcons::GetScale();
	const float IconSize = 14.0f * S;
	const float MidY = (Min.y + Max.y) * 0.5f;
	float X = Min.x + ImGui::GetTreeNodeToLabelSpacing();
	ImDrawList* DL = ImGui::GetWindowDrawList();

	EEditorIcon Icon;
	ImU32 Color;
	ComponentTypeInfo::GetComponentIcon(Component->GetClass(), Icon, Color);
	EditorIcons::Draw(DL, Icon, ImVec2(X + IconSize * 0.5f, MidY), IconSize, Color);
	X += IconSize + 6.0f * S;

	const float TextY = MidY - ImGui::GetFontSize() * 0.5f;
	const FString Name = Component->GetName();
	DL->AddText(ImVec2(X, TextY), ImGui::GetColorU32(ImGuiCol_Text), Name.c_str());
	X += ImGui::CalcTextSize(Name.c_str()).x + 5.0f * S;
	const FString Kind = "(" + ComponentTypeInfo::GetComponentDisplayName(Component->GetClass()->Name) + ")";
	DL->AddText(ImVec2(X, TextY), ImGui::GetColorU32(ImGuiCol_TextDisabled), Kind.c_str());
}

bool FBlueprintComponentsPanel::SubtreeMatches(USceneComponent* Component) const
{
	if (!Component || Component->IsHiddenInDetails())
		return false;
	if (EditorIcons::MatchesFilter(Component->GetName().c_str(), TreeSearch))
		return true;
	for (USceneComponent* Child : Component->GetAttachChildren())
		if (Child && Child->GetOwner() == Component->GetOwner() && SubtreeMatches(Child))
			return true;
	return false;
}

void FBlueprintComponentsPanel::DrawSceneNode(USceneComponent* Component, USceneComponent* Root)
{
	if (!Component || Component->IsHiddenInDetails())
		return;
	// 검색 중에는 맞는 줄과 그 조상만 펼쳐서 보인다.
	const bool bFiltering = TreeSearch[0] != '\0';
	if (bFiltering && !SubtreeMatches(Component))
		return;

	TArray<USceneComponent*> Children;
	for (USceneComponent* Child : Component->GetAttachChildren())
		if (Child && !Child->IsHiddenInDetails() && Child->GetOwner() == Component->GetOwner())
			Children.Add(Child);

	const bool bSelected = Editor.GetSelectedComponent() == Component;
	ImGuiTreeNodeFlags Flags = ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_DefaultOpen;
	if (bSelected) Flags |= ImGuiTreeNodeFlags_Selected;
	if (Children.IsEmpty()) Flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;

	ImGui::PushID(Component);
	if (bFiltering && !Children.IsEmpty())
		ImGui::SetNextItemOpen(true);
	const bool bOpen = ImGui::TreeNodeEx("##Node", Flags, "%s", "");
	const ImVec2 Min = ImGui::GetItemRectMin();
	const ImVec2 Max = ImGui::GetItemRectMax();
	const bool bRenaming = RenamingComponent == Component;

	if (!bRenaming)
	{
		if (ImGui::IsItemClicked())
			Editor.SelectComponent(Component);
		// 더블클릭으로 이름 바꾸기 (루트 제외, 레벨 Details와 같다)
		if (Component != Root && ImGui::IsItemHovered() && ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
		{
			RenamingComponent = Component;
			strncpy_s(RenameBuffer, sizeof(RenameBuffer), Component->GetName().c_str(), _TRUNCATE);
			bFocusRename = true;
		}
		if (ImGui::BeginPopupContextItem("##Context"))
		{
			if (ImGui::MenuItem("Delete", nullptr, false, Component != Root))
				PendingDelete = Component;
			ImGui::EndPopup();
		}
		DrawRowLabel(Component, Min, Max);
	}
	else
	{
		const float S = EditorIcons::GetScale();
		ImGui::SameLine(0.0f, 20.0f * S);
		ImGui::SetNextItemWidth(-FLT_MIN);
		if (bFocusRename)
		{
			ImGui::SetKeyboardFocusHere();
			bFocusRename = false;
		}
		const bool bEnter = ImGui::InputText("##Rename", RenameBuffer, sizeof(RenameBuffer),
			ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
		if (bEnter || ImGui::IsItemDeactivated())
		{
			Editor.RenameComponent(Component, RenameBuffer);
			RenamingComponent = nullptr;
		}
	}

	if (bOpen && !Children.IsEmpty())
	{
		for (USceneComponent* Child : Children)
			DrawSceneNode(Child, Root);
		ImGui::TreePop();
	}
	ImGui::PopID();
}

// ---------------- Viewport ----------------

void FBlueprintViewportPanel::DrawContent()
{
	FEditorViewportClient* Client = Editor.GetViewportClient();
	const ImVec2 Size = ImGui::GetContentRegionAvail();
	if (!Client || Size.x < 1.0f || Size.y < 1.0f)
		return;

	const ImVec2 Origin = ImGui::GetCursorScreenPos();
	const ImVec2 ViewMax(Origin.x + Size.x, Origin.y + Size.y);
	if (FTexture2D* Target = Client->Viewport ? Client->Viewport->GetRenderTargetTexture() : nullptr; Target && Target->GetSRV())
		ImGui::GetWindowDrawList()->AddImage(Target->GetSRV(), Origin, ViewMax);

	// 툴바의 기즈모 버튼(이동/회전/크기)도 함께 그린다.
	const bool bToolbarBusy = EditorViewportUI::DrawAssetViewportToolbar(Client, Origin, ViewMax, Editor.GetGizmoMode(),
		[this](UE::Widget::EWidgetMode Mode) { Editor.SetGizmoMode(Mode); });

	ImGui::SetCursorScreenPos(Origin);
	ImGui::InvisibleButton("##BlueprintViewport", Size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
	const bool bHovered = ImGui::IsItemHovered() && !bToolbarBusy;
	if (bHovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) || ImGui::IsMouseClicked(ImGuiMouseButton_Right)))
		ImGui::SetWindowFocus();

	const bool bFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	if (bFocused && bHovered)
		EditorViewportUI::HandleViewTypeShortcuts(Client);
	if (bFocused && bHovered && ImGui::IsKeyPressed(ImGuiKey_F, false))
		Editor.FocusTemplate();

	const ImGuiIO& IO = ImGui::GetIO();
	const bool bMouseDown = ImGui::IsMouseDown(ImGuiMouseButton_Left);
	const bool bCameraDragging = ImGui::IsMouseDown(ImGuiMouseButton_Right);
	const FBlueprintViewportPointer Pointer
	{
		.MouseUV = FVector2((IO.MousePos.x - Origin.x) / Size.x, (IO.MousePos.y - Origin.y) / Size.y),
		.bHovered = bHovered,
		.bMousePressed = bHovered && !bCameraDragging && ImGui::IsMouseClicked(ImGuiMouseButton_Left),
		.bMouseDown = bMouseDown,
		.bCancel = ImGui::IsKeyPressed(ImGuiKey_Escape, false),
	};

	// W/E/R: 이동/회전/크기, Space: 순환. 우클릭으로 카메라를 날리는 중에는 WASD가 이동이므로 바꾸지 않는다.
	if (bFocused && bHovered && !bCameraDragging && !IO.WantTextInput && !Editor.IsGizmoDragging())
	{
		if (ImGui::IsKeyPressed(ImGuiKey_W, false)) Editor.SetGizmoMode(UE::Widget::WM_Translate);
		if (ImGui::IsKeyPressed(ImGuiKey_E, false)) Editor.SetGizmoMode(UE::Widget::WM_Rotate);
		if (ImGui::IsKeyPressed(ImGuiKey_R, false)) Editor.SetGizmoMode(UE::Widget::WM_Scale);
		if (ImGui::IsKeyPressed(ImGuiKey_Space, false))
			Editor.SetGizmoMode(static_cast<UE::Widget::EWidgetMode>((static_cast<int32>(Editor.GetGizmoMode()) + 1) % 3));
	}

	FViewportCameraInput Input
	{
		.bCaptured   = bFocused && ImGui::IsItemActive() && bCameraDragging && !bMouseDown && !Editor.IsGizmoDragging(),
		.bAllowWheel = bHovered && !Editor.IsGizmoDragging(),
		.bForward    = ImGui::IsKeyDown(ImGuiKey_W),
		.bBackward   = ImGui::IsKeyDown(ImGuiKey_S),
		.bRight      = ImGui::IsKeyDown(ImGuiKey_D),
		.bLeft       = ImGui::IsKeyDown(ImGuiKey_A),
		.bUp         = ImGui::IsKeyDown(ImGuiKey_E),
		.bDown       = ImGui::IsKeyDown(ImGuiKey_Q),
		.MouseX      = IO.MouseDelta.x,
		.MouseY      = IO.MouseDelta.y,
		.Wheel       = IO.MouseWheel * 120.0f,
	};
	Editor.SetViewportState(static_cast<uint32>(Size.x), static_cast<uint32>(Size.y), Input, Pointer);
}

// ---------------- Details ----------------

void FBlueprintDetailsPanel::DrawContent()
{
	AActor* Template = Editor.GetTemplate();
	UClass* BlueprintClass = Editor.GetBlueprintClass();
	if (!Template || !BlueprintClass)
		return;

	// UE5처럼 맨 위에 속성 검색 칸
	EditorIcons::SearchBox("##BlueprintDetailsSearch", Search, sizeof(Search), "Search");
	ImGui::Spacing();

	// 고른 컴포넌트가 지워졌을 수 있으니 템플릿에 아직 있는지 확인한다.
	UActorComponent* Selected = Editor.GetSelectedComponent();
	if (Selected && Template->GetComponents().Find(Selected) == INDEX_NONE)
	{
		Editor.SelectComponent(nullptr);
		Selected = nullptr;
	}

	// My Blueprint에서 고른 함수 / 지역 변수 (지워졌으면 고르기를 푼다)
	if (Editor.GetSelectedFunctionId() != 0 && !Editor.GetGraphs().FindFunctionById(Editor.GetSelectedFunctionId()))
		Editor.ClearGraphSelection();
	if (Editor.GetSelectedLocalFunctionId() != 0)
	{
		const FBPFunction* Function = Editor.GetGraphs().FindFunctionById(Editor.GetSelectedLocalFunctionId());
		if (!Function || Editor.GetSelectedLocalIndex() < 0 || Editor.GetSelectedLocalIndex() >= Function->Locals.Num())
			Editor.ClearGraphSelection();
	}

	if (Editor.GetSelectedFunctionId() != 0)
	{
		DrawFunctionDetails(Editor.GetSelectedFunctionId());
	}
	else if (Editor.GetSelectedLocalFunctionId() != 0)
	{
		DrawLocalVariableDetails(Editor.GetSelectedLocalFunctionId(), Editor.GetSelectedLocalIndex());
	}
	else if (Editor.IsShowingClassSettings())
	{
		DrawClassSettings();
	}
	else if (Selected)
	{
		ImGui::PushID(Selected);
		if (!Editor.IsComponentBlueprint())   // 컴포넌트 BP는 BP 자체가 컴포넌트라 변수 이름이 없다
			DrawVariableSection(Selected);
		FPropertyEditor::DrawObjectProperties(Selected, nullptr, Search);
		if (Search[0] == '\0')
			FPropertyEditor::DrawComponentExtras(Selected);
		ImGui::PopID();
	}
	else
	{
		ImGui::PushID(Template);
		FPropertyEditor::DrawObjectProperties(Template, nullptr, Search);
		if (Search[0] == '\0')
			FPropertyEditor::DrawActorExtras(Template);
		ImGui::PopID();
	}

	// 이 패널에서 값이 바뀌었거나 마우스를 놓았으면 저장 표시(*)를 다시 계산한다.
	const bool bFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_ChildWindows);
	const bool bHovered = ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows | ImGuiHoveredFlags_AllowWhenBlockedByActiveItem);
	if ((bFocused && ImGui::GetCurrentContext()->ActiveIdHasBeenEditedThisFrame) ||
		((bFocused || bHovered) && ImGui::IsMouseReleased(ImGuiMouseButton_Left)))
		Editor.NoteEdited();
}

void FBlueprintDetailsPanel::DrawVariableSection(UActorComponent* Component)
{
	// UE5 Details의 Variable 칸: 컴포넌트는 BP 안에서 변수 하나이고, 그 이름을 여기서 바꾼다.
	if (!EditorIcons::MatchesFilter("Variable Name", Search) && !EditorIcons::MatchesFilter("Component Class", Search))
		return;
	if (!SectionHeader("Variable"))
		return;

	// 다른 컴포넌트로 바뀌었거나 칸을 고치고 있지 않으면 지금 이름으로 다시 채운다.
	if (NameBufferOwner != Component || ImGui::GetActiveID() != ImGui::GetID("##VariableName"))
	{
		strncpy_s(NameBuffer, sizeof(NameBuffer), Component->GetName().c_str(), _TRUNCATE);
		NameBufferOwner = Component;
	}

	const bool bIsRoot = Editor.GetTemplate() && Component == Editor.GetTemplate()->GetRootComponent();
	BeginDetailRow("Variable Name");
	ImGui::BeginDisabled(bIsRoot);
	ImGui::InputText("##VariableName", NameBuffer, sizeof(NameBuffer), ImGuiInputTextFlags_AutoSelectAll);
	if (ImGui::IsItemDeactivatedAfterEdit() && !Editor.RenameComponent(Component, NameBuffer))
		strncpy_s(NameBuffer, sizeof(NameBuffer), Component->GetName().c_str(), _TRUNCATE);
	ImGui::EndDisabled();
	if (bIsRoot)
		ImGui::SetItemTooltip("The root component keeps its name");

	BeginDetailRow("Component Class");
	ImGui::TextDisabled("%s", ComponentTypeInfo::GetComponentDisplayName(Component->GetClass()->Name).c_str());
}

void FBlueprintDetailsPanel::DrawClassSettings()
{
	UClass* BlueprintClass = Editor.GetBlueprintClass();
	if (SectionHeader("Class Options"))
	{
		BeginDetailRow("Parent Class");
		ImGui::TextUnformatted(BlueprintClass->Super ? BlueprintClass->Super->Name.c_str() : "None");
		BeginDetailRow("Blueprint Type");
		ImGui::TextUnformatted(Editor.IsComponentBlueprint() ? "Component Blueprint" : "Actor Blueprint");
		BeginDetailRow("Blueprint");
		ImGui::TextUnformatted(BlueprintClass->Name.c_str());
		BeginDetailRow("Asset Path");
		ImGui::TextDisabled("%s", Editor.GetAssetPath().c_str());
	}
}

void FBlueprintDetailsPanel::DrawFunctionDetails(int32 FunctionId)
{
	FBPGraphSet& Graphs = Editor.GetGraphs();
	FBPFunction* Function = Graphs.FindFunctionById(FunctionId);
	if (!Function)
		return;
	const float S = EditorIcons::GetScale();
	ImGui::PushID(FunctionId);

	if (SectionHeader("Graph"))
	{
		BeginDetailRow("Name");
		NameField("##FunctionName", Function->Name, [&](const FString& NewName)
		{
			FString Error;
			if (!Graphs.RenameFunction(FunctionId, NewName, &Error))
			{
				HTR_LOG(Warning, "Cannot rename function: {}", Error);
				return false;
			}
			Editor.NoteEdited();
			return true;
		});
		BeginDetailRow("Pure");
		bool bPure = Function->bPure;
		if (EditorStyle::Checkbox("##Pure", &bPure))
		{
			Graphs.SetFunctionPure(FunctionId, bPure);
			Editor.NoteEdited();
		}
		ImGui::SetItemTooltip("A pure function has no execution pins. It runs again each time one of its outputs is read");
	}

	// Inputs / Outputs: 줄마다 이름, 타입, (입력은) 기본값, 지우기. UE5 함수 Details와 같은 자리다.
	auto DrawParams = [&](const char* Header, bool bOutput)
	{
		if (!SectionHeader(Header))
			return;
		ImGui::PushID(Header);
		if (ImGui::Button(bOutput ? "+ Add Output" : "+ Add Input"))
		{
			Graphs.AddFunctionParam(FunctionId, bOutput);
			Editor.NoteEdited();
		}
		Function = Graphs.FindFunctionById(FunctionId);   // 배열이 바뀌었을 수 있다
		const TArray<FBPVariable>& List = bOutput ? Function->Outputs : Function->Inputs;
		int32 RemoveIndex = INDEX_NONE;
		if (List.IsEmpty())
			ImGui::TextDisabled(bOutput ? "No outputs. Add one to get a Return Node" : "No inputs");
		if (!List.IsEmpty() && ImGui::BeginTable("##Params", bOutput ? 3 : 4, ImGuiTableFlags_SizingStretchProp | ImGuiTableFlags_RowBg))
		{
			ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableSetupColumn("Type", ImGuiTableColumnFlags_WidthFixed, 96.0f * S);
			if (!bOutput)
				ImGui::TableSetupColumn("Default", ImGuiTableColumnFlags_WidthStretch, 1.0f);
			ImGui::TableSetupColumn("##Remove", ImGuiTableColumnFlags_WidthFixed, 22.0f * S);
			ImGui::TableHeadersRow();
			for (int32 Index = 0; Index < List.Num(); ++Index)
			{
				ImGui::PushID(Index);
				ImGui::TableNextRow();
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(-FLT_MIN);
				const FString CurrentName = List[Index].Name;
				NameField("##Name", CurrentName, [&](const FString& NewName)
				{
					FString Error;
					if (!Graphs.RenameFunctionParam(FunctionId, bOutput, Index, NewName, &Error))
					{
						HTR_LOG(Warning, "Cannot rename parameter: {}", Error);
						return false;
					}
					Editor.NoteEdited();
					return true;
				});
				ImGui::TableNextColumn();
				ImGui::SetNextItemWidth(-FLT_MIN);
				EBPPinType Type = List[Index].Type;
				if (TypeCombo("##Type", Type))
				{
					Graphs.SetFunctionParamType(FunctionId, bOutput, Index, Type);
					Editor.NoteEdited();
				}
				if (!bOutput)
				{
					ImGui::TableNextColumn();
					ImGui::SetNextItemWidth(-FLT_MIN);
					FBPFunction* Editable = Graphs.FindFunctionById(FunctionId);
					if (ValueEditor("##Default", Editable->Inputs[Index].Default, Editable->Inputs[Index].Type))
						Editor.NoteEdited();
					ImGui::SetItemTooltip("Value used by new call nodes for this input");
				}
				ImGui::TableNextColumn();
				if (ImGui::SmallButton("x"))
					RemoveIndex = Index;
				ImGui::SetItemTooltip("Remove");
				ImGui::PopID();
			}
			ImGui::EndTable();
		}
		if (RemoveIndex != INDEX_NONE)
		{
			Graphs.RemoveFunctionParam(FunctionId, bOutput, RemoveIndex);
			Editor.NoteEdited();
		}
		ImGui::PopID();
	};
	DrawParams("Inputs", false);
	DrawParams("Outputs", true);

	if (SectionHeader("Usage"))
	{
		Function = Graphs.FindFunctionById(FunctionId);
		BeginDetailRow("Call Nodes");
		ImGui::Text("%d", Graphs.CountFunctionCalls(Function->Name));
		BeginDetailRow("Local Variables");
		ImGui::Text("%d", Function->Locals.Num());
	}
	ImGui::PopID();
}

void FBlueprintDetailsPanel::DrawLocalVariableDetails(int32 FunctionId, int32 Index)
{
	FBPGraphSet& Graphs = Editor.GetGraphs();
	FBPFunction* Function = Graphs.FindFunctionById(FunctionId);
	if (!Function || Index < 0 || Index >= Function->Locals.Num())
		return;
	ImGui::PushID(FunctionId);
	ImGui::PushID(Index);
	if (SectionHeader("Variable"))
	{
		BeginDetailRow("Variable Name");
		NameField("##LocalName", Function->Locals[Index].Name, [&](const FString& NewName)
		{
			FString Error;
			if (!Graphs.RenameLocalVariable(FunctionId, Index, NewName, &Error))
			{
				HTR_LOG(Warning, "Cannot rename local variable: {}", Error);
				return false;
			}
			Editor.NoteEdited();
			return true;
		});
		BeginDetailRow("Variable Type");
		EBPPinType Type = Function->Locals[Index].Type;
		if (TypeCombo("##LocalType", Type))
		{
			Graphs.SetLocalVariableType(FunctionId, Index, Type);
			Editor.NoteEdited();
		}
		BeginDetailRow("Scope");
		ImGui::TextDisabled("Local to %s", Function->Name.c_str());
	}
	if (SectionHeader("Default Value"))
	{
		Function = Graphs.FindFunctionById(FunctionId);
		BeginDetailRow(Function->Locals[Index].Name.c_str());
		if (ValueEditor("##LocalDefault", Function->Locals[Index].Default, Function->Locals[Index].Type))
			Editor.NoteEdited();
		ImGui::TextDisabled("Reset to this value every time the function is called");
	}
	ImGui::PopID();
	ImGui::PopID();
}

// ---------------- My Blueprint ----------------

void FBlueprintMyBlueprintPanel::DrawContent()
{
	AActor* Template = Editor.GetTemplate();
	if (!Template)
		return;

	const float S = EditorIcons::GetScale();
	EditorIcons::SearchBox("##MyBlueprintSearch", Search, sizeof(Search), "Search");
	ImGui::Spacing();

	ImGui::PushStyleColor(ImGuiCol_Header, SelectionBlue);
	ImGui::PushStyleColor(ImGuiCol_HeaderHovered, SelectionBlueHovered);
	ImGui::PushStyleColor(ImGuiCol_HeaderActive, SelectionBlue);

	// GRAPHS: EventGraph와 그 안의 이벤트. 누르면 그래프 탭을 열고 그 노드로 옮긴다.
	if (SectionHeader("GRAPHS"))
	{
		const FBPGraph& EventGraph = Editor.GetGraph(EBlueprintGraphKind::EventGraph);
		ImGui::Indent(8.0f * S);
		const bool bOpen = ImGui::TreeNodeEx("EventGraph", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth | ImGuiTreeNodeFlags_OpenOnArrow);
		if (ImGui::IsItemClicked() && !ImGui::IsItemToggledOpen())
			Editor.RequestOpenGraph(EBlueprintGraphKind::EventGraph);
		if (bOpen)
		{
			for (const FBPNode& Node : EventGraph.Nodes)
			{
				const FBPNodeDef* Def = FBlueprintNodeLibrary::Find(Node.Type);
				if (!Def || Def->Kind != EBPNodeKind::Event)
					continue;
				const FString Title = FBlueprintNodeLibrary::GetTitle(Node);
				if (!EditorIcons::MatchesFilter(Title.c_str(), Search))
					continue;
				ImGui::PushID(Node.Id);
				if (ImGui::Selectable(Title.c_str()))
					Editor.RequestOpenGraph(EBlueprintGraphKind::EventGraph, Node.Id);
				ImGui::PopID();
			}
			ImGui::TreePop();
		}
		ImGui::Unindent(8.0f * S);
	}

	// FUNCTIONS: Construction Script (UE에서도 함수 칸에 있다)와 BP 함수들. 머리줄 [+]로 새 함수를 만든다.
	DrawFunctions();
	ImGui::PopStyleColor(3);

	// 컴포넌트는 UE처럼 Variables > Components 아래에 변수로 보인다. 그래프로 끌어다 놓을 수 있다.
	if (!SectionHeader("VARIABLES"))
	{
		DrawLocalVariables();
		return;
	}

	ImGui::Indent(8.0f * S);
	if (ImGui::TreeNodeEx("Components", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth))
	{
		ImGui::PushStyleColor(ImGuiCol_Header, SelectionBlue);
		ImGui::PushStyleColor(ImGuiCol_HeaderHovered, SelectionBlueHovered);
		ImGui::PushStyleColor(ImGuiCol_HeaderActive, SelectionBlue);
		ImDrawList* DL = ImGui::GetWindowDrawList();
		for (UActorComponent* Component : Template->GetComponents())
		{
			if (!Component)
				continue;
			if (const USceneComponent* Scene = Cast<USceneComponent>(Component); Scene && Scene->IsHiddenInDetails())
				continue;
			const FString Name = Component->GetName();
			if (!EditorIcons::MatchesFilter(Name.c_str(), Search))
				continue;

			ImGui::PushID(Component);
			const float H = ImGui::GetTextLineHeight() + 4.0f * S;
			const ImVec2 Min = ImGui::GetCursorScreenPos();
			if (ImGui::Selectable("##Var", Editor.GetSelectedComponent() == Component, 0, ImVec2(0.0f, H)))
				Editor.SelectComponent(Component);
			// 그래프에 끌어다 놓으면 이 컴포넌트를 가리키는 노드가 생긴다.
			if (ImGui::BeginDragDropSource())
			{
				ImGui::SetDragDropPayload(BlueprintDragPayload::Component, Name.c_str(), Name.size() + 1);
				ImGui::Text("Get %s", Name.c_str());
				ImGui::EndDragDropSource();
			}
			ImGui::SetItemTooltip("%s (drag into a graph)", ComponentTypeInfo::GetComponentDisplayName(Component->GetClass()->Name).c_str());
			const float TextY = Min.y + (H - ImGui::GetFontSize()) * 0.5f;
			DL->AddText(ImVec2(Min.x + 12.0f * S, TextY), ImGui::GetColorU32(ImGuiCol_Text), Name.c_str());
			// UE의 오브젝트 참조 변수 색 표시(파란 알약)
			const float PillX = Min.x + 12.0f * S + ImGui::CalcTextSize(Name.c_str()).x + 8.0f * S;
			const float MidY = Min.y + H * 0.5f;
			DL->AddRectFilled(ImVec2(PillX, MidY - 3.0f * S), ImVec2(PillX + 16.0f * S, MidY + 3.0f * S),
				IM_COL32(0, 168, 240, 255), 3.0f * S);
			ImGui::PopID();
		}
		ImGui::PopStyleColor(3);
		ImGui::TreePop();
	}
	ImGui::Unindent(8.0f * S);
	DrawLocalVariables();
}

namespace
{
	// UE5 My Blueprint 머리줄 오른쪽 [+] 버튼. 눌렀으면 true. 머리줄은 AllowOverlap으로 그려야 한다.
	bool HeaderAddButton(const char* Id, const char* Tooltip)
	{
		const float S = EditorIcons::GetScale();
		const ImVec2 HeaderMin = ImGui::GetItemRectMin();
		const ImVec2 HeaderMax = ImGui::GetItemRectMax();
		const float Size = HeaderMax.y - HeaderMin.y;
		const ImVec2 Restore = ImGui::GetCursorScreenPos();
		ImGui::SetCursorScreenPos(ImVec2(HeaderMax.x - Size - 4.0f * S, HeaderMin.y));
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0, 0, 0, 0));
		const bool bPressed = ImGui::Button(Id, ImVec2(Size, Size));
		ImGui::PopStyleColor();
		const ImVec2 Center((ImGui::GetItemRectMin().x + ImGui::GetItemRectMax().x) * 0.5f, (HeaderMin.y + HeaderMax.y) * 0.5f);
		const float Half = Size * 0.22f;
		ImDrawList* DL = ImGui::GetWindowDrawList();
		const ImU32 Green = IM_COL32(110, 200, 90, 255);
		DL->AddLine(ImVec2(Center.x - Half, Center.y), ImVec2(Center.x + Half, Center.y), Green, 2.0f * S);
		DL->AddLine(ImVec2(Center.x, Center.y - Half), ImVec2(Center.x, Center.y + Half), Green, 2.0f * S);
		ImGui::SetItemTooltip("%s", Tooltip);
		ImGui::SetCursorScreenPos(Restore);
		return bPressed;
	}
}

void FBlueprintMyBlueprintPanel::DrawFunctions()
{
	const float S = EditorIcons::GetScale();
	FBPGraphSet& Graphs = Editor.GetGraphs();
	const bool bOpen = SectionHeader("FUNCTIONS", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
	if (HeaderAddButton("##AddFunction", "Add a new function"))
	{
		FBPFunction& Added = Graphs.AddFunction();
		Editor.SelectFunction(Added.Id);
		Editor.RequestOpenGraph(EBlueprintGraphKind::Function, 0, Added.Id);
		// UE처럼 만들자마자 이름을 고칠 수 있게 한다.
		RenamingFunctionId = Added.Id;
		strncpy_s(RenameBuffer, sizeof(RenameBuffer), Added.Name.c_str(), _TRUNCATE);
		bFocusRename = true;
		Editor.NoteEdited();
	}
	if (!bOpen)
		return;

	ImGui::Indent(8.0f * S);
	if (EditorIcons::MatchesFilter("Construction Script", Search) && ImGui::Selectable("Construction Script"))
		Editor.RequestOpenGraph(EBlueprintGraphKind::ConstructionScript);

	ImDrawList* DL = ImGui::GetWindowDrawList();
	int32 OpenRename = 0;
	for (const FBPFunction& Function : Graphs.Functions)
	{
		if (!EditorIcons::MatchesFilter(Function.Name.c_str(), Search) && RenamingFunctionId != Function.Id)
			continue;
		ImGui::PushID(Function.Id);
		if (RenamingFunctionId == Function.Id)
		{
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (bFocusRename)
			{
				ImGui::SetKeyboardFocusHere();
				bFocusRename = false;
			}
			const bool bEnter = ImGui::InputText("##RenameFunction", RenameBuffer, sizeof(RenameBuffer),
				ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
			if (bEnter || ImGui::IsItemDeactivated())
			{
				FString Error;
				if (Graphs.RenameFunction(Function.Id, RenameBuffer, &Error))
					Editor.NoteEdited();
				else
					HTR_LOG(Warning, "Cannot rename function: {}", Error);
				RenamingFunctionId = 0;
			}
			ImGui::PopID();
			continue;
		}

		const float H = ImGui::GetTextLineHeight() + 4.0f * S;
		const ImVec2 Min = ImGui::GetCursorScreenPos();
		if (ImGui::Selectable("##Function", Editor.GetSelectedFunctionId() == Function.Id, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.0f, H)))
		{
			Editor.SelectFunction(Function.Id);
			Editor.RequestOpenGraph(EBlueprintGraphKind::Function, 0, Function.Id);
			if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
				OpenRename = Function.Id;
		}
		// 그래프에 끌어다 놓으면 호출 노드가 생긴다.
		if (ImGui::BeginDragDropSource())
		{
			ImGui::SetDragDropPayload(BlueprintDragPayload::Function, Function.Name.c_str(), Function.Name.size() + 1);
			ImGui::Text("Call %s", Function.Name.c_str());
			ImGui::EndDragDropSource();
		}
		if (ImGui::BeginPopupContextItem("##FunctionContext"))
		{
			if (ImGui::MenuItem("Open Graph"))
				Editor.RequestOpenGraph(EBlueprintGraphKind::Function, 0, Function.Id);
			if (ImGui::MenuItem("Rename", "F2"))
				OpenRename = Function.Id;
			if (ImGui::MenuItem("Delete"))
				PendingDeleteFunctionId = Function.Id;
			ImGui::EndPopup();
		}
		ImGui::SetItemTooltip("%s%s (drag into a graph to call it)", Function.Name.c_str(), Function.bPure ? " [pure]" : "");
		// 함수 아이콘 대신 작은 f 표시와 이름
		const float TextY = Min.y + (H - ImGui::GetFontSize()) * 0.5f;
		DL->AddText(ImVec2(Min.x + 2.0f * S, TextY), Function.bPure ? IM_COL32(110, 200, 90, 255) : IM_COL32(120, 170, 255, 255), "f");
		DL->AddText(ImVec2(Min.x + 14.0f * S, TextY), ImGui::GetColorU32(ImGuiCol_Text), Function.Name.c_str());
		ImGui::PopID();
	}
	if (Editor.GetSelectedFunctionId() != 0 && ImGui::IsWindowFocused() && ImGui::IsKeyPressed(ImGuiKey_F2, false))
		OpenRename = Editor.GetSelectedFunctionId();
	if (Editor.GetSelectedFunctionId() != 0 && ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false))
		PendingDeleteFunctionId = Editor.GetSelectedFunctionId();
	if (OpenRename != 0)
		if (const FBPFunction* Function = Graphs.FindFunctionById(OpenRename))
		{
			RenamingFunctionId = OpenRename;
			strncpy_s(RenameBuffer, sizeof(RenameBuffer), Function->Name.c_str(), _TRUNCATE);
			bFocusRename = true;
		}
	ImGui::Unindent(8.0f * S);

	// 지우기 확인: 이 함수를 부르는 노드도 함께 지워진다.
	if (PendingDeleteFunctionId != 0)
		ImGui::OpenPopup("Delete Function?");
	if (ImGui::BeginPopupModal("Delete Function?", nullptr, ImGuiWindowFlags_AlwaysAutoResize))
	{
		const FBPFunction* Function = Graphs.FindFunctionById(PendingDeleteFunctionId);
		if (!Function)
		{
			PendingDeleteFunctionId = 0;
			ImGui::CloseCurrentPopup();
		}
		else
		{
			const int32 Calls = Graphs.CountFunctionCalls(Function->Name);
			ImGui::Text("Delete function '%s'?", Function->Name.c_str());
			if (Calls > 0)
				ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "%d call node(s) will also be removed.", Calls);
			ImGui::Spacing();
			if (ImGui::Button("Delete", ImVec2(90.0f * S, 0.0f)))
			{
				Graphs.RemoveFunction(PendingDeleteFunctionId);
				Editor.ClearGraphSelection();
				Editor.NoteEdited();
				PendingDeleteFunctionId = 0;
				ImGui::CloseCurrentPopup();
			}
			ImGui::SameLine();
			if (ImGui::Button("Cancel", ImVec2(90.0f * S, 0.0f)))
			{
				PendingDeleteFunctionId = 0;
				ImGui::CloseCurrentPopup();
			}
		}
		ImGui::EndPopup();
	}
}

void FBlueprintMyBlueprintPanel::DrawLocalVariables()
{
	// UE처럼 함수 그래프 탭이 앞에 있을 때만 그 함수의 지역 변수 칸이 보인다.
	FBPGraphSet& Graphs = Editor.GetGraphs();
	FBPFunction* Function = Graphs.FindFunctionById(Editor.GetFocusedFunctionId());
	if (!Function)
		return;
	const float S = EditorIcons::GetScale();
	const int32 FunctionId = Function->Id;
	const FString Header = "LOCAL VARIABLES (" + Function->Name + ")###LocalVariables";
	const bool bOpen = SectionHeader(Header.c_str(), ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_AllowOverlap);
	if (HeaderAddButton("##AddLocal", "Add a local variable to this function"))
	{
		Graphs.AddLocalVariable(FunctionId);
		Function = Graphs.FindFunctionById(FunctionId);
		const int32 NewIndex = Function->Locals.Num() - 1;
		Editor.SelectLocalVariable(FunctionId, NewIndex);
		RenamingLocalIndex = NewIndex;
		strncpy_s(RenameBuffer, sizeof(RenameBuffer), Function->Locals[NewIndex].Name.c_str(), _TRUNCATE);
		bFocusRename = true;
		Editor.NoteEdited();
	}
	if (!bOpen)
		return;

	ImGui::PushStyleColor(ImGuiCol_Header, SelectionBlue);
	ImGui::PushStyleColor(ImGuiCol_HeaderHovered, SelectionBlueHovered);
	ImGui::PushStyleColor(ImGuiCol_HeaderActive, SelectionBlue);
	ImGui::Indent(8.0f * S);
	if (Function->Locals.IsEmpty())
		ImGui::TextDisabled("No local variables. Press + to add one");
	ImDrawList* DL = ImGui::GetWindowDrawList();
	int32 RemoveIndex = INDEX_NONE;
	int32 OpenRename = INDEX_NONE;
	for (int32 Index = 0; Index < Function->Locals.Num(); ++Index)
	{
		const FBPVariable& Var = Function->Locals[Index];
		if (!EditorIcons::MatchesFilter(Var.Name.c_str(), Search) && RenamingLocalIndex != Index)
			continue;
		ImGui::PushID(Index);
		if (RenamingLocalIndex == Index)
		{
			ImGui::SetNextItemWidth(-FLT_MIN);
			if (bFocusRename)
			{
				ImGui::SetKeyboardFocusHere();
				bFocusRename = false;
			}
			const bool bEnter = ImGui::InputText("##RenameLocal", RenameBuffer, sizeof(RenameBuffer),
				ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_AutoSelectAll);
			if (bEnter || ImGui::IsItemDeactivated())
			{
				FString Error;
				if (Graphs.RenameLocalVariable(FunctionId, Index, RenameBuffer, &Error))
					Editor.NoteEdited();
				else
					HTR_LOG(Warning, "Cannot rename local variable: {}", Error);
				RenamingLocalIndex = -1;
			}
			ImGui::PopID();
			continue;
		}
		const float H = ImGui::GetTextLineHeight() + 4.0f * S;
		const ImVec2 Min = ImGui::GetCursorScreenPos();
		const bool bSelected = Editor.GetSelectedLocalFunctionId() == FunctionId && Editor.GetSelectedLocalIndex() == Index;
		if (ImGui::Selectable("##Local", bSelected, ImGuiSelectableFlags_AllowDoubleClick, ImVec2(0.0f, H)))
		{
			Editor.SelectLocalVariable(FunctionId, Index);
			if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
				OpenRename = Index;
		}
		if (ImGui::BeginDragDropSource())
		{
			ImGui::SetDragDropPayload(BlueprintDragPayload::LocalVariable, Var.Name.c_str(), Var.Name.size() + 1);
			ImGui::Text("%s (Ctrl: Get, Alt: Set)", Var.Name.c_str());
			ImGui::EndDragDropSource();
		}
		if (ImGui::BeginPopupContextItem("##LocalContext"))
		{
			if (ImGui::MenuItem("Rename"))
				OpenRename = Index;
			if (ImGui::MenuItem("Delete"))
				RemoveIndex = Index;
			ImGui::EndPopup();
		}
		ImGui::SetItemTooltip("%s (%s, local to %s). Drag into the function graph", Var.Name.c_str(), BPPinTypeName(Var.Type), Function->Name.c_str());
		const float TextY = Min.y + (H - ImGui::GetFontSize()) * 0.5f;
		DL->AddText(ImVec2(Min.x + 12.0f * S, TextY), ImGui::GetColorU32(ImGuiCol_Text), Var.Name.c_str());
		DrawTypePill(DL, ImVec2(Min.x + 12.0f * S + ImGui::CalcTextSize(Var.Name.c_str()).x + 8.0f * S, Min.y), H, Var.Type);
		ImGui::PopID();
	}
	ImGui::Unindent(8.0f * S);
	ImGui::PopStyleColor(3);

	if (OpenRename != INDEX_NONE)
	{
		RenamingLocalIndex = OpenRename;
		strncpy_s(RenameBuffer, sizeof(RenameBuffer), Function->Locals[OpenRename].Name.c_str(), _TRUNCATE);
		bFocusRename = true;
	}
	if (RemoveIndex != INDEX_NONE)
	{
		// 지역 변수의 Get/Set 노드도 함께 지워진다.
		Graphs.RemoveLocalVariable(FunctionId, RemoveIndex);
		Editor.ClearGraphSelection();
		RenamingLocalIndex = -1;
		Editor.NoteEdited();
	}
}

// ---------------- Tab ----------------

FBlueprintEditorTab::FBlueprintEditorTab(FBlueprintEditor& InEditor)
	: FAssetEditorTab(InEditor)
	, BlueprintEditor(InEditor)
{
	const ImGuiID AssetId = ImHashStr(InEditor.GetAssetPath().c_str());
	DockSpaceId = ImHashStr("BlueprintDockSpace", 0, AssetId);
	PanelClassId = ImHashStr("BlueprintPanelClass", 0, AssetId);

	// 순서는 BuildDefaultLayout이 쓴다.
	if (InEditor.IsComponentBlueprint())
	{
		// UE5 Component Blueprint 에디터처럼 Details + Viewport만 둔다 (컴포넌트 트리와 노드 그래프 없음).
		Panels.Add(MakeUnique<FBlueprintDetailsPanel>(InEditor));
		Panels.Add(MakeUnique<FBlueprintViewportPanel>(InEditor));
		for (auto& Panel : Panels)
		{
			Panel->SetDockClass(PanelClassId);
			Panel->Init();
		}
		return;
	}
	Panels.Add(MakeUnique<FBlueprintComponentsPanel>(InEditor));
	Panels.Add(MakeUnique<FBlueprintMyBlueprintPanel>(InEditor));
	Panels.Add(MakeUnique<FBlueprintDetailsPanel>(InEditor));
	Panels.Add(MakeUnique<FBlueprintViewportPanel>(InEditor));
	Panels.Add(MakeUnique<FBlueprintGraphPanel>(InEditor, EBlueprintGraphKind::ConstructionScript, "Construction Script"));
	Panels.Add(MakeUnique<FBlueprintGraphPanel>(InEditor, EBlueprintGraphKind::EventGraph, "EventGraph"));
	for (auto& Panel : Panels)
	{
		Panel->SetDockClass(PanelClassId);
		Panel->Init();
	}
	// 파일에 있던 함수의 탭. 처음 레이아웃을 만들 때 가운데에 함께 붙인다.
	for (const FBPFunction& Function : InEditor.GetGraphs().Functions)
	{
		auto Panel = MakeUnique<FBlueprintGraphPanel>(InEditor, Function.Id, Function.Name);
		Panel->SetDockClass(PanelClassId);
		Panel->Init();
		FunctionPanels.Add(std::move(Panel));
	}
}

FBlueprintEditorTab::~FBlueprintEditorTab() = default;

void FBlueprintEditorTab::SyncFunctionPanels()
{
	if (BlueprintEditor.IsComponentBlueprint())
		return;
	FBPGraphSet& Graphs = BlueprintEditor.GetGraphs();

	// 지운 함수의 탭을 없앤다.
	for (int32 Index = FunctionPanels.Num() - 1; Index >= 0; --Index)
		if (!Graphs.FindFunctionById(FunctionPanels[Index]->GetFunctionId()))
			FunctionPanels.RemoveAt(Index);

	// 이름이 바뀐 함수는 탭 이름만 바꾸고, 새 함수는 탭을 만들어 EventGraph가 있는 도킹 칸에 붙인다.
	const ImGuiWindow* EventGraphWindow = Panels.Num() > 5 ? ImGui::FindWindowByName(Panels[5]->GetWindowName()) : nullptr;
	const ImGuiID CenterDockId = EventGraphWindow ? EventGraphWindow->DockId : 0;
	for (const FBPFunction& Function : Graphs.Functions)
	{
		FBlueprintGraphPanel* Existing = nullptr;
		for (auto& Panel : FunctionPanels)
			if (Panel->GetFunctionId() == Function.Id)
				Existing = Panel.get();
		if (Existing)
		{
			if (Function.Name != Existing->GetPanelName())
				Existing->SetDisplayName(Function.Name);
			continue;
		}
		auto Panel = MakeUnique<FBlueprintGraphPanel>(BlueprintEditor, Function.Id, Function.Name);
		Panel->SetDockClass(PanelClassId);
		Panel->Init();
		if (CenterDockId != 0)
			Panel->DockOnNextRender(CenterDockId);
		FunctionPanels.Add(std::move(Panel));
	}
}

void FBlueprintEditorTab::DrawMenuBar()
{
	if (ImGui::BeginMenu("File"))
	{
		if (ImGui::MenuItem("Save", "Ctrl+S", false, BlueprintEditor.IsDirty()))
			BlueprintEditor.Save();
		ImGui::Separator();
		if (ImGui::MenuItem("Close Blueprint"))
			BlueprintEditor.Close();
		ImGui::EndMenu();
	}
	if (ImGui::BeginMenu("Window"))
	{
		for (auto& Panel : Panels)
			if (ImGui::MenuItem(Panel->GetPanelName(), nullptr, Panel->IsOpen()))
				Panel->SetOpen(!Panel->IsOpen());
		if (!FunctionPanels.IsEmpty())
		{
			ImGui::SeparatorText("Functions");
			for (auto& Panel : FunctionPanels)
			{
				ImGui::PushID(Panel->GetFunctionId());
				if (ImGui::MenuItem(Panel->GetPanelName(), nullptr, Panel->IsOpen()))
					Panel->SetOpen(!Panel->IsOpen());
				ImGui::PopID();
			}
		}
		ImGui::EndMenu();
	}
}

void FBlueprintEditorTab::DrawToolbar()
{
	const float S = EditorIcons::GetScale();
	const float ButtonHeight = 28.0f * S;
	const float BarHeight = ButtonHeight + 10.0f * S;
	const ImU32 IconGray = ImGui::GetColorU32(ImGuiCol_Text, 0.78f);

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f * S, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f * S, 4.0f * S));
	if (ImGui::BeginChild("##BlueprintToolbar", ImVec2(0.0f, BarHeight), ImGuiChildFlags_AlwaysUseWindowPadding,
		ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse))
	{
		ImGui::SetCursorPosY((BarHeight - ButtonHeight) * 0.5f);
		auto Gap = [S]()
		{
			ImGui::SameLine(0.0f, 8.0f * S);
			const ImVec2 P = ImGui::GetCursorScreenPos();
			ImGui::GetWindowDrawList()->AddLine(ImVec2(P.x, P.y + 4.0f * S), ImVec2(P.x, P.y + 24.0f * S),
				ImGui::GetColorU32(ImGuiCol_Separator));
			ImGui::Dummy(ImVec2(1.0f, 0.0f));
			ImGui::SameLine(0.0f, 8.0f * S);
		};

		// Save
		ImGui::BeginDisabled(!BlueprintEditor.IsDirty());
		if (EditorIcons::Button("##BPSave", EEditorIcon::Save, IconGray, nullptr, false, false, ButtonHeight))
			BlueprintEditor.Save();
		ImGui::EndDisabled();
		ImGui::SetItemTooltip("Save (Ctrl+S)");

		// Class Settings / Class Defaults: Details에 보일 것을 고른다.
		Gap();
		const bool bClassSettings = BlueprintEditor.IsShowingClassSettings();
		const bool bClassDefaults = !bClassSettings && !BlueprintEditor.HasGraphSelection() &&
			BlueprintEditor.GetSelectedComponent() == BlueprintEditor.GetComponentTemplate();
		if (EditorIcons::Button("##BPClassSettings", EEditorIcon::Settings, IconGray, "Class Settings", false, bClassSettings, ButtonHeight))
			BlueprintEditor.ShowClassSettings();
		ImGui::SetItemTooltip("Edit Class Settings (parent class and blueprint options)");
		ImGui::SameLine();
		const EEditorIcon DefaultsIcon = BlueprintEditor.IsComponentBlueprint() ? EEditorIcon::ClassComponent : EEditorIcon::ClassActor;
		if (EditorIcons::Button("##BPClassDefaults", DefaultsIcon, IconGray, "Class Defaults", false, bClassDefaults, ButtonHeight))
			BlueprintEditor.SelectComponent(nullptr);
		ImGui::SetItemTooltip("Edit the default values of this blueprint");

		// 뷰포트
		Gap();
		if (EditorIcons::Button("##BPFocus", EEditorIcon::Camera, IconGray, "Focus", false, false, ButtonHeight))
			BlueprintEditor.FocusTemplate();
		ImGui::SetItemTooltip("Frame the whole blueprint in the viewport (F)");
	}
	ImGui::EndChild();
	ImGui::PopStyleVar(2);
}

void FBlueprintEditorTab::BuildDefaultLayout(ImGuiID InDockSpaceId, const ImVec2& Size)
{
	// UE5 Blueprint 에디터처럼 왼쪽 위 Components, 왼쪽 아래 My Blueprint, 오른쪽 Details, 가운데 Viewport
	ImGui::DockBuilderAddNode(InDockSpaceId, ImGuiDockNodeFlags_DockSpace);
	ImGui::DockBuilderSetNodeSize(InDockSpaceId, Size);
	ImGuiID ViewportId = InDockSpaceId;
	if (BlueprintEditor.IsComponentBlueprint())
	{
		// 컴포넌트 BP: 가운데 Viewport, 오른쪽 Details
		const ImGuiID DetailsOnlyId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Right, 0.40f, nullptr, &ViewportId);
		ImGui::DockBuilderDockWindow(Panels[0]->GetWindowName(), DetailsOnlyId);
		ImGui::DockBuilderDockWindow(Panels[1]->GetWindowName(), ViewportId);
		ImGui::DockBuilderFinish(InDockSpaceId);
		return;
	}
	ImGuiID MyBlueprintId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Left, 0.16f, nullptr, &ViewportId);
	const ImGuiID ComponentsId = ImGui::DockBuilderSplitNode(MyBlueprintId, ImGuiDir_Up, 0.35f, nullptr, &MyBlueprintId);
	const ImGuiID DetailsId = ImGui::DockBuilderSplitNode(ViewportId, ImGuiDir_Right, 0.30f, nullptr, &ViewportId);

	ImGui::DockBuilderDockWindow(Panels[0]->GetWindowName(), ComponentsId);
	ImGui::DockBuilderDockWindow(Panels[1]->GetWindowName(), MyBlueprintId);
	ImGui::DockBuilderDockWindow(Panels[2]->GetWindowName(), DetailsId);
	// 가운데는 UE처럼 Viewport | Construction Script | EventGraph 탭
	ImGui::DockBuilderDockWindow(Panels[3]->GetWindowName(), ViewportId);
	ImGui::DockBuilderDockWindow(Panels[4]->GetWindowName(), ViewportId);
	ImGui::DockBuilderDockWindow(Panels[5]->GetWindowName(), ViewportId);
	// BP 함수 그래프 탭도 같은 칸에 (EventGraph 뒤)
	for (auto& Panel : FunctionPanels)
		ImGui::DockBuilderDockWindow(Panel->GetWindowName(), ViewportId);
	ImGui::DockBuilderFinish(InDockSpaceId);
}

void FBlueprintEditorTab::OnRender(bool bActive)
{
	BlueprintEditor.SetViewportState(0, 0, {});
	if (BlueprintEditor.IsCloseRequested())
		return;

	// Ctrl+S: 이 탭이 앞에 있을 때 BP를 저장한다 (레벨 저장 단축키는 레벨 탭에서만 동작한다).
	if (bActive && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_S, false) && BlueprintEditor.IsDirty())
		BlueprintEditor.Save();

	if (bActive)
		DrawToolbar();

	if (ImGui::GetIO().ConfigFlags & ImGuiConfigFlags_DockingEnable)
	{
		const ImVec2 Size = ImGui::GetContentRegionAvail();
		if (bActive && Size.x > 0.0f && Size.y > 0.0f && (!bLayoutInitialized || !ImGui::DockBuilderGetNode(DockSpaceId)))
		{
			ImGui::DockBuilderRemoveNode(DockSpaceId);
			BuildDefaultLayout(DockSpaceId, Size);
			bLayoutInitialized = true;
		}

		ImGuiWindowClass WindowClass;
		WindowClass.ClassId = PanelClassId;
		WindowClass.DockingAllowUnclassed = false;
		const ImGuiDockNodeFlags Flags = bActive ? ImGuiDockNodeFlags_None : ImGuiDockNodeFlags_KeepAliveOnly;
		if (bActive || ImGui::DockBuilderGetNode(DockSpaceId))
			EditorPanelUI::DockSpace(DockSpaceId, ImVec2(0.0f, 0.0f), Flags, &WindowClass);
	}

	SyncFunctionPanels();
	for (auto& Panel : Panels)
		if (Panel->IsOpen() && (bActive || Panel->IsDetached(DockSpaceId)))
			Panel->OnRender();
	for (auto& Panel : FunctionPanels)
		if (Panel->IsOpen() && (bActive || Panel->IsDetached(DockSpaceId)))
			Panel->OnRender();
}
