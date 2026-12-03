#include "EnginePCH.h"
#include "SkeletonDetailsPanel.h"
#include "Core/Misc/Paths.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Editor/SkeletonEditor/TranslationRetargetingUI.h"

namespace
{
	bool BeginPropertyTable(const char* Id)
	{
		if (!ImGui::BeginTable(Id, 2, ImGuiTableFlags_Resizable | ImGuiTableFlags_BordersInnerV))
		{
			return false;
		}
		ImGui::TableSetupColumn("Name", ImGuiTableColumnFlags_WidthStretch, 0.35f);
		ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.65f);
		return true;
	}

	// 이름 칸에 라벨을 쓰고 값 칸으로 넘어간다.
	void PropertyLabel(const char* Label)
	{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(Label);
		ImGui::TableSetColumnIndex(1);
		ImGui::AlignTextToFramePadding();
	}

	bool Category(const char* Title)
	{
		ImGui::SetNextItemOpen(true, ImGuiCond_Once);
		return ImGui::CollapsingHeader(Title);
	}
}

void FSkeletonDetailsPanel::DrawContent()
{
	const int32 Selected = Editor.GetSelectedSkeletonBone();
	if (Editor.GetSkeleton().GetBones().IsValidIndex(Selected))
	{
		DrawBone(Selected);
	}
	else
	{
		ImGui::TextDisabled("Select a bone in the Skeleton Tree or the viewport.");
	}

	if (Category("Skeleton"))
	{
		DrawSkeleton();
	}
	if (Category("Meshes Using This Skeleton"))
	{
		DrawMeshes();
	}
}

void FSkeletonDetailsPanel::DrawBone(int32 BoneIndex)
{
	const TArray<FSkeletonBone>& Bones = Editor.GetSkeleton().GetBones();
	const FSkeletonBone& Bone = Bones[BoneIndex];

	if (Category("Bone") && BeginPropertyTable("Bone"))
	{
		PropertyLabel("Bone Name");
		ImGui::TextUnformatted(Bone.Name.c_str());
		PropertyLabel("Bone Index");
		ImGui::Text("%d", BoneIndex);
		PropertyLabel("Parent");
		if (Bone.ParentIndex < 0)
		{
			ImGui::TextUnformatted("(root)");
		}
		else if (ImGui::TextLink(Bones[Bone.ParentIndex].Name.c_str()))
		{
			Editor.SelectSkeletonBone(Bone.ParentIndex);
		}
		PropertyLabel("Preview Mesh");
		ImGui::TextUnformatted(!Editor.GetMesh() ? "None" : Editor.IsBoneInPreviewMesh(BoneIndex) ? "Has this bone" : "Does not have this bone");
		ImGui::EndTable();
	}

	if (Category("Retargeting") && BeginPropertyTable("Retargeting"))
	{
		PropertyLabel("Translation");
		EBoneTranslationRetargetingMode Mode = Bone.TranslationRetargetingMode;
		if (TranslationRetargetingUI::Combo("##Mode", Mode))
		{
			Editor.SetRetargetingMode(BoneIndex, Mode, false);
		}
		PropertyLabel("");
		if (ImGui::Button("Apply to Children", ImVec2(-FLT_MIN, 0.0f)))
		{
			Editor.SetRetargetingMode(BoneIndex, Mode, true);
		}
		ImGui::SetItemTooltip("Set this mode on every bone below this one");
		ImGui::EndTable();
	}

	// 기본 포즈는 본을 처음 넣은 메시에서 온 값이라 여기서 고치지 않는다
	if (Category("Reference Pose") && BeginPropertyTable("ReferencePose"))
	{
		const FVector& Location = Bone.RefPose.Location;
		const FRotator Rotation = Bone.RefPose.Rotation.ToFRotator();
		const FVector& Scale = Bone.RefPose.Scale;
		PropertyLabel("Location");
		ImGui::Text("%.3f   %.3f   %.3f", Location.X, Location.Y, Location.Z);
		PropertyLabel("Rotation");
		ImGui::Text("%.2f   %.2f   %.2f", Rotation.V[0], Rotation.V[1], Rotation.V[2]);
		PropertyLabel("Scale");
		ImGui::Text("%.3f   %.3f   %.3f", Scale.X, Scale.Y, Scale.Z);
		ImGui::EndTable();
	}
}

void FSkeletonDetailsPanel::DrawSkeleton()
{
	if (!BeginPropertyTable("Skeleton"))
	{
		return;
	}

	const TArray<FSkeletonBone>& Bones = Editor.GetSkeleton().GetBones();
	int32 Counts[TranslationRetargetingUI::ModeCount] = {};
	for (const FSkeletonBone& Bone : Bones)
	{
		++Counts[static_cast<int32>(Bone.TranslationRetargetingMode)];
	}

	PropertyLabel("Asset Path");
	ImGui::TextWrapped("%s", Editor.GetAssetPath().c_str());
	PropertyLabel("Bones");
	ImGui::Text("%d", Bones.Num());
	for (int32 Index = 0; Index < TranslationRetargetingUI::ModeCount; ++Index)
	{
		PropertyLabel(TranslationRetargetingUI::GetModeName(static_cast<EBoneTranslationRetargetingMode>(Index)));
		ImGui::Text("%d", Counts[Index]);
	}
	ImGui::EndTable();
}

void FSkeletonDetailsPanel::DrawMeshes()
{
	const FString Current = Editor.GetPreviewMeshAssetPath();
	FString Preview;
	for (const FString& Path : Editor.GetMeshPaths())
	{
		if (ImGui::Selectable(Path.c_str(), Path == Current, ImGuiSelectableFlags_AllowDoubleClick))
		{
			if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left))
			{
				Editor.OpenAsset(Path);
			}
			else
			{
				Preview = Path;
			}
		}
		ImGui::SetItemTooltip("Click to preview, double-click to open");
	}
	if (Editor.GetMeshPaths().IsEmpty())
	{
		ImGui::TextWrapped("No skeletal mesh uses this skeleton. Assign it in Asset Details of the Skeletal Mesh Editor.");
	}

	if (!Preview.empty())
	{
		Editor.SetPreviewMesh(Preview);
	}
	if (ImGui::Button("Refresh"))
	{
		Editor.RefreshMeshPaths();
		// 쓰는 메시 없이 연 뒤에 메시를 연결했으면 바로 띄운다
		if (!Editor.GetMesh() && !Editor.GetMeshPaths().IsEmpty())
		{
			Editor.SetPreviewMesh(Editor.GetMeshPaths()[0]);
		}
	}
}
