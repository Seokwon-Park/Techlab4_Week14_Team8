#include "EnginePCH.h"
#include "SkeletonTreePanel.h"
#include "Editor/EditorUI/EditorIcons.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Editor/SkeletonEditor/TranslationRetargetingUI.h"

void FSkeletonTreePanel::RebuildChildren()
{
	const TArray<FSkeletonBone>& Bones = Editor.GetSkeleton().GetBones();
	Children.Empty();
	Children.SetNum(Bones.Num());
	Roots.Empty();
	for (int32 Index = 0; Index < Bones.Num(); ++Index)
	{
		const int32 Parent = Bones[Index].ParentIndex;
		(Parent >= 0 ? Children[Parent] : Roots).Add(Index);
	}
}

void FSkeletonTreePanel::DrawContent()
{
	const TArray<FSkeletonBone>& Bones = Editor.GetSkeleton().GetBones();
	// 다른 메시를 이 스켈레톤에 연결하면 열려 있는 동안에도 본이 늘어난다
	if (Children.Num() != Bones.Num())
	{
		RebuildChildren();
	}

	EditorIcons::SearchBox("##SkeletonTreeSearch", SearchBuffer, sizeof(SearchBuffer), "Search Skeleton Tree...");

	// 이름이 맞는 본과 그 조상만 남긴다. 부모가 항상 앞 인덱스이므로 뒤에서부터 올린다
	const bool bFiltering = SearchBuffer[0] != '\0';
	TArray<uint8> Visible;
	if (bFiltering)
	{
		Visible.SetNum(Bones.Num());
		for (int32 Index = Bones.Num() - 1; Index >= 0; --Index)
		{
			Visible[Index] |= EditorStyle::ContainsIgnoreCase(Bones[Index].Name.c_str(), SearchBuffer) ? 1 : 0;
			if (Visible[Index] && Bones[Index].ParentIndex >= 0)
			{
				Visible[Bones[Index].ParentIndex] = 1;
			}
		}
	}

	// 뷰포트에서 골랐으면 접힌 조상을 펼치고 그 줄로 스크롤한다
	const int32 Selected = Editor.GetSelectedSkeletonBone();
	TArray<uint8> Reveal;
	if (Selected != LastSelected)
	{
		LastSelected = Selected;
		bScrollToSelected = Selected >= 0;
		if (Bones.IsValidIndex(Selected))
		{
			Reveal.SetNum(Bones.Num());
			for (int32 Index = Bones[Selected].ParentIndex; Index >= 0; Index = Bones[Index].ParentIndex)
			{
				Reveal[Index] = 1;
			}
		}
	}

	const ImGuiTableFlags Flags = ImGuiTableFlags_ScrollY | ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV
		| ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp;
	if (ImGui::BeginTable("##SkeletonTree", 2, Flags))
	{
		ImGui::TableSetupScrollFreeze(0, 1);
		ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 0.66f);
		ImGui::TableSetupColumn("Translation Retargeting", ImGuiTableColumnFlags_WidthStretch, 0.34f);
		ImGui::TableHeadersRow();

		ImGui::PushStyleVar(ImGuiStyleVar_IndentSpacing, EditorStyle::Scale(7.0f));
		for (int32 Root : Roots)
		{
			DrawBone(Root, bFiltering, Visible, Reveal);
		}
		ImGui::PopStyleVar();
		ImGui::EndTable();
	}
}

void FSkeletonTreePanel::DrawBone(int32 BoneIndex, bool bFiltering, const TArray<uint8>& Visible, const TArray<uint8>& Reveal)
{
	if (bFiltering && !Visible[BoneIndex])
	{
		return;
	}

	const FSkeletonBone& Bone = Editor.GetSkeleton().GetBones()[BoneIndex];
	const bool bSelected = Editor.GetSelectedSkeletonBone() == BoneIndex;
	const bool bInMesh = Editor.IsBoneInPreviewMesh(BoneIndex);

	ImGuiTreeNodeFlags Flags = ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
	if (Children[BoneIndex].IsEmpty())
	{
		Flags |= ImGuiTreeNodeFlags_Leaf;
	}
	if (bSelected)
	{
		Flags |= ImGuiTreeNodeFlags_Selected;
	}

	ImGui::PushID(BoneIndex);
	ImGui::TableNextRow();
	ImGui::TableNextColumn();
	ImGui::AlignTextToFramePadding();
	if (bFiltering || (!Reveal.IsEmpty() && Reveal[BoneIndex]))
	{
		ImGui::SetNextItemOpen(true);
	}

	ImGui::PushStyleColor(ImGuiCol_Text, bInMesh ? EditorColor::TextPrimary : EditorColor::TextDisabled);
	const bool bOpen = ImGui::TreeNodeEx("Bone", Flags, "%s", Bone.Name.c_str());
	ImGui::PopStyleColor();
	if (ImGui::IsItemClicked(ImGuiMouseButton_Left) && !ImGui::IsItemToggledOpen())
	{
		Editor.SelectSkeletonBone(BoneIndex);
		LastSelected = BoneIndex;   // 이미 보이는 줄이므로 스크롤하지 않는다
	}
	if (ImGui::IsItemClicked(ImGuiMouseButton_Right))
	{
		Editor.SelectSkeletonBone(BoneIndex);
		LastSelected = BoneIndex;
	}
	// 깊은 본은 이름이 칸에서 잘리므로 전체 이름을 보여 준다
	ImGui::SetItemTooltip("%s%s", Bone.Name.c_str(), bInMesh ? "" : "\nThe preview mesh does not have this bone.");
	if (bSelected && bScrollToSelected)
	{
		ImGui::SetScrollHereY(0.5f);
		bScrollToSelected = false;
	}
	DrawContextMenu(BoneIndex);

	ImGui::TableNextColumn();
	EBoneTranslationRetargetingMode Mode = Bone.TranslationRetargetingMode;
	if (TranslationRetargetingUI::Combo("##Mode", Mode))
	{
		Editor.SetRetargetingMode(BoneIndex, Mode, false);
	}

	if (bOpen)
	{
		for (int32 Child : Children[BoneIndex])
		{
			DrawBone(Child, bFiltering, Visible, Reveal);
		}
		ImGui::TreePop();
	}
	ImGui::PopID();
}

void FSkeletonTreePanel::DrawContextMenu(int32 BoneIndex)
{
	if (!ImGui::BeginPopupContextItem("BoneMenu"))
	{
		return;
	}

	// UE5의 Recursively Set Translation Retargeting
	ImGui::TextDisabled("Set Translation Retargeting on This Bone and Its Children");
	ImGui::Separator();
	for (int32 Index = 0; Index < TranslationRetargetingUI::ModeCount; ++Index)
	{
		const EBoneTranslationRetargetingMode Mode = static_cast<EBoneTranslationRetargetingMode>(Index);
		if (ImGui::MenuItem(TranslationRetargetingUI::GetModeName(Mode)))
		{
			Editor.SetRetargetingMode(BoneIndex, Mode, true);
		}
	}
	ImGui::Separator();
	if (ImGui::MenuItem("Copy Bone Name"))
	{
		ImGui::SetClipboardText(Editor.GetSkeleton().GetBones()[BoneIndex].Name.c_str());
	}
	ImGui::EndPopup();
}
