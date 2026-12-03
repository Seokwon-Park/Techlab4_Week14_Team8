#pragma once

#include "AnimationAsset.h"
#include "AnimNode_SequencePlayer.h"
#include "AnimNode_BlendSpacePlayer.h"
#include "AnimNode_BlendSpace2DPlayer.h"
#include "AnimNode_AimOffset.h"
#include "UObject/Casts.h"

struct FAnimNode_SingleNode : public FAnimNode_Base
{

public:
    bool bPlaying = false;

    void SetAnimationAsset(UAnimationAsset* Asset, bool bLoop, float PlayRate)
    {
        // 이전 에셋 연결 해제
        ActivePlayer = nullptr;
        SequencePlayer.Sequence = nullptr;
        BlendSpacePlayer.BlendSpace = nullptr;
        BlendSpace2DPlayer.BlendSpace = nullptr;
        AimOffsetPlayer.BlendSpace = nullptr;
        PreviewBasePlayer.Sequence = nullptr;

        if (auto* Sequence = Cast<UAnimSequence>(Asset))
        {
            SequencePlayer.Sequence = Sequence;
            SequencePlayer.CurrentTime = 0.0f;
            SequencePlayer.bLooping = bLoop;
            SequencePlayer.PlayRate = PlayRate;

            ActivePlayer = &SequencePlayer;
        }
        else if (auto* BlendSpace = Cast<UBlendSpace1D>(Asset))
        {
            BlendSpacePlayer.BlendSpace = BlendSpace;
            BlendSpacePlayer.Phase = 0.0f;
            BlendSpacePlayer.PlayRate = PlayRate;

            ActivePlayer = &BlendSpacePlayer;
        }
        else if (auto* AimOffset = Cast<UAimOffsetBlendSpace>(Asset))
        {
            // Aim Offset만 재생하면 얹을 포즈가 없으므로 Preview Base Pose 위에 보인다 (UE의 Aim Offset 에디터와 같다)
            AimOffsetPlayer.BlendSpace = AimOffset;
            AimOffsetPlayer.Phase = 0.0f;
            AimOffsetPlayer.PlayRate = PlayRate;
            AimOffsetPlayer.BasePose.SetLinkNode(&PreviewBasePlayer);
            PreviewBasePlayer.CurrentTime = 0.0f;
            PreviewBasePlayer.bLooping = true;

            ActivePlayer = &AimOffsetPlayer;
        }
        else if (auto* BlendSpace2D = Cast<UBlendSpace2D>(Asset))
        {
            BlendSpace2DPlayer.BlendSpace = BlendSpace2D;
            BlendSpace2DPlayer.Phase = 0.0f;
            BlendSpace2DPlayer.PlayRate = PlayRate;

            ActivePlayer = &BlendSpace2DPlayer;
        }
    }

    void SetBlendSpaceInput(float Value)
    {
        BlendSpacePlayer.X = Value;
        BlendSpace2DPlayer.X = Value;
        AimOffsetPlayer.X = Value;
    }

    // BlendSpace 2D의 세로축 입력. 1D는 쓰지 않는다.
    void SetBlendSpaceInputY(float Value)
    {
        BlendSpace2DPlayer.Y = Value;
        AimOffsetPlayer.Y = Value;
    }

    void SetLooping(bool bLoop)
    {
        SequencePlayer.bLooping = bLoop;
        BlendSpacePlayer.bLooping = bLoop;
        BlendSpace2DPlayer.bLooping = bLoop;
        AimOffsetPlayer.bLooping = bLoop;
    }

    void SetPlayRate(float Rate)
    {
        SequencePlayer.PlayRate = Rate;
        BlendSpacePlayer.PlayRate = Rate;
        BlendSpace2DPlayer.PlayRate = Rate;
        AimOffsetPlayer.PlayRate = Rate;
    }

