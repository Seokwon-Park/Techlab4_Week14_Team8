#include "EnginePCH.h"

#include "Material.h"

#include "Asset/AssetManager.h"
#include "Serialization/TypeSerializer.h"
#include "Serialization/MathSerialization.h"

namespace
{
	// 저장된 경로로 텍스처를 찾고, 아직 로드 전이면 로드한다
	UTexture2D* FindOrLoadTexture(const FString& Path)
	{
		if (UTexture2D* Texture = UAssetManager::GetAssetByPath<UTexture2D>(Path))
		{
			return Texture;
		}
		return UAssetManager::Get().LoadTexture(Path);
	}

	template <typename T>
	void SerializeOptionalField(FStructuredArchive::FRecord& Record, const char* Name, T& Value)
	{
		if (TOptional<FStructuredArchive::FSlot> FieldSlot = Record.TryEnterField(Name, true))
			FieldSlot.GetValue() << Value;
	}
}

void UMaterial::PostEditChangeMaterial()
{
	SyncLegacyStates();
	NotifyDependentsChanged();
}

void UMaterial::Serialize(FStructuredArchive::FRecord Record)
{
	FArchive& Ar = Record.GetUnderlyingArchive();

	// "Properties": 예전에 리플렉션 프로퍼티(UPROPERTY)로 쓰던 묶음. 같은 모양으로 직접 읽고 쓴다.
	// bRenderBeforeDOF / bTwoSided는 여기에만 있다
	if (TOptional<FStructuredArchive::FSlot> PropertiesSlot = Record.TryEnterField("Properties", true))
	{
		FStructuredArchive::FRecord Properties = PropertiesSlot.GetValue().EnterRecord();
		SerializeOptionalField(Properties, "bRenderBeforeDOF", bRenderBeforeDOF);
		SerializeOptionalField(Properties, "bTwoSided", bTwoSided);
		SerializeOptionalField(Properties, "Metallic", Metallic);
		SerializeOptionalField(Properties, "Roughness", Roughness);
		SerializeOptionalField(Properties, "EmissiveIntensity", EmissiveIntensity);
	}

	// 같은 .mat 확장자를 인스턴스(MaterialInstanceConstant)와 나눠 쓰므로 종류를 남긴다. 없으면 Material
	if (TOptional<FStructuredArchive::FSlot> ClassSlot = Record.TryEnterField("MaterialClass", true))
	{
		FString ClassName = "Material";
		ClassSlot.GetValue() << ClassName;
	}

	// 저장 직전에 실제로 그리는 상태(PSOType/BlendState)에서 BlendMode를 맞춘다.
	// 에디터 디테일 패널은 예전 필드만 바꾸므로, 그대로 저장하면 BlendMode가 어긋난다
	if (Ar.IsSaving())
		SyncBlendModeFromLegacy();

	// ── 머티리얼 상태 속성. 예전 씬 파일에는 없으므로 TryEnterField로 읽는다 ──
	bool bHasExplicitBlendMode = false;
	if (TOptional<FStructuredArchive::FSlot> DomainSlot = Record.TryEnterField("MaterialDomain", true))
	{
		FString Domain = Ar.IsSaving() ? FString(MaterialDomainToString(MaterialDomain)) : FString();
		DomainSlot.GetValue() << Domain;
		if (Ar.IsLoading())
			MaterialDomain = StringToMaterialDomain(Domain);
	}
	if (TOptional<FStructuredArchive::FSlot> BlendModeSlot = Record.TryEnterField("BlendMode", true))
	{
		FString Mode = Ar.IsSaving() ? FString(MaterialBlendModeToString(BlendMode)) : FString();
		BlendModeSlot.GetValue() << Mode;
		if (Ar.IsLoading())
		{
			BlendMode = StringToMaterialBlendMode(Mode);
			bHasExplicitBlendMode = true;
		}
	}
	if (TOptional<FStructuredArchive::FSlot> ShadingSlot = Record.TryEnterField("ShadingModel", true))
	{
		FString Model = Ar.IsSaving() ? FString(MaterialShadingModelToString(ShadingModel)) : FString();
		ShadingSlot.GetValue() << Model;
		if (Ar.IsLoading())
			ShadingModel = StringToMaterialShadingModel(Model);
	}
	SerializeOptionalField(Record, "OpacityMaskClipValue", OpacityMaskClipValue);

	Record 	<< SA_VALUE("BaseColor", BaseColor)
			<< SA_VALUE("SpecularColor", SpecularColor)
			<< SA_VALUE("Shininess", Shininess)
			<< SA_VALUE("UVScrollSpeed", UVScrollSpeed)
			<< SA_VALUE("FlipNormalY", bFlipNormalY);
	SerializeOptionalField(Record, "Metallic", Metallic);
	SerializeOptionalField(Record, "Roughness", Roughness);
	SerializeOptionalField(Record, "EmissiveIntensity", EmissiveIntensity);

	// enum은 이름 문자열로 (UE 텍스트 포맷도 enum을 이름으로 쓴다)
	FString Sampler = SamplerStateToString(SamplerState);
	Record << SA_VALUE("SamplerState", Sampler);
	if (Ar.IsLoading())
		SamplerState = StringToSamplerState(Sampler);

	// 예전 필드. 씬 파일 호환을 위해 계속 쓰고 읽는다(PSOType 번호는 EPSOType 순서가 밀리지 않아야 한다)
	FString Blend = BlendState == EBlendState::AlphaBlend ? "AlphaBlend"
		: BlendState == EBlendState::Additive ? "Additive" : "Opaque";
	Record << SA_VALUE("BlendState", Blend);
	if (Ar.IsLoading())
		BlendState = Blend == "AlphaBlend" ? EBlendState::AlphaBlend
			: Blend == "Additive" ? EBlendState::Additive : EBlendState::Opaque;

	uint8 PSOVal = static_cast<uint8>(PSOType);
	Record << SA_VALUE("PSOType", PSOVal);
	if (Ar.IsLoading())
	{
		PSOType = PSOVal < static_cast<uint8>(EPSOType::Count) ? static_cast<EPSOType>(PSOVal) : EPSOType::StaticMesh_Opaque;
		// BlendMode가 없는 예전 파일은 PSOType/BlendState에서 정하고, 있으면 BlendMode로 메시 PSO를 맞춘다
		if (bHasExplicitBlendMode)
			SyncLegacyStates();
		else
			SyncBlendModeFromLegacy();
	}

	// 텍스처: 경로 문자열 배열. 없는 칸은 빈 문자열
	int32 Num = Textures.Num();
	FStructuredArchive::FArray TextureArray = Record.EnterArray("Textures", Num);
	if (Ar.IsLoading())
		Textures.Reset();

	for (int32 i = 0; i < Num; ++i)
	{
		FString Path;
		if (Ar.IsSaving() && Textures[i])
			Path = Textures[i]->GetPath();

		TextureArray.EnterElement() << Path;

		if (Ar.IsLoading())
			Textures.Add(Path.empty() ? nullptr : FindOrLoadTexture(Path));
	}
}
