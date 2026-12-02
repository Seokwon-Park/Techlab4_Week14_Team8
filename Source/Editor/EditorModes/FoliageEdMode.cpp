#include "EnginePCH.h"
#include "Editor/EditorModes/FoliageEdMode.h"

#include "Editor/EditorModes/FoliageModePanel.h"
#include "Editor/HitoriEd/LevelUndoHistory.h"
#include "Collision/HitResult.h"
#include "Collision/Ray.h"
#include "Components/StaticMeshComponent.h"
#include "Debug/DrawDebugHelpers.h"
#include "Engine/World.h"
#include "Foliage/InstancedFoliageActor.h"
#include "Math/EngineMath.h"
#include "Render/Mesh.h"
#include "Landscape/LandscapeComponent.h"

#include <algorithm>
#include <cmath>

namespace
{
	// FoliageModePanel의 FoliageTools 순서
	enum EFoliageTool : int { Select, All, Deselect, Invalid, Lasso, Paint, Reapply, Single, Fill, Erase, Remove, Move };

	constexpr float Pi = 3.14159265f;
	constexpr float AreaPerDensity = 100.0f;   // Density는 10m x 10m(100m²)당 개수
	constexpr int32 MaxAttemptsPerFrame = 400; // Paint 한 프레임에 시도하는 자리 수 상한
	constexpr int32 MaxFillAttempts = 60000;   // Fill 한 번에 시도하는 자리 수 상한

	const FVector4 PaintBrushColor(0.35f, 0.95f, 0.45f, 1.0f);
	const FVector4 EraseBrushColor(1.0f, 0.4f, 0.35f, 1.0f);
	const FVector4 SelectBrushColor(1.0f, 0.65f, 0.15f, 1.0f);
	const FVector4 SelectedInstanceColor(1.0f, 0.55f, 0.1f, 1.0f);
	constexpr int32 MaxSelectionBoxes = 600;   // 고른 인스턴스 상자를 이만큼만 그린다 (All로 수만 개를 골라도 프레임이 버티게)
	constexpr float InvalidToleranceCm = 10.0f; // 표면과 이만큼 넘게 떨어지면 Invalid

	// 위(+Z)를 Normal 쪽으로 세우는 가장 짧은 회전
	FQuat AlignUpTo(const FVector& Normal)
	{
		const FVector Up(0.0f, 0.0f, 1.0f);
		const FVector Cross = FVector::Cross(Up, Normal);
		const float Angle = std::acos(std::clamp(Normal.Z, -1.0f, 1.0f));
		if (Cross.Length() > 1e-4f && Angle > 1e-4f)
			return FQuat::MakeFromAxisAngle(Cross.Normalized(), Angle);
		return FQuat::Identity();
	}

	// 인스턴스 경계 상자 (메시 로컬 AABB의 8 모서리를 월드로). 메시가 없으면 false
	bool InstanceBox(const AInstancedFoliageActor& Foliage, const FFoliageInstance& Instance, FBox& OutBox)
	{
		const TArray<AInstancedFoliageActor::FTypeCache>& Cache = Foliage.GetDrawCache();
		if (Instance.Type < 0 || Instance.Type >= Cache.Num() || !Cache[Instance.Type].Mesh)
			return false;
		const FStaticMeshData& Data = Cache[Instance.Type].Mesh->GetMeshData();
		const FMatrix World = Instance.Transform.GetLocalMatrix();
		for (int32 Corner = 0; Corner < 8; ++Corner)
		{
			const FVector Local((Corner & 1) ? Data.AABB.Max.X : Data.AABB.Min.X, (Corner & 2) ? Data.AABB.Max.Y : Data.AABB.Min.Y,
				(Corner & 4) ? Data.AABB.Max.Z : Data.AABB.Min.Z);
			const FVector P = World.TransformPosition(Local);
			if (Corner == 0)
				OutBox = FBox{ P, P };
			else
			{
				OutBox.Min = FVector(std::min(OutBox.Min.X, P.X), std::min(OutBox.Min.Y, P.Y), std::min(OutBox.Min.Z, P.Z));
				OutBox.Max = FVector(std::max(OutBox.Max.X, P.X), std::max(OutBox.Max.Y, P.Y), std::max(OutBox.Max.Z, P.Z));
			}
		}
		return true;
	}

