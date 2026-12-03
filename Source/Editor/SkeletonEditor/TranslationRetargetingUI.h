#pragma once

#include "Animation/Skeleton.h"

// 본 이동값 리타게팅 방식을 고르는 콤보. 스켈레톤 에디터와 스켈레탈 메시 에디터가 함께 쓴다.
namespace TranslationRetargetingUI
{
	constexpr int32 ModeCount = 3;
	const char* GetModeName(EBoneTranslationRetargetingMode Mode);

	// 남은 너비를 채워 그린다. 다른 방식을 고르면 InOutMode를 바꾸고 true
	bool Combo(const char* Id, EBoneTranslationRetargetingMode& InOutMode);
}
