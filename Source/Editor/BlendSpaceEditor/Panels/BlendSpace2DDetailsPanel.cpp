#include "EnginePCH.h"
#include "BlendSpace2DDetailsPanel.h"

#include <cstring>
#include <filesystem>

#include "Animation/AnimSequence.h"
#include "Animation/AnimSingleNodeInstance.h"
#include "Animation/BlendSpace2D.h"
#include "Animation/AimOffsetBlendSpace.h"
#include "Components/SkeletalMeshComponent.h"
#include "Editor/EditorUI/EditorStyle.h"

namespace
{
	FString FileName(const FString& Path) { return std::filesystem::path(Path).filename().string(); }

	FString AnimationName(const UAnimSequence* Animation)
	{
		return Animation ? FileName(Animation->GetAssetPath()) : FString("(missing)");
	}
}

void FBlendSpace2DDetailsPanel::DrawContent()
{
	UBlendSpace2D* BlendSpace = Editor.GetBlendSpace();
	if (!BlendSpace)
		return;

	ImGui::BeginDisabled(!Editor.IsDirty());
	if (ImGui::Button("Save"))
		Editor.Save();
	ImGui::EndDisabled();
	ImGui::SameLine();
	ImGui::TextDisabled(Editor.IsDirty() ? "Unsaved changes (Ctrl+S)" : "Saved");
	if (!Editor.GetMessage().empty())
		ImGui::TextWrapped("%s", Editor.GetMessage().c_str());

	if (Editor.GetAimOffset() && ImGui::CollapsingHeader("Aim Offset", ImGuiTreeNodeFlags_DefaultOpen))
		DrawAimOffset();
	if (ImGui::CollapsingHeader("Axis Settings", ImGuiTreeNodeFlags_DefaultOpen))
	{
		DrawAxis(0);
		DrawAxis(1);
	}
	if (ImGui::CollapsingHeader("Blend Samples", ImGuiTreeNodeFlags_DefaultOpen))
		DrawSamples();
	if (!SampleMessage.empty())
		ImGui::TextWrapped("%s", SampleMessage.c_str());
	if (ImGui::CollapsingHeader("Preview", ImGuiTreeNodeFlags_DefaultOpen))
		DrawPreview();
}

bool FBlendSpace2DDetailsPanel::DrawPoseSelector(const char* Label, const char* NoneLabel, UAnimSequence* Current, UAnimSequence*& OutAnimation)
{
	bool bChanged = false;
	if (!ImGui::BeginCombo(Label, Current ? AnimationName(Current).c_str() : NoneLabel))
		return false;
	if (ImGui::Selectable(NoneLabel, !Current) && Current)
	{
		OutAnimation = nullptr;
		bChanged = true;
	}
	for (const FString& Path : Editor.GetAnimationPaths())
	{
		if (!ImGui::Selectable(FileName(Path).c_str(), Current && Current->GetAssetPath() == Path))
			continue;
		SampleMessage.clear();
		if (UAnimSequence* Sequence = Editor.LoadCompatibleAnimation(Path, SampleMessage))
		{
			OutAnimation = Sequence;
			bChanged = true;
		}
	}
	ImGui::EndCombo();
	return bChanged;
}

void FBlendSpace2DDetailsPanel::DrawAimOffset()
{
	UAimOffsetBlendSpace* AimOffset = Editor.GetAimOffset();
	UAnimSequence* Picked = nullptr;
	if (DrawPoseSelector("Base Pose", "Sample at (0, 0)", AimOffset->GetBasePoseOverride(), Picked))
	{
		AimOffset->SetBasePose(Picked);
		Editor.NotifyBlendSpaceChanged();
	}
	ImGui::SetItemTooltip("Straight-ahead aim pose. Each sample adds its difference from the first frame of this pose.");
	if (!AimOffset->GetBasePose())
		ImGui::TextColored(ImVec4(1.0f, 0.75f, 0.3f, 1.0f), "Choose a Base Pose or place a sample at (0, 0).");

	if (DrawPoseSelector("Preview Base Pose", "Same as Base Pose", AimOffset->GetPreviewBasePoseOverride(), Picked))
	{
		AimOffset->SetPreviewBasePose(Picked);
		Editor.NotifyBlendSpaceChanged();
	}
	ImGui::SetItemTooltip("Animation under the aim in this preview only. In game the Aim Offset node's pose input is used.");
}

