// Source/Runtime/Render/MaterialInstance.h
// 부모 머티리얼 + 덮어쓴 파라미터. UE의 UMaterialInstance 자리다.
// 덮어쓰지 않은 값은 부모(UMaterial 또는 다른 인스턴스)를 따라간다. 부모를 에디터에서 고치면 UpdateRenderState로 다시 만든다.
#pragma once

#include "MaterialInterface.h"
#include "MaterialInstance.generated.h"

struct FScalarParameterValue
{
	FString ParameterName;
	float ParameterValue = 0.0f;
};

struct FVectorParameterValue
{
	FString ParameterName;
	FVector4 ParameterValue = FVector4(0, 0, 0, 0);
};

struct FTextureParameterValue
{
	FString ParameterName;
	UTexture2D* ParameterValue = nullptr;
};

// 인스턴스가 부모의 머티리얼 속성 일부를 덮어쓴다. UE의 FMaterialInstanceBasePropertyOverrides 자리다.
// SamplerState / bRenderBeforeDOF는 이 엔진에서 덧붙인 항목이다 (예전 컴포넌트 덮어쓰기 UI가 바꾸던 값).
struct FMaterialInstanceBasePropertyOverrides
{
	bool bOverride_BlendMode = false;
	EMaterialBlendMode BlendMode = EMaterialBlendMode::Opaque;

	bool bOverride_ShadingModel = false;
	EMaterialShadingModel ShadingModel = EMaterialShadingModel::DefaultLit;

	bool bOverride_TwoSided = false;
	bool TwoSided = false;

	bool bOverride_OpacityMaskClipValue = false;
	float OpacityMaskClipValue = 0.333f;

	bool bOverride_SamplerState = false;
	ESamplerState SamplerState = ESamplerState::LinearClamp;

	bool bOverride_RenderBeforeDOF = false;
	bool bRenderBeforeDOF = false;

	bool HasAnyOverride() const
	{
		return bOverride_BlendMode || bOverride_ShadingModel || bOverride_TwoSided || bOverride_OpacityMaskClipValue
			|| bOverride_SamplerState || bOverride_RenderBeforeDOF;
	}
};

// 인스턴스가 갖는 덮어쓰기 전체. 에셋 파일(.mat의 인스턴스)과 씬 파일(인라인 인스턴스)이 같은 형식으로 쓴다
struct FMaterialInstanceOverrides
{
	TArray<FScalarParameterValue> ScalarParameterValues;
	TArray<FVectorParameterValue> VectorParameterValues;
	TArray<FTextureParameterValue> TextureParameterValues;
	FMaterialInstanceBasePropertyOverrides BasePropertyOverrides;

	bool IsEmpty() const
	{
		return ScalarParameterValues.IsEmpty() && VectorParameterValues.IsEmpty() && TextureParameterValues.IsEmpty()
			&& !BasePropertyOverrides.HasAnyOverride();
	}
	void Reset() { *this = FMaterialInstanceOverrides(); }

	// Record 안에 "ScalarParameterValues" 등을 읽고 쓴다
	void Serialize(FStructuredArchive::FRecord Record);
};

UCLASS()
class UMaterialInstance : public UMaterialInterface
{
	GENERATED_BODY()

public:
	UMaterialInstance() = default;
	virtual ~UMaterialInstance() override = default;

	UMaterial* GetMaterial() override;
	const UMaterial* GetMaterial() const override;
	UMaterialInterface* GetParentInterface() const override { return Parent; }
	bool IsMaterialInstance() const override { return true; }

	UMaterialInterface* GetParent() const { return Parent; }

	// 부모를 바꾸고 렌더 상태를 다시 만든다. 자기 자신이나 자기 자손은 부모가 될 수 없다
	bool SetParent(UMaterialInterface* NewParent);

	// 부모의 해석된 값을 복사하고 덮어쓰기를 얹어 렌더 상태를 다시 만든다.
	// bNotifyDependents면 이 인스턴스를 부모로 둔 인스턴스들도 다시 만든다 (모든 인스턴스를 훑으므로 에디터에서만 켠다)
	void UpdateRenderState(bool bNotifyDependents);

	const FMaterialInstanceOverrides& GetOverrides() const { return Overrides; }
	const TArray<FScalarParameterValue>& GetScalarParameterValues() const { return Overrides.ScalarParameterValues; }
	const TArray<FVectorParameterValue>& GetVectorParameterValues() const { return Overrides.VectorParameterValues; }
	const TArray<FTextureParameterValue>& GetTextureParameterValues() const { return Overrides.TextureParameterValues; }
	const FMaterialInstanceBasePropertyOverrides& GetBasePropertyOverrides() const { return Overrides.BasePropertyOverrides; }

	bool IsScalarParameterOverridden(const FString& Name) const;
	bool IsVectorParameterOverridden(const FString& Name) const;
	bool IsTextureParameterOverridden(const FString& Name) const;

	// 덮어쓰기를 지우고 그 값을 부모 값으로 되돌린다
	void ClearScalarParameterOverride(const FString& Name);
	void ClearVectorParameterOverride(const FString& Name);
	void ClearTextureParameterOverride(const FString& Name);
	void ClearParameterValues();

	// 아래 셋은 자식 인스턴스에 알리지 않는다. 에디터에서 바꿨다면 NotifyDependentsChanged를 따로 부른다
	// 덮어쓰기 목록을 통째로 바꾸고 렌더 상태를 다시 만든다
	void SetOverrides(const FMaterialInstanceOverrides& InOverrides);
	// 머티리얼 속성 덮어쓰기를 바꾸고 렌더 상태를 다시 만든다
	void SetBasePropertyOverrides(const FMaterialInstanceBasePropertyOverrides& InOverrides);

	// 경로 없는 인스턴스를 씬에 저장할 때 쓴다. BaseAsset(가장 가까운 에셋) 기준으로 달라진 값 + 중간 인스턴스들이 덮어쓴 값을 모은다
	static FMaterialInstanceOverrides FlattenOverrides(const UMaterialInterface& Material, const UMaterialInterface& BaseAsset);

protected:
	// 덮어쓰기를 기록하고 해석된 값에 바로 반영한다 (자식에게는 알리지 않는다)
	bool SetScalarParameterValueInternal(const FString& Name, float Value);
	bool SetVectorParameterValueInternal(const FString& Name, const FVector4& Value);
	bool SetTextureParameterValueInternal(const FString& Name, UTexture2D* Value);

	// 해석된 값에 덮어쓰기를 얹는다
	void ApplyOverrides();

	UMaterialInterface* Parent = nullptr;
	FMaterialInstanceOverrides Overrides;
};
