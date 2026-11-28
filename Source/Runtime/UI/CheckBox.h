#pragma once

#include "UI/Widget.h"

#include <functional>
#include "CheckBox.generated.h"

// UE UCheckBox의 축소판. 왼쪽 정사각형 칸에 체크 표시를 그리고, 놓을 때 상태를 뒤집는다.
UCLASS()
class UCheckBox : public UWidget
{
	GENERATED_BODY()

public:
	UCheckBox();

	void SetIsChecked(bool bInChecked) { bIsChecked = bInChecked; }
	bool IsChecked() const { return bIsChecked; }

	// 클릭으로 상태가 바뀐 뒤 불린다 (SetIsChecked로는 불리지 않는다).
	std::function<void(bool)> OnCheckStateChanged;

	virtual void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
	virtual void OnMouseEnter() override { bHovered = true; }
	virtual void OnMouseLeave() override { bHovered = false; }
	virtual bool OnMouseButtonDown() override { bPressed = true; return true; }
	virtual void OnMouseButtonUp(bool bInside) override;

	UPROPERTY(EditAnywhere)
	bool bIsChecked = false;
	UPROPERTY(EditAnywhere)
	FLinearColor BoxColor = FLinearColor(0.12f, 0.15f, 0.20f, 0.95f);
	UPROPERTY(EditAnywhere)
	FLinearColor HoveredBoxColor = FLinearColor(0.20f, 0.25f, 0.32f, 1.0f);
	UPROPERTY(EditAnywhere)
	FLinearColor CheckColor = FLinearColor(1.0f, 1.0f, 1.0f, 1.0f);

private:
	bool bHovered = false;
	bool bPressed = false;
};