void FBlendSpace2DDetailsPanel::DrawAxis(int32 Axis)
{
	UBlendSpace2D* BlendSpace = Editor.GetBlendSpace();
	FBlendParameter P = BlendSpace->GetAxis(Axis);
	ImGui::PushID(Axis);
	ImGui::SeparatorText(Axis == 0 ? "Horizontal Axis (X)" : "Vertical Axis (Y)");

	// 값이 바뀌는 대로 반영한다 (샘플이 수십 개라 삼각형을 매번 다시 만들어도 가볍다).
	bool bChanged = false;
	char Name[64];
	strncpy_s(Name, sizeof(Name), P.DisplayName.c_str(), _TRUNCATE);
	if (ImGui::InputText("Name", Name, sizeof(Name)))
	{
		P.DisplayName = Name;
		bChanged = true;
	}
	bChanged |= ImGui::DragFloat("Minimum", &P.Min, 1.0f, -100000.0f, P.Max - 0.01f);
	bChanged |= ImGui::DragFloat("Maximum", &P.Max, 1.0f, P.Min + 0.01f, 100000.0f);
	bChanged |= ImGui::SliderInt("Grid Divisions", &P.GridNum, 1, 16);
	bChanged |= EditorStyle::Checkbox("Snap to Grid", &P.bSnapToGrid);
	ImGui::SetItemTooltip("Samples dragged on the grid snap to grid points");
	if (bChanged)
	{
		BlendSpace->SetAxis(Axis, P);
		Editor.NotifyBlendSpaceChanged();
	}
	ImGui::PopID();
}

void FBlendSpace2DDetailsPanel::DrawSamples()
{
	UBlendSpace2D* BlendSpace = Editor.GetBlendSpace();
	const TArray<FBlendSample>& Samples = BlendSpace->GetSampleData();
	ImGui::Text("%d samples, %d triangles", Samples.Num(), BlendSpace->GetTriangles().Num());

	int32 RemoveIndex = -1;
	if (ImGui::BeginTable("##Samples", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH | ImGuiTableFlags_SizingStretchProp))
	{
		ImGui::TableSetupColumn("Animation", ImGuiTableColumnFlags_WidthStretch, 1.0f);
		ImGui::TableSetupColumn("X, Y", ImGuiTableColumnFlags_WidthFixed, ImGui::CalcTextSize("-000.0, -000.0").x);
		ImGui::TableSetupColumn("##Remove", ImGuiTableColumnFlags_WidthFixed, 22.0f);
		ImGui::TableHeadersRow();
		for (int32 Index = 0; Index < Samples.Num(); ++Index)
		{
			ImGui::PushID(Index);
			ImGui::TableNextRow();
			ImGui::TableNextColumn();
			if (ImGui::Selectable(AnimationName(Samples[Index].Animation).c_str(), Editor.GetSelectedSample() == Index, ImGuiSelectableFlags_SpanAllColumns | ImGuiSelectableFlags_AllowOverlap))
				Editor.SelectSample(Index);
			ImGui::TableNextColumn();
			ImGui::Text("%.1f, %.1f", Samples[Index].SampleValue.X, Samples[Index].SampleValue.Y);
			ImGui::TableNextColumn();
			if (ImGui::SmallButton("x"))
				RemoveIndex = Index;
			ImGui::SetItemTooltip("Delete sample");
			ImGui::PopID();
		}
		ImGui::EndTable();
	}
	if (RemoveIndex >= 0)
	{
		BlendSpace->RemoveSample(RemoveIndex);
		Editor.SelectSample(-1);
		Editor.NotifyBlendSpaceChanged();
	}

	// 고른 샘플: 자리와 애니메이션
	const int32 Selected = Editor.GetSelectedSample();
	if (Selected < 0 || Selected >= Samples.Num())
		return;
	ImGui::SeparatorText("Selected Sample");
	float Value[2] = { Samples[Selected].SampleValue.X, Samples[Selected].SampleValue.Y };
	ImGui::DragFloat2("Value (X, Y)", Value, 0.5f);
	if (ImGui::IsItemDeactivatedAfterEdit())
	{
		if (BlendSpace->SetSampleValue(Selected, BlendSpace->ClampToRange(FVector2(Value[0], Value[1]))))
			Editor.NotifyBlendSpaceChanged();
		else
			SampleMessage = "Another sample is already at that position.";
	}
	const TArray<FString>& Paths = Editor.GetAnimationPaths();
	if (ImGui::BeginCombo("Animation", AnimationName(Samples[Selected].Animation).c_str()))
	{
		for (const FString& Path : Paths)
		{
			const bool bCurrent = Samples[Selected].Animation && Samples[Selected].Animation->GetAssetPath() == Path;
			if (!ImGui::Selectable(FileName(Path).c_str(), bCurrent))
				continue;
			FString Error;
			if (UAnimSequence* Sequence = Editor.LoadCompatibleAnimation(Path, Error))
			{
				BlendSpace->SetSampleAnimation(Selected, Sequence);
				Editor.NotifyBlendSpaceChanged();
			}
			else
			{
				SampleMessage = Error;
			}
		}
		ImGui::EndCombo();
	}
	if (ImGui::Button("Move Preview to Sample"))
		Editor.SetPreviewInput(FVector2(Samples[Selected].SampleValue.X, Samples[Selected].SampleValue.Y));
}

