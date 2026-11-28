#pragma once

#include "UI/PanelWidget.h"
#include "Border.generated.h"

class UTexture2D;

// UE UBorder의 축소판. 배경(색 또는 텍스처)을 깔고 Padding만큼 안쪽에 자식을 앵커로 배치한다.
UCLASS()
class UBorder : public UPanelWidget
{
	GENERATED_BODY()

public:
	UBorder();

	virtual void SetGeometry(const FUIRect& InRect, float InScale) override;
	virtual void Paint(FUIDrawList& DrawList, float ParentOpacity) const override;
	virtual void PostEditChangeProperty(const FProperty& Property) override;
	virtual void OnLoaded() override { ResolveTexture(); }

	UPROPERTY(EditAnywhere)
	FLinearColor BrushColor = FLinearColor(0.05f, 0.06f, 0.08f, 0.85f);
	UPROPERTY(EditAnywhere)
	FString TexturePath;
	// 디자인 해상도 기준 픽셀. 왼쪽, 위, 오른쪽, 아래
	UPROPERTY(EditAnywhere)
	FVector4 Padding = FVector4(8.0f, 8.0f, 8.0f, 8.0f);

private:
	void ResolveTexture();

	UTexture2D* Texture = nullptr;
};
