#include "EnginePCH.h"

#include "RenderCommand.h"

#include "MaterialInterface.h"
#include "Material.h"
#include "MaterialInstance.h"
#include "MaterialInstanceDynamic.h"

#include "Asset/AssetManager.h"
#include "UObject/UObjectGlobals.h"
#include "UObject/UObjectIterator.h"
#include "Serialization/TypeSerializer.h"
#include "Serialization/MathSerialization.h"

// ───────── enum ↔ 문자열 ─────────

const char* MaterialDomainToString(EMaterialDomain Domain)
{
	switch (Domain)
	{
	case EMaterialDomain::Particle: return "Particle";
	case EMaterialDomain::Decal:    return "Decal";
	case EMaterialDomain::UI:       return "UI";
	case EMaterialDomain::Surface:
	default:                        return "Surface";
	}
}

EMaterialDomain StringToMaterialDomain(const FString& Str)
{
	if (Str == "Particle") return EMaterialDomain::Particle;
	if (Str == "Decal")    return EMaterialDomain::Decal;
	if (Str == "UI")       return EMaterialDomain::UI;
	return EMaterialDomain::Surface;
}

const char* MaterialBlendModeToString(EMaterialBlendMode Mode)
{
	switch (Mode)
	{
	case EMaterialBlendMode::Masked:      return "Masked";
	case EMaterialBlendMode::Translucent: return "Translucent";
	case EMaterialBlendMode::Additive:    return "Additive";
	case EMaterialBlendMode::Opaque:
	default:                              return "Opaque";
	}
}

EMaterialBlendMode StringToMaterialBlendMode(const FString& Str)
{
	if (Str == "Masked")      return EMaterialBlendMode::Masked;
	if (Str == "Translucent") return EMaterialBlendMode::Translucent;
	if (Str == "Additive")    return EMaterialBlendMode::Additive;
	return EMaterialBlendMode::Opaque;
}

const char* MaterialShadingModelToString(EMaterialShadingModel Model)
{
	return Model == EMaterialShadingModel::Unlit ? "Unlit" : "DefaultLit";
}

EMaterialShadingModel StringToMaterialShadingModel(const FString& Str)
{
	return Str == "Unlit" ? EMaterialShadingModel::Unlit : EMaterialShadingModel::DefaultLit;
}

const char* SamplerStateToString(ESamplerState State)
{
	switch (State)
	{
	case ESamplerState::LinearWrap:        return "LinearWrap";
	case ESamplerState::PointClamp:        return "PointClamp";
	case ESamplerState::LinearWrapUClampV: return "LinearWrapUClampV";
	case ESamplerState::LinearClamp:
	default:                               return "LinearClamp";
	}
}

ESamplerState StringToSamplerState(const FString& Str)
{
	if (Str == "LinearWrap")        return ESamplerState::LinearWrap;
	if (Str == "PointClamp")        return ESamplerState::PointClamp;
	if (Str == "LinearWrapUClampV") return ESamplerState::LinearWrapUClampV;
	return ESamplerState::LinearClamp;
}

// ───────── 파라미터 목록 ─────────
// 셰이더 입력(FForwardMaterialConstants / FStaticMeshMaterialParams)에 들어가는 값들이다.
// 그래프가 없으므로 모든 머티리얼이 같은 목록을 갖는다. 이름은 저장 파일에 그대로 쓰이니 바꾸지 않는다.

const TArray<FMaterialParameterInfo>& UMaterialInterface::GetParameterInfos()
{
	static const TArray<FMaterialParameterInfo> Infos = []
	{
		TArray<FMaterialParameterInfo> Result;
		// Vector
		Result.Add({ .Name = "BaseColor", .Type = EMaterialParameterType::Vector, .Group = "Surface", .Extra = 4, .bIsColor = true });
		// Texture (Extra = 텍스처 슬롯)
		Result.Add({ .Name = "BaseColorTexture", .Type = EMaterialParameterType::Texture, .Group = "Surface", .Extra = 0 });
		Result.Add({ .Name = "NormalTexture", .Type = EMaterialParameterType::Texture, .Group = "Surface", .Extra = 1 });
		// Scalar
		Result.Add({ .Name = "Metallic", .Type = EMaterialParameterType::Scalar, .Group = "Surface", .Min = 0.0f, .Max = 1.0f });
		Result.Add({ .Name = "Roughness", .Type = EMaterialParameterType::Scalar, .Group = "Surface", .Min = 0.03f, .Max = 1.0f });
		Result.Add({ .Name = "EmissiveIntensity", .Type = EMaterialParameterType::Scalar, .Group = "Surface", .Min = 0.0f, .Max = 10.0f });
		Result.Add({ .Name = "FlipNormalY", .Type = EMaterialParameterType::Scalar, .Group = "Surface", .Min = 0.0f, .Max = 1.0f, .bIsBool = true });
		// Forward(Phong) 전용
		Result.Add({ .Name = "SpecularColor", .Type = EMaterialParameterType::Vector, .Group = "Specular (Forward)", .Extra = 3, .bIsColor = true });
		Result.Add({ .Name = "Shininess", .Type = EMaterialParameterType::Scalar, .Group = "Specular (Forward)", .Min = 1.0f, .Max = 256.0f });
		// UV
		Result.Add({ .Name = "UVScrollSpeed", .Type = EMaterialParameterType::Vector, .Group = "UV", .Extra = 2 });
		return Result;
	}();
	return Infos;
}

