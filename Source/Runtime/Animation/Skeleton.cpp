#include "EnginePCH.h"
#include "Animation/Skeleton.h"
#include "Asset/AssetUtils.h"
#include "Core/Misc/Paths.h"
#include "Render/SkeletalMeshData.h"

#include <Windows.h>
#include <cctype>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace
{
	constexpr int32 FileVersion = 1;
	constexpr std::streamoff MaxFileSize = 16 * 1024 * 1024;
	constexpr const char* ModeNames[] = { "Animation", "Skeleton", "AnimationScaled" };

	EBoneTranslationRetargetingMode ParseMode(const FString& Name)
	{
		for (int32 Index = 0; Index < static_cast<int32>(std::size(ModeNames)); ++Index)
		{
			if (Name == ModeNames[Index])
			{
				return static_cast<EBoneTranslationRetargetingMode>(Index);
			}
		}
		throw std::runtime_error("unknown translation retargeting mode: " + Name);
	}

	bool EndsWithIgnoreCase(const FString& Text, const FString& Suffix)
	{
		if (Text.size() < Suffix.size())
		{
			return false;
		}
		return std::equal(Suffix.begin(), Suffix.end(), Text.end() - Suffix.size(), [](char A, char B)
		{
			return std::tolower(static_cast<unsigned char>(A)) == std::tolower(static_cast<unsigned char>(B));
		});
	}

	bool FileExists(const FString& Path)
	{
		const FString FilePath = FAssetUtils::ResolveAssetFilePath(Path);
		std::error_code Error;
		return !FilePath.empty() && std::filesystem::is_regular_file(FPaths::FromUtf8(FilePath), Error);
	}
}

int32 USkeleton::FindBoneIndex(const FString& Name) const
{
	const int32* Found = BoneIndexMap.Find(Name);
	return Found ? *Found : -1;
}

bool USkeleton::CanMergeBones(const TArray<FBoneInfo>& MeshBones, FString& OutReason) const
{
	OutReason.clear();
	if (Bones.IsEmpty())
	{
		return true;
	}

	for (const FBoneInfo& Bone : MeshBones)
	{
		const int32 Existing = FindBoneIndex(Bone.Name);
		const FString ParentName = Bone.ParentIndex >= 0 ? MeshBones[Bone.ParentIndex].Name : FString();
		if (Existing < 0)
		{
			if (Bone.ParentIndex < 0)
			{
				OutReason = "Root bone '" + Bone.Name + "' is not in the skeleton.";
				return false;
			}
			continue;
		}

		const int32 ExistingParent = Bones[Existing].ParentIndex;
		const FString ExistingParentName = ExistingParent >= 0 ? Bones[ExistingParent].Name : FString();
		if (ParentName != ExistingParentName)
		{
			OutReason = "Bone '" + Bone.Name + "' has a different parent: mesh '" + (ParentName.empty() ? "(root)" : ParentName)
				+ "', skeleton '" + (ExistingParentName.empty() ? "(root)" : ExistingParentName) + "'.";
			return false;
		}
	}
	return true;
}

bool USkeleton::MergeBones(const TArray<FBoneInfo>& MeshBones, FString& OutReason)
{
	if (!CanMergeBones(MeshBones, OutReason))
	{
		return false;
	}

	for (const FBoneInfo& MeshBone : MeshBones)
	{
		if (BoneIndexMap.Contains(MeshBone.Name))
		{
			continue;
		}
		FSkeletonBone Bone;
		Bone.Name = MeshBone.Name;
		// 부모가 항상 앞에 있으므로 이때는 이미 들어 있다
		Bone.ParentIndex = MeshBone.ParentIndex >= 0 ? FindBoneIndex(MeshBones[MeshBone.ParentIndex].Name) : -1;
		Bone.RefPose = MeshBone.LocalBindPose;
		BoneIndexMap.Add(Bone.Name, Bones.Num());
		Bones.Add(std::move(Bone));
		bDirty = true;
	}
	return true;
}

void USkeleton::SetBoneTranslationRetargetingMode(int32 BoneIndex, EBoneTranslationRetargetingMode Mode, bool bChildrenToo)
{
	if (!Bones.IsValidIndex(BoneIndex))
	{
		return;
	}

	TArray<uint8> Selected;
	Selected.SetNum(Bones.Num());
	for (int32 Index = BoneIndex; Index < Bones.Num(); ++Index)
	{
		const int32 Parent = Bones[Index].ParentIndex;
		Selected[Index] = Index == BoneIndex || (bChildrenToo && Parent >= BoneIndex && Selected[Parent]);
		if (Selected[Index] && Bones[Index].TranslationRetargetingMode != Mode)
		{
			Bones[Index].TranslationRetargetingMode = Mode;
			bDirty = true;
		}
	}
}

bool USkeleton::SetBones(TArray<FSkeletonBone> InBones, FString& OutError)
{
	TMap<FString, int32> NewMap;
	for (int32 Index = 0; Index < InBones.Num(); ++Index)
	{
		const FSkeletonBone& Bone = InBones[Index];
		if (Bone.Name.empty() || NewMap.Contains(Bone.Name) || Bone.ParentIndex < -1 || Bone.ParentIndex >= Index)
		{
			OutError = "Skeleton: invalid bone '" + Bone.Name + "' at index " + std::to_string(Index);
			return false;
		}
		NewMap.Add(Bone.Name, Index);
	}
	Bones = std::move(InBones);
	BoneIndexMap = std::move(NewMap);
	return true;
}

