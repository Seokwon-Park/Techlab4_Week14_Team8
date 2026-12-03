#pragma once

#include "Containers/Array.h"
#include "Core/EngineString.h"

class UAnimSequence;
class USkeletalMesh;
class USkeleton;

// 에디터에서 스켈레톤과 그 스켈레톤을 쓰는 에셋을 찾고 연결한다
namespace SkeletonAssetUtils
{
	// Content 아래의 모든 .skeleton (Content 기준 경로, 이름순)
	TArray<FString> FindSkeletonPaths();

	// 스켈레톤이 같거나, 이 메시로 임포트한 애니메이션이면 true
	bool IsAnimationForMesh(const UAnimSequence& Sequence, const USkeletalMesh& Mesh);
	// 메시와 같은 폴더에 있거나 IsAnimationForMesh인 모든 .anim.bin (Content 기준 경로, 이름순). 처음 부를 때 애니메이션을 읽는다
	TArray<FString> FindAnimationsForMesh(const USkeletalMesh& Mesh);

	// 이 스켈레톤을 쓰는 모든 스켈레탈 메시 (Content 기준 경로, 이름순). 처음 부를 때 메시를 읽는다
	TArray<FString> FindMeshesForSkeleton(const USkeleton& Skeleton);

	// 저장하고 변경 표시를 지운다
	bool SaveSkeleton(USkeleton& Skeleton, FString& OutError);
	// 파일 내용으로 되돌린다
	bool RevertSkeleton(USkeleton& Skeleton, FString& OutError);

	// 스켈레톤이 없는 메시에 전용 스켈레톤(Name.fbx.bin 옆의 Name.skeleton)을 만들어 연결한다
	bool CreateSkeleton(USkeletalMesh& Mesh, FString& OutError);
	// 메시의 본을 이 스켈레톤에 합치고 연결을 메시 파일에 저장한다 (Unreal Assign Skeleton)
	bool AssignSkeleton(USkeletalMesh& Mesh, const FString& SkeletonPath, FString& OutError);
}
