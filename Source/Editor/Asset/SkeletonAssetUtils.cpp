#include "EnginePCH.h"
#include "Editor/Asset/SkeletonAssetUtils.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceFile.h"
#include "Animation/Skeleton.h"
#include "Asset/AssetManager.h"
#include "Asset/AssetUtils.h"
#include "Asset/FbxImporter/FbxMeshBake.h"
#include "Core/Misc/Paths.h"
#include "Render/SkeletalMesh.h"

#include <algorithm>
#include <filesystem>

namespace
{
	template <typename TPredicate>
	TArray<FString> FindContentFiles(TPredicate&& Predicate)
	{
		TArray<FString> Paths;
		std::error_code Error;
		for (std::filesystem::recursive_directory_iterator It(FPaths::ProjectContentDir(),
			std::filesystem::directory_options::skip_permission_denied, Error), End; !Error && It != End; It.increment(Error))
		{
			std::error_code FileError;
			if (!It->is_regular_file(FileError))
			{
				continue;
			}
			const FString Path = FPaths::ToUtf8(It->path());
			if (Predicate(Path))
			{
				Paths.Add(FAssetUtils::GetAssetKey(Path));
			}
		}
		std::sort(Paths.begin(), Paths.end());
		return Paths;
	}
}

TArray<FString> SkeletonAssetUtils::FindSkeletonPaths()
{
	return FindContentFiles(SkeletonFile::IsSkeletonPath);
}

bool SkeletonAssetUtils::IsAnimationForMesh(const UAnimSequence& Sequence, const USkeletalMesh& Mesh)
{
	return (Mesh.GetSkeleton() && Sequence.GetSkeleton() == Mesh.GetSkeleton())
		|| FAssetUtils::GetAssetKey(Sequence.GetPreviewMeshPath()) == FAssetUtils::GetAssetKey(Mesh.GetPath());
}

TArray<FString> SkeletonAssetUtils::FindAnimationsForMesh(const USkeletalMesh& Mesh)
{
	const std::filesystem::path MeshFolder = FPaths::FromUtf8(FAssetUtils::GetAssetKey(Mesh.GetPath())).parent_path();
	return FindContentFiles([&Mesh, &MeshFolder](const FString& Path)
	{
		if (!AnimSequenceFile::IsAnimSequencePath(Path))
		{
			return false;
		}
		if (FPaths::FromUtf8(FAssetUtils::GetAssetKey(Path)).parent_path() == MeshFolder)
		{
			return true;
		}
		const UAnimSequence* Sequence = UAssetManager::LoadAnimSequence(FAssetUtils::GetAssetKey(Path));
		return Sequence && IsAnimationForMesh(*Sequence, Mesh);
	});
}

TArray<FString> SkeletonAssetUtils::FindMeshesForSkeleton(const USkeleton& Skeleton)
{
	return FindContentFiles([&Skeleton](const FString& Path)
	{
		if (!FFbxMeshBake::IsSkeletalMeshFile(Path))
		{
			return false;
		}
		FString Error;
		const USkeletalMesh* Mesh = Cast<USkeletalMesh>(UAssetManager::LoadFbxMesh(Path, Error));
		return Mesh && Mesh->GetSkeleton() == &Skeleton;
	});
}

bool SkeletonAssetUtils::SaveSkeleton(USkeleton& Skeleton, FString& OutError)
{
	if (!SkeletonFile::Write(FPaths::FromUtf8(FAssetUtils::ResolveAssetFilePath(Skeleton.GetAssetPath())), Skeleton, OutError))
	{
		return false;
	}
	Skeleton.SetDirty(false);
	HTR_LOG(Info, "Skeleton saved: {}", Skeleton.GetAssetPath());
	return true;
}

bool SkeletonAssetUtils::RevertSkeleton(USkeleton& Skeleton, FString& OutError)
{
	return SkeletonFile::Read(FPaths::FromUtf8(FAssetUtils::ResolveAssetFilePath(Skeleton.GetAssetPath())), Skeleton, OutError);
}

bool SkeletonAssetUtils::CreateSkeleton(USkeletalMesh& Mesh, FString& OutError)
{
	const FString Path = FAssetUtils::ResolveAssetFilePath(SkeletonFile::GetDefaultPath(Mesh.GetPath()));
	if (Path.empty())
	{
		OutError = "This mesh has no .fbx.bin file.";
		return false;
	}
	std::error_code Error;
	if (std::filesystem::exists(FPaths::FromUtf8(Path), Error))
	{
		OutError = "Skeleton file already exists: " + Path;
		return false;
	}

	const std::unique_ptr<USkeleton> Skeleton(NewObject<USkeleton>());
	if (!Skeleton->MergeBones(Mesh.GetRefSkeleton(), OutError)
		|| !SkeletonFile::Write(FPaths::FromUtf8(Path), *Skeleton, OutError))
	{
		return false;
	}
	if (!Mesh.GetSkeletonPath().empty())
	{
		// 저장된 연결의 파일이 사라진 메시는 새 스켈레톤으로 연결을 고친다
		return AssignSkeleton(Mesh, FAssetUtils::GetAssetKey(Path), OutError);
	}
	UAssetManager::RelinkSkeletons();
	return true;
}

bool SkeletonAssetUtils::AssignSkeleton(USkeletalMesh& Mesh, const FString& SkeletonPath, FString& OutError)
{
	USkeleton* Skeleton = UAssetManager::LoadSkeleton(SkeletonPath);
	if (!Skeleton)
	{
		OutError = "Cannot load skeleton: " + SkeletonPath;
		return false;
	}

	const FString MeshFile = FAssetUtils::ResolveAssetFilePath(Mesh.GetPath());
	FFbxBakedMesh Baked;
	if (!FFbxMeshBake::Read(MeshFile, Baked, OutError))
	{
		return false;
	}
	if (Baked.Kind != EFbxMeshKind::Skeletal)
	{
		OutError = "Not a skeletal mesh file: " + MeshFile;
		return false;
	}

	// 스켈레톤 파일을 먼저 쓴다. 메시 저장이 실패해도 스켈레톤에는 쓰지 않는 본이 늘어날 뿐이다
	if (!Skeleton->MergeBones(Mesh.GetRefSkeleton(), OutError))
	{
		return false;
	}
	if (Skeleton->IsDirty() && !SaveSkeleton(*Skeleton, OutError))
	{
		return false;
	}

	Baked.SkeletalMesh.SkeletonPath = Skeleton->GetAssetPath();
	if (!FFbxMeshBake::WriteAtomically(MeshFile, Baked, OutError))
	{
		return false;
	}
	Mesh.SetSkeletonPath(Skeleton->GetAssetPath());
	Mesh.ResolveSkeleton();
	return true;
}