	bool IsSurfaceAllowed(const UPrimitiveComponent* Component, const FFoliageModePanel::FBrushOptions& Brush)
	{
		if (Cast<ULandscapeComponent>(Component))
			return Brush.bFilterLandscape;
		if (const UStaticMeshComponent* Mesh = Cast<UStaticMeshComponent>(Component))
			return Brush.bFilterStaticMesh && !Mesh->IsEditorIcon();
		return false;   // 빌보드, Foliage 자신 등
	}

	float Distance2D(const FVector& A, const FVector& B)
	{
		const float DX = A.X - B.X, DY = A.Y - B.Y;
		return std::sqrt(DX * DX + DY * DY);
	}

	// 칠할 타입 = 목록에서 체크했고 메시가 읽힌 타입
	TArray<int32> GetPaintTypes(const AInstancedFoliageActor& Foliage)
	{
		TArray<int32> Result;
		const TArray<FFoliageType>& Types = Foliage.GetFoliageTypes();
		const TArray<AInstancedFoliageActor::FTypeCache>& Cache = Foliage.GetDrawCache();
		for (int32 Index = 0; Index < Types.Num(); ++Index)
			if (Types[Index].bPaint && Index < Cache.Num() && Cache[Index].Mesh)
				Result.Add(Index);
		return Result;
	}
}

bool FFoliageEdMode::TraceSurface(UWorld* World, const FRay& Ray, const FFoliageModePanel& Panel, FSurfaceHit& OutHit)
{
	FHitResult Hit;
	if (!World || !World->LineTraceSingle(Ray, Hit) || !IsSurfaceAllowed(Hit.HitComponent, Panel.GetBrush()))
		return false;
	// 법선은 맞은 점 위에서 아래로 다시 쏴서 구한다
	if (!TraceDown(World, Hit.ImpactPoint.X, Hit.ImpactPoint.Y, Hit.ImpactPoint.Z + 1.0f, Panel, OutHit))
	{
		OutHit.Point = Hit.ImpactPoint;
		OutHit.Normal = FVector(0.0f, 0.0f, 1.0f);
		OutHit.Component = Hit.HitComponent;
	}
	return true;
}

bool FFoliageEdMode::TraceDown(UWorld* World, float X, float Y, float TopZ, const FFoliageModePanel& Panel, FSurfaceHit& OutHit)
{
	auto Down = [World](float PX, float PY, float PZ, FHitResult& Hit)
	{
		FRay Ray;
		Ray.Origin = FVector(PX, PY, PZ);
		Ray.Direction = FVector(0.0f, 0.0f, -1.0f);
		return World->LineTraceSingle(Ray, Hit);
	};

	FHitResult Hit;
	if (!World || !Down(X, Y, TopZ, Hit) || !IsSurfaceAllowed(Hit.HitComponent, Panel.GetBrush()))
		return false;
	OutHit.Point = Hit.ImpactPoint;
	OutHit.Component = Hit.HitComponent;

	// 옆 두 점(10cm)의 높이로 법선을 만든다. 둘 중 하나라도 같은 표면에 안 맞으면 위를 본다
	constexpr float Step = 10.0f * CmToWorld;
	FHitResult HitX, HitY;
	if (Down(X + Step, Y, TopZ, HitX) && Down(X, Y + Step, TopZ, HitY) &&
		HitX.HitComponent == Hit.HitComponent && HitY.HitComponent == Hit.HitComponent)
	{
		FVector Normal = FVector::Cross(HitX.ImpactPoint - Hit.ImpactPoint, HitY.ImpactPoint - Hit.ImpactPoint).Normalized();
		if (Normal.Z < 0.0f)
			Normal = Normal * -1.0f;
		OutHit.Normal = Normal.Length() > 0.5f ? Normal : FVector(0.0f, 0.0f, 1.0f);
	}
	else
	{
		OutHit.Normal = FVector(0.0f, 0.0f, 1.0f);
	}
	return true;
}

