#pragma once

#include "BonePose.h"
#include "Math/EngineMath.h"
#include "AnimTypes.h"

// 메시 공간 Additive 한 본. 회전은 메시 공간의 차이, 위치와 크기는 부모 기준 차이다 (UE의 Mesh Space Additive와 같다).
// 가중치를 곱해 누적하므로 0에서 시작한다.
struct FMeshSpaceAdditiveBone
{
	FQuat Rotation = FQuat(0.0f, 0.0f, 0.0f, 0.0f);
	FVector Location = FVector(0.0f, 0.0f, 0.0f);
	FVector Scale = FVector(0.0f, 0.0f, 0.0f);   // 배율 - 1
};

struct FAnimationRuntime
{
	// 본마다 부모를 따라 곱한 메시 공간 회전. 부모가 항상 앞 인덱스라 한 번만 훑는다.
	static inline void GetMeshSpaceRotations(const FCompactPose& Pose, const TArray<FBoneInfo>& RefSkeleton, TArray<FQuat>& OutRotations)
	{
		OutRotations.SetNum(Pose.GetNumBones());
		for (int32 BoneIndex = 0; BoneIndex < Pose.GetNumBones(); ++BoneIndex)
		{
			const int32 ParentIndex = RefSkeleton[BoneIndex].ParentIndex;
			OutRotations[BoneIndex] = ParentIndex >= 0
				? (OutRotations[ParentIndex] * Pose[BoneIndex].Rotation).Normalized()
				: Pose[BoneIndex].Rotation;
		}
	}

	// Target과 Reference의 차이를 Weight만큼 InOutAdditive에 더한다. ReferenceRotations는 Reference의 메시 공간 회전이다.
	static inline void AccumulateMeshSpaceAdditive(const FCompactPose& Target, const FCompactPose& Reference,
		const TArray<FQuat>& ReferenceRotations, const TArray<FBoneInfo>& RefSkeleton, float Weight,
		TArray<FMeshSpaceAdditiveBone>& InOutAdditive)
	{
		TArray<FQuat> TargetRotations;
		GetMeshSpaceRotations(Target, RefSkeleton, TargetRotations);
		auto ScaleDelta = [](float T, float R) { return std::fabs(R) > 1e-6f ? T / R - 1.0f : 0.0f; };

		for (int32 BoneIndex = 0; BoneIndex < Target.GetNumBones(); ++BoneIndex)
		{
			FMeshSpaceAdditiveBone& Bone = InOutAdditive[BoneIndex];
			const FQuat Delta = TargetRotations[BoneIndex] * ReferenceRotations[BoneIndex].UnitInverse();
			// q와 -q는 같은 회전이다. 항등(W = 1) 쪽으로 부호를 맞춰야 더할 때 서로 지우지 않는다.
			const float Signed = Delta.W < 0.0f ? -Weight : Weight;
			Bone.Rotation.X += Delta.X * Signed;
			Bone.Rotation.Y += Delta.Y * Signed;
			Bone.Rotation.Z += Delta.Z * Signed;
			Bone.Rotation.W += Delta.W * Signed;

			const FTransform& T = Target[BoneIndex];
			const FTransform& R = Reference[BoneIndex];
			Bone.Location = Bone.Location + (T.Location - R.Location) * Weight;
			Bone.Scale = Bone.Scale + FVector(ScaleDelta(T.Scale.X, R.Scale.X), ScaleDelta(T.Scale.Y, R.Scale.Y), ScaleDelta(T.Scale.Z, R.Scale.Z)) * Weight;
		}
	}

