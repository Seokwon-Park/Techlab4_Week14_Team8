// Source/Runtime/Render/MaterialInterface.h
// 머티리얼 계층의 뿌리. UE의 UMaterialInterface 자리다.
//
//   UMaterialInterface                (렌더러가 보는 공통 창구. 이 파일)
//     ├─ UMaterial                    (.mat 에셋. 기본값과 셰이더·렌더 상태를 직접 갖는다)
//     └─ UMaterialInstance            (부모 + 덮어쓴 파라미터만 갖는다)
//          ├─ UMaterialInstanceConstant  (.mat 에셋으로 저장되는 인스턴스. 에디터에서 만든다)
//          └─ UMaterialInstanceDynamic   (런타임/컴포넌트 전용 인스턴스. 코드에서 Set*ParameterValue로 바꾼다)
//
// 렌더 상태(아래 public 필드)는 UE의 FMaterialRenderProxy가 들고 있는 "해석된 값"에 해당한다.
//   UMaterial은 이 값이 곧 자기 값이고,
//   UMaterialInstance는 부모의 해석된 값을 복사한 뒤 덮어쓴 파라미터를 얹어서 만든다(UpdateRenderState).
// 렌더러는 계층을 몰라도 되고 여기 필드만 읽는다.
//
// 셰이더가 고정(UberLit / StaticMeshGBuffer)이라 파라미터는 셰이더 입력에 1:1로 대응하는 이름 있는 값들이다.
// 목록은 GetParameterInfos()에 있다 (Scalar: Metallic 등, Vector: BaseColor 등, Texture: BaseColorTexture 등).
#pragma once

#include "Asset/RenderAsset.h"
#include "RenderResourceManager.h"
#include "Render/RenderStates.h"
#include "Render/Texture2D.h"
#include "Render/Buffer.h"
#include "Serialization/StructuredArchive.h"
#include <algorithm>
#include "MaterialInterface.generated.h"

class FShader;
class IMaterialPassOverride;
class UMaterial;

enum class EMaterialParamLayout
{
	None,
	StaticMesh,
	ParticleSubUV
};

// 머티리얼이 어디에 쓰이는지. UE의 EMaterialDomain과 같은 자리다
enum class EMaterialDomain : uint8
{
	Surface,
	Particle,
	Decal,
	UI
};

// 화면에 섞는 방식. UE의 EBlendMode와 같은 자리다.
// Masked는 불투명 패스에서 그리되 알파가 OpacityMaskClipValue보다 작은 픽셀을 버린다
enum class EMaterialBlendMode : uint8
{
	Opaque,
	Masked,
	Translucent,
	Additive
};

// 조명 계산 방식. UE의 EMaterialShadingModel과 같은 자리다.
// Unlit은 Forward 경로에서만 머티리얼별로 적용된다(Deferred는 GBuffer 조명을 그대로 받는다)
enum class EMaterialShadingModel : uint8
{
	DefaultLit,
	Unlit
};

// 머티리얼 파라미터 종류. UE의 Scalar/Vector/Texture Parameter와 같다
enum class EMaterialParameterType : uint8
{
	Scalar,
	Vector,
	Texture
};

// 파라미터 하나의 설명. 에디터가 목록을 그리고, 인스턴스가 이름으로 값을 찾을 때 쓴다
struct FMaterialParameterInfo
{
	const char* Name;
	EMaterialParameterType Type;
	const char* Group;
	// Scalar: 에디터 슬라이더 범위. Vector: 쓰는 성분 수(2~4). Texture: 텍스처 슬롯 번호
	float Min = 0.0f;
	float Max = 1.0f;
	int32 Extra = 0;
	bool bIsBool = false;   // Scalar지만 0/1 체크박스로 보여 준다 (UE의 Static Switch 자리)
	bool bIsColor = false;  // Vector지만 색으로 보여 준다
};

const char* MaterialDomainToString(EMaterialDomain Domain);
EMaterialDomain StringToMaterialDomain(const FString& Str);
const char* MaterialBlendModeToString(EMaterialBlendMode Mode);
EMaterialBlendMode StringToMaterialBlendMode(const FString& Str);
const char* MaterialShadingModelToString(EMaterialShadingModel Model);
EMaterialShadingModel StringToMaterialShadingModel(const FString& Str);
const char* SamplerStateToString(ESamplerState State);
ESamplerState StringToSamplerState(const FString& Str);