void FFoliageEdMode::DrawBrush(UWorld* World, const FVector& Center, float Radius, const FVector4& Color) const
{
	// 표면을 따라가는 원. 점마다 위에서 아래로 한 번만 쏴서 높이를 찾는다 (법선은 필요 없어서 TraceDown의 옆 두 레이는 쏘지 않는다)
	constexpr int32 Segments = 32;
	const float Lift = 0.05f;
	const float TopZ = Center.Z + Radius + 50.0f;
	FVector Prev;
	bool bHasPrev = false;
	for (int32 I = 0; I <= Segments; ++I)
	{
		const float Angle = 2.0f * Pi * static_cast<float>(I) / Segments;
		const float X = Center.X + std::cos(Angle) * Radius;
		const float Y = Center.Y + std::sin(Angle) * Radius;
		FRay Ray;
		Ray.Origin = FVector(X, Y, TopZ);
		Ray.Direction = FVector(0.0f, 0.0f, -1.0f);
		FHitResult Hit;
		const FVector Point = World->LineTraceSingle(Ray, Hit) ? Hit.ImpactPoint + FVector(0.0f, 0.0f, Lift) : FVector(X, Y, Center.Z + Lift);
		if (bHasPrev)
			DrawDebugLine(World, Prev, Point, Color);
		Prev = Point;
		bHasPrev = true;
	}
	DrawDebugLine(World, Center + FVector(0.0f, 0.0f, Lift), Center + FVector(0.0f, 0.0f, Lift + Radius * 0.15f), Color);
}

bool FFoliageEdMode::TryPlace(AInstancedFoliageActor& Foliage, int32 TypeIndex, const FSurfaceHit& Hit, TArray<FVector>* Nearby)
{
	const FFoliageType& Type = Foliage.GetFoliageTypes()[TypeIndex];

	// 높이 범위 (cm)
	const float HeightCm = Hit.Point.Z / CmToWorld;
	if (HeightCm < Type.HeightMin || HeightCm > Type.HeightMax)
		return false;
	// 경사 범위 (도) = 법선과 위쪽 사이 각
	const float SlopeDeg = std::acos(std::clamp(Hit.Normal.Z, -1.0f, 1.0f)) * 180.0f / Pi;
	if (SlopeDeg < Type.SlopeMin || SlopeDeg > Type.SlopeMax)
		return false;
	// 같은 타입끼리 최소 간격
	const float MinGap = Type.Radius * CmToWorld;
	if (Nearby && MinGap > 0.0f)
		for (const FVector& Other : *Nearby)
			if (Distance2D(Other, Hit.Point) < MinGap)
				return false;

	std::uniform_real_distribution<float> Unit(0.0f, 1.0f);
	const float Scale = Type.ScaleMin + (Type.ScaleMax - Type.ScaleMin) * Unit(Rng);

	// 회전: 먼저 위(+Z)를 법선 쪽으로 세우고(Align to Normal), 그 다음 법선 둘레로 돌린다(Random Yaw)
	const FVector Up(0.0f, 0.0f, 1.0f);
	const FQuat Rotation0 = Type.bAlignToNormal ? AlignUpTo(Hit.Normal) : FQuat::Identity();
	const FVector Axis = Type.bAlignToNormal ? Hit.Normal : Up;
	FQuat Rotation = Rotation0;
	if (Type.bRandomYaw)
		Rotation = FQuat::MakeFromAxisAngle(Axis, Unit(Rng) * 2.0f * Pi) * Rotation;   // 해밀턴 곱: 오른쪽(정렬)이 먼저

	Foliage.AddInstance(TypeIndex, FTransform(Rotation, Hit.Point, FVector(Scale, Scale, Scale)));
	if (Nearby)
		Nearby->Add(Hit.Point);
	return true;
}

int32 FFoliageEdMode::PaintInBrush(UWorld* World, AInstancedFoliageActor& Foliage, const FVector& Center, float Radius, const FFoliageModePanel& Panel)
{
	const FFoliageModePanel::FBrushOptions& Brush = Panel.GetBrush();
	const float AreaM2 = Pi * Radius * Radius;
	std::uniform_real_distribution<float> Unit(0.0f, 1.0f);
	int32 Placed = 0;

	for (const int32 TypeIndex : GetPaintTypes(Foliage))
	{
		const FFoliageType& Type = Foliage.GetFoliageTypes()[TypeIndex];
		const float Gap = Type.Radius * CmToWorld;

		// 브러시 안(+간격)의 같은 타입 인스턴스: 목표 개수 세기와 최소 간격 검사에 쓴다
		TArray<FVector> Nearby;
		int32 Inside = 0;
		for (const FFoliageInstance& Instance : Foliage.GetInstances())
		{
			if (Instance.Type != TypeIndex)
				continue;
			const float D = Distance2D(Instance.Transform.Location, Center);
			if (D <= Radius + Gap)
				Nearby.Add(Instance.Transform.Location);
			if (D <= Radius)
				++Inside;
		}

		const int32 Target = static_cast<int32>(std::floor(Type.Density / AreaPerDensity * AreaM2 * Brush.PaintDensity));
		const int32 Need = Target - Inside;
		if (Need <= 0)
			continue;

		// 원 안의 고른 점 (반지름은 sqrt로 뽑아야 가운데에 몰리지 않는다). 조건에 안 맞는 자리가 있으니 넉넉히 시도한다
		const int32 Attempts = std::min(Need * 4, MaxAttemptsPerFrame);
		int32 PlacedThisType = 0;
		for (int32 Attempt = 0; Attempt < Attempts && PlacedThisType < Need; ++Attempt)
		{
			const float R = Radius * std::sqrt(Unit(Rng));
			const float Angle = 2.0f * Pi * Unit(Rng);
			FSurfaceHit Hit;
			if (!TraceDown(World, Center.X + std::cos(Angle) * R, Center.Y + std::sin(Angle) * R, Center.Z + Radius + 50.0f, Panel, Hit))
				continue;
			if (TryPlace(Foliage, TypeIndex, Hit, &Nearby))
				++PlacedThisType;
		}
		Placed += PlacedThisType;
	}
	return Placed;
}

