#pragma once

#include "Containers/Array.h"
#include "Containers/Map.h"
#include "Core/EngineString.h"
#include "Math/Transform.h"
#include "UObject/Object.h"
#include <filesystem>
#include "Skeleton.generated.h"

struct FBoneInfo;

// 애니메이션 본의 이동값을 어디서 가져올지. 회전과 스케일은 항상 애니메이션 값을 쓴다. (Unreal EBoneTranslationRetargetingMode)
UENUM()
enum class EBoneTranslationRetargetingMode : uint8
{
	Animation,       // 애니메이션 값 그대로
	Skeleton,        // 재생하는 메시의 기본 포즈 값. 뼈 길이가 그 메시의 비율로 유지된다
	AnimationScaled, // 애니메이션 값 × (재생하는 메시의 뼈 길이 / 원본 메시의 뼈 길이). 골반처럼 실제로 움직이는 본에 쓴다
};

struct FSkeletonBone
{
	FString Name;
	int32 ParentIndex = -1; // 부모가 항상 앞 인덱스
	FTransform RefPose;     // 부모 기준
	EBoneTranslationRetargetingMode TranslationRetargetingMode = EBoneTranslationRetargetingMode::Animation;
};

// 여러 스켈레탈 메시가 애니메이션을 함께 쓰기 위한 공용 본 계층 (.skeleton 파일).
// 메시마다 본 순서와 비율은 달라도 된다. 본은 이름으로 짝짓는다.
UCLASS()
class USkeleton : public UObject
{
	GENERATED_BODY()

public:
	const TArray<FSkeletonBone>& GetBones() const { return Bones; }
	int32 FindBoneIndex(const FString& Name) const;

	// 메시의 본을 이 계층에 넣을 수 있는지. 같은 이름의 본은 부모 이름도 같아야 하고, 루트는 이미 있어야 한다.
	// 빈 스켈레톤에는 무엇이든 넣을 수 있다.
	bool CanMergeBones(const TArray<FBoneInfo>& MeshBones, FString& OutReason) const;
	// 없는 본만 덧붙인다. 기존 본의 기본 포즈와 설정은 바꾸지 않는다. (Unreal MergeAllBonesToBoneTree)
	bool MergeBones(const TArray<FBoneInfo>& MeshBones, FString& OutReason);

	void SetBoneTranslationRetargetingMode(int32 BoneIndex, EBoneTranslationRetargetingMode Mode, bool bChildrenToo);

	// 본 배열 전체를 바꾼다. 순서나 이름이 잘못됐으면 바꾸지 않고 false
	bool SetBones(TArray<FSkeletonBone> InBones, FString& OutError);

	// Content 기준 경로
	const FString& GetAssetPath() const { return AssetPath; }
	void SetAssetPath(const FString& InPath) { AssetPath = InPath; }

	// 저장하지 않은 편집. 같은 스켈레톤을 쓰는 에디터들이 함께 본다
	bool IsDirty() const { return bDirty; }
	void SetDirty(bool bInDirty) { bDirty = bInDirty; }

private:
	TArray<FSkeletonBone> Bones;
	TMap<FString, int32> BoneIndexMap;
	FString AssetPath;
	bool bDirty = false;
};

namespace SkeletonFile
{
	bool Read(const std::filesystem::path& Path, USkeleton& Skeleton, FString& OutError);
	// 임시 파일에 쓴 뒤 바꿔치기한다. 실패하면 기존 파일이 남는다
	bool Write(const std::filesystem::path& Path, const USkeleton& Skeleton, FString& OutError);
	bool IsSkeletonPath(const FString& Path);

	// 메시 전용 스켈레톤의 위치: Name.fbx.bin 옆의 Name.skeleton
	FString GetDefaultPath(const FString& MeshPath);
	// 에셋에 저장된 경로를 실제로 있는 파일의 Content 기준 경로로 바꾼다. 없으면 빈 문자열.
	// StoredPath가 비어 있으면 MeshPath의 기본 위치를, 그 자리에 파일이 없으면 OwnerPath와 같은 폴더를 찾는다 (폴더째 옮긴 경우).
	FString Resolve(const FString& StoredPath, const FString& MeshPath, const FString& OwnerPath);
}