bool SkeletonFile::Read(const std::filesystem::path& Path, USkeleton& Skeleton, FString& OutError)
{
	OutError.clear();
	try
	{
		std::ifstream File(Path, std::ios::binary | std::ios::ate);
		const std::streamoff Size = File ? static_cast<std::streamoff>(File.tellg()) : 0;
		if (Size <= 0 || Size > MaxFileSize)
		{
			OutError = "Skeleton: cannot open file or invalid size";
			return false;
		}
		File.seekg(0);

		const json Root = json::parse(File);
		if (Root.at("Version").get<int32>() != FileVersion)
		{
			OutError = "Skeleton: unsupported version";
			return false;
		}

		auto ReadFloats = [](const json& Values, float* Out, size_t Count)
		{
			if (!Values.is_array() || Values.size() != Count)
			{
				throw std::runtime_error("wrong number of components");
			}
			for (size_t Index = 0; Index < Count; ++Index)
			{
				Out[Index] = Values[Index].get<float>();
				if (!std::isfinite(Out[Index]))
				{
					throw std::runtime_error("non-finite number");
				}
			}
		};

		TArray<FSkeletonBone> Bones;
		for (const json& Item : Root.at("Bones"))
		{
			FSkeletonBone Bone;
			Bone.Name = Item.at("Name").get<FString>();
			Bone.ParentIndex = Item.at("Parent").get<int32>();
			ReadFloats(Item.at("Location"), Bone.RefPose.Location.V, 3);
			ReadFloats(Item.at("Rotation"), Bone.RefPose.Rotation.V, 4);
			ReadFloats(Item.at("Scale"), Bone.RefPose.Scale.V, 3);
			Bone.TranslationRetargetingMode = ParseMode(Item.at("TranslationRetargeting").get<FString>());
			Bones.Add(std::move(Bone));
		}
		if (Bones.IsEmpty())
		{
			OutError = "Skeleton: no bones";
			return false;
		}
		if (!Skeleton.SetBones(std::move(Bones), OutError))
		{
			return false;
		}
		Skeleton.SetAssetPath(FAssetUtils::GetAssetKey(FPaths::ToUtf8(Path)));
		Skeleton.SetDirty(false);
		return true;
	}
	catch (const std::exception& Error)
	{
		OutError = FString("Skeleton: ") + Error.what();
		return false;
	}
}

bool SkeletonFile::Write(const std::filesystem::path& Path, const USkeleton& Skeleton, FString& OutError)
{
	OutError.clear();
	FString Text;
	try
	{
		json Bones = json::array();
		for (const FSkeletonBone& Bone : Skeleton.GetBones())
		{
			const FTransform& Pose = Bone.RefPose;
			Bones.push_back({
				{ "Name", Bone.Name },
				{ "Parent", Bone.ParentIndex },
				{ "Location", { Pose.Location.X, Pose.Location.Y, Pose.Location.Z } },
				{ "Rotation", { Pose.Rotation.X, Pose.Rotation.Y, Pose.Rotation.Z, Pose.Rotation.W } },
				{ "Scale", { Pose.Scale.X, Pose.Scale.Y, Pose.Scale.Z } },
				{ "TranslationRetargeting", ModeNames[static_cast<int32>(Bone.TranslationRetargetingMode)] },
			});
		}
		json Root;
		Root["Version"] = FileVersion;
		Root["Bones"] = std::move(Bones);
		Text = Root.dump(1, '\t');   // 본 이름이 UTF-8이 아니면 여기서 던진다
	}
	catch (const std::exception& Error)
	{
		OutError = FString("Skeleton: ") + Error.what();
		return false;
	}

	std::filesystem::path Temporary = Path;
	Temporary += L".tmp." + std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
	std::ofstream File(Temporary, std::ios::binary | std::ios::trunc);
	File.write(Text.data(), static_cast<std::streamsize>(Text.size()));
	File.close();
	if (!File || !MoveFileExW(Temporary.c_str(), Path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
	{
		std::error_code Ignored;
		std::filesystem::remove(Temporary, Ignored);
		OutError = "Skeleton: cannot write file: " + FPaths::ToUtf8(Path);
		return false;
	}
	return true;
}

bool SkeletonFile::IsSkeletonPath(const FString& Path)
{
	return EndsWithIgnoreCase(Path, ".skeleton");
}

FString SkeletonFile::GetDefaultPath(const FString& MeshPath)
{
	const FString MeshExtension = ".fbx.bin";
	return EndsWithIgnoreCase(MeshPath, MeshExtension)
		? MeshPath.substr(0, MeshPath.size() - MeshExtension.size()) + ".skeleton"
		: FString();
}

FString SkeletonFile::Resolve(const FString& StoredPath, const FString& MeshPath, const FString& OwnerPath)
{
	const FString Path = StoredPath.empty() ? GetDefaultPath(MeshPath) : StoredPath;
	if (Path.empty())
	{
		return FString();
	}
	if (FileExists(Path))
	{
		return FAssetUtils::GetAssetKey(Path);
	}

	const FString OwnerFile = FAssetUtils::ResolveAssetFilePath(OwnerPath);
	if (OwnerFile.empty())
	{
		return FString();
	}
	const FString Sibling = FPaths::ToUtf8(FPaths::FromUtf8(OwnerFile).parent_path() / FPaths::FromUtf8(Path).filename());
	return FileExists(Sibling) ? FAssetUtils::GetAssetKey(Sibling) : FString();
}