int32 FFoliageEdMode::EraseInBrush(AInstancedFoliageActor& Foliage, const FVector& Center, float Radius, float KeepFraction)
{
	const float AreaM2 = Pi * Radius * Radius;
	const TArray<FFoliageInstance>& Instances = Foliage.GetInstances();
	TArray<uint8> Remove;
	Remove.SetNum(Instances.Num());
	int32 Removed = 0;

	for (const int32 TypeIndex : GetPaintTypes(Foliage))
	{
		const FFoliageType& Type = Foliage.GetFoliageTypes()[TypeIndex];
		TArray<int32> Inside;
		for (int32 Index = 0; Index < Instances.Num(); ++Index)
			if (Instances[Index].Type == TypeIndex && Distance2D(Instances[Index].Transform.Location, Center) <= Radius)
				Inside.Add(Index);

		const int32 Keep = static_cast<int32>(std::floor(Type.Density / AreaPerDensity * AreaM2 * std::clamp(KeepFraction, 0.0f, 1.0f)));
		if (Inside.Num() <= Keep)
			continue;
		std::shuffle(Inside.begin(), Inside.end(), Rng);   // 어느 것을 남길지는 고르게
		for (int32 I = Keep; I < Inside.Num(); ++I)
		{
			Remove[Inside[I]] = 1;
			++Removed;
		}
	}
	if (Removed == 0)
		return 0;

	return RemoveMasked(Foliage, Remove);
}

int32 FFoliageEdMode::PlaceSingle(AInstancedFoliageActor& Foliage, const FSurfaceHit& Hit, const FFoliageModePanel& Panel)
{
	const TArray<int32> Types = GetPaintTypes(Foliage);
	if (Types.IsEmpty())
		return 0;
	const FFoliageModePanel::FBrushOptions& Brush = Panel.GetBrush();
	const int32 Mode = Brush.bSingleInstanceMode ? Brush.SingleInstanceType : 0;
	if (Mode == 1)   // Cycle Through: 누를 때마다 다음 타입
	{
		const int32 TypeIndex = Types[CycleIndex++ % Types.Num()];
		return TryPlace(Foliage, TypeIndex, Hit, nullptr) ? 1 : 0;
	}
	if (Mode == 2)   // Random
	{
		std::uniform_int_distribution<int32> Pick(0, Types.Num() - 1);
		return TryPlace(Foliage, Types[Pick(Rng)], Hit, nullptr) ? 1 : 0;
	}
	int32 Placed = 0;   // All Selected: 체크된 타입마다 하나씩
	for (const int32 TypeIndex : Types)
		Placed += TryPlace(Foliage, TypeIndex, Hit, nullptr) ? 1 : 0;
	return Placed;
}

