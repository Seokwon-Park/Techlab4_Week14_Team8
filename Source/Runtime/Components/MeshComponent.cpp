#include "EnginePCH.h"
#include "MeshComponent.h"

#include "Asset/AssetManager.h"
#include "Render/Material.h"
#include "Render/MaterialInstanceDynamic.h"
#include "Render/Texture2D.h"
#include "Serialization/TypeSerializer.h"

UMeshComponent::UMeshComponent()
{
}

UMeshComponent::~UMeshComponent()
{
}

void UMeshComponent::BeginPlay()
{
	Super::BeginPlay();
}

void UMeshComponent::TickComponent(float DeltaTime)
{
	Super::TickComponent(DeltaTime);
}

UMaterialInterface* UMeshComponent::GetMaterial(int32 SlotIndex) const
{
	if (UMaterialInterface* Override = GetOverrideMaterial(SlotIndex))
	{
		return Override;
	}
	return GetDefaultMaterial(SlotIndex);
}

UMaterialInterface* UMeshComponent::GetOverrideMaterial(int32 SlotIndex) const
{
	if (SlotIndex < 0 || SlotIndex >= OverrideMaterials.Num())
	{
		return nullptr;
	}
	return OverrideMaterials[SlotIndex];
}

void UMeshComponent::SetMaterial(int32 SlotIndex, UMaterialInterface* InMaterial)
{
	if (SlotIndex < 0)
	{
		return;
	}

	while (OverrideMaterials.Num() <= SlotIndex)
	{
		OverrideMaterials.Add(nullptr);
	}
	OverrideMaterials[SlotIndex] = InMaterial;
	MarkRenderStateDirty();
}

UMaterialInstanceDynamic* UMeshComponent::CreateDynamicMaterialInstance(int32 SlotIndex, UMaterialInterface* SourceMaterial)
{
	if (SlotIndex < 0)
		return nullptr;

	UMaterialInterface* Override = GetOverrideMaterial(SlotIndex);
	if (!SourceMaterial)
	{
		if (UMaterialInstanceDynamic* Existing = Cast<UMaterialInstanceDynamic>(Override))
			return Existing;
		SourceMaterial = GetMaterial(SlotIndex);
	}
	if (!SourceMaterial)
		SourceMaterial = UAssetManager::GetAssetByPath<UMaterialInterface>("DefaultMaterial");

	UMaterialInstanceDynamic* Instance = UMaterialInstanceDynamic::Create(SourceMaterial);
	if (Instance)
		SetMaterial(SlotIndex, Instance);
	return Instance;
}

void UMeshComponent::Serialize(FStructuredArchive::FRecord Record)
{
	// StaticMesh(리플렉션)가 먼저 정해져야 슬롯 수가 메시 기준으로 맞는다
	Super::Serialize(Record);

	FArchive& Ar = Record.GetUnderlyingArchive();
	if (Ar.IsLoading())
		ClearOverrideMaterials();

	int32 Num = OverrideMaterials.Num();
	FStructuredArchive::FArray SlotArray = Record.EnterArray("OverrideMaterials", Num);
	for (int32 i = 0; i < Num; ++i)
	{
		UMaterialInterface* Material = Ar.IsSaving() ? OverrideMaterials[i] : nullptr;
		UMaterialInterface::SerializeMaterialReference(SlotArray.EnterElement(), Material);

		if (Ar.IsLoading() && Material)
			SetMaterial(i, Material);   // null이면 덮어쓰기 없음 = 메시 기본값
	}
}