    float GetLength() const
    {
        if (SequencePlayer.Sequence && SequencePlayer.Sequence->GetDataModel())
        {
            return SequencePlayer.Sequence->GetDataModel()->GetPlayLength();
        }

        if (const FAnimNode_BlendSpace2DPlayer* Player2D = GetActive2DPlayer())
        {
            return Player2D->GetLength();
        }

        FBlendSample A;
        FBlendSample B;
        float Alpha = 0.0f;

        if (BlendSpacePlayer.BlendSpace 
            && BlendSpacePlayer.BlendSpace->GetSamples(BlendSpacePlayer.X, A, B, Alpha) 
            && A.Animation->GetDataModel() 
            && B.Animation->GetDataModel())
        {
            return FMath::Lerp(A.Animation->GetDataModel()->GetPlayLength(), B.Animation->GetDataModel()->GetPlayLength(), Alpha);
        }
        return 0.0f;
    }

    float GetCurrentTime() const
    {
        const FAnimNode_BlendSpace2DPlayer* Player2D = GetActive2DPlayer();
        return SequencePlayer.Sequence
            ? SequencePlayer.CurrentTime
            : (Player2D ? Player2D->Phase : BlendSpacePlayer.Phase) * GetLength();
    }

    void SetPosition(float Time)
    {
        const float Length = GetLength();
        SequencePlayer.CurrentTime = FMath::Clamp(Time, 0.0f, Length);
        BlendSpacePlayer.Phase = Length > 0.0f 
            ? FMath::Clamp(Time / Length, 0.0f, 1.0f) 
            : 0.0f;
        BlendSpace2DPlayer.Phase = BlendSpacePlayer.Phase;
        AimOffsetPlayer.Phase = BlendSpacePlayer.Phase;
    }

    void Initialize(const FAnimationInitializeContext& Context) override
    {
        if (ActivePlayer)
        {
            ActivePlayer->Initialize(Context);
        }
    }

    void Update(const FAnimationUpdateContext& Context) override
    {
        if (ActivePlayer && bPlaying)
        {
            SyncPreviewBasePose();
            ActivePlayer->Update(Context);
            const FAnimNode_BlendSpace2DPlayer* Player2D = GetActive2DPlayer();
            const bool bLoop = SequencePlayer.Sequence ? SequencePlayer.bLooping
                : (Player2D ? Player2D->bLooping : BlendSpacePlayer.bLooping);
            const float Rate = SequencePlayer.Sequence ? SequencePlayer.PlayRate
                : (Player2D ? Player2D->PlayRate : BlendSpacePlayer.PlayRate);
            if (!bLoop && ((Rate > 0.0f && GetCurrentTime() >= GetLength()) || (Rate < 0.0f && GetCurrentTime() <= 0.0f)))
            {
                bPlaying = false;
            }
        }
    }

    void Evaluate(FPoseContext& Output) override
    {
        if (ActivePlayer)
        {
            SyncPreviewBasePose();
            ActivePlayer->Evaluate(Output);
        }
        else
        {
            Output.ResetToRefPose();
        }
    }

private:
    const FAnimNode_BlendSpace2DPlayer* GetActive2DPlayer() const
    {
        if (AimOffsetPlayer.BlendSpace)
        {
            return &AimOffsetPlayer;
        }
        return BlendSpace2DPlayer.BlendSpace ? &BlendSpace2DPlayer : nullptr;
    }

    // 에디터에서 기준 포즈나 샘플을 바꾸면 다음 평가에 바로 반영한다
    void SyncPreviewBasePose()
    {
        if (const auto* AimOffset = static_cast<const UAimOffsetBlendSpace*>(AimOffsetPlayer.BlendSpace))
        {
            PreviewBasePlayer.Sequence = AimOffset->GetPreviewBasePose();
        }
    }

    FAnimNode_SequencePlayer SequencePlayer;
    FAnimNode_BlendSpacePlayer BlendSpacePlayer;
    FAnimNode_BlendSpace2DPlayer BlendSpace2DPlayer;
    FAnimNode_AimOffset AimOffsetPlayer;
    FAnimNode_SequencePlayer PreviewBasePlayer;

    FAnimNode_Base* ActivePlayer = nullptr;
};
