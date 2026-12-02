#pragma once

#include "Engine/PrimitiveSceneProxy.h"
#include "Landscape/LandscapeComponent.h"

// UE FLandscapeComponentSceneProxy 자리. 메시가 없어도 그림자 깊이 패스에 청크를 낸다고 알린다
class FLandscapeSceneProxy : public FPrimitiveSceneProxy
{
public:
	explicit FLandscapeSceneProxy(ULandscapeComponent* InComponent) : FPrimitiveSceneProxy(InComponent) {}
	bool HasDynamicShadowElements() const override { return true; }
};