#include "EnginePCH.h"

#include "Components/DecalComponent.h"
#include "DecalActor.h"
#include "Asset/AssetManager.h"
#include "Render/MaterialInstanceDynamic.h"


ADecalActor::ADecalActor() {
	DecalComponent = CreateDefaultSubobject<UDecalComponent>("UDecalComponent");
	SetRootComponent(DecalComponent);

	BillboardComponent = CreateDefaultSubobject<UBillboardComponent>("UBillboardComponent");
	BillboardComponent->SetEditorIcon(true);
	BillboardComponent->SetIconSize(2.0f);
	BillboardComponent->SetHiddenInGame(true);
	BillboardComponent->SetupAttachment(DecalComponent);
	BillboardComponent->SetHiddenInDetails(true);

	UMaterialInterface* Base = UAssetManager::GetAssetByPath<UMaterialInterface>("BillboardMaterial");
	UTexture2D* Icon = UAssetManager::Get().LoadTexture("Engine/Icons/Decal.png");
	if (Base && Icon)
	{
		UMaterialInstanceDynamic* IconMat = UMaterialInstanceDynamic::Create(Base);
		IconMat->SetTextureParameterValue("BaseColorTexture", Icon);
		BillboardComponent->SetMaterial(0, IconMat);
	}
}