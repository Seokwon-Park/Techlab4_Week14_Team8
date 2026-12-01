#pragma once

#include "Engine/PrimitiveSceneProxy.h"
#include "Terrain/TerrainComponent.h"

// UE FLandscapeComponentSceneProxy 자리. 메시가 없어도 그림자 깊이 패스에 청크를 낸다고 알린다
class FTerrainSceneProxy : public FPrimitiveSceneProxy
{
public:
	explicit FTerrainSceneProxy(UTerrainComponent* InComponent) : FPrimitiveSceneProxy(InComponent) {}
	bool HasDynamicShadowElements() const override { return true; }
};