#include "EnginePCH.h"
#include "BlendSpace2D.h"
#include "Serialization/MathSerialization.h"

#include <algorithm>
#include <cmath>

namespace
{
	constexpr float SampleEpsilon = 1e-4f;   // 정규화 공간에서 "같은 자리"로 보는 거리

	float Cross(const FVector2& A, const FVector2& B, const FVector2& C)
	{
		return (B.X - A.X) * (C.Y - A.Y) - (B.Y - A.Y) * (C.X - A.X);
	}

	float DistSq(const FVector2& A, const FVector2& B)
	{
		const float DX = A.X - B.X;
		const float DY = A.Y - B.Y;
		return DX * DX + DY * DY;
	}

	// P가 삼각형 ABC의 외접원 안에 있는가 (들로네 조건). 삼각형 방향(시계/반시계)에 상관없이 판정한다.
	bool InCircumcircle(const FVector2& A, const FVector2& B, const FVector2& C, const FVector2& P)
	{
		const double AX = A.X - P.X, AY = A.Y - P.Y;
		const double BX = B.X - P.X, BY = B.Y - P.Y;
		const double CX = C.X - P.X, CY = C.Y - P.Y;
		const double Det =
			(AX * AX + AY * AY) * (BX * CY - CX * BY) -
			(BX * BX + BY * BY) * (AX * CY - CX * AY) +
			(CX * CX + CY * CY) * (AX * BY - BX * AY);
		const double Orientation = (B.X - A.X) * (C.Y - A.Y) - (B.Y - A.Y) * (C.X - A.X);
		return Orientation > 0.0 ? Det > 1e-12 : Det < -1e-12;
	}

	// P에서 선분 AB 위 가장 가까운 점의 매개변수 t (0~1)
	float ClosestT(const FVector2& A, const FVector2& B, const FVector2& P)
	{
		const FVector2 AB = B - A;
		const float LenSq = AB.X * AB.X + AB.Y * AB.Y;
		if (LenSq <= 1e-12f)
			return 0.0f;
		const float T = ((P.X - A.X) * AB.X + (P.Y - A.Y) * AB.Y) / LenSq;
		return (std::max)(0.0f, (std::min)(1.0f, T));
	}

	void AddWeight(TArray<FBlendSampleWeight>& Out, const TArray<FBlendSample>& Samples, int32 Index, float Weight)
	{
		if (Weight <= 1e-5f)
			return;
		Out.Add(FBlendSampleWeight{ Index, Samples[Index].Animation, Weight });
	}
}

void UBlendSpace2D::SetAxis(int32 Axis, const FBlendParameter& Parameter)
{
	FBlendParameter& Target = Axes[Axis == 0 ? 0 : 1];
	Target = Parameter;
	if (Target.Max <= Target.Min)
		Target.Max = Target.Min + 1.0f;
	Target.GridNum = (std::max)(1, (std::min)(64, Target.GridNum));
	RebuildTriangulation();
}

FVector2 UBlendSpace2D::Normalize(const FVector2& Value) const
{
	return FVector2((Value.X - Axes[0].Min) / (Axes[0].Max - Axes[0].Min), (Value.Y - Axes[1].Min) / (Axes[1].Max - Axes[1].Min));
}

FVector2 UBlendSpace2D::ClampToRange(const FVector2& Value) const
{
	return FVector2((std::max)(Axes[0].Min, (std::min)(Axes[0].Max, Value.X)), (std::max)(Axes[1].Min, (std::min)(Axes[1].Max, Value.Y)));
}

FVector2 UBlendSpace2D::SnapValue(const FVector2& Value) const
{
	FVector2 Result = ClampToRange(Value);
	for (int32 Axis = 0; Axis < 2; ++Axis)
	{
		const FBlendParameter& P = Axes[Axis];
		if (!P.bSnapToGrid)
			continue;
		const float Step = (P.Max - P.Min) / static_cast<float>(P.GridNum);
		Result[Axis] = P.Min + std::round((Result[Axis] - P.Min) / Step) * Step;
	}
	return Result;
}

bool UBlendSpace2D::HasSampleAt(const FVector2& Value, int32 IgnoreIndex) const
{
	const FVector2 N = Normalize(Value);
	for (int32 Index = 0; Index < BlendSampleData.Num(); ++Index)
	{
		if (Index == IgnoreIndex)
			continue;
		const FVector& V = BlendSampleData[Index].SampleValue;
		if (DistSq(Normalize(FVector2(V.X, V.Y)), N) < SampleEpsilon * SampleEpsilon)
			return true;
	}
	return false;
}

