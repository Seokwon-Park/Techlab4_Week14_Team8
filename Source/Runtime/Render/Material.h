#pragma once

#include "MaterialInterface.h"
#include "Material.generated.h"

// .mat 머티리얼 에셋. UE의 UMaterial 자리다.
// 셰이더·렌더 상태·파라미터 기본값을 직접 갖는다 (UMaterialInterface의 필드가 곧 자기 값).
// 인스턴스는 이 값을 부모로 삼아 덮어쓴 파라미터만 따로 갖는다 (MaterialInstance.h).
UCLASS()
class UMaterial : public UMaterialInterface
{
	GENERATED_BODY()

public:
	UMaterial() = default;
	virtual ~UMaterial() override = default;

	UMaterial* GetMaterial() override { return this; }
	const UMaterial* GetMaterial() const override { return this; }

	// 에디터에서 값을 바꾼 뒤 부른다. 렌더 상태를 맞추고 이 머티리얼을 부모로 둔 인스턴스들에 알린다 (UE의 PostEditChange)
	void PostEditChangeMaterial();

	using Super::Serialize;
	// .mat 파일 / 예전 씬 파일의 인스턴스 값. 객체는 이미 만들어져 있어야 한다.
	virtual void Serialize(FStructuredArchive::FRecord Record) override;
};