int32 FFoliageEdMode::FillSurface(UWorld* World, AInstancedFoliageActor& Foliage, const FSurfaceHit& Hit, const FFoliageModePanel& Panel)
{
	if (!Hit.Component)
		return 0;
	// 누른 표면(지형이면 지형 전체, 메시면 그 메시)의 월드 박스 안을 채운다
	const FBox Bounds = Hit.Component->CalcBounds();
	const float SizeX = Bounds.Max.X - Bounds.Min.X;
	const float SizeY = Bounds.Max.Y - Bounds.Min.Y;
	if (SizeX <= 0.0f || SizeY <= 0.0f)
		return 0;
	std::uniform_real_distribution<float> Unit(0.0f, 1.0f);
	int32 Placed = 0;

	for (const int32 TypeIndex : GetPaintTypes(Foliage))
	{
		const FFoliageType& Type = Foliage.GetFoliageTypes()[TypeIndex];
		const int32 Target = static_cast<int32>(std::floor(Type.Density / AreaPerDensity * SizeX * SizeY));
		TArray<FVector> Nearby;
		const float Gap = Type.Radius * CmToWorld;
		if (Gap > 0.0f)
			for (const FFoliageInstance& Instance : Foliage.GetInstances())
				if (Instance.Type == TypeIndex)
					Nearby.Add(Instance.Transform.Location);

		const int32 Attempts = std::min(Target * 2, MaxFillAttempts);
		int32 PlacedThisType = 0;
		for (int32 Attempt = 0; Attempt < Attempts && PlacedThisType < Target; ++Attempt)
		{
			FSurfaceHit Sample;
			const float X = Bounds.Min.X + SizeX * Unit(Rng);
			const float Y = Bounds.Min.Y + SizeY * Unit(Rng);
			if (!TraceDown(World, X, Y, Bounds.Max.Z + 1.0f, Panel, Sample) || Sample.Component != Hit.Component)
				continue;   // 다른 물체 위는 채우지 않는다
			if (TryPlace(Foliage, TypeIndex, Sample, Gap > 0.0f ? &Nearby : nullptr))
				++PlacedThisType;
		}
		if (Attempts == MaxFillAttempts && PlacedThisType < Target)
			HTR_LOG(Warning, "Foliage Fill: placed {} of {} (attempt limit {})", PlacedThisType, Target, MaxFillAttempts);
		Placed += PlacedThisType;
	}
	return Placed;
}

void FFoliageEdMode::SyncSelection(const AInstancedFoliageActor* Foliage)
{
	if (Foliage != SelectionOwner)
	{
		Selection.Empty();
		Reapplied.Empty();
		SelectionOwner = Foliage;
	}
	const int32 Count = Foliage ? Foliage->GetInstances().Num() : 0;
	if (Selection.Num() > Count)
		Selection.Empty();   // 다른 곳(타입 지우기 등)에서 인스턴스가 줄어 번호가 어긋났다
	if (Reapplied.Num() > Count)
		Reapplied.Empty();
	Selection.SetNum(Count);   // 새로 칠한 인스턴스는 뒤에 붙고 고르지 않은 채다
}

int32 FFoliageEdMode::RemoveMasked(AInstancedFoliageActor& Foliage, const TArray<uint8>& Mask)
{
	if (Mask.Num() != Foliage.GetInstances().Num())
		return 0;
	int32 Count = 0;
	for (const uint8 Flag : Mask)
		Count += Flag ? 1 : 0;
	if (Count == 0)
		return 0;

	int32 Cursor = 0;   // RemoveInstancesIf는 앞에서부터 한 번씩 묻는다
	Foliage.RemoveInstancesIf([&Mask, &Cursor](const FFoliageInstance&) { return Mask[Cursor++] != 0; });
	// 선택·Reapply 표시도 같은 자리를 지워 번호를 맞춘다
	auto Compact = [&Mask](TArray<uint8>& Flags)
	{
		if (Flags.Num() != Mask.Num())
		{
			Flags.Empty();
			return;
		}
		int32 Write = 0;
		for (int32 Read = 0; Read < Mask.Num(); ++Read)
			if (!Mask[Read])
				Flags[Write++] = Flags[Read];
		Flags.SetNum(Write);
	};
	Compact(Selection);
	Compact(Reapplied);
	Foliage.OnFoliageChanged();
	return Count;
}

int32 FFoliageEdMode::PickInstance(const AInstancedFoliageActor& Foliage, const FRay& Ray)
{
	// 인스턴스 경계 상자와 레이 (슬랩). 가장 가까운 것
	const TArray<FFoliageInstance>& Instances = Foliage.GetInstances();
	const float O[3] = { Ray.Origin.X, Ray.Origin.Y, Ray.Origin.Z };
	const float D[3] = { Ray.Direction.X, Ray.Direction.Y, Ray.Direction.Z };
	int32 Best = -1;
	float BestT = FLT_MAX;
	for (int32 Index = 0; Index < Instances.Num(); ++Index)
	{
		FBox Box;
		if (!InstanceBox(Foliage, Instances[Index], Box))
			continue;
		const float Min[3] = { Box.Min.X, Box.Min.Y, Box.Min.Z };
		const float Max[3] = { Box.Max.X, Box.Max.Y, Box.Max.Z };
		float TEnter = 0.0f, TExit = BestT;
		bool bHit = true;
		for (int32 Axis = 0; Axis < 3 && bHit; ++Axis)
		{
			if (std::fabs(D[Axis]) < 1e-8f)
			{
				bHit = O[Axis] >= Min[Axis] && O[Axis] <= Max[Axis];
				continue;
			}
			float T0 = (Min[Axis] - O[Axis]) / D[Axis];
			float T1 = (Max[Axis] - O[Axis]) / D[Axis];
			if (T0 > T1)
				std::swap(T0, T1);
			TEnter = std::max(TEnter, T0);
			TExit = std::min(TExit, T1);
			bHit = TEnter <= TExit;
		}
		if (bHit && TEnter < BestT)
		{
			BestT = TEnter;
			Best = Index;
		}
	}
	return Best;
}

