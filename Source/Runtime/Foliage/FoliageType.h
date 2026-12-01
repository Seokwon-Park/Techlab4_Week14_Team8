// Source/Runtime/Foliage/FoliageType.h   (담당: B)
// Foliage 데이터 두 가지. AInstancedFoliageActor가 UPROPERTY 배열로 들고 .scene에 저장한다.
//   FFoliageType     : 메시 하나와 그 메시를 칠할 때의 규칙 (UE UFoliageType_InstancedStaticMesh 자리)
//   FFoliageInstance : 놓인 인스턴스 하나 = 어느 타입인지 + 월드 Transform (UE FFoliageInstance 자리)
// 리플렉션은 구조체 안의 TArray를 저장하지 못해서, 인스턴스를 타입 안에 두지 않고 Type 번호로 가리킨다.
#pragma once

#include "Core/EngineString.h"
#include "Math/Transform.h"
#include "UObject/Class.h"
#include "FoliageType.generated.h"

USTRUCT()
struct FFoliageType
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere) FString Mesh;                  // 스태틱 메시 에셋 경로
	UPROPERTY(EditAnywhere) bool bPaint = true;            // 칠할 대상에 포함 (Foliage 탭 목록 왼쪽 체크)
	// Painting
	UPROPERTY(EditAnywhere) float Density = 100.0f;        // 1000 x 1000 cm(10m x 10m)당 개수
	UPROPERTY(EditAnywhere) float Radius = 0.0f;           // 인스턴스 사이 최소 거리 (cm)
	UPROPERTY(EditAnywhere) float ScaleMin = 1.0f;
	UPROPERTY(EditAnywhere) float ScaleMax = 1.0f;
	// Placement
	UPROPERTY(EditAnywhere) bool bAlignToNormal = true;
	UPROPERTY(EditAnywhere) bool bRandomYaw = true;
	UPROPERTY(EditAnywhere) float HeightMin = -262144.0f;  // 이 높이 범위 안에만 놓는다 (cm)
	UPROPERTY(EditAnywhere) float HeightMax = 262144.0f;
	UPROPERTY(EditAnywhere) float SlopeMin = 0.0f;         // 이 경사 범위 안에만 놓는다 (도)
	UPROPERTY(EditAnywhere) float SlopeMax = 45.0f;
	// Instance Settings
	UPROPERTY(EditAnywhere) float CullDistance = 20000.0f; // 이 거리보다 멀면 그리지 않는다 (cm). 0이면 끝까지 그린다
};

USTRUCT()
struct FFoliageInstance
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere) int32 Type = 0;             // AInstancedFoliageActor::FoliageTypes 번호
	UPROPERTY(EditAnywhere) FTransform Transform;       // 월드 기준
};
