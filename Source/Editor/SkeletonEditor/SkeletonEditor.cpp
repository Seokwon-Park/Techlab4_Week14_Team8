#include "EnginePCH.h"
#include "SkeletonEditor.h"
#include "SkeletonEditorTab.h"

#include "Animation/AnimSequence.h"
#include "Asset/AssetManager.h"
#include "Asset/AssetUtils.h"
#include "Components/SkeletalMeshComponent.h"
#include "Core/Misc/Paths.h"
#include "Editor/Asset/SkeletonAssetUtils.h"
#include "Editor/AssetEditor/EditorManager.h"
#include "Editor/EditorUI/EditorDialogs.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Render/SkeletalMesh.h"

FSkeletonEditor::FSkeletonEditor(UEditorEngine& InEditorEngine, FEditorManager& InEditorManager, const FString& InAssetPath,
	USkeleton& InSkeleton, USkeletalMesh* InPreviewMesh)
	: FSkeletalPreviewEditor(InEditorEngine, InEditorManager, InAssetPath)
	, Skeleton(InSkeleton)
	, InitialMesh(InPreviewMesh)
{
}

bool FSkeletonEditor::InitializeResources()
{
	// 쓰는 메시가 없어도 열려야 하므로 InitializePreview 대신 빈 프리뷰 씬부터 만든다
	if (!FAssetEditor::InitializeResources())
	{
		return false;
	}

	RefreshMeshPaths();
	if (InitialMesh && InitialMesh->GetSkeleton() == &Skeleton)
	{
		SetPreviewMesh(InitialMesh);
	}
	else if (!MeshPaths.IsEmpty())
	{
		// 스켈레톤을 만든 메시(이름이 같은 메시)를 먼저 띄운다
		FString Path = MeshPaths[0];
		for (const FString& Candidate : MeshPaths)
		{
			if (SkeletonFile::GetDefaultPath(Candidate) == Skeleton.GetAssetPath())
			{
				Path = Candidate;
			}
		}
		SetPreviewMesh(Path);
	}
	return true;
}

void FSkeletonEditor::ShutdownResources()
{
	if (MeshComponent)
	{
		MeshComponent->Stop();
	}
	PreviewAnimation = nullptr;
	FSkeletalPreviewEditor::ShutdownResources();
}

TUniquePtr<IEditorTab> FSkeletonEditor::CreateTab()
{
	return MakeUnique<FSkeletonEditorTab>(*this);
}

FString FSkeletonEditor::GetPreviewMeshAssetPath() const
{
	return Mesh ? Mesh->GetPath() : FString();
}

FString FSkeletonEditor::GetPreferredAnimationPath() const
{
	return PreviewAnimation ? PreviewAnimation->GetAssetPath() : FString();
}

void FSkeletonEditor::DrawViewportOverlay(const ImVec2& ViewMin, const ImVec2& ViewMax)
{
	ImDrawList* DrawList = ImGui::GetWindowDrawList();
	if (!Mesh)
	{
		const char* Text = "No skeletal mesh uses this skeleton.";
		const ImVec2 Size = ImGui::CalcTextSize(Text);
		DrawList->AddText(ImVec2((ViewMin.x + ViewMax.x - Size.x) * 0.5f, (ViewMin.y + ViewMax.y - Size.y) * 0.5f),
			EditorColor::TextSecondary, Text);
		return;
	}

	const FString Text = PreviewAnimation
		? "Previewing Animation " + FPaths::ToUtf8(FPaths::FromUtf8(PreviewAnimation->GetAssetPath()).filename())
		: FString("Previewing Reference Pose");
	const ImVec2 Pos(ViewMin.x + EditorStyle::Scale(10.0f), ViewMin.y + EditorStyle::Scale(42.0f));
	DrawList->AddText(ImVec2(Pos.x + 1.0f, Pos.y + 1.0f), IM_COL32(0, 0, 0, 200), Text.c_str());
	DrawList->AddText(Pos, IM_COL32(230, 230, 230, 255), Text.c_str());
}

bool FSkeletonEditor::Save()
{
	FString Error;
	if (!SkeletonAssetUtils::SaveSkeleton(Skeleton, Error))
	{
		HTR_LOG(Error, "{}", Error);
		EditorDialogs::ShowMessage(EEditorDialogType::Error, "Save Skeleton", Error);
		return false;
	}
	return true;
}

void FSkeletonEditor::DiscardChanges()
{
	FString Error;
	if (!SkeletonAssetUtils::RevertSkeleton(Skeleton, Error))
	{
		HTR_LOG(Warning, "Failed to revert skeleton: {}", Error);
		return;
	}
	UndoStack.Empty();
	RedoStack.Empty();
	if (!Skeleton.GetBones().IsValidIndex(SelectedSkeletonBone))
	{
		SelectSkeletonBone(-1);
	}
	RefreshPreviewPose();
}

