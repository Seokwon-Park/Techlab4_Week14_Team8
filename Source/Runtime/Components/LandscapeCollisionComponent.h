#pragma once

#include "PrimitiveComponent.h"
#include "LandscapeCollisionComponent.generated.h"

UCLASS()
class ULandscapeCollisionComponent : public UPrimitiveComponent
{
	GENERATED_BODY()
public:
	ULandscapeCollisionComponent();

protected:
	bool ShouldCreateRenderState() const override { return false; }
	bool ShouldCreatePhysicsState() const override;
	void OnCreatePhysicsState() override;
};