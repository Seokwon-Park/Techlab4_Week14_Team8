#include "EnginePCH.h"

#include "MaterialInstance.h"
#include "MaterialInstanceConstant.h"
#include "MaterialInstanceDynamic.h"
#include "Material.h"

#include "Asset/AssetManager.h"
#include "UObject/UObjectGlobals.h"
#include "Serialization/TypeSerializer.h"
#include "Serialization/MathSerialization.h"

namespace
{
	UTexture2D* FindOrLoadTexture(const FString& Path)
	{
		if (Path.empty()) return nullptr;
		if (UTexture2D* Texture = UAssetManager::GetAssetByPath<UTexture2D>(Path))
			return Texture;
		return UAssetManager::Get().LoadTexture(Path);
	}

	template <typename TValue>
	TValue* FindParam(TArray<TValue>& Values, const FString& Name)
	{
		for (TValue& Value : Values)
		{
			if (Value.ParameterName == Name)
				return &Value;
		}
		return nullptr;
	}

	template <typename TValue>
	const TValue* FindParam(const TArray<TValue>& Values, const FString& Name)
	{
		for (const TValue& Value : Values)
		{
			if (Value.ParameterName == Name)
				return &Value;
		}
		return nullptr;
	}

	template <typename TValue>
	void RemoveParam(TArray<TValue>& Values, const FString& Name)
	{
		for (int32 i = Values.Num() - 1; i >= 0; --i)
		{
			if (Values[i].ParameterName == Name)
				Values.RemoveAt(i);
		}
	}

	bool NearlyEqual(float A, float B) { return std::fabs(A - B) <= 1.0e-6f; }
	bool NearlyEqual(const FVector4& A, const FVector4& B)
	{
		return NearlyEqual(A.X, B.X) && NearlyEqual(A.Y, B.Y) && NearlyEqual(A.Z, B.Z) && NearlyEqual(A.W, B.W);
	}

	// BasePropertyOverrides에서 bOverride_X가 켜진 항목만 쓴다. 불러올 때는 필드가 있으면 켠다
	template <typename T>
	void SerializeOverrideField(FStructuredArchive::FRecord& Record, const char* Name, bool& bOverride, T& Value)
	{
		FArchive& Ar = Record.GetUnderlyingArchive();
		if (TOptional<FStructuredArchive::FSlot> Slot = Record.TryEnterField(Name, bOverride))
		{
			Slot.GetValue() << Value;
			if (Ar.IsLoading())
				bOverride = true;
		}
		else if (Ar.IsLoading())
		{
			bOverride = false;
		}
	}

	template <typename TEnum>
	void SerializeOverrideEnum(FStructuredArchive::FRecord& Record, const char* Name, bool& bOverride, TEnum& Value,
		const char* (*ToString)(TEnum), TEnum (*FromString)(const FString&))
	{
		FArchive& Ar = Record.GetUnderlyingArchive();
		if (TOptional<FStructuredArchive::FSlot> Slot = Record.TryEnterField(Name, bOverride))
		{
			FString Text = Ar.IsSaving() ? FString(ToString(Value)) : FString();
			Slot.GetValue() << Text;
			if (Ar.IsLoading())
			{
				Value = FromString(Text);
				bOverride = true;
			}
		}
		else if (Ar.IsLoading())
		{
			bOverride = false;
		}
	}
}

// ───────── FMaterialInstanceOverrides ─────────

