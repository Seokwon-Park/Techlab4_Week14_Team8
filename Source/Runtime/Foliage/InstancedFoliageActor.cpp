#include "EnginePCH.h"
#include "Foliage/InstancedFoliageActor.h"
#include "Foliage/FoliageInstancedComponent.h"

#include "Asset/AssetManager.h"
#include "Engine/World.h"
#include "Render/Mesh.h"
#include "UObject/UObjectIterator.h"

#include <algorithm>
#include <cmath>

AInstancedFoliageActor::AInstancedFoliageActor()
{
	FoliageComponent = CreateDefaultSubobject<UFoliageInstancedComponent>("FoliageComponent");
	FoliageComponent->SetupAttachment(GetRootComponent());
}

AInstancedFoliageActor* AInstancedFoliageActor::Find(UWorld* World)
{
	if (!World)
		return nullptr;
	for (TObjectIterator<AInstancedFoliageActor> It; It; ++It)
		if (It->GetWorld() == World)
			return *It;
	return nullptr;
}

AInstancedFoliageActor* AInstancedFoliageActor::GetOrCreate(UWorld* World)
{
	if (AInstancedFoliageActor* Existing = Find(World))
		return Existing;
	if (!World)
		return nullptr;
	return Cast<AInstancedFoliageActor>(World->SpawnActor(AInstancedFoliageActor::StaticClass()));
}

int32 AInstancedFoliageActor::FindType(const FString& MeshPath) const
{
	for (int32 Index = 0; Index < FoliageTypes.Num(); ++Index)
		if (FoliageTypes[Index].Mesh == MeshPath)
			return Index;
	return -1;
}

int32 AInstancedFoliageActor::AddType(const FString& MeshPath)
{
	if (const int32 Existing = FindType(MeshPath); Existing >= 0)
		return Existing;
	FFoliageType& Type = FoliageTypes.AddDefaulted_GetRef();
	Type.Mesh = MeshPath;
	OnFoliageChanged();
	return FoliageTypes.Num() - 1;
}

void AInstancedFoliageActor::RemoveType(int32 Index)
{
	if (Index < 0 || Index >= FoliageTypes.Num())
		return;
	RemoveInstancesIf([Index](const FFoliageInstance& Instance) { return Instance.Type == Index; });
	for (FFoliageInstance& Instance : Instances)
		if (Instance.Type > Index)
			--Instance.Type;
	FoliageTypes.RemoveAt(static_cast<uint32>(Index));
	OnFoliageChanged();
}

int32 AInstancedFoliageActor::GetInstanceCount(int32 Type) const
{
	int32 Count = 0;
	for (const FFoliageInstance& Instance : Instances)
		Count += Instance.Type == Type ? 1 : 0;
	return Count;
}

void AInstancedFoliageActor::AddInstance(int32 Type, const FTransform& WorldTransform)
{
	if (Type < 0 || Type >= FoliageTypes.Num())
		return;
	FFoliageInstance& Instance = Instances.AddDefaulted_GetRef();
	Instance.Type = Type;
	Instance.Transform = WorldTransform;
}

void AInstancedFoliageActor::OnFoliageChanged()
{
	bDrawCacheDirty = true;
	// 프록시의 바운드(BVH 컬링에 쓰인다)를 새 인스턴스 범위로
	if (FoliageComponent)
		FoliageComponent->MarkRenderStateDirty();
}

void AInstancedFoliageActor::PostEditChangeProperty(const FProperty& Property)
{
	Super::PostEditChangeProperty(Property);
	OnFoliageChanged();
}

const TArray<AInstancedFoliageActor::FTypeCache>& AInstancedFoliageActor::GetDrawCache() const
{
	if (bDrawCacheDirty)
		RebuildDrawCache();
	return DrawCache;
}

FBox AInstancedFoliageActor::GetInstancesBounds() const
{
	if (bDrawCacheDirty)
		RebuildDrawCache();
	return CachedBounds;
}

void AInstancedFoliageActor::RebuildDrawCache() const
{
	bDrawCacheDirty = false;
	DrawCache.Empty();
	DrawCache.SetNum(FoliageTypes.Num());

	// 타입마다 메시를 찾고 (처음이면 읽는다), 메시 AABB로 인스턴스 경계 구를 만든다
	TArray<FVector> Centers;   // 메시 로컬 AABB 중심
	TArray<float> Radii;       // 메시 로컬 AABB 반대각선
	Centers.SetNum(FoliageTypes.Num());
	Radii.SetNum(FoliageTypes.Num());
	for (int32 TypeIndex = 0; TypeIndex < FoliageTypes.Num(); ++TypeIndex)
	{
		UStaticMesh* Mesh = FoliageTypes[TypeIndex].Mesh.empty() ? nullptr : UAssetManager::GetAssetByPath<UStaticMesh>(FoliageTypes[TypeIndex].Mesh);
		DrawCache[TypeIndex].Mesh = Mesh;
		if (Mesh)
		{
			const FStaticMeshData& Data = Mesh->GetMeshData();
			Centers[TypeIndex] = (Data.AABB.Min + Data.AABB.Max) * 0.5f;
			Radii[TypeIndex] = ((Data.AABB.Max - Data.AABB.Min) * 0.5f).Length();
		}
	}

	bool bHasBounds = false;
	FVector Min(0.0f, 0.0f, 0.0f), Max(0.0f, 0.0f, 0.0f);
	for (const FFoliageInstance& Instance : Instances)
	{
		if (Instance.Type < 0 || Instance.Type >= DrawCache.Num() || !DrawCache[Instance.Type].Mesh)
			continue;
		FTypeCache& Cache = DrawCache[Instance.Type];
		const FMatrix World = Instance.Transform.GetLocalMatrix();
		const FVector& S = Instance.Transform.Scale;
		const float MaxScale = std::max({ std::fabs(S.X), std::fabs(S.Y), std::fabs(S.Z) });
		const FVector Center = World.TransformPosition(Centers[Instance.Type]);
		const float Radius = Radii[Instance.Type] * MaxScale;
		Cache.WorldMatrices.Add(World);
		Cache.Spheres.Add(FVector4(Center.X, Center.Y, Center.Z, Radius));

		const FVector R(Radius, Radius, Radius);
		if (!bHasBounds)
		{
			Min = Center - R;
			Max = Center + R;
			bHasBounds = true;
		}
		else
		{
			Min = FVector(std::min(Min.X, Center.X - Radius), std::min(Min.Y, Center.Y - Radius), std::min(Min.Z, Center.Z - Radius));
			Max = FVector(std::max(Max.X, Center.X + Radius), std::max(Max.Y, Center.Y + Radius), std::max(Max.Z, Center.Z + Radius));
		}
	}
	CachedBounds = FBox{ Min, Max };
}
