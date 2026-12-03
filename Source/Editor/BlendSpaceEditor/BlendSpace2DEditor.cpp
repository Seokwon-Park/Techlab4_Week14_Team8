#include "EnginePCH.h"

#include "BlendSpace2DEditor.h"
#include "BlendSpace2DEditorTab.h"
#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceFile.h"
#include "Animation/BlendSpace2D.h"
#include "Animation/AimOffsetBlendSpace.h"
#include "Animation/BlendSpaceFile.h"
#include "Asset/AssetManager.h"
#include "Asset/AssetUtils.h"
#include "Components/SkeletalMeshComponent.h"
#include "Render/SkeletalMesh.h"
#include "UObject/Casts.h"

#include <algorithm>
#include <filesystem>

FBlendSpace2DEditor::FBlendSpace2DEditor(UEditorEngine& InEditorEngine, FEditorManager& InEditorManager,
	const FString& InAssetPath, UBlendSpace2D* InBlendSpace)
	: FSkeletalPreviewEditor(InEditorEngine, InEditorManager, InAssetPath)
	, BlendSpace(InBlendSpace)
	, AimOffset(Cast<UAimOffsetBlendSpace>(InBlendSpace))
{
}

bool FBlendSpace2DEditor::InitializeResources()
{
	if (!BlendSpace)
		return false;

	const FString& PreviewPath = BlendSpace->GetPreviewMeshPath();
	if (PreviewPath.empty())
	{
		HTR_LOG(Warning, "BlendSpace 2D has no preview mesh: {}", GetAssetPath());
		return false;
	}
	const FString FilePath = FAssetUtils::ResolveAssetFilePath(PreviewPath);
	FString Error;
	Mesh = Cast<USkeletalMesh>(UAssetManager::LoadFbxMesh(FilePath.empty() ? PreviewPath : FilePath, Error));
	if (!Mesh)
	{
		HTR_LOG(Warning, "BlendSpace 2D preview mesh failed: {} ({})", PreviewPath, Error);
		return false;
	}
	if (!InitializePreview())
		return false;

	// 미리보기 점은 격자 가운데 아래(속도 0)에서 시작한다.
	const FBlendParameter& AxisX = BlendSpace->GetAxis(0);
	const FBlendParameter& AxisY = BlendSpace->GetAxis(1);
	PreviewInput = FVector2((AxisX.Min + AxisX.Max) * 0.5f, AxisY.Min);
	if (AimOffset)
		PreviewInput = FVector2(0.0f, 0.0f);   // 정면 조준
	MeshComponent->SetAnimation(BlendSpace);
	SetPreviewInput(PreviewInput);
	MeshComponent->Play(true);
	return true;
}

void FBlendSpace2DEditor::ShutdownResources()
{
	if (MeshComponent)
		MeshComponent->Stop();
	FSkeletalPreviewEditor::ShutdownResources();
	BlendSpace = nullptr;
	AimOffset = nullptr;
}

TUniquePtr<IEditorTab> FBlendSpace2DEditor::CreateTab()
{
	return MakeUnique<FBlendSpace2DEditorTab>(*this);
}

void FBlendSpace2DEditor::SetPreviewInput(const FVector2& Value)
{
	PreviewInput = BlendSpace ? BlendSpace->ClampToRange(Value) : Value;
	if (!MeshComponent)
		return;
	MeshComponent->BlendSpaceInput = PreviewInput.X;
	MeshComponent->BlendSpaceInputY = PreviewInput.Y;
	MeshComponent->RefreshAnimationPose();
}

void FBlendSpace2DEditor::NotifyBlendSpaceChanged()
{
	bDirty = true;
	SetPreviewInput(PreviewInput);   // 축 범위가 바뀌었으면 점을 안으로 넣고 포즈를 다시 계산한다
}

bool FBlendSpace2DEditor::Save()
{
	if (!BlendSpace)
		return false;
	const FString FilePath = FAssetUtils::ResolveAssetFilePath(GetAssetPath());
	if (!BlendSpaceFile::Write(FilePath.empty() ? GetAssetPath() : FilePath, *BlendSpace, Message))
		return false;
	bDirty = false;
	Message = "BlendSpace saved.";
	return true;
}

void FBlendSpace2DEditor::DiscardChanges()
{
	// 캐시된 객체를 레벨과 공유하므로 저장하지 않은 편집을 남기지 않는다
	const FString FilePath = FAssetUtils::ResolveAssetFilePath(GetAssetPath());
	FString Error;
	if (!BlendSpace || !BlendSpaceFile::Read(FilePath.empty() ? GetAssetPath() : FilePath, *BlendSpace, Error))
	{
		HTR_LOG(Warning, "Failed to revert BlendSpace: {} ({})", GetAssetPath(), Error);
		return;
	}
	bDirty = false;
}

const TArray<FString>& FBlendSpace2DEditor::GetAnimationPaths()
{
	if (!bAnimationPathsReady)
		RefreshAnimationPaths();
	return AnimationPaths;
}

void FBlendSpace2DEditor::RefreshAnimationPaths()
{
	bAnimationPathsReady = true;
	AnimationPaths.Empty();
	FString FilePath = FAssetUtils::ResolveAssetFilePath(GetAssetPath());
	if (FilePath.empty())
		FilePath = GetAssetPath();
	const std::filesystem::path Directory = std::filesystem::path(FilePath).parent_path();

	// 1D 에디터와 같이 BlendSpace가 있는 폴더의 애니메이션을 보인다.
	std::error_code Error;
	for (std::filesystem::directory_iterator It(Directory, Error), End; !Error && It != End; It.increment(Error))
	{
		if (!It->is_regular_file(Error))
			continue;
		const FString Path = It->path().generic_string();
		if (AnimSequenceFile::IsAnimSequencePath(Path))
			AnimationPaths.Add(FAssetUtils::GetAssetKey(Path));
	}
	std::sort(AnimationPaths.begin(), AnimationPaths.end());
}

UAnimSequence* FBlendSpace2DEditor::LoadCompatibleAnimation(const FString& Path, FString& OutError) const
{
	UAnimSequence* Sequence = UAssetManager::LoadAnimSequence(Path);
	if (!Sequence || !Sequence->GetDataModel())
	{
		OutError = "Failed to load animation.";
		return nullptr;
	}
	if (MeshComponent)
	{
		for (const FBoneAnimationTrack& Track : Sequence->GetDataModel()->GetBoneAnimationTracks())
		{
			if (MeshComponent->FindBoneIndex(Track.Name) < 0)
			{
				OutError = "Animation bones do not match the preview mesh.";
				return nullptr;
			}
		}
	}
	return Sequence;
}
