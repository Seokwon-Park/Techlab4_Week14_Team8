#include "EnginePCH.h"
#include "Components/PathFollowingComponent.h"
#include "Components/CapsuleComponent.h"
#include "GameFramework/Character.h"
#include "AI/Navigation/NavigationSubsystem.h"
#include "Debug/DrawDebugHelpers.h"
#include "Engine/World.h"
#include <cmath>

namespace
{
	// 중간 점은 이 반경 안에 들어오면 다음 점으로 넘어간다
	constexpr float WAYPOINT_REACH_RADIUS = 30.0f;

	float Dist2D(const FVector& A, const FVector& B)
	{
		const float X = A.X - B.X;
		const float Y = A.Y - B.Y;
		return std::sqrt(X * X + Y * Y);
	}
}

UPathFollowingComponent::UPathFollowingComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
}

APawn* UPathFollowingComponent::GetControlledPawn() const
{
	return Cast<APawn>(GetOwner());
}

bool UPathFollowingComponent::GetPawnFootLocation(FVector& OutLocation) const
{
	const APawn* Pawn = GetControlledPawn();
	if (!Pawn)
		return false;

	OutLocation = Pawn->GetActorLocation();
	// FindPath의 수직 탐색 범위가 ±0.3m라서 캡슐 중심이 아니라 발 위치로 질의한다
	if (const ACharacter* Character = Cast<ACharacter>(Pawn); Character && Character->CapsuleComponent)
	{
		OutLocation = Character->CapsuleComponent->GetWorldLocation();
		OutLocation.Z -= Character->CapsuleComponent->GetScaledCapsuleHalfHeight();
	}
	return true;
}

bool UPathFollowingComponent::RequestMoveTo(const FVector& Goal)
{
	const bool bWasMoving = bMoving;

	if (bMoving)
		Finish(EPathFollowingResult::Aborted);

	RequestedGoal = Goal;
	Path = FNavPathResult();

	UWorld* World = GetWorld();
	FNavigationSubsystem* Navigation = World ? World->GetSubsystem<FNavigationSubsystem>() : nullptr;
	FVector Start;

	if (Navigation && GetPawnFootLocation(Start))
	{
		Path = Navigation->FindPath(Start, Goal);
	}

	if (!Navigation || !Path.IsValid() || Path.Points.Num() == 0)
	{
		LastResult = EPathFollowingResult::Invalid;
		DrawDebugNavPath(World, RequestedGoal, Path, AcceptanceRadius * CmToWorld, 3.0f);
		HTR_LOG(Warning, "[PathFollowing] no path (status {})", static_cast<int32>(Path.Status));
		return false;
	}

	// 0번 점은 출발점이다
	SegmentIndex = std::min(1, Path.Points.Num() - 1);
	NavigationRevision = Navigation->GetNavigationRevision();

	bMoving = true;
	
	if (!bWasMoving)
	{
		BlockTimer = 0.0f;
		BlockCheckLocation = Start;
	}
	
	return true;
}

void UPathFollowingComponent::AbortMove()
{
	if (bMoving)
		Finish(EPathFollowingResult::Aborted);
}

void UPathFollowingComponent::Finish(EPathFollowingResult Result)
{
	bMoving = false;
	LastResult = Result;
	HTR_LOG(Info, "[PathFollowing] finished: {}", static_cast<int32>(Result));
}

void UPathFollowingComponent::TickComponent(float DeltaTime)
{
	Super::TickComponent(DeltaTime);
	if (!bMoving)
		return;

	UWorld* World = GetWorld();
	const FNavigationSubsystem* Navigation = World ? World->GetSubsystem<FNavigationSubsystem>() : nullptr;
	if (!Navigation || NavigationRevision != Navigation->GetNavigationRevision())
	{
		Finish(EPathFollowingResult::Aborted);
		return;
	}

	DrawDebugNavPath(World, RequestedGoal, Path, AcceptanceRadius * CmToWorld);

	APawn* Pawn = GetControlledPawn();
	FVector Foot;
	if (!Pawn || !GetPawnFootLocation(Foot))
	{
		Finish(EPathFollowingResult::Aborted);
		return;
	}

	const bool bLastPoint = SegmentIndex == Path.Points.Num() - 1;
	const float ReachRadius = (bLastPoint ? AcceptanceRadius : WAYPOINT_REACH_RADIUS) * CmToWorld;
	const FVector Target = Path.Points[SegmentIndex];
	if (Dist2D(Foot, Target) <= ReachRadius)
	{
		if (bLastPoint)
			Finish(Path.Status == ENavPathStatus::Success ? EPathFollowingResult::Success : EPathFollowingResult::Partial);
		else
			++SegmentIndex;
		return;
	}

	const FVector Direction = FVector(Target.X - Foot.X, Target.Y - Foot.Y, 0.0f).GetSafeNormal();
	Pawn->AddMovementInput(Direction, 1.0f);

	BlockTimer += DeltaTime;
	if (BlockTimer >= BlockDetectionTime)
	{
		if (Dist2D(Foot, BlockCheckLocation) < BlockDetectionDistance * CmToWorld)
		{
			Finish(EPathFollowingResult::Blocked);
			return;
		}
		BlockTimer = 0.0f;
		BlockCheckLocation = Foot;
	}
}