void FMaterialInstanceOverrides::Serialize(FStructuredArchive::FRecord Record)
{
	FArchive& Ar = Record.GetUnderlyingArchive();

	if (TOptional<FStructuredArchive::FSlot> Slot = Record.TryEnterField("ScalarParameterValues", true))
	{
		int32 Num = ScalarParameterValues.Num();
		FStructuredArchive::FArray Array = Slot.GetValue().EnterArray(Num);
		if (Ar.IsLoading())
			ScalarParameterValues.SetNum(Num);
		for (int32 i = 0; i < Num; ++i)
		{
			FScalarParameterValue& Value = ScalarParameterValues[i];
			FStructuredArchive::FRecord Element = Array.EnterElement().EnterRecord();
			Element << SA_VALUE("Name", Value.ParameterName) << SA_VALUE("Value", Value.ParameterValue);
		}
	}

	if (TOptional<FStructuredArchive::FSlot> Slot = Record.TryEnterField("VectorParameterValues", true))
	{
		int32 Num = VectorParameterValues.Num();
		FStructuredArchive::FArray Array = Slot.GetValue().EnterArray(Num);
		if (Ar.IsLoading())
			VectorParameterValues.SetNum(Num);
		for (int32 i = 0; i < Num; ++i)
		{
			FVectorParameterValue& Value = VectorParameterValues[i];
			FStructuredArchive::FRecord Element = Array.EnterElement().EnterRecord();
			Element << SA_VALUE("Name", Value.ParameterName) << SA_VALUE("Value", Value.ParameterValue);
		}
	}

	if (TOptional<FStructuredArchive::FSlot> Slot = Record.TryEnterField("TextureParameterValues", true))
	{
		int32 Num = TextureParameterValues.Num();
		FStructuredArchive::FArray Array = Slot.GetValue().EnterArray(Num);
		if (Ar.IsLoading())
			TextureParameterValues.SetNum(Num);
		for (int32 i = 0; i < Num; ++i)
		{
			FTextureParameterValue& Value = TextureParameterValues[i];
			FStructuredArchive::FRecord Element = Array.EnterElement().EnterRecord();
			// 텍스처는 경로로. 빈 문자열 = "텍스처 없음"으로 덮어쓰기
			FString Path = Ar.IsSaving() && Value.ParameterValue ? Value.ParameterValue->GetPath() : FString();
			Element << SA_VALUE("Name", Value.ParameterName) << SA_VALUE("Value", Path);
			if (Ar.IsLoading())
				Value.ParameterValue = FindOrLoadTexture(Path);
		}
	}

	FMaterialInstanceBasePropertyOverrides& Base = BasePropertyOverrides;
	bool bHasBase = Ar.IsSaving() && Base.HasAnyOverride();
	if (TOptional<FStructuredArchive::FSlot> Slot = Record.TryEnterField("BasePropertyOverrides", bHasBase))
	{
		FStructuredArchive::FRecord BaseRecord = Slot.GetValue().EnterRecord();
		SerializeOverrideEnum(BaseRecord, "BlendMode", Base.bOverride_BlendMode, Base.BlendMode,
			&MaterialBlendModeToString, &StringToMaterialBlendMode);
		SerializeOverrideEnum(BaseRecord, "ShadingModel", Base.bOverride_ShadingModel, Base.ShadingModel,
			&MaterialShadingModelToString, &StringToMaterialShadingModel);
		SerializeOverrideField(BaseRecord, "TwoSided", Base.bOverride_TwoSided, Base.TwoSided);
		SerializeOverrideField(BaseRecord, "OpacityMaskClipValue", Base.bOverride_OpacityMaskClipValue, Base.OpacityMaskClipValue);
		SerializeOverrideEnum(BaseRecord, "SamplerState", Base.bOverride_SamplerState, Base.SamplerState,
			&SamplerStateToString, &StringToSamplerState);
		SerializeOverrideField(BaseRecord, "RenderBeforeDOF", Base.bOverride_RenderBeforeDOF, Base.bRenderBeforeDOF);
	}
	else if (Ar.IsLoading())
	{
		Base = FMaterialInstanceBasePropertyOverrides();
	}
}

// ───────── UMaterialInstance ─────────

UMaterial* UMaterialInstance::GetMaterial()
{
	// 부모 고리가 잘못 이어져도 멈추도록 깊이를 제한한다
	UMaterialInterface* Current = Parent;
	for (int32 Depth = 0; Current && Depth < 64; ++Depth)
	{
		if (UMaterial* Material = Cast<UMaterial>(Current))
			return Material;
		Current = Current->GetParentInterface();
	}
	return nullptr;
}

const UMaterial* UMaterialInstance::GetMaterial() const
{
	return const_cast<UMaterialInstance*>(this)->GetMaterial();
}

bool UMaterialInstance::SetParent(UMaterialInterface* NewParent)
{
	// 자기 자신이나 자기 자손을 부모로 삼으면 고리가 생긴다
	for (const UMaterialInterface* Current = NewParent; Current; Current = Current->GetParentInterface())
	{
		if (Current == this)
		{
			HTR_LOG(Warning, "MaterialInstance: cannot set parent (circular reference)");
			return false;
		}
	}

	Parent = NewParent;
	UpdateRenderState(true);
	return true;
}

void UMaterialInstance::UpdateRenderState(bool bNotifyDependents)
{
	if (Parent)
	{
		CopyRenderStateFrom(*Parent);
		EnsureParamBufferLike(*Parent);
	}
	ApplyOverrides();
	if (bNotifyDependents)
		NotifyDependentsChanged();
}

void UMaterialInstance::ApplyOverrides()
{
	for (const FScalarParameterValue& Value : Overrides.ScalarParameterValues)
		ApplyScalarParameter(Value.ParameterName, Value.ParameterValue);
	for (const FVectorParameterValue& Value : Overrides.VectorParameterValues)
		ApplyVectorParameter(Value.ParameterName, Value.ParameterValue);
	for (const FTextureParameterValue& Value : Overrides.TextureParameterValues)
		ApplyTextureParameter(Value.ParameterName, Value.ParameterValue);

	const FMaterialInstanceBasePropertyOverrides& Base = Overrides.BasePropertyOverrides;
	if (Base.bOverride_ShadingModel)         ShadingModel = Base.ShadingModel;
	if (Base.bOverride_TwoSided)             bTwoSided = Base.TwoSided;
	if (Base.bOverride_OpacityMaskClipValue) OpacityMaskClipValue = Base.OpacityMaskClipValue;
	if (Base.bOverride_SamplerState)         SamplerState = Base.SamplerState;
	if (Base.bOverride_RenderBeforeDOF)      bRenderBeforeDOF = Base.bRenderBeforeDOF;
	if (Base.bOverride_BlendMode)
	{
		BlendMode = Base.BlendMode;
		SyncLegacyStates();
	}
}

bool UMaterialInstance::IsScalarParameterOverridden(const FString& Name) const
{
	return FindParam(Overrides.ScalarParameterValues, Name) != nullptr;
}

bool UMaterialInstance::IsVectorParameterOverridden(const FString& Name) const
{
	return FindParam(Overrides.VectorParameterValues, Name) != nullptr;
}

bool UMaterialInstance::IsTextureParameterOverridden(const FString& Name) const
{
	return FindParam(Overrides.TextureParameterValues, Name) != nullptr;
}

bool UMaterialInstance::SetScalarParameterValueInternal(const FString& Name, float Value)
{
	if (!FindParameterInfo(Name, EMaterialParameterType::Scalar))
	{
		HTR_LOG(Warning, "MaterialInstance: unknown scalar parameter '{}'", Name);
		return false;
	}
	if (FScalarParameterValue* Existing = FindParam(Overrides.ScalarParameterValues, Name))
		Existing->ParameterValue = Value;
	else
		Overrides.ScalarParameterValues.Add({ Name, Value });
	return ApplyScalarParameter(Name, Value);
}

bool UMaterialInstance::SetVectorParameterValueInternal(const FString& Name, const FVector4& Value)
{
	if (!FindParameterInfo(Name, EMaterialParameterType::Vector))
	{
		HTR_LOG(Warning, "MaterialInstance: unknown vector parameter '{}'", Name);
		return false;
	}
	if (FVectorParameterValue* Existing = FindParam(Overrides.VectorParameterValues, Name))
		Existing->ParameterValue = Value;
	else
		Overrides.VectorParameterValues.Add({ Name, Value });
	return ApplyVectorParameter(Name, Value);
}

bool UMaterialInstance::SetTextureParameterValueInternal(const FString& Name, UTexture2D* Value)
{
	if (!FindParameterInfo(Name, EMaterialParameterType::Texture))
	{
		HTR_LOG(Warning, "MaterialInstance: unknown texture parameter '{}'", Name);
		return false;
	}
	if (FTextureParameterValue* Existing = FindParam(Overrides.TextureParameterValues, Name))
		Existing->ParameterValue = Value;
	else
		Overrides.TextureParameterValues.Add({ Name, Value });
	return ApplyTextureParameter(Name, Value);
}

void UMaterialInstance::ClearScalarParameterOverride(const FString& Name)
{
	RemoveParam(Overrides.ScalarParameterValues, Name);
	float ParentValue = 0.0f;
	if (Parent && Parent->GetScalarParameterValue(Name, ParentValue))
		ApplyScalarParameter(Name, ParentValue);
}

void UMaterialInstance::ClearVectorParameterOverride(const FString& Name)
{
	RemoveParam(Overrides.VectorParameterValues, Name);
	FVector4 ParentValue;
	if (Parent && Parent->GetVectorParameterValue(Name, ParentValue))
		ApplyVectorParameter(Name, ParentValue);
}

void UMaterialInstance::ClearTextureParameterOverride(const FString& Name)
{
	RemoveParam(Overrides.TextureParameterValues, Name);
	UTexture2D* ParentValue = nullptr;
	if (Parent && Parent->GetTextureParameterValue(Name, ParentValue))
		ApplyTextureParameter(Name, ParentValue);
}

void UMaterialInstance::ClearParameterValues()
{
	Overrides.ScalarParameterValues.Reset();
	Overrides.VectorParameterValues.Reset();
	Overrides.TextureParameterValues.Reset();
	UpdateRenderState(false);
}

void UMaterialInstance::SetOverrides(const FMaterialInstanceOverrides& InOverrides)
{
	Overrides = InOverrides;
	UpdateRenderState(false);
}

void UMaterialInstance::SetBasePropertyOverrides(const FMaterialInstanceBasePropertyOverrides& InOverrides)
{
	Overrides.BasePropertyOverrides = InOverrides;
	UpdateRenderState(false);
}

FMaterialInstanceOverrides UMaterialInstance::FlattenOverrides(const UMaterialInterface& Material, const UMaterialInterface& BaseAsset)
{
	FMaterialInstanceOverrides Result;

	// Material에서 BaseAsset 사이의 인스턴스들이 명시적으로 덮어쓴 것 (값이 기준과 같아도 덮어쓰기로 남긴다)
	TArray<const UMaterialInstance*> Chain;
	{
		int32 Depth = 0;
		for (const UMaterialInterface* Current = &Material; Current && Current != &BaseAsset && Depth < 64;
			Current = Current->GetParentInterface(), ++Depth)
		{
			if (const UMaterialInstance* Instance = Cast<UMaterialInstance>(const_cast<UMaterialInterface*>(Current)))
				Chain.Add(Instance);
		}
	}
	auto IsExplicit = [&Chain](EMaterialParameterType Type, const FString& Name)
	{
		for (const UMaterialInstance* Instance : Chain)
		{
			if ((Type == EMaterialParameterType::Scalar && Instance->IsScalarParameterOverridden(Name))
				|| (Type == EMaterialParameterType::Vector && Instance->IsVectorParameterOverridden(Name))
				|| (Type == EMaterialParameterType::Texture && Instance->IsTextureParameterOverridden(Name)))
				return true;
		}
		return false;
	};

	for (const FMaterialParameterInfo& Info : GetParameterInfos())
	{
		const FString Name = Info.Name;
		switch (Info.Type)
		{
		case EMaterialParameterType::Scalar:
		{
			float A = 0.0f, B = 0.0f;
			Material.GetScalarParameterValue(Name, A);
			BaseAsset.GetScalarParameterValue(Name, B);
			if (!NearlyEqual(A, B) || IsExplicit(Info.Type, Name))
				Result.ScalarParameterValues.Add({ Name, A });
			break;
		}
		case EMaterialParameterType::Vector:
		{
			FVector4 A, B;
			Material.GetVectorParameterValue(Name, A);
			BaseAsset.GetVectorParameterValue(Name, B);
			if (!NearlyEqual(A, B) || IsExplicit(Info.Type, Name))
				Result.VectorParameterValues.Add({ Name, A });
			break;
		}
		case EMaterialParameterType::Texture:
		{
			UTexture2D* A = nullptr;
			UTexture2D* B = nullptr;
			Material.GetTextureParameterValue(Name, A);
			BaseAsset.GetTextureParameterValue(Name, B);
			if (A != B || IsExplicit(Info.Type, Name))
				Result.TextureParameterValues.Add({ Name, A });
			break;
		}
		}
	}

	// 머티리얼 속성: 기준과 다르거나 중간 인스턴스가 덮어쓴 것
	FMaterialInstanceBasePropertyOverrides ChainBase;
	for (const UMaterialInstance* Instance : Chain)
	{
		const FMaterialInstanceBasePropertyOverrides& O = Instance->GetBasePropertyOverrides();
		ChainBase.bOverride_BlendMode |= O.bOverride_BlendMode;
		ChainBase.bOverride_ShadingModel |= O.bOverride_ShadingModel;
		ChainBase.bOverride_TwoSided |= O.bOverride_TwoSided;
		ChainBase.bOverride_OpacityMaskClipValue |= O.bOverride_OpacityMaskClipValue;
		ChainBase.bOverride_SamplerState |= O.bOverride_SamplerState;
		ChainBase.bOverride_RenderBeforeDOF |= O.bOverride_RenderBeforeDOF;
	}

	FMaterialInstanceBasePropertyOverrides& Out = Result.BasePropertyOverrides;
	// 블렌드는 실제로 그리는 상태(PSOType/BlendState)에서 정한다. 예전 컴포넌트 UI가 BlendState만 바꾼 경우도 잡힌다
	const EMaterialBlendMode BlendA = Material.ComputeBlendModeFromLegacy();
	const EMaterialBlendMode BlendB = BaseAsset.ComputeBlendModeFromLegacy();
	Out.bOverride_BlendMode = BlendA != BlendB || ChainBase.bOverride_BlendMode;
	Out.BlendMode = BlendA;
	Out.bOverride_ShadingModel = Material.ShadingModel != BaseAsset.ShadingModel || ChainBase.bOverride_ShadingModel;
	Out.ShadingModel = Material.ShadingModel;
	Out.bOverride_TwoSided = Material.bTwoSided != BaseAsset.bTwoSided || ChainBase.bOverride_TwoSided;
	Out.TwoSided = Material.bTwoSided;
	Out.bOverride_OpacityMaskClipValue = !NearlyEqual(Material.OpacityMaskClipValue, BaseAsset.OpacityMaskClipValue)
		|| ChainBase.bOverride_OpacityMaskClipValue;
	Out.OpacityMaskClipValue = Material.OpacityMaskClipValue;
	Out.bOverride_SamplerState = Material.SamplerState != BaseAsset.SamplerState || ChainBase.bOverride_SamplerState;
	Out.SamplerState = Material.SamplerState;
	Out.bOverride_RenderBeforeDOF = Material.bRenderBeforeDOF != BaseAsset.bRenderBeforeDOF || ChainBase.bOverride_RenderBeforeDOF;
	Out.bRenderBeforeDOF = Material.bRenderBeforeDOF;

	return Result;
}

