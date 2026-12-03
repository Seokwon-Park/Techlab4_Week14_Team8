#pragma once

#include "AimOffsetBlendSpace.h"
#include "AnimNode_BlendSpace2DPlayer.h"

// UE의 AimOffset Player (FAnimNode_RotationOffsetBlendSpace).
// BasePose로 들어온 포즈 위에 Aim Offset의 조준 차이를 더한다. X = Yaw, Y = Pitch (도).
//
//   샘플마다 본의 메시 공간 회전 차이   Delta = Sample * Base^-1
//   샘플 가중치로 섞은 차이를 얹는다     Result = Blend(Delta) * Current
//
// 부모 기준(로컬)이 아니라 메시 공간에서 더하므로, 기본 포즈의 허리가 숙거나 틀어져 있어도
// 조준은 캐릭터 기준으로 같은 방향으로 움직인다.
struct FAnimNode_AimOffset : public FAnimNode_BlendSpace2DPlayer
{
	FPoseLink BasePose;
	float Alpha = 1.0f;

	void Initialize(const FAnimationInitializeContext& Context) override
	{
		BasePose.Initialize(Context);
	}

	void Update(const FAnimationUpdateContext& Context) override
	{
		// 조준은 더하기만 하므로 기본 포즈의 몫은 줄지 않는다.
		BasePose.Update(Context);
		const float Weight = FMath::Clamp(Alpha, 0.0f, 1.0f);
		if (Weight > 0.0f)
			FAnimNode_BlendSpace2DPlayer::Update(Context.FractionalWeight(Weight));
	}

	void Evaluate(FPoseContext& Output) override
	{
		BasePose.Evaluate(Output);

		const float Weight = FMath::Clamp(Alpha, 0.0f, 1.0f);
		const auto* AimOffset = static_cast<const UAimOffsetBlendSpace*>(BlendSpace);
		const UAnimSequence* Reference = AimOffset ? AimOffset->GetBasePose() : nullptr;
		TArray<FBlendSampleWeight> Weights;
		if (Weight <= 0.0f || !Reference || !Reference->GetDataModel() || !GetWeights(Weights))
			return;

		const TArray<FBoneInfo>& RefSkeleton = Output.GetRefSkeleton();
		FPoseContext ReferencePose(Output);
		Reference->GetAnimationPose(0.0f, ReferencePose.Pose, RefSkeleton);
		TArray<FQuat> ReferenceRotations;
		FAnimationRuntime::GetMeshSpaceRotations(ReferencePose.Pose, RefSkeleton, ReferenceRotations);

		TArray<FMeshSpaceAdditiveBone> Additive;
		Additive.SetNum(RefSkeleton.Num());
		for (const FBlendSampleWeight& W : Weights)
		{
			FPoseContext SamplePose(Output);
			W.Animation->GetAnimationPose(Phase * W.Animation->GetDataModel()->GetPlayLength(), SamplePose.Pose, RefSkeleton);
			FAnimationRuntime::AccumulateMeshSpaceAdditive(SamplePose.Pose, ReferencePose.Pose, ReferenceRotations, RefSkeleton, W.Weight, Additive);
		}
		FAnimationRuntime::ApplyMeshSpaceAdditive(Additive, Weight, RefSkeleton, Output.Pose);
	}
};