void FSkeletonEditor::SelectSkeletonBone(int32 SkeletonBone)
{
	const bool bValid = Skeleton.GetBones().IsValidIndex(SkeletonBone);
	SelectBone(bValid && Mesh ? Mesh->FindBoneIndex(Skeleton.GetBones()[SkeletonBone].Name) : -1);
	// 화면의 메시에 없는 본도 고를 수 있으므로 OnBoneSelected가 정한 값을 덮는다
	SelectedSkeletonBone = bValid ? SkeletonBone : -1;
}

void FSkeletonEditor::OnBoneSelected()
{
	SelectedSkeletonBone = Mesh && SelectedBoneIndex >= 0
		? Skeleton.FindBoneIndex(Mesh->GetRefSkeleton()[SelectedBoneIndex].Name)
		: -1;
}

bool FSkeletonEditor::IsBoneInPreviewMesh(int32 SkeletonBone) const
{
	return !Mesh || Mesh->FindBoneIndex(Skeleton.GetBones()[SkeletonBone].Name) >= 0;
}

FSkeletonEditor::FModes FSkeletonEditor::CaptureModes() const
{
	FModes Modes;
	Modes.Reserve(Skeleton.GetBones().Num());
	for (const FSkeletonBone& Bone : Skeleton.GetBones())
	{
		Modes.Add(Bone.TranslationRetargetingMode);
	}
	return Modes;
}

void FSkeletonEditor::SetRetargetingMode(int32 SkeletonBone, EBoneTranslationRetargetingMode Mode, bool bChildrenToo)
{
	FModes Before = CaptureModes();
	Skeleton.SetBoneTranslationRetargetingMode(SkeletonBone, Mode, bChildrenToo);

	bool bChanged = false;
	for (int32 Index = 0; Index < Before.Num(); ++Index)
	{
		bChanged |= Before[Index] != Skeleton.GetBones()[Index].TranslationRetargetingMode;
	}
	if (!bChanged)
	{
		return;
	}

	UndoStack.Add(std::move(Before));
	if (UndoStack.Num() > 50)
	{
		UndoStack.RemoveAt(0);
	}
	RedoStack.Empty();
	RefreshPreviewPose();
}

void FSkeletonEditor::RestoreModes(TArray<FModes>& From, TArray<FModes>& To)
{
	if (From.IsEmpty())
	{
		return;
	}

	To.Add(CaptureModes());
	const FModes Modes = std::move(From[From.Num() - 1]);
	From.RemoveAt(From.Num() - 1);

	// 본은 뒤에 덧붙기만 하므로 그 사이 본이 늘었어도 앞쪽 인덱스는 그대로다
	const int32 Count = FMath::Min(Modes.Num(), Skeleton.GetBones().Num());
	for (int32 Index = 0; Index < Count; ++Index)
	{
		Skeleton.SetBoneTranslationRetargetingMode(Index, Modes[Index], false);
	}
	RefreshPreviewPose();
}

void FSkeletonEditor::RefreshPreviewPose()
{
	// 재생이 멈춰 있어도 바뀐 리타게팅이 바로 보이게 한다
	if (MeshComponent && PreviewAnimation)
	{
		MeshComponent->RefreshAnimationPose();
	}
}

void FSkeletonEditor::RefreshMeshPaths()
{
	MeshPaths = SkeletonAssetUtils::FindMeshesForSkeleton(Skeleton);
}

void FSkeletonEditor::SetPreviewMesh(const FString& MeshPath)
{
	const FString FilePath = FAssetUtils::ResolveAssetFilePath(MeshPath);
	FString Error;
	USkeletalMesh* NewMesh = Cast<USkeletalMesh>(UAssetManager::LoadFbxMesh(FilePath.empty() ? MeshPath : FilePath, Error));
	if (!NewMesh)
	{
		HTR_LOG(Warning, "Skeleton preview mesh failed: {} ({})", MeshPath, Error);
		return;
	}
	SetPreviewMesh(NewMesh);
}

void FSkeletonEditor::SetPreviewMesh(USkeletalMesh* InMesh)
{
	if (!InMesh || InMesh == Mesh || InMesh->GetSkeleton() != &Skeleton)
	{
		return;
	}

	const int32 PreviousBone = SelectedSkeletonBone;
	UAnimSequence* PreviousAnimation = PreviewAnimation;
	SetPreviewAnimation(nullptr);
	if (!ShowPreviewMesh(InMesh))
	{
		HTR_LOG(Warning, "Skeleton preview mesh has no geometry: {}", InMesh->GetPath());
	}
	SetPreviewAnimation(PreviousAnimation);
	SelectSkeletonBone(PreviousBone);
}

void FSkeletonEditor::SetPreviewAnimation(UAnimSequence* InAnimation)
{
	PreviewAnimation = MeshComponent ? InAnimation : nullptr;
	if (MeshComponent)
	{
		MeshComponent->PlayAnimation(PreviewAnimation, true);
	}
}

void FSkeletonEditor::OpenAsset(const FString& Path)
{
	if (!Path.empty())
	{
		EditorManager.OpenEditor(Path);
	}
}
