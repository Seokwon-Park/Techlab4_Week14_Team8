#pragma once

#include "AnimNodeBase.h"
#include "BlendSpace2D.h"
#include "AnimationRuntime.h"
#include "AnimInstance.h"
#include "AnimNotifyQueue.h"

#include <cmath>

// BlendSpace 2D 재생 노드. 1D 노드(FAnimNode_BlendSpacePlayer)와 같은 방식이고 섞는 샘플이 셋까지다.
//   - 모든 샘플을 같은 Phase(0~1)로 맞춰 재생한다. 걸음 주기가 다른 애니메이션도 발이 맞는다 (UE의 sync).
//   - 재생 길이는 가중치로 섞은 길이다: Length = Σ w_i · Length_i
//   - 포즈는 두 개씩 차례로 섞는다: 지금까지 결과(가중치 합 W)와 다음 샘플(w)을 w / (W + w) 비율로.
struct FAnimNode_BlendSpace2DPlayer : public FAnimNode_Base
{
	UBlendSpace2D* BlendSpace = nullptr;

	float X = 0.0f;
	float Y = 0.0f;
	float PlayRate = 1.0f;
	float Phase = 0.0f;
	bool bLooping = true;

	// 쓸 수 있는 샘플(데이터가 있는 애니메이션)의 가중치. 가중치는 다시 합이 1이 되게 맞춘다.
	bool GetWeights(TArray<FBlendSampleWeight>& OutWeights) const
	{
		OutWeights.Empty();
		if (!BlendSpace)
			return false;
		TArray<FBlendSampleWeight> Raw;
		if (!BlendSpace->GetSampleWeights(FVector2(X, Y), Raw))
			return false;
		float Sum = 0.0f;
		for (const FBlendSampleWeight& W : Raw)
			if (W.Animation && W.Animation->GetDataModel())
			{
				OutWeights.Add(W);
				Sum += W.Weight;
			}
		if (Sum <= 0.0f)
		{
			OutWeights.Empty();
			return false;
		}
		for (FBlendSampleWeight& W : OutWeights)
			W.Weight /= Sum;
		return true;
	}

	float GetLength() const
	{
		TArray<FBlendSampleWeight> Weights;
		if (!GetWeights(Weights))
			return 0.0f;
		float Length = 0.0f;
		for (const FBlendSampleWeight& W : Weights)
			Length += W.Weight * W.Animation->GetDataModel()->GetPlayLength();
		return Length;
	}

	void Update(const FAnimationUpdateContext& Context) override
	{
		TArray<FBlendSampleWeight> Weights;
		if (!GetWeights(Weights))
			return;

		float EffectiveLength = 0.0f;
		for (const FBlendSampleWeight& W : Weights)
			EffectiveLength += W.Weight * W.Animation->GetDataModel()->GetPlayLength();
		if (EffectiveLength <= 0.0f)
		{
			Phase = 0.0f;
			return;
		}

		const float PrevPhase = Phase;
		const float DeltaPhase = Context.GetDeltaTime() * PlayRate / EffectiveLength;
		Phase += DeltaPhase;
		if (!bLooping)
		{
			Phase = FMath::Clamp(Phase, 0.0f, 1.0f);
			return;
		}
		Phase = std::fmod(Phase, 1.0f);
		if (Phase < 0.0f)
			Phase += 1.0f;

		// 1D와 같이 모든 샘플에서 Notify를 모으고 샘플 가중치로 거른다.
		UAnimInstance* AnimInstance = Context.GetAnimInstance<UAnimInstance>();
		if (!AnimInstance)
			return;
		const float FinalWeight = Context.GetFinalBlendWeight();
		for (const FBlendSampleWeight& W : Weights)
		{
			const float Length = W.Animation->GetDataModel()->GetPlayLength();
			FAnimNotifyContext NotifyContext(true, W.Animation);
			W.Animation->GetAnimNotifies(PrevPhase * Length, DeltaPhase * Length, NotifyContext);
			AnimInstance->AddNotifies(NotifyContext.ActiveNotifies, FinalWeight * W.Weight);
		}
	}

	void Evaluate(FPoseContext& Output) override
	{
		TArray<FBlendSampleWeight> Weights;
		if (!GetWeights(Weights))
		{
			Output.ResetToRefPose();
			return;
		}

		float Accumulated = 0.0f;
		for (int32 Index = 0; Index < Weights.Num(); ++Index)
		{
			const FBlendSampleWeight& W = Weights[Index];
			FPoseContext SamplePose(Output);
			W.Animation->GetAnimationPose(Phase * W.Animation->GetDataModel()->GetPlayLength(), SamplePose.Pose, Output.GetRefSkeleton());
			if (Index == 0)
			{
				Output.Pose = SamplePose.Pose;
				Output.Curve = SamplePose.Curve;
				Accumulated = W.Weight;
				continue;
			}
			// 지금까지 섞은 포즈의 몫 = Accumulated / (Accumulated + w)
			const float Total = Accumulated + W.Weight;
			FPoseContext Previous(Output);
			Previous.Pose = Output.Pose;
			Previous.Curve = Output.Curve;
			FAnimationRuntime::BlendTwoPosesTogether(Previous.Pose, SamplePose.Pose, Previous.Curve, SamplePose.Curve,
				Total > 0.0f ? Accumulated / Total : 1.0f, Output.Pose, Output.Curve);
			Accumulated = Total;
		}
	}
};
