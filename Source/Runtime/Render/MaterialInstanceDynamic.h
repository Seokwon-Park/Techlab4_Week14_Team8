// Source/Runtime/Render/MaterialInstanceDynamic.h
// 런타임에 만들고 코드로 값을 바꾸는 머티리얼 인스턴스. UE의 UMaterialInstanceDynamic 자리다.
// 컴포넌트 슬롯 덮어쓰기, 차량 라이트처럼 매 프레임 값이 바뀌는 곳, 엔진 내부의 일회용 머티리얼이 쓴다.
// 에셋 파일로 저장되지 않는다. 씬에 저장될 때는 기준 에셋 + 덮어쓴 값으로 들어간다 (UMaterialInterface::SerializeMaterialReference).
#pragma once

#include "MaterialInstance.h"
#include "MaterialInstanceDynamic.generated.h"

UCLASS()
class UMaterialInstanceDynamic : public UMaterialInstance
{
	GENERATED_BODY()

public:
	UMaterialInstanceDynamic() = default;
	virtual ~UMaterialInstanceDynamic() override = default;

	// Parent를 부모로 하는 인스턴스를 만든다. Parent가 null이면 null
	static UMaterialInstanceDynamic* Create(UMaterialInterface* Parent);

	void SetScalarParameterValue(const FString& Name, float Value) { SetScalarParameterValueInternal(Name, Value); }
	void SetVectorParameterValue(const FString& Name, const FVector4& Value) { SetVectorParameterValueInternal(Name, Value); }
	void SetTextureParameterValue(const FString& Name, UTexture2D* Value) { SetTextureParameterValueInternal(Name, Value); }

	// Source가 인스턴스면 그 덮어쓰기를 그대로 가져온다
	void CopyParameterOverrides(const UMaterialInstance* Source);
};