	// 누적한 차이(가중치 합 1)를 포즈 위에 Alpha만큼 더한다.
	static inline void ApplyMeshSpaceAdditive(const TArray<FMeshSpaceAdditiveBone>& Additive, float Alpha,
		const TArray<FBoneInfo>& RefSkeleton, FCompactPose& InOutPose)
	{
		TArray<FQuat> BaseRotations;
		GetMeshSpaceRotations(InOutPose, RefSkeleton, BaseRotations);
		TArray<FQuat> ResultRotations;
		ResultRotations.SetNum(InOutPose.GetNumBones());

		for (int32 BoneIndex = 0; BoneIndex < InOutPose.GetNumBones(); ++BoneIndex)
		{
			const FMeshSpaceAdditiveBone& Bone = Additive[BoneIndex];
			// 항등 회전과 Alpha로 섞는다.
			const FQuat Delta = FQuat(Bone.Rotation.X * Alpha, Bone.Rotation.Y * Alpha, Bone.Rotation.Z * Alpha,
				Bone.Rotation.W * Alpha + (1.0f - Alpha)).Normalized();
			ResultRotations[BoneIndex] = (Delta * BaseRotations[BoneIndex]).Normalized();

			// 메시 공간 결과를 다시 부모 기준으로. 부모도 이미 돌아간 값을 쓴다.
			const int32 ParentIndex = RefSkeleton[BoneIndex].ParentIndex;
			FTransform& Result = InOutPose[BoneIndex];
			Result.Rotation = ParentIndex >= 0
				? (ResultRotations[ParentIndex].UnitInverse() * ResultRotations[BoneIndex]).Normalized()
				: ResultRotations[BoneIndex];
			Result.Location = Result.Location + Bone.Location * Alpha;
			Result.Scale = FVector(Result.Scale.X * (1.0f + Bone.Scale.X * Alpha), Result.Scale.Y * (1.0f + Bone.Scale.Y * Alpha),
				Result.Scale.Z * (1.0f + Bone.Scale.Z * Alpha));
		}
	}

	static inline void BlendTwoPosesTogether(
		const FCompactPose& PoseA,
		const FCompactPose& PoseB,
		const FBlendedCurve& CurveA,
		const FBlendedCurve& CurveB,
		float WeightA,
		FCompactPose& OutPose,
		FBlendedCurve& OutCurve
	)
	{
		if (PoseA.GetNumBones() != PoseB.GetNumBones())
		{
			return;
		}

		WeightA = FMath::Clamp(WeightA, 0.0f, 1.0f);
		const float Alpha = 1.0f - WeightA;

		OutPose.SetNumBones(PoseA.GetNumBones());

		for (int32 BoneIndex = 0; BoneIndex < PoseA.GetNumBones(); ++BoneIndex)
		{
			const FTransform& A = PoseA[BoneIndex];
			const FTransform& B = PoseB[BoneIndex];
			FTransform& Result = OutPose[BoneIndex];

			Result.Location = FMath::Lerp(A.Location, B.Location, Alpha);
			Result.Rotation = FMath::Slerp(A.Rotation, B.Rotation, Alpha);
			Result.Scale = FMath::Lerp(A.Scale, B.Scale, Alpha);
		}
		OutCurve = FBlendedCurve();
	}

	static inline ETypeAdvanceAnim AdvanceTime(const bool bAllowLooping, const float MoveDelta, float& InOutTime, const float EndTime)
	{
		float NewTime = InOutTime + MoveDelta;

		if (NewTime < 0.f || NewTime > EndTime)
		{
			if (bAllowLooping)
			{
				if (EndTime != 0.f)
				{
					NewTime = FMath::Fmod(NewTime, EndTime);
					// Fmod doesn't give result that falls into (0, EndTime), but one that falls into (-EndTime, EndTime). Negative values need to be handled in custom way
					if (NewTime < 0.f)
					{
						NewTime += EndTime;
					}
				}
				else
				{
					// end time is 0.f
					NewTime = 0.f;
				}

				// it has been looped
				InOutTime = NewTime;
				return ETypeAdvanceAnim::ETAA_Looped;
			}
			else
			{
				// If not, snap time to end of sequence and stop playing.
				InOutTime = FMath::Clamp(NewTime, 0.f, EndTime);
				return ETypeAdvanceAnim::ETAA_Finished;
			}
		}

		InOutTime = NewTime;
		return ETypeAdvanceAnim::ETAA_Default;
	}
};