// Source/Runtime/Foliage/InstancedFoliageActor.h   (담당: B)
// UE AInstancedFoliageActor 자리. 레벨에 하나 두고, 그 레벨의 모든 Foliage(타입 목록 + 인스턴스)를 들고 있다.
//
// 저장: FoliageTypes와 Instances가 UPROPERTY 배열이라 .scene에 그대로 들어간다 (인스턴스 = 타입 번호 + 월드 Transform).
// 그리기: UFoliageInstancedComponent 하나가 타입마다 "보이는 인스턴스만" 모아 인스턴싱 드로우 한 번으로 그린다.
// 충돌·NavMesh·그림자에는 들어가지 않는다 (아래 알려진 한계).
//   - 충돌 없음: 플레이어가 풀·작은 돌을 지나간다. 나무처럼 막아야 하는 것은 지금은 스태틱 메시 액터로 놓는다
//   - NavMesh 입력은 스태틱 메시 컴포넌트만 모으므로 Foliage는 길찾기에 영향이 없다
//   - 그림자 패스는 프록시 하나에 행렬 하나만 받아서, 인스턴스마다 다른 행렬을 넘길 수 없다
// 인스턴스 Transform은 월드 기준이다. 이 액터를 옮겨도 인스턴스는 그대로다 (액터는 원점에 둔다).
#pragma once

#include "GameFramework/Actor.h"
#include "Foliage/FoliageType.h"
#include "Math/Box.h"
#include "InstancedFoliageActor.generated.h"

class UFoliageInstancedComponent;
class UStaticMesh;
class UWorld;

UCLASS()
class AInstancedFoliageActor : public AActor
{
	GENERATED_BODY()
public:
	AInstancedFoliageActor();

	// 레벨의 Foliage 액터. 없으면 nullptr
	static AInstancedFoliageActor* Find(UWorld* World);
	// 없으면 원점에 하나 만든다 (Foliage 탭에서 타입을 처음 추가할 때)
	static AInstancedFoliageActor* GetOrCreate(UWorld* World);

	const TArray<FFoliageType>& GetFoliageTypes() const { return FoliageTypes; }
	// 값을 고친 뒤 OnFoliageChanged를 부른다
	FFoliageType* GetFoliageType(int32 Index) { return Index >= 0 && Index < FoliageTypes.Num() ? &FoliageTypes[Index] : nullptr; }
	int32 FindType(const FString& MeshPath) const;
	// 같은 메시 타입이 있으면 그 번호
	int32 AddType(const FString& MeshPath);
	// 타입과 그 타입의 인스턴스를 지운다. 뒤 타입 번호는 하나씩 당겨진다
	void RemoveType(int32 Index);

	const TArray<FFoliageInstance>& GetInstances() const { return Instances; }
	// Transform을 고칠 때 (Foliage Reapply). 고친 뒤 OnFoliageChanged를 부른다. 개수는 AddInstance·RemoveInstancesIf로만 바꾼다
	TArray<FFoliageInstance>& GetMutableInstances() { return Instances; }
	int32 GetInstanceCount(int32 Type) const;
	void AddInstance(int32 Type, const FTransform& WorldTransform);
	// Pred(인스턴스)가 true인 인스턴스를 지우고 지운 수를 돌려준다
	template <typename TPredicate>
	int32 RemoveInstancesIf(TPredicate Pred)
	{
		const int32 Before = Instances.Num();
		int32 Write = 0;
		for (int32 Read = 0; Read < Before; ++Read)
			if (!Pred(Instances[Read]))
				Instances[Write++] = Instances[Read];
		Instances.SetNum(Write);
		return Before - Write;
	}

	// 타입이나 인스턴스를 바꾼 뒤 부른다. 그리기 캐시를 버리고 바운드를 다시 잡는다
	void OnFoliageChanged();
	void PostEditChangeProperty(const FProperty& Property) override;

	// ---- UFoliageInstancedComponent가 쓰는 그리기 캐시 ----
	struct FTypeCache
	{
		UStaticMesh* Mesh = nullptr;
		TArray<FMatrix> WorldMatrices;    // 인스턴스 월드 행렬
		TArray<FVector4> Spheres;         // xyz 중심, w 반지름 (월드). 거리·절두체 컬링용
	};
	// 바뀐 뒤 처음 부를 때 다시 만든다
	const TArray<FTypeCache>& GetDrawCache() const;
	// 모든 인스턴스를 덮는 월드 박스 (없으면 원점 크기 0)
	FBox GetInstancesBounds() const;

	UFoliageInstancedComponent* GetFoliageComponent() const { return FoliageComponent; }

private:
	void RebuildDrawCache() const;

	UPROPERTY() TArray<FFoliageType> FoliageTypes;
	UPROPERTY() TArray<FFoliageInstance> Instances;

	UFoliageInstancedComponent* FoliageComponent = nullptr;

	mutable TArray<FTypeCache> DrawCache;
	mutable FBox CachedBounds{};
	mutable bool bDrawCacheDirty = true;
};