int32 UBlendSpace2D::AddSample(UAnimSequence* Animation, const FVector2& Value)
{
	if (!Animation || !std::isfinite(Value.X) || !std::isfinite(Value.Y) || HasSampleAt(Value, INDEX_NONE))
		return INDEX_NONE;
	FBlendSample Sample;
	Sample.Animation = Animation;
	Sample.SampleValue = FVector(Value.X, Value.Y, 0.0f);
	BlendSampleData.Add(Sample);
	RebuildTriangulation();
	return BlendSampleData.Num() - 1;
}

bool UBlendSpace2D::RemoveSample(int32 Index)
{
	if (Index < 0 || Index >= BlendSampleData.Num())
		return false;
	BlendSampleData.RemoveAt(Index);
	RebuildTriangulation();
	return true;
}

bool UBlendSpace2D::SetSampleValue(int32 Index, const FVector2& Value)
{
	if (Index < 0 || Index >= BlendSampleData.Num() || !std::isfinite(Value.X) || !std::isfinite(Value.Y) || HasSampleAt(Value, Index))
		return false;
	BlendSampleData[Index].SampleValue = FVector(Value.X, Value.Y, 0.0f);
	RebuildTriangulation();
	return true;
}

bool UBlendSpace2D::SetSampleAnimation(int32 Index, UAnimSequence* Animation)
{
	if (Index < 0 || Index >= BlendSampleData.Num() || !Animation)
		return false;
	BlendSampleData[Index].Animation = Animation;
	return true;
}

// Bowyer-Watson 들로네 삼각분할.
//  1. 모든 점을 덮는 큰 "슈퍼 삼각형"으로 시작한다.
//  2. 점을 하나씩 넣는다: 외접원 안에 그 점이 들어가는 삼각형들(나쁜 삼각형)을 지우고,
//     그 구멍의 경계 변마다 새 점과 이어 삼각형을 만든다.
//  3. 슈퍼 삼각형 꼭짓점을 쓰는 삼각형을 버린다.
// 샘플 수가 수십 개라 O(n^2)로 충분하다.
void UBlendSpace2D::RebuildTriangulation()
{
	Triangles.Empty();
	const int32 Count = BlendSampleData.Num();
	if (Count < 3)
		return;

	TArray<FVector2> Points;
	for (const FBlendSample& Sample : BlendSampleData)
		Points.Add(Normalize(FVector2(Sample.SampleValue.X, Sample.SampleValue.Y)));
	// 정규화 공간은 대략 0~1이므로 이 정도면 모든 점을 덮는다.
	Points.Add(FVector2(-10.0f, -10.0f));
	Points.Add(FVector2(10.0f, -10.0f));
	Points.Add(FVector2(0.5f, 20.0f));

	struct FTri { int32 A, B, C; };
	TArray<FTri> Work;
	Work.Add(FTri{ Count, Count + 1, Count + 2 });

	for (int32 PointIndex = 0; PointIndex < Count; ++PointIndex)
	{
		const FVector2& P = Points[PointIndex];
		struct FEdge { int32 A, B; };
		TArray<FEdge> Edges;
		for (int32 Index = Work.Num() - 1; Index >= 0; --Index)
		{
			const FTri& T = Work[Index];
			if (!InCircumcircle(Points[T.A], Points[T.B], Points[T.C], P))
				continue;
			Edges.Add(FEdge{ T.A, T.B });
			Edges.Add(FEdge{ T.B, T.C });
			Edges.Add(FEdge{ T.C, T.A });
			Work.RemoveAt(Index);
		}
		// 두 나쁜 삼각형이 함께 쓰는 변은 구멍 안쪽이므로 지운다. 한 번만 나온 변이 경계다.
		for (int32 I = 0; I < Edges.Num(); ++I)
		{
			bool bShared = false;
			for (int32 J = 0; J < Edges.Num(); ++J)
				if (I != J && ((Edges[I].A == Edges[J].A && Edges[I].B == Edges[J].B) || (Edges[I].A == Edges[J].B && Edges[I].B == Edges[J].A)))
					bShared = true;
			if (!bShared)
				Work.Add(FTri{ Edges[I].A, Edges[I].B, PointIndex });
		}
	}

	for (const FTri& T : Work)
	{
		if (T.A >= Count || T.B >= Count || T.C >= Count)
			continue;
		// 거의 납작한 삼각형(한 줄 위의 세 점)은 가중치를 낼 수 없으므로 버린다.
		if (std::fabs(Cross(Points[T.A], Points[T.B], Points[T.C])) < 1e-6f)
			continue;
		FBlendTriangle Triangle;
		Triangle.Indices[0] = T.A;
		Triangle.Indices[1] = T.B;
		Triangle.Indices[2] = T.C;
		Triangles.Add(Triangle);
	}
}

