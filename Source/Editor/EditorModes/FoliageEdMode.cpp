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

void FFoliageEdMode::DrawBrush(UWorld* World, const FVector& Center, float Radius, bool bErase, const FFoliageModePanel& Panel) const
{
	// 표면을 따라가는 원. 점마다 위에서 아래로 한 번만 쏴서 높이를 찾는다 (법선은 필요 없어서 TraceDown의 옆 두 레이는 쏘지 않는다)
	(void)Panel;
	constexpr int32 Segments = 32;
	const FVector4& Color = bErase ? EraseBrushColor : PaintBrushColor;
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
	FQuat Rotation = FQuat::Identity();
	FVector Axis = Up;
	if (Type.bAlignToNormal)
	{
		const FVector Cross = FVector::Cross(Up, Hit.Normal);
		const float Angle = std::acos(std::clamp(Hit.Normal.Z, -1.0f, 1.0f));
		if (Cross.Length() > 1e-4f && Angle > 1e-4f)
			Rotation = FQuat::MakeFromAxisAngle(Cross.Normalized(), Angle);
		Axis = Hit.Normal;
	}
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

	int32 Cursor = 0;   // RemoveInstancesIf는 앞에서부터 한 번씩 묻는다
	Foliage.RemoveInstancesIf([&Remove, &Cursor](const FFoliageInstance&) { return Remove[Cursor++] != 0; });
	return Removed;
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

bool FFoliageEdMode::Tick(UWorld* World, const FRay& Ray, bool bLeftDown, bool bShiftDown, float DeltaTime, const FFoliageModePanel& Panel)
{
	(void)DeltaTime;
	const int32 Tool = Panel.GetTool();
	const bool bBrushTool = Tool == Paint || Tool == Erase;
	const bool bClickTool = Tool == Single || Tool == Fill;
	const bool bPressed = bLeftDown && !bWasDown;
	bWasDown = bLeftDown;

	if (!bBrushTool && !bClickTool)
	{
		EndStroke();
		return false;   // Select 등은 아직 없다. 평소처럼 선택
	}

	FSurfaceHit Hit;
	const bool bHit = TraceSurface(World, Ray, Panel, Hit);
	const float Radius = std::max(Panel.GetBrush().BrushSize * 0.5f * CmToWorld, 0.01f);
	const bool bErase = Tool == Erase || (Tool == Paint && bShiftDown);
	if (bHit && bBrushTool)
		DrawBrush(World, Hit.Point, Radius, bErase, Panel);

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
	}

	AInstancedFoliageActor* Foliage = AInstancedFoliageActor::Find(World);
	if (!Foliage || !bHit)
		return true;   // Foliage 타입이 없다 (패널에서 + Foliage로 먼저 추가)

	int32 Changed = 0;
	if (Tool == Paint && !bShiftDown)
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
