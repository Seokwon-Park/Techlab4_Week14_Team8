#include "EnginePCH.h"
#include "UI/CheckBox.h"

#include <algorithm>

UCheckBox::UCheckBox()
{
	Offsets = FVector4(0.0f, 0.0f, 32.0f, 32.0f);
}

void UCheckBox::OnMouseButtonUp(bool bInside)
{
	bPressed = false;
	if (!bInside) return;
	bIsChecked = !bIsChecked;
	if (OnCheckStateChanged) OnCheckStateChanged(bIsChecked);
}

void UCheckBox::Paint(FUIDrawList& DrawList, float ParentOpacity) const
{
	if (!IsVisible()) return;
	const float Opacity = ParentOpacity * RenderOpacity;

	// 영역 왼쪽, 세로 가운데에 정사각형 칸
	const float Side = std::min(CachedRect.W, CachedRect.H);
	const FUIRect Box{ CachedRect.X, CachedRect.Y + (CachedRect.H - Side) * 0.5f, Side, Side };
	FLinearColor Color = (bHovered || bPressed) ? HoveredBoxColor : BoxColor;
	Color.A *= Opacity;
	DrawList.AddRect(Box, Color);

	if (bIsChecked)
	{
		const float Inset = Side * 0.25f;
		FLinearColor Check = CheckColor;
		Check.A *= Opacity;
		DrawList.AddRect(FUIRect{ Box.X + Inset, Box.Y + Inset, Side - Inset * 2.0f, Side - Inset * 2.0f }, Check);
	}
}
