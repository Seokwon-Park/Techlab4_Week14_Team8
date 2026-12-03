#pragma once

#include "BlendSpace2D.h"
#include "AimOffsetBlendSpace.generated.h"

// UE의 UAimOffsetBlendSpace. Yaw(가로)와 Pitch(세로)에 조준 포즈를 놓은 2D 블렌드 스페이스다.
//
//   - 보통 블렌드 스페이스는 섞은 포즈가 그대로 결과다. Aim Offset은 "기준 포즈와의 차이"만 뽑아
//     걷기·대기 같은 다른 포즈 위에 더한다 (메시 공간 Additive, FAnimNode_AimOffset).
//   - 기준 포즈(Base Pose)는 정면을 조준하는 애니메이션의 첫 프레임이다.
//     정하지 않으면 (0, 0)에 놓인 샘플을 쓴다. UE는 시퀀스마다 기준을 정하지만 여기서는 에셋 하나에 하나다.
//   - 파일은 .aimoffset (JSON). .blendspace2d 내용에 기준 포즈가 더 있다.
UCLASS()
class UAimOffsetBlendSpace : public UBlendSpace2D
{
	GENERATED_BODY()

public:
	UAimOffsetBlendSpace();

	// 차이를 잴 기준 애니메이션. 지정한 것이 없으면 (0, 0) 샘플, 그것도 없으면 nullptr
	UAnimSequence* GetBasePose() const;
	// 직접 지정한 값 (없으면 nullptr)
	UAnimSequence* GetBasePoseOverride() const { return BasePose; }
	void SetBasePose(UAnimSequence* Animation) { BasePose = Animation; }

	// 에디터 미리보기에서 조준을 얹을 포즈 (UE의 Preview Base Pose). 없으면 기준 포즈
	UAnimSequence* GetPreviewBasePose() const { return PreviewBasePose ? PreviewBasePose : GetBasePose(); }
	UAnimSequence* GetPreviewBasePoseOverride() const { return PreviewBasePose; }
	void SetPreviewBasePose(UAnimSequence* Animation) { PreviewBasePose = Animation; }

	using Super::Serialize;
	void Serialize(FStructuredArchive::FRecord Record) override;

private:
	UAnimSequence* BasePose = nullptr;
	UAnimSequence* PreviewBasePose = nullptr;
};