const FMaterialParameterInfo* UMaterialInterface::FindParameterInfo(const FString& Name, EMaterialParameterType Type)
{
	for (const FMaterialParameterInfo& Info : GetParameterInfos())
	{
		if (Info.Type == Type && Name == Info.Name)
			return &Info;
	}
	return nullptr;
}

bool UMaterialInterface::GetScalarParameterValue(const FString& Name, float& OutValue) const
{
	if (Name == "Metallic")          { OutValue = Metallic; return true; }
	if (Name == "Roughness")         { OutValue = Roughness; return true; }
	if (Name == "EmissiveIntensity") { OutValue = EmissiveIntensity; return true; }
	if (Name == "Shininess")         { OutValue = Shininess; return true; }
	if (Name == "FlipNormalY")       { OutValue = bFlipNormalY ? 1.0f : 0.0f; return true; }
	return false;
}

bool UMaterialInterface::GetVectorParameterValue(const FString& Name, FVector4& OutValue) const
{
	if (Name == "BaseColor")     { OutValue = BaseColor; return true; }
	if (Name == "SpecularColor") { OutValue = FVector4(SpecularColor.X, SpecularColor.Y, SpecularColor.Z, 1.0f); return true; }
	if (Name == "UVScrollSpeed") { OutValue = FVector4(UVScrollSpeed.X, UVScrollSpeed.Y, 0.0f, 0.0f); return true; }
	return false;
}

bool UMaterialInterface::GetTextureParameterValue(const FString& Name, UTexture2D*& OutValue) const
{
	const FMaterialParameterInfo* Info = FindParameterInfo(Name, EMaterialParameterType::Texture);
	if (!Info) return false;
	OutValue = GetTexture(Info->Extra);
	return true;
}

bool UMaterialInterface::ApplyScalarParameter(const FString& Name, float Value)
{
	if (Name == "Metallic")          { Metallic = Value; return true; }
	if (Name == "Roughness")         { Roughness = Value; return true; }
	if (Name == "EmissiveIntensity") { EmissiveIntensity = Value; return true; }
	if (Name == "Shininess")         { Shininess = Value; return true; }
	if (Name == "FlipNormalY")       { bFlipNormalY = Value >= 0.5f; return true; }
	return false;
}

bool UMaterialInterface::ApplyVectorParameter(const FString& Name, const FVector4& Value)
{
	if (Name == "BaseColor")     { BaseColor = Value; return true; }
	if (Name == "SpecularColor") { SpecularColor = FVector(Value.X, Value.Y, Value.Z); return true; }
	if (Name == "UVScrollSpeed") { UVScrollSpeed = FVector2(Value.X, Value.Y); return true; }
	return false;
}

bool UMaterialInterface::ApplyTextureParameter(const FString& Name, UTexture2D* Value)
{
	const FMaterialParameterInfo* Info = FindParameterInfo(Name, EMaterialParameterType::Texture);
	if (!Info) return false;
	SetTexture(Info->Extra, Value);
	return true;
}

// ───────── 렌더 상태 ─────────

void UMaterialInterface::CopyRenderStateFrom(const UMaterialInterface& Source)
{
	ParamLayout = Source.ParamLayout;
	Shader = Source.Shader;
	Textures = Source.Textures;
	PSOType = Source.PSOType;
	BlendState = Source.BlendState;
	bRenderBeforeDOF = Source.bRenderBeforeDOF;
	bTwoSided = Source.bTwoSided;
	DepthStencilState = Source.DepthStencilState;
	SamplerState = Source.SamplerState;

	MaterialDomain = Source.MaterialDomain;
	BlendMode = Source.BlendMode;
	ShadingModel = Source.ShadingModel;
	OpacityMaskClipValue = Source.OpacityMaskClipValue;

	BaseColor = Source.BaseColor;
	SpecularColor = Source.SpecularColor;
	Shininess = Source.Shininess;
	Metallic = Source.Metallic;
	Roughness = Source.Roughness;
	EmissiveIntensity = Source.EmissiveIntensity;
	UVScrollSpeed = Source.UVScrollSpeed;
	bFlipNormalY = Source.bFlipNormalY;
}

