#pragma once

#include "Animation/AnimSequenceBase.h"
#include "Animation/BonePose.h"
#include "AnimSequence.generated.h"

class USkeleton;

// 디버그: root 고정을 건너뛴다. 루트 모션은 그대로 캡슐을 움직이므로 메시가 2배로 이동하는 문제를 재현한다
// Settings > Debug Draw (PIE) > Skip Root Lock
extern bool GDebugSkipRootLock;

// Unreal ERootMotionRootLock: root를 고정할 때 어느 위치에 고정할지.
UENUM()
enum class ERootMotionRootLock : uint8
{
	RefPose,         // 스켈레톤 기본 포즈의 root 위치
	AnimFirstFrame,  // 클립 첫 프레임의 root 위치
	Zero,            // 원점
};

UCLASS()
class UAnimSequence : public UAnimSequenceBase
{
	GENERATED_BODY()

public:
	using Super::Serialize;
	void Serialize(FArchive& Ar) override;

	void Initialize(
		FString InClipName, TArray<FBoneAnimationTrack> Tracks,
		FFrameRate FrameRate, float PlayLength)
	{
		ClipName = std::move(InClipName);
		InitializeDataModel(std::move(Tracks), FrameRate, PlayLength);
	}

	// bExtractRootMotion: 호출하는 쪽이 루트 모션을 뽑는 중인가 (Unreal ExtractionContext.bExtractRootMotion).
	// root 고정 조건 = (bExtractRootMotion && bEnableRootMotion) || bForceRootLock
	void GetAnimationPose(float Time, FCompactPose& OutPose, const TArray<FBoneInfo>& RefSkeleton, bool bExtractRootMotion = true) const;
	const FString& GetClipName() const { return ClipName; }

	// 이 애니메이션이 속한 스켈레톤. 본별 이동값 리타게팅 설정을 여기서 읽는다. 없으면 nullptr이고 리타게팅하지 않는다
	USkeleton* GetSkeleton() const { return Skeleton; }
	const FString& GetSkeletonPath() const { return SkeletonPath; }
	void SetSkeletonPath(const FString& InPath) { SkeletonPath = InPath; }
	// SkeletonPath(비어 있으면 미리보기 메시의 기본 스켈레톤)를 찾아 연결한다
	void ResolveSkeleton();
	// 애니메이션을 만든 메시의 기본 포즈에서 트랙마다 뼈 위치를 기억한다. AnimationScaled의 원본 길이로 쓴다 (Unreal RetargetSourceAssetReferencePose)
	void SetRetargetSource(const TArray<FBoneInfo>& SourceBones);

	// 루트 모션 설정. .anim.bin에 저장된다. 뷰어 Details에서 바꾸고 Save로 저장한다
	bool GetEnableRootMotion() const { return bEnableRootMotion; }
	void SetEnableRootMotion(bool bEnable) { bEnableRootMotion = bEnable; }
	bool GetForceRootLock() const { return bForceRootLock; }
	void SetForceRootLock(bool bForce) { bForceRootLock = bForce; }
	ERootMotionRootLock GetRootMotionRootLock() const { return RootMotionRootLock; }
	void SetRootMotionRootLock(ERootMotionRootLock InLock) { RootMotionRootLock = InLock; }

	// StartTime부터 DeltaTime만큼 재생하는 동안 root 본이 움직인 양을 root 기준 공간으로 돌려준다. (Unreal ExtractRootMotion)
	// bAllowLooping이면 클립 끝을 넘는 구간을 [StartTime, 끝] + [처음, 나머지]로 나눠 합친다.
	FTransform ExtractRootMotion(float StartTime, float DeltaTime, bool bAllowLooping) const;

private:
	// 구간 [StartTime, EndTime]의 root 이동량. 두 시각 모두 [0, PlayLength] 안이어야 한다. (Unreal ExtractRootMotionFromRange)
	FTransform ExtractRootMotionFromRange(float StartTime, float EndTime) const;
	// 시각 Time의 root 본 로컬 Transform. root 트랙이 없으면 단위 Transform. (Unreal ExtractRootTrackTransform)
	FTransform ExtractRootTrackTransform(float Time) const;
	// 루트 모션에 쓸 root 트랙. "root" 이름을 먼저 찾고, 없으면 첫 트랙. 트랙이 없으면 nullptr.
	const FBoneAnimationTrack* FindRootTrack() const;

	// 스켈레톤의 본 설정에 따라 애니메이션의 이동값을 재생하는 메시에 맞춘다
	FVector RetargetTranslation(const FVector& Location, int32 TrackIndex, const FBoneInfo& TargetBone) const;

	FString ClipName;
	FString SkeletonPath;
	USkeleton* Skeleton = nullptr;
	TArray<FVector> RetargetSourceLocations; // 트랙과 같은 순서. v5 이하 파일은 비어 있고 스켈레톤의 기본 포즈를 대신 쓴다
	bool bEnableRootMotion = false;  // 켜면 root 이동을 추출해 Actor 이동으로 넘긴다
	bool bForceRootLock = false;     // 루트 모션 추출 여부와 관계없이 선택한 기준으로 root를 고정한다
	ERootMotionRootLock RootMotionRootLock = ERootMotionRootLock::AnimFirstFrame;
};