void FBlendSpace2DDetailsPanel::DrawPreview()
{
	UBlendSpace2D* BlendSpace = Editor.GetBlendSpace();
	FVector2 Input = Editor.GetPreviewInput();
	float Value[2] = { Input.X, Input.Y };
	const FString Label = BlendSpace->GetAxis(0).DisplayName + ", " + BlendSpace->GetAxis(1).DisplayName;
	if (ImGui::DragFloat2(Label.c_str(), Value, 0.5f))
		Editor.SetPreviewInput(FVector2(Value[0], Value[1]));

	// 지금 섞이는 샘플과 가중치
	TArray<FBlendSampleWeight> Weights;
	BlendSpace->GetSampleWeights(Editor.GetPreviewInput(), Weights);
	for (const FBlendSampleWeight& W : Weights)
	{
		ImGui::ProgressBar(W.Weight, ImVec2(80.0f, 0.0f));
		ImGui::SameLine();
		ImGui::TextUnformatted(AnimationName(W.Animation).c_str());
	}
	if (Weights.IsEmpty())
		ImGui::TextDisabled("No samples to blend");

	USkeletalMeshComponent* Component = Editor.GetMeshComponent();
	UAnimSingleNodeInstance* Instance = Component ? Component->GetSingleNodeInstance() : nullptr;
	if (!Instance)
		return;
	ImGui::SeparatorText("Playback");
	if (EditorStyle::Checkbox("Loop", &bLoop))
		Instance->SetLooping(bLoop);
	ImGui::SameLine();
	if (ImGui::Button(Component->IsPlaying() ? "Pause" : "Play"))
	{
		if (Component->IsPlaying())
			Component->Stop();
		else
			Component->Play(bLoop);
	}
	float Rate = Instance->GetPlayRate();
	if (ImGui::SliderFloat("Play Rate", &Rate, -2.0f, 2.0f))
		Instance->SetPlayRate(Rate);
	const float Length = Instance->GetLength();
	float Time = Instance->GetCurrentTime();
	if (Length > 0.0f && ImGui::SliderFloat("Time", &Time, 0.0f, Length))
	{
		Component->Stop();
		Instance->SetPosition(Time);
		Component->RefreshAnimationPose();
	}
	ImGui::Text("%.3f / %.3f s (blended length)", Instance->GetCurrentTime(), Length);

}
