#pragma once

#include "AnimSequence.h"
#include "AnimationAsset.h"
#include "BlendSpace1D.h"
#include "Math/Vector2.h"
#include "BlendSpace2D.generated.h"

// UE의 UBlendSpace (2D). 두 입력(예: Direction, Speed)으로 여러 애니메이션을 섞는다.
//
//   - 샘플은 (X, Y) 자리에 놓은 애니메이션이다. 1D와 같은 FBlendSample을 쓰고 SampleValue의 X, Y를 쓴다.
//   - 샘플을 정규화한 공간(축 범위를 0~1로)에서 들로네 삼각분할로 삼각형을 만든다 (UE5와 같은 방식).
//   - 입력 점이 들어 있는 삼각형의 무게중심 좌표(barycentric)가 세 샘플의 가중치다.
//     삼각형 밖이면 바깥 경계에서 가장 가까운 점을 쓰고, 그 변의 두 샘플을 섞는다.
//   - 샘플이 한 줄에 놓였으면(삼각형이 없으면) 그 줄 위에서 이웃 두 샘플을 섞는다.
//
// 파일은 .blendspace2d (JSON). 1D(.blendspace)와 확장자로 가린다.

struct FBlendParameter
{
	FString DisplayName = "None";
	float Min = 0.0f;
	float Max = 100.0f;
	int32 GridNum = 4;          // 격자 칸 수. 에디터가 격자를 그리고 샘플을 붙인다 (UE의 Grid Divisions)
	bool bSnapToGrid = true;
};

struct FBlendSampleWeight
{
	int32 SampleIndex = -1;
	UAnimSequence* Animation = nullptr;
	float Weight = 0.0f;
};

struct FBlendTriangle
{
	int32 Indices[3] = { 0, 0, 0 };
};

UCLASS()
class UBlendSpace2D : public UAnimationAsset
{
	GENERATED_BODY()

public:
	// 0 = 가로축(X), 1 = 세로축(Y). 범위를 바꾸면 RebuildTriangulation을 불러야 한다 (SetAxis가 부른다).
	const FBlendParameter& GetAxis(int32 Axis) const { return Axes[Axis == 0 ? 0 : 1]; }
	void SetAxis(int32 Axis, const FBlendParameter& Parameter);

	const TArray<FBlendSample>& GetSampleData() const { return BlendSampleData; }
	const TArray<FBlendTriangle>& GetTriangles() const { return Triangles; }

	// 샘플을 더한다. 같은 자리에 샘플이 있거나 애니메이션이 없으면 -1, 아니면 새 샘플 번호.
	int32 AddSample(UAnimSequence* Animation, const FVector2& Value);
	bool RemoveSample(int32 Index);
	// 샘플 자리를 옮긴다. 다른 샘플과 같은 자리면 false.
	bool SetSampleValue(int32 Index, const FVector2& Value);
	bool SetSampleAnimation(int32 Index, UAnimSequence* Animation);
	// Value가 놓일 자리: 축 범위 안으로 자르고, 격자 붙임이 켜져 있으면 가장 가까운 격자점으로.
	FVector2 SnapValue(const FVector2& Value) const;
	FVector2 ClampToRange(const FVector2& Value) const;

	// 입력 (X, Y)에서 각 샘플의 가중치. 합은 1이고 0인 샘플은 넣지 않는다. 샘플이 없으면 false.
	bool GetSampleWeights(const FVector2& Input, TArray<FBlendSampleWeight>& OutWeights) const;

	// 샘플 자리나 축 범위가 바뀌면 삼각형을 다시 만든다.
	void RebuildTriangulation();

	using Super::Serialize;
	void Serialize(FStructuredArchive::FRecord Record) override;

private:
	// 축 범위로 0~1로 바꾼 자리. 축마다 단위가 달라도(각도와 속도) 삼각형이 한쪽으로 찌그러지지 않게 한다.
	FVector2 Normalize(const FVector2& Value) const;
	bool HasSampleAt(const FVector2& Value, int32 IgnoreIndex) const;

	// UE의 이동 블렌드 스페이스처럼 기본은 방향(-180~180도)과 속도(0~600)
	FBlendParameter Axes[2] = { { "Direction", -180.0f, 180.0f, 4, true }, { "Speed", 0.0f, 600.0f, 4, true } };
	TArray<FBlendSample> BlendSampleData;
	TArray<FBlendTriangle> Triangles;
};
