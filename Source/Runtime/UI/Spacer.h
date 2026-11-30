#pragma once

#include "UI/Widget.h"
#include "Spacer.generated.h"

// UE USpacer. 아무것도 그리지 않고 박스 안에서 자리만 차지한다 (크기는 Offsets의 폭/높이).
UCLASS()
class USpacer : public UWidget
{
	GENERATED_BODY()

public:
	USpacer();

	virtual UWidget* HitTest(float X, float Y) override { return nullptr; }
};
