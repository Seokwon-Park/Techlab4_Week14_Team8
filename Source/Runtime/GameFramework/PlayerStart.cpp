#include "EnginePCH.h"
#include "PlayerStart.h"

#include "Components/CapsuleComponent.h"

APlayerStart::APlayerStart()
{
	// 루트 캡슐: 위치·회전을 가지는 자리이자, 에디터 Collision 표시에 사람 크기로 보이는 표식.
	// 크기는 계약 2의 에이전트 기본값(반지름 42cm, 높이 192cm)에 맞춰 "여기에 캐릭터가 들어가는가"를 눈으로 확인하게 한다.
	CapsuleComponent = CreateDefaultSubobject<UCapsuleComponent>("CapsuleComponent");
	CapsuleComponent->CapsuleRadius = 42.0f * CmToWorld;
	CapsuleComponent->CapsuleHalfHeight = 96.0f * CmToWorld;
	// 입구 표식이 캐릭터를 밀어내거나 트리거를 건드리면 안 되므로 충돌과 겹침 이벤트를 모두 끈다.
	CapsuleComponent->BodyInstance.CollisionEnabled = ECollisionEnabled::NoCollision;
	CapsuleComponent->bGenerateOverlapEvents = false;
	CapsuleComponent->ShapeColor = FColor(255, 160, 40, 255);// 주황: 트리거(초록)와 구분
	SetRootComponent(CapsuleComponent);
}
