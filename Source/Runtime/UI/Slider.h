#pragma once

#include "UI/Widget.h"

#include <functional>
#include "Slider.generated.h"

// UE USlider의 축소판 (가로). 막대 위 손잡이를 누르거나 끌어서 MinValue~MaxValue 사이 값을 고른다.
UCLASS()
class USlider : public UWidget
{
	GENERATED_BODY()

public:
	USlider();

	// MinValue~MaxValue로 자르고 StepSize에 맞춘다.
	void SetValue(float InValue);
	float GetValue() const { return Value; }

	// 마우스로 값이 바뀌었을 때 불린다 (SetValue로는 불리지 않는다).
	std::function<void(float)> OnValueChanged;

	virtual void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
	virtual void OnMouseEnter() override { bHovered = true; }
	virtual void OnMouseLeave() override { bHovered = false; }
	virtual bool OnMouseButtonDownAt(float X, float Y) override;
	virtual void OnMouseDrag(float X, float Y) override;
	virtual void OnMouseButtonUp(bool bInside) override { bDragging = false; }
	virtual void PostEditChangeProperty(const FProperty& Property) override { SetValue(Value); }

	UPROPERTY(EditAnywhere)
	float Value = 0.5f;
	UPROPERTY(EditAnywhere)
	float MinValue = 0.0f;
	UPROPERTY(EditAnywhere)
	float MaxValue = 1.0f;
	UPROPERTY(EditAnywhere)
	float StepSize = 0.0f;                    // 0이면 연속
	UPROPERTY(EditAnywhere)
	float BarThickness = 6.0f;                // 디자인 해상도 기준 픽셀
	UPROPERTY(EditAnywhere)
	float HandleSize = 20.0f;
	UPROPERTY(EditAnywhere)
	FLinearColor BarColor = FLinearColor(0.05f, 0.05f, 0.07f, 0.85f);
	UPROPERTY(EditAnywhere)
	FLinearColor FillColor = FLinearColor(0.85f, 0.55f, 0.10f, 1.0f);
	UPROPERTY(EditAnywhere)
	FLinearColor HandleColor = FLinearColor(0.90f, 0.90f, 0.90f, 1.0f);

private:
	void SetValueFromX(float X);

	bool bHovered = false;
	bool bDragging = false;
};