// ───────── UMaterialInstanceConstant ─────────

void UMaterialInstanceConstant::SetScalarParameterValueEditorOnly(const FString& Name, float Value)
{
	if (SetScalarParameterValueInternal(Name, Value))
		NotifyDependentsChanged();
}

void UMaterialInstanceConstant::SetVectorParameterValueEditorOnly(const FString& Name, const FVector4& Value)
{
	if (SetVectorParameterValueInternal(Name, Value))
		NotifyDependentsChanged();
}

void UMaterialInstanceConstant::SetTextureParameterValueEditorOnly(const FString& Name, UTexture2D* Value)
{
	if (SetTextureParameterValueInternal(Name, Value))
		NotifyDependentsChanged();
}

void UMaterialInstanceConstant::Serialize(FStructuredArchive::FRecord Record)
{
	FArchive& Ar = Record.GetUnderlyingArchive();

	FString ClassName = "MaterialInstanceConstant";
	Record << SA_VALUE("MaterialClass", ClassName);

	FString ParentPath;
	if (Ar.IsSaving() && Parent)
	{
		const UMaterialInterface* ParentAsset = Parent->GetBaseAsset();
		ParentPath = ParentAsset ? ParentAsset->GetPath() : FString();
	}
	Record << SA_VALUE("Parent", ParentPath);

	Overrides.Serialize(Record);

	if (Ar.IsLoading())
	{
		UMaterialInterface* NewParent = ParentPath.empty() ? nullptr : UAssetManager::GetAssetByPath<UMaterialInterface>(ParentPath);
		if (!NewParent)
		{
			HTR_LOG(Warning, "MaterialInstanceConstant: parent '{}' not found, using DefaultMaterial", ParentPath);
			NewParent = UAssetManager::GetAssetByPath<UMaterialInterface>("DefaultMaterial");
		}
		if (!SetParent(NewParent))
			SetParent(UAssetManager::GetAssetByPath<UMaterialInterface>("DefaultMaterial"));
	}
}

// ───────── UMaterialInstanceDynamic ─────────

UMaterialInstanceDynamic* UMaterialInstanceDynamic::Create(UMaterialInterface* Parent)
{
	if (!Parent)
		return nullptr;

	UMaterialInstanceDynamic* Instance = NewObject<UMaterialInstanceDynamic>();
	Instance->Parent = Parent;
	Instance->UpdateRenderState(false);   // 갓 만든 인스턴스는 자식이 없다
	return Instance;
}

void UMaterialInstanceDynamic::CopyParameterOverrides(const UMaterialInstance* Source)
{
	if (!Source) return;
	SetOverrides(Source->GetOverrides());
}