struct FStaticMeshMaterialParams
{
	FVector4 BaseColor;
	FVector2 UVOffset;
	FVector2 TextureFlags; // 패스에 따라 노멀맵 정보 또는 색 공간 변환 플래그
	FVector4 MaskParams;   // x: Masked 알파 기준값(0이면 끔), y: Unlit이면 1. StaticMeshGBufferShader.hlsl의 MaterialParams와 같은 순서
};
static_assert(sizeof(FStaticMeshMaterialParams) == 48);

UCLASS()
class UMaterialInterface : public URenderAsset
{
	GENERATED_BODY()

public:
	UMaterialInterface() : SortID(NextSortID++) {}
	virtual ~UMaterialInterface() override = default;

	// ───────── 계층 ─────────

	// 계층 맨 위의 UMaterial. UMaterial이면 자신
	virtual UMaterial* GetMaterial() { return nullptr; }
	virtual const UMaterial* GetMaterial() const { return nullptr; }
	// 바로 위 부모. UMaterial은 nullptr
	virtual UMaterialInterface* GetParentInterface() const { return nullptr; }
	virtual bool IsMaterialInstance() const { return false; }

	// 경로가 있는(=에셋으로 등록된) 가장 가까운 조상. 자신이 에셋이면 자신
	const UMaterialInterface* GetBaseAsset() const;

	// 이 머티리얼을 부모로 둔(직계) 인스턴스들의 렌더 상태를 다시 만든다. 에디터에서 값을 바꾼 뒤 부른다.
	// 인스턴스는 자기 UpdateRenderState에서 다시 자기 자식에게 알린다
	void NotifyDependentsChanged();

	// ───────── 파라미터 ─────────

	// 이 엔진 머티리얼이 노출하는 파라미터 목록 (셰이더가 고정이라 모든 머티리얼이 같다)
	static const TArray<FMaterialParameterInfo>& GetParameterInfos();
	static const FMaterialParameterInfo* FindParameterInfo(const FString& Name, EMaterialParameterType Type);

	// 해석된(부모 + 덮어쓰기가 반영된) 값을 읽는다. 없는 이름이면 false
	bool GetScalarParameterValue(const FString& Name, float& OutValue) const;
	bool GetVectorParameterValue(const FString& Name, FVector4& OutValue) const;
	bool GetTextureParameterValue(const FString& Name, UTexture2D*& OutValue) const;

	// ───────── 렌더 상태 (해석된 값) ─────────
	// 렌더러는 아래 필드만 읽는다. 인스턴스의 값은 UpdateRenderState가 다시 만들므로,
	// 저장되어야 하는 변경은 UMaterial이면 필드를, 인스턴스면 Set*ParameterValue / BasePropertyOverrides를 쓴다.
	// (엔진 내부의 일회용 인스턴스 - 파티클 띠, 지형 등 - 는 필드를 직접 바꿔도 된다. 저장되지 않는다)

	EMaterialParamLayout ParamLayout = EMaterialParamLayout::None;
	FShaderProgram* Shader = nullptr;
	TArray<UTexture2D*> Textures;
	TUniquePtr<FConstantBuffer> ParamBuffer;
	EPSOType PSOType = EPSOType::StaticMesh_Opaque;
	EBlendState BlendState = EBlendState::Opaque;
	bool bRenderBeforeDOF = false;
	// 뒷면 컬링을 끄고 뒷면 픽셀의 법선을 뒤집는다. 천처럼 면 한 장으로 된 메시에 쓴다
	bool bTwoSided = false;
	EDepthStencilState DepthStencilState = EDepthStencilState::Default;
	ESamplerState SamplerState = ESamplerState::LinearClamp;

	// 머티리얼 렌더링 속성. 메시 PSO(StaticMesh_Opaque/Translucent/Additive)는 SyncLegacyStates가 이 값으로 맞춘다.
	// 파티클/빌보드/데칼처럼 전용 PSO를 쓰는 머티리얼은 PSOType이 그대로 기준이다
	EMaterialDomain MaterialDomain = EMaterialDomain::Surface;
	EMaterialBlendMode BlendMode = EMaterialBlendMode::Opaque;
	EMaterialShadingModel ShadingModel = EMaterialShadingModel::DefaultLit;
	// Masked에서 알파(BaseColor 텍스처 a × BaseColor.a)가 이 값보다 작으면 픽셀을 버린다. UE 기본값과 같다
	float OpacityMaskClipValue = 0.333f;