bool UBlendSpace2D::GetSampleWeights(const FVector2& Input, TArray<FBlendSampleWeight>& OutWeights) const
{
	OutWeights.Empty();
	const int32 Count = BlendSampleData.Num();
	if (Count == 0)
		return false;
	if (Count == 1)
	{
		AddWeight(OutWeights, BlendSampleData, 0, 1.0f);
		return true;
	}

	const FVector2 P = Normalize(ClampToRange(FVector2(std::isfinite(Input.X) ? Input.X : 0.0f, std::isfinite(Input.Y) ? Input.Y : 0.0f)));
	auto PointOf = [this](int32 Index)
	{
		const FVector& V = BlendSampleData[Index].SampleValue;
		return Normalize(FVector2(V.X, V.Y));
	};

	if (!Triangles.IsEmpty())
	{
		// 1) 점을 담은 삼각형: 무게중심 좌표가 그대로 가중치
		for (const FBlendTriangle& T : Triangles)
		{
			const FVector2 A = PointOf(T.Indices[0]);
			const FVector2 B = PointOf(T.Indices[1]);
			const FVector2 C = PointOf(T.Indices[2]);
			const float Area = Cross(A, B, C);
			const float WA = Cross(P, B, C) / Area;
			const float WB = Cross(A, P, C) / Area;
			const float WC = 1.0f - WA - WB;
			if (WA >= -1e-4f && WB >= -1e-4f && WC >= -1e-4f)
			{
				const float Sum = (std::max)(WA, 0.0f) + (std::max)(WB, 0.0f) + (std::max)(WC, 0.0f);
				AddWeight(OutWeights, BlendSampleData, T.Indices[0], (std::max)(WA, 0.0f) / Sum);
				AddWeight(OutWeights, BlendSampleData, T.Indices[1], (std::max)(WB, 0.0f) / Sum);
				AddWeight(OutWeights, BlendSampleData, T.Indices[2], (std::max)(WC, 0.0f) / Sum);
				return !OutWeights.IsEmpty();
			}
		}

		// 2) 삼각형 밖: 바깥 경계 변(삼각형 하나만 쓰는 변) 중 가장 가까운 변 위의 점
		float BestDist = FLT_MAX;
		int32 BestA = 0, BestB = 0;
		float BestT = 0.0f;
		for (int32 I = 0; I < Triangles.Num(); ++I)
		{
			for (int32 E = 0; E < 3; ++E)
			{
				const int32 A = Triangles[I].Indices[E];
				const int32 B = Triangles[I].Indices[(E + 1) % 3];
				bool bShared = false;
				for (int32 J = 0; J < Triangles.Num() && !bShared; ++J)
				{
					if (I == J)
						continue;
					for (int32 F = 0; F < 3; ++F)
					{
						const int32 C = Triangles[J].Indices[F];
						const int32 D = Triangles[J].Indices[(F + 1) % 3];
						if ((A == C && B == D) || (A == D && B == C))
							bShared = true;
					}
				}
				if (bShared)
					continue;
				const float T = ClosestT(PointOf(A), PointOf(B), P);
				const FVector2 Q = PointOf(A) + (PointOf(B) - PointOf(A)) * T;
				const float Dist = DistSq(P, Q);
				if (Dist < BestDist)
				{
					BestDist = Dist;
					BestA = A;
					BestB = B;
					BestT = T;
				}
			}
		}
		AddWeight(OutWeights, BlendSampleData, BestA, 1.0f - BestT);
		AddWeight(OutWeights, BlendSampleData, BestB, BestT);
		return !OutWeights.IsEmpty();
	}

	// 3) 삼각형이 없다 (샘플 2개, 또는 모두 한 줄 위): 가장 먼 두 샘플이 정하는 방향으로 줄을 세우고
	//    이웃한 두 샘플 사이 선분 중 가장 가까운 곳을 쓴다.
	int32 FarA = 0, FarB = 1;
	float FarDist = -1.0f;
	for (int32 I = 0; I < Count; ++I)
		for (int32 J = I + 1; J < Count; ++J)
			if (const float D = DistSq(PointOf(I), PointOf(J)); D > FarDist)
			{
				FarDist = D;
				FarA = I;
				FarB = J;
			}
	const FVector2 Origin = PointOf(FarA);
	const FVector2 Dir = PointOf(FarB) - Origin;
	TArray<int32> Order;
	for (int32 I = 0; I < Count; ++I)
		Order.Add(I);
	std::sort(Order.begin(), Order.end(), [&](int32 L, int32 R)
	{
		const FVector2 DL = PointOf(L) - Origin;
		const FVector2 DR = PointOf(R) - Origin;
		return DL.X * Dir.X + DL.Y * Dir.Y < DR.X * Dir.X + DR.Y * Dir.Y;
	});
	float BestDist = FLT_MAX;
	int32 BestA = Order[0], BestB = Order[1];
	float BestT = 0.0f;
	for (int32 I = 0; I + 1 < Order.Num(); ++I)
	{
		const FVector2 A = PointOf(Order[I]);
		const FVector2 B = PointOf(Order[I + 1]);
		const float T = ClosestT(A, B, P);
		const float Dist = DistSq(P, A + (B - A) * T);
		if (Dist < BestDist)
		{
			BestDist = Dist;
			BestA = Order[I];
			BestB = Order[I + 1];
			BestT = T;
		}
	}
	AddWeight(OutWeights, BlendSampleData, BestA, 1.0f - BestT);
	AddWeight(OutWeights, BlendSampleData, BestB, BestT);
	return !OutWeights.IsEmpty();
}