namespace
{
	// 목록에서 체크된 타입 표시 (타입 번호마다 1)
	TArray<uint8> CheckedTypeMask(const AInstancedFoliageActor& Foliage)
	{
		TArray<uint8> Checked;
		Checked.SetNum(Foliage.GetFoliageTypes().Num());
		for (const int32 Type : GetPaintTypes(Foliage))
			Checked[Type] = 1;
		return Checked;
	}

	bool IsChecked(const TArray<uint8>& Checked, int32 Type)
	{
		return Type >= 0 && Type < Checked.Num() && Checked[Type];
	}
}

void FFoliageEdMode::SelectInBrush(const AInstancedFoliageActor& Foliage, const FVector& Center, float Radius, bool bSelect)
{
	// Lasso: 체크된 타입만 (UE와 같다)
	const TArray<uint8> Checked = CheckedTypeMask(Foliage);
	const TArray<FFoliageInstance>& Instances = Foliage.GetInstances();
	for (int32 Index = 0; Index < Instances.Num() && Index < Selection.Num(); ++Index)
		if (IsChecked(Checked, Instances[Index].Type) && Distance2D(Instances[Index].Transform.Location, Center) <= Radius)
			Selection[Index] = bSelect ? 1 : 0;
}

int32 FFoliageEdMode::SelectAllOfCheckedTypes(AInstancedFoliageActor& Foliage)
{
	SyncSelection(&Foliage);
	const TArray<uint8> Checked = CheckedTypeMask(Foliage);
	int32 Count = 0;
	const TArray<FFoliageInstance>& Instances = Foliage.GetInstances();
	for (int32 Index = 0; Index < Instances.Num(); ++Index)
	{
		Selection[Index] = IsChecked(Checked, Instances[Index].Type) ? 1 : 0;
		Count += Selection[Index];
	}
	return Count;
}

void FFoliageEdMode::ClearSelection()
{
	for (uint8& Flag : Selection)
		Flag = 0;
}

int32 FFoliageEdMode::GetSelectedCount() const
{
	int32 Count = 0;
	for (const uint8 Flag : Selection)
		Count += Flag ? 1 : 0;
	return Count;
}

int32 FFoliageEdMode::SelectInvalid(UWorld* World, AInstancedFoliageActor& Foliage)
{
	// 인스턴스 위 높은 곳에서 아래로 쏴서 맞은 표면과 인스턴스 바닥의 높이 차를 본다.
	// 지형을 조각한 뒤 떠 있거나 묻힌 인스턴스, 아래 표면이 사라진 인스턴스가 걸린다. 체크된 타입만 보고, 지금 선택을 바꾼다
	SyncSelection(&Foliage);
	if (!World)
		return 0;
	const TArray<uint8> Checked = CheckedTypeMask(Foliage);
	const float Tolerance = InvalidToleranceCm * CmToWorld;
	const float Above = 10000.0f * CmToWorld;   // 100m 위에서
	int32 Count = 0;
	const TArray<FFoliageInstance>& Instances = Foliage.GetInstances();
	for (int32 Index = 0; Index < Instances.Num(); ++Index)
	{
		Selection[Index] = 0;
		if (!IsChecked(Checked, Instances[Index].Type))
			continue;
		const FVector& Location = Instances[Index].Transform.Location;
		FRay Ray;
		Ray.Origin = FVector(Location.X, Location.Y, Location.Z + Above);
		Ray.Direction = FVector(0.0f, 0.0f, -1.0f);
		FHitResult Hit;
		const bool bInvalid = !World->LineTraceSingle(Ray, Hit) || std::fabs(Hit.ImpactPoint.Z - Location.Z) > Tolerance;
		Selection[Index] = bInvalid ? 1 : 0;
		Count += Selection[Index];
	}
	return Count;
}