	FVector4 BaseColor = FVector4(1, 1, 1, 1);
	FVector SpecularColor = FVector(1.0f, 1.0f, 1.0f);
	float Shininess = 32.0f;
	float Metallic = 0.0f;
	float Roughness = 0.8f;
	float EmissiveIntensity = 0.0f; // > 0이면 GBuffer Unlit 발광(HDR) 강도로 사용
	FVector2 UVScrollSpeed = FVector2(0.0f, 0.0f);
	bool bFlipNormalY = false;

	// [Week14 B] 자기 셰이더·추가 리소스를 메시 패스에 끼워 넣는 객체 (지형 FLandscapeMaterial). 저장하지 않고, 소유하지 않는다.
	// CopyRenderStateFrom은 복사하지 않는다. 인스턴스를 만든 쪽이 직접 넣는다.
	const IMaterialPassOverride* PassOverride = nullptr;

	const uint16 SortID;

	bool ShouldRenderBeforeDOF() const
	{
		return (PSOType == EPSOType::StaticMesh_Translucent || PSOType == EPSOType::StaticMesh_Additive) && bRenderBeforeDOF;
	}

	// 다른 머티리얼의 렌더 상태를 복사한다 (Path, SortID, ParamBuffer, PassOverride는 유지)
	void CopyRenderStateFrom(const UMaterialInterface& Source);

	// 메시 PSO를 쓰는 머티리얼이면 BlendMode에 맞춰 PSOType/BlendState/DepthStencilState를 맞춘다
	void SyncLegacyStates();
	// 반대로 PSOType/BlendState(예전 씬 파일, 에디터의 블렌드 콤보)에서 BlendMode를 정한다. Masked는 유지한다
	void SyncBlendModeFromLegacy();
	// SyncBlendModeFromLegacy가 정할 BlendMode를 값만 계산한다 (자신은 바꾸지 않는다)
	EMaterialBlendMode ComputeBlendModeFromLegacy() const;

	bool UsesMeshPSO() const
	{
		return PSOType == EPSOType::StaticMesh_Opaque || PSOType == EPSOType::StaticMesh_Translucent
			|| PSOType == EPSOType::StaticMesh_Additive;
	}
	bool IsTranslucent() const
	{
		return BlendMode == EMaterialBlendMode::Translucent || BlendMode == EMaterialBlendMode::Additive;
	}
	// 불투명 메시 PSO로 그리면서 알파로 픽셀을 버리는지. 에디터가 PSOType만 바꿔도 어긋나지 않게 둘 다 본다
	bool IsMasked() const { return BlendMode == EMaterialBlendMode::Masked && PSOType == EPSOType::StaticMesh_Opaque; }
	bool IsUnlit() const { return ShadingModel == EMaterialShadingModel::Unlit; }
	// 셰이더에 넘길 Masked 기준값. Masked가 아니면 0(끔)
	float GetMaskClipValue() const { return IsMasked() ? std::max(OpacityMaskClipValue, 1.0e-4f) : 0.0f; }

	UTexture2D* GetTexture(int32 Slot) const;
	void SetTexture(int32 Slot, UTexture2D* Texture);

	// 머티리얼 참조 하나를 Slot에 읽고 쓴다 (씬·컴포넌트의 머티리얼 슬롯).
	//   에셋(UMaterial, UMaterialInstanceConstant): {"Asset": 경로}
	//   경로 없는 인스턴스: {"Base": 가장 가까운 에셋 경로, "Overrides": {덮어쓴 파라미터}} → 불러올 때 UMaterialInstanceDynamic을 만든다.
	//   예전 형식 {"Base", "Instance": {전체 값}}도 읽는다 (기준 에셋과 다른 값만 덮어쓰기로 바꾼다).
	//   null이면 빈 Record({})로 기록되고, 불러오면 nullptr이 된다.
	static void SerializeMaterialReference(FStructuredArchive::FSlot Slot, UMaterialInterface*& Material);

protected:
	// 해석된 값에 파라미터 하나를 써 넣는다. 없는 이름이면 false
	bool ApplyScalarParameter(const FString& Name, float Value);
	bool ApplyVectorParameter(const FString& Name, const FVector4& Value);
	bool ApplyTextureParameter(const FString& Name, UTexture2D* Value);

	// 부모의 ParamBuffer와 같은 크기로 자기 상수 버퍼를 만든다 (TUniquePtr라 복사할 수 없다)
	void EnsureParamBufferLike(const UMaterialInterface& Source);

private:
	inline static uint16 NextSortID = 0;
};