void UBlendSpace2D::Serialize(FStructuredArchive::FRecord Record)
{
	Super::Serialize(Record);

	FArchive& Ar = Record.GetUnderlyingArchive();

	int32 Version = Ar.IsSaving() ? 1 : 0;
	Record << SA_VALUE("Version", Version);
	if (Version != 1)
	{
		Ar.SetError();
		return;
	}

	FString PreviewMeshPath = Ar.IsSaving() ? GetPreviewMeshPath() : FString{};
	Record << SA_VALUE("PreviewMesh", PreviewMeshPath);
	if (Ar.IsLoading())
		SetPreviewMeshPath(std::move(PreviewMeshPath));

	// 축 설정: "AxisX", "AxisY"
	const char* AxisKeys[2] = { "AxisX", "AxisY" };
	for (int32 Axis = 0; Axis < 2; ++Axis)
	{
		FStructuredArchive::FRecord AxisRecord = Record.EnterRecord(AxisKeys[Axis]);
		FBlendParameter& P = Axes[Axis];
		AxisRecord << SA_VALUE("Name", P.DisplayName);
		AxisRecord << SA_VALUE("Min", P.Min);
		AxisRecord << SA_VALUE("Max", P.Max);
		AxisRecord << SA_VALUE("GridNum", P.GridNum);
		AxisRecord << SA_VALUE("SnapToGrid", P.bSnapToGrid);
		if (Ar.IsLoading())
		{
			if (P.Max <= P.Min)
				P.Max = P.Min + 1.0f;
			P.GridNum = (std::max)(1, (std::min)(64, P.GridNum));
		}
	}

	int32 Count = Ar.IsSaving() ? BlendSampleData.Num() : 0;
	auto Samples = Record.EnterArray("Samples", Count);
	if (Ar.IsLoading())
		BlendSampleData.SetNum(Count);

	for (int32 Index = 0; Index < Count; ++Index)
	{
		auto SampleRecord = Samples.EnterElement().EnterRecord();
		FBlendSample& Sample = BlendSampleData[Index];
		UObject* Animation = Ar.IsLoading() ? nullptr : Sample.Animation;
		SampleRecord << SA_VALUE("Animation", Animation);
		SampleRecord << SA_VALUE("SampleValue", Sample.SampleValue);
		if (Ar.IsLoading())
			Sample.Animation = static_cast<UAnimSequence*>(Animation);
	}

	if (Ar.IsLoading())
	{
		// 애니메이션을 찾지 못한 샘플은 섞을 수 없으므로 뺀다.
		for (int32 Index = BlendSampleData.Num() - 1; Index >= 0; --Index)
			if (!BlendSampleData[Index].Animation)
				BlendSampleData.RemoveAt(Index);
		RebuildTriangulation();
	}
}