int32 FFoliageEdMode::RemoveSelected(AInstancedFoliageActor& Foliage)
{
	SyncSelection(&Foliage);
	const TArray<uint8> Mask = Selection;   // RemoveMasked가 Selection을 당기므로 사본으로
	return RemoveMasked(Foliage, Mask);
}

int32 FFoliageEdMode::ReapplyInBrush(UWorld* World, AInstancedFoliageActor& Foliage, const FVector& Center, float Radius, const FFoliageModePanel& Panel)
{
	// 브러시 안 인스턴스(체크된 타입)에 지금 타입 설정을 다시 적용한다. 한 획에서 인스턴스마다 한 번만
	//   - 아래 표면에 다시 붙인다 (지형을 조각해 떠 있거나 묻힌 것)
	//   - 높이·경사 범위를 벗어나면 지운다
	//   - Scale Min~Max 밖이면 범위 안에서 다시 뽑는다
	//   - Align to Normal을 새 법선으로 다시 맞춘다. 법선 둘레 회전(Yaw)은 그대로 둔다
	const TArray<uint8> Checked = CheckedTypeMask(Foliage);
	TArray<FFoliageInstance>& Instances = Foliage.GetMutableInstances();
	const TArray<FFoliageType>& Types = Foliage.GetFoliageTypes();
	Reapplied.SetNum(Instances.Num());

	TArray<uint8> Remove;
	Remove.SetNum(Instances.Num());
	std::uniform_real_distribution<float> Unit(0.0f, 1.0f);
	const FVector Up(0.0f, 0.0f, 1.0f);
	int32 Changed = 0;
	for (int32 Index = 0; Index < Instances.Num(); ++Index)
	{
		FFoliageInstance& Instance = Instances[Index];
		if (!IsChecked(Checked, Instance.Type) || Reapplied[Index] || Distance2D(Instance.Transform.Location, Center) > Radius)
			continue;
		Reapplied[Index] = 1;
		const FFoliageType& Type = Types[Instance.Type];

		FSurfaceHit Hit;
		if (!TraceDown(World, Instance.Transform.Location.X, Instance.Transform.Location.Y, Center.Z + Radius + 50.0f, Panel, Hit))
			continue;   // 아래에 칠할 수 있는 표면이 없다 (Filters) → 건드리지 않는다
		const float HeightCm = Hit.Point.Z / CmToWorld;
		const float SlopeDeg = std::acos(std::clamp(Hit.Normal.Z, -1.0f, 1.0f)) * 180.0f / Pi;
		if (HeightCm < Type.HeightMin || HeightCm > Type.HeightMax || SlopeDeg < Type.SlopeMin || SlopeDeg > Type.SlopeMax)
		{
			Remove[Index] = 1;
			++Changed;
			continue;
		}

		// 지금 회전에서 정렬을 풀어 Yaw만 남긴다 (TryPlace: Rotation = Yaw(법선 둘레) × Align)
		const FQuat Old = Instance.Transform.Rotation;
		const FQuat Unalign = AlignUpTo(Old.RotateVector(Up)).Inverse();
		const FVector Forward = (Unalign * Old).RotateVector(FVector(1.0f, 0.0f, 0.0f));
		const float Yaw = std::atan2(Forward.Y, Forward.X);
		const FQuat Align = Type.bAlignToNormal ? AlignUpTo(Hit.Normal) : FQuat::Identity();
		const FVector Axis = Type.bAlignToNormal ? Hit.Normal : Up;
		const FQuat Rotation = FQuat::MakeFromAxisAngle(Axis, Yaw) * Align;

		float Scale = Instance.Transform.Scale.X;
		if (Scale < Type.ScaleMin || Scale > Type.ScaleMax)
			Scale = Type.ScaleMin + (Type.ScaleMax - Type.ScaleMin) * Unit(Rng);

		Instance.Transform = FTransform(Rotation, Hit.Point, FVector(Scale, Scale, Scale));
		++Changed;
	}
	RemoveMasked(Foliage, Remove);
	return Changed;
}

void FFoliageEdMode::DrawSelection(UWorld* World, const AInstancedFoliageActor& Foliage) const
{
	const TArray<FFoliageInstance>& Instances = Foliage.GetInstances();
	int32 Drawn = 0;
	for (int32 Index = 0; Index < Instances.Num() && Index < Selection.Num() && Drawn < MaxSelectionBoxes; ++Index)
	{
		FBox Box;
		if (!Selection[Index] || !InstanceBox(Foliage, Instances[Index], Box))
			continue;
		DrawDebugBox(World, Box, SelectedInstanceColor);
		++Drawn;
	}
}