void UMaterialInterface::EnsureParamBufferLike(const UMaterialInterface& Source)
{
	// 내용은 매 프레임 갱신되므로 옮기지 않는다
	if (!Source.ParamBuffer) return;
	const uint32 Size = Source.ParamBuffer->GetBufferSize();
	if (!ParamBuffer || ParamBuffer->GetBufferSize() != Size)
		ParamBuffer = RenderCommand::CreateConstantBuffer(Size);
}

void UMaterialInterface::SyncLegacyStates()
{
	// 파티클/빌보드/데칼 등 전용 PSO는 PSOType이 기준이다
	if (!UsesMeshPSO()) return;

	switch (BlendMode)
	{
	case EMaterialBlendMode::Translucent:
		PSOType = EPSOType::StaticMesh_Translucent;
		BlendState = EBlendState::AlphaBlend;
		DepthStencilState = EDepthStencilState::ReadOnly;
		break;
	case EMaterialBlendMode::Additive:
		PSOType = EPSOType::StaticMesh_Additive;
		BlendState = EBlendState::Additive;
		DepthStencilState = EDepthStencilState::ReadOnly;
		break;
	case EMaterialBlendMode::Masked:
	case EMaterialBlendMode::Opaque:
	default:
		PSOType = EPSOType::StaticMesh_Opaque;
		BlendState = EBlendState::Opaque;
		DepthStencilState = EDepthStencilState::Default;
		break;
	}
}

EMaterialBlendMode UMaterialInterface::ComputeBlendModeFromLegacy() const
{
	switch (PSOType)
	{
	case EPSOType::StaticMesh_Translucent:
	case EPSOType::Particle_AlphaBlend:
	case EPSOType::ParticleSprite_AlphaBlend:
	case EPSOType::ParticleTrail_AlphaBlend:
		return EMaterialBlendMode::Translucent;
	case EPSOType::StaticMesh_Additive:
	case EPSOType::Particle_Additive:
	case EPSOType::ParticleSprite_Additive:
	case EPSOType::ParticleTrail_Additive:
		return EMaterialBlendMode::Additive;
	case EPSOType::StaticMesh_Opaque:
		// 에디터 블렌드 콤보는 BlendState만 바꿀 수도 있다
		if (BlendState == EBlendState::AlphaBlend)
			return EMaterialBlendMode::Translucent;
		return BlendMode == EMaterialBlendMode::Masked ? EMaterialBlendMode::Masked : EMaterialBlendMode::Opaque;
	default:
		return BlendMode;
	}
}

void UMaterialInterface::SyncBlendModeFromLegacy()
{
	BlendMode = ComputeBlendModeFromLegacy();

	switch (PSOType)
	{
	case EPSOType::Particle_AlphaBlend:
	case EPSOType::Particle_Additive:
	case EPSOType::ParticleSprite_AlphaBlend:
	case EPSOType::ParticleSprite_Additive:
	case EPSOType::ParticleTrail_AlphaBlend:
	case EPSOType::ParticleTrail_Additive:
		MaterialDomain = EMaterialDomain::Particle;
		break;
	case EPSOType::Decal:
	case EPSOType::DecalAdditive:
		MaterialDomain = EMaterialDomain::Decal;
		break;
	default:
		break;
	}
}

UTexture2D* UMaterialInterface::GetTexture(int32 Slot) const
{
	return Slot >= 0 && Slot < Textures.Num() ? Textures[Slot] : nullptr;
}

void UMaterialInterface::SetTexture(int32 Slot, UTexture2D* Texture)
{
	if (Slot < 0) return;
	while (Textures.Num() <= Slot)
		Textures.Add(nullptr);
	Textures[Slot] = Texture;
}

// ───────── 계층 ─────────

const UMaterialInterface* UMaterialInterface::GetBaseAsset() const
{
	for (const UMaterialInterface* Current = this; Current; Current = Current->GetParentInterface())
	{
		if (!Current->GetPath().empty())
			return Current;
	}
	return nullptr;
}

void UMaterialInterface::NotifyDependentsChanged()
{
	// 먼저 모은 뒤 갱신한다 (갱신 중에 다시 순회하므로)
	TArray<UMaterialInstance*> Children;
	for (TObjectIterator<UMaterialInstance> It; It; ++It)
	{
		UMaterialInstance* Instance = *It;
		if (Instance && Instance != this && Instance->GetParent() == this)
			Children.Add(Instance);
	}
	for (UMaterialInstance* Child : Children)
		Child->UpdateRenderState(true);
}

// ───────── 참조 직렬화 ─────────

void UMaterialInterface::SerializeMaterialReference(FStructuredArchive::FSlot Slot, UMaterialInterface*& Material)
{
	FArchive& Ar = Slot.GetUnderlyingArchive();
	FStructuredArchive::FRecord Record = Slot.EnterRecord();

	// ── 에셋 참조 (UMaterial / UMaterialInstanceConstant / 경로로 등록된 내장 머티리얼) ──
	// 저장과 불러오기가 같은 순서로 같은 함수를 부르게 TryEnterField를 쓴다 (바이너리 포맷에서도 맞도록)
	const bool bIsAsset = Ar.IsSaving() && Material && !Material->GetPath().empty();
	if (TOptional<FStructuredArchive::FSlot> AssetSlot = Record.TryEnterField("Asset", bIsAsset))
	{
		FString Path = Ar.IsSaving() ? Material->GetPath() : FString();
		AssetSlot.GetValue() << Path;
		if (Ar.IsLoading())
		{
			Material = UAssetManager::GetAssetByPath<UMaterialInterface>(Path);
			if (!Material)
				HTR_LOG(Warning, "Load: material '{}' not found", Path);
		}
		return;
	}

	// ── 경로 없는 인스턴스 ──
	const bool bIsInstance = Ar.IsSaving() && Material != nullptr;
	TOptional<FStructuredArchive::FSlot> BaseSlot = Record.TryEnterField("Base", bIsInstance);
	if (!BaseSlot.IsSet())
	{
		if (Ar.IsLoading())
			Material = nullptr;     // 빈 Record = 머티리얼 없음
		return;
	}

	UMaterialInterface* Base = nullptr;
	FString BasePath;
	if (Ar.IsSaving())
	{
		const UMaterialInterface* BaseAsset = Material->GetBaseAsset();
		BasePath = BaseAsset ? BaseAsset->GetPath() : FString("DefaultMaterial");
		Base = BaseAsset ? const_cast<UMaterialInterface*>(BaseAsset) : UAssetManager::GetAssetByPath<UMaterialInterface>("DefaultMaterial");
	}
	BaseSlot.GetValue() << BasePath;

	if (Ar.IsLoading())
	{
		Base = UAssetManager::GetAssetByPath<UMaterialInterface>(BasePath);
		if (!Base)
		{
			HTR_LOG(Warning, "Load: base material '{}' not found, using DefaultMaterial", BasePath);
			Base = UAssetManager::GetAssetByPath<UMaterialInterface>("DefaultMaterial");
		}
	}

	if (Ar.IsSaving())
	{
		// 기준 에셋에서 달라진 값만 쓴다
		FMaterialInstanceOverrides Overrides;
		if (Base)
			Overrides = UMaterialInstance::FlattenOverrides(*Material, *Base);
		if (TOptional<FStructuredArchive::FSlot> OverridesSlot = Record.TryEnterField("Overrides", true))
			Overrides.Serialize(OverridesSlot.GetValue().EnterRecord());
		return;
	}

	// ── 불러오기 ──
	UMaterialInstanceDynamic* Instance = UMaterialInstanceDynamic::Create(Base);
	Material = Instance;
	if (!Instance)
		return;

	if (TOptional<FStructuredArchive::FSlot> OverridesSlot = Record.TryEnterField("Overrides", true))
	{
		FMaterialInstanceOverrides Overrides;
		Overrides.Serialize(OverridesSlot.GetValue().EnterRecord());
		Instance->SetOverrides(Overrides);
	}
	else if (TOptional<FStructuredArchive::FSlot> LegacySlot = Record.TryEnterField("Instance", false))
	{
		// 예전 형식: 인스턴스의 전체 값. 기준 에셋 값 위에 읽은 뒤, 기준과 다른 값만 덮어쓰기로 옮긴다
		UMaterial* Temp = NewObject<UMaterial>();
		Temp->CopyRenderStateFrom(*Base);
		Temp->Serialize(LegacySlot.GetValue().EnterRecord());
		Instance->SetOverrides(UMaterialInstance::FlattenOverrides(*Temp, *Base));
		delete Temp;
	}
}
