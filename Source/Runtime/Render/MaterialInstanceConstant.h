// Source/Runtime/Render/MaterialInstanceConstant.h
// .mat 파일로 저장되는 머티리얼 인스턴스. UE의 UMaterialInstanceConstant 자리다.
// 파일에는 "MaterialClass": "MaterialInstanceConstant", "Parent": 부모 경로, 덮어쓴 파라미터만 들어간다.
#pragma once

#include "MaterialInstance.h"
#include "MaterialInstanceConstant.generated.h"

UCLASS()
class UMaterialInstanceConstant : public UMaterialInstance
{
	GENERATED_BODY()

public:
	UMaterialInstanceConstant() = default;
	virtual ~UMaterialInstanceConstant() override = default;

	// 에디터에서 쓰는 이름 (UE의 Set*ParameterValueEditorOnly). 바꾼 뒤 자식 인스턴스에도 알린다
	void SetScalarParameterValueEditorOnly(const FString& Name, float Value);
	void SetVectorParameterValueEditorOnly(const FString& Name, const FVector4& Value);
	void SetTextureParameterValueEditorOnly(const FString& Name, UTexture2D* Value);
	bool SetParentEditorOnly(UMaterialInterface* NewParent) { return SetParent(NewParent); }

	using Super::Serialize;
	// .mat 파일 내용. 불러오면 부모를 찾고 렌더 상태를 만든다
	virtual void Serialize(FStructuredArchive::FRecord Record) override;
};
