#pragma once

#include "ActorComponent.h"
#include "AI/Navigation/NavigationTypes.h"
#include "PathFollowingComponent.generated.h"

class APawn;

enum class EPathFollowingResult : uint8
{
	Success,
	// NavMesh 밖 목적지라 갈 수 있는 데까지만 갔다
	Partial,
	// 진행이 막혀서 중단
	Blocked,
	// 경로가 없어서 이동하지 않음
	Invalid,
	Aborted,
};

// 소유한 Pawn을 NavMesh 경로를 따라 움직인다
UCLASS()
class UPathFollowingComponent : public UActorComponent
{
	GENERATED_BODY()
public:
	UPathFollowingComponent();
	void TickComponent(float DeltaTime) override;

	// 경로가 없으면 false를 돌려주고 이동하지 않는다
	bool RequestMoveTo(const FVector& Goal);
	void AbortMove();
	bool IsMoving() const { return bMoving; }
	EPathFollowingResult GetLastResult() const { return LastResult; }

	// cm
	UPROPERTY(EditAnywhere)
	float AcceptanceRadius = 50.0f;
	// BlockDetectionTime(s) 동안 BlockDetectionDistance(cm)보다 못 움직이면 막힌 것으로 본다
	UPROPERTY(EditAnywhere)
	float BlockDetectionDistance = 10.0f;
	UPROPERTY(EditAnywhere)
	float BlockDetectionTime = 2.0f;

private:
	APawn* GetControlledPawn() const;
	bool GetPawnFootLocation(FVector& OutLocation) const;
	void Finish(EPathFollowingResult Result);

	FNavPathResult Path;
	FVector RequestedGoal;
	int32 SegmentIndex = 0;
	uint32 NavigationRevision = 0;
	bool bMoving = false;
	EPathFollowingResult LastResult = EPathFollowingResult::Invalid;

	FVector BlockCheckLocation;
	float BlockTimer = 0.0f;
};