bool FFoliageEdMode::Tick(UWorld* World, const FRay& Ray, bool bLeftDown, bool bShiftDown, float DeltaTime, const FFoliageModePanel& Panel)
{
	(void)DeltaTime;
	const int32 Tool = Panel.GetTool();
	const bool bPressed = bLeftDown && !bWasDown;
	bWasDown = bLeftDown;

	AInstancedFoliageActor* Foliage = AInstancedFoliageActor::Find(World);
	SyncSelection(Foliage);
	if (Foliage)
		DrawSelection(World, *Foliage);

	// Select: 클릭한 인스턴스를 고른다 (Ctrl = 더하기·빼기). 빈 곳을 누르면 선택을 비운다
	if (Tool == Select)
	{
		EndStroke();
		if (!Foliage)
			return false;
		if (bPressed)
		{
			const bool bCtrl = ImGui::GetIO().KeyCtrl;
			const int32 Picked = PickInstance(*Foliage, Ray);
			if (!bCtrl)
				ClearSelection();
			if (Picked >= 0)
				Selection[Picked] = (bCtrl && Selection[Picked]) ? 0 : 1;
		}
		return bLeftDown;   // Foliage 선택 중에는 액터 선택·기즈모로 넘기지 않는다 (UE와 같다)
	}

	const bool bBrushTool = Tool == Paint || Tool == Erase || Tool == Lasso || Tool == Reapply;
	const bool bClickTool = Tool == Single || Tool == Fill;
	if (!bBrushTool && !bClickTool)
	{
		EndStroke();
		return false;
	}

	FSurfaceHit Hit;
	const bool bHit = TraceSurface(World, Ray, Panel, Hit);
	const float Radius = std::max(Panel.GetBrush().BrushSize * 0.5f * CmToWorld, 0.01f);
	const bool bErase = Tool == Erase || (Tool == Paint && bShiftDown);
	if (bHit && bBrushTool)
	{
		const FVector4& Color = Tool == Lasso ? (bShiftDown ? EraseBrushColor : SelectBrushColor)
			: Tool == Reapply ? SelectBrushColor
			: bErase ? EraseBrushColor : PaintBrushColor;
		DrawBrush(World, Hit.Point, Radius, Color);
	}

	if (!bLeftDown)
	{
		EndStroke();
		return false;
	}
	if (!bStroking)
	{
		if (!bHit)
			return false;   // 표면 밖에서 누른 클릭은 평소처럼 선택으로
		bStroking = true;
		bChanged = false;
		Reapplied.Empty();   // Reapply는 획마다 인스턴스당 한 번
	}

	if (!Foliage || !bHit)
		return true;   // Foliage 타입이 없다 (패널에서 + Foliage로 먼저 추가)

	int32 Changed = 0;
	if (Tool == Lasso)
		SelectInBrush(*Foliage, Hit.Point, Radius, !bShiftDown);   // 선택은 저장하지 않아서 실행 취소 단계가 없다
	else if (Tool == Reapply)
		Changed = ReapplyInBrush(World, *Foliage, Hit.Point, Radius, Panel);
	else if (Tool == Paint && !bShiftDown)
		Changed = PaintInBrush(World, *Foliage, Hit.Point, Radius, Panel);
	else if (bErase)
		Changed = EraseInBrush(*Foliage, Hit.Point, Radius, Tool == Erase ? Panel.GetBrush().EraseDensity : 0.0f);
	else if (bPressed && Tool == Single)
		Changed = PlaceSingle(*Foliage, Hit, Panel);
	else if (bPressed && Tool == Fill)
		Changed = FillSurface(World, *Foliage, Hit, Panel);

	if (Changed > 0)
	{
		Foliage->OnFoliageChanged();
		bChanged = true;
	}
	SyncSelection(Foliage);   // 칠해서 늘어난 인스턴스만큼 선택 배열도 늘린다
	return true;
}

void FFoliageEdMode::EndStroke()
{
	// 획 전체를 레벨 실행 취소 한 단계로 (인스턴스는 .scene에 저장되는 UPROPERTY라 스냅샷에 들어간다)
	if (bStroking && bChanged)
		FLevelUndoHistory::MarkDirty();
	bStroking = false;
	bChanged = false;
}
