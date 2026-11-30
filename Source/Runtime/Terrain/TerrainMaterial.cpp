#include "EnginePCH.h"
#include "Terrain/TerrainMaterial.h"

#include "Asset/AssetManager.h"
#include "Debug/DrawDebugHelpers.h"
#include "Render/Material.h"
#include "Render/MeshPassProcessor.h"
#include "Render/RenderCommand.h"
#include "Render/RenderResourceManager.h"
#include "Render/Texture2D.h"

namespace
{
	// 경로가 비었거나 파일을 못 읽으면 Fallback 키의 기본 텍스처를 돌려준다.
	// "WhiteTexture"(1x1 흰색)와 "FlatNormalTexture"(0.5,0.5,1 = 위를 보는 노멀)는 엔진이 시작할 때 만든다.
	UTexture2D* LoadOrFallback(const FString& Path, const char* Fallback, const char* What)
	{
		if (!Path.empty())
		{
			if (UTexture2D* Texture = UAssetManager::Get().LoadTexture(Path))
				return Texture;
			HTR_LOG(Warning, "TerrainMaterial: cannot load {} '{}', using {}", What, Path, Fallback);
		}
		return UAssetManager::GetAssetByPath<UTexture2D>(Fallback);
	}

	// GetChunkDrawKey가 돌려주는 정적 표. [LOD][LOD 컬러][와이어프레임]
	constexpr int32 MaxKeyLOD = 8;
	FTerrainChunkDrawKey GChunkDrawKeys[MaxKeyLOD][2][2];
	const bool GChunkDrawKeysReady = []
	{
		for (int32 LOD = 0; LOD < MaxKeyLOD; ++LOD)
			for (int32 Color = 0; Color < 2; ++Color)
				for (int32 Wire = 0; Wire < 2; ++Wire)
					GChunkDrawKeys[LOD][Color][Wire] = { LOD, Color != 0, Wire != 0 };
		return true;
	}();

	const char* LightingMacro(int32 Index)
	{
		static const char* Names[] = { "LIGHTING_MODEL_GOURAUD", "LIGHTING_MODEL_LAMBERT", "LIGHTING_MODEL_PHONG", "LIGHTING_MODEL_UNLIT" };
		return Names[Index];
	}
}

const FString& FTerrainMaterialDesc::GetAlbedo(int32 Layer) const
{
	const FString* Paths[] = { &Albedo0, &Albedo1, &Albedo2, &Albedo3 };
	return *Paths[std::clamp(Layer, 0, TerrainShaderSlot::LayerCount - 1)];
}

const FString& FTerrainMaterialDesc::GetNormal(int32 Layer) const
{
	const FString* Paths[] = { &Normal0, &Normal1, &Normal2, &Normal3 };
	return *Paths[std::clamp(Layer, 0, TerrainShaderSlot::LayerCount - 1)];
}

FTerrainMaterial::FTerrainMaterial() = default;

FTerrainMaterial::~FTerrainMaterial()
{
	Release();
}

bool FTerrainMaterial::Load(const FTerrainMaterialDesc& Desc)
{
	Release();

	// SplatMap이 없으면 흰색(1,1,1,1) → 네 레이어가 같은 비율로 섞인다. "칠하지 않은 지형"이 회색 섞임으로 보여 바로 티가 난다.
	SplatMap = LoadOrFallback(Desc.SplatMap, "WhiteTexture", "splat map");
	bHasNormalMaps = false;
	for (int32 i = 0; i < TerrainShaderSlot::LayerCount; ++i)
	{
		Albedo[i] = LoadOrFallback(Desc.GetAlbedo(i), "WhiteTexture", "layer albedo");
		Normal[i] = LoadOrFallback(Desc.GetNormal(i), "FlatNormalTexture", "layer normal");
		// 노멀맵이 한 장이라도 있으면 블렌딩을 켠다. 없는 레이어는 평평한 노멀이라 결과에 영향이 없다.
		bHasNormalMaps |= !Desc.GetNormal(i).empty();
	}
	TileScale = Desc.TileScale > 0.0f ? Desc.TileScale : 0.25f;

	// 패스별 셰이더. GBuffer는 시작할 때 ScanShaders가 이미 컴파일해 둔 것을 찾고,
	// Forward는 UberLit처럼 조명 모델마다 매크로를 켜서 처음 한 번 컴파일한다 (.cso 캐시가 있으면 읽기만 한다).
	GBufferShader = FRenderResourceManager::GetShaderProgramVariant(HITORI_ENGINE_SHADER("TerrainSplatGBuffer.hlsl"), nullptr);
	for (int32 i = 0; i < 4; ++i)
		ForwardShaders[i] = FRenderResourceManager::GetShaderProgramVariant(HITORI_ENGINE_SHADER("TerrainSplat.hlsl"), LightingMacro(i));

	ConstantBuffer = RenderCommand::CreateConstantBuffer(sizeof(FTerrainMaterialConstants));

	// 지형 전용 머티리얼. DefaultMaterial의 사본이라 셰이더를 바꾸지 않는 패스(깊이 프리패스, World Normal 뷰 등)는 기본 머티리얼처럼 그린다.
	RenderMaterial = UMaterial::CreateInstance(UAssetManager::GetAssetByPath<UMaterial>("DefaultMaterial"));
	if (RenderMaterial)
	{
		// 흙·풀은 거의 반사가 없다. Deferred는 Roughness/Metallic, Forward(Phong 등)는 SpecularColor/Shininess를 쓴다.
		// DefaultMaterial 그대로(스페큘러 1)면 Forward에서 지형이 젖은 것처럼 번쩍인다.
		RenderMaterial->Roughness = 0.9f;
		RenderMaterial->Metallic = 0.0f;
		RenderMaterial->SpecularColor = FVector(0.04f, 0.04f, 0.04f);
		RenderMaterial->Shininess = 8.0f;
		RenderMaterial->PassOverride = this;
	}

	bLoaded = ConstantBuffer != nullptr && RenderMaterial != nullptr;
	HTR_LOG(Info, "TerrainMaterial: loaded (GBuffer shader {}, Forward shaders {}/{}/{}/{})",
		GBufferShader ? "ok" : "MISSING",
		ForwardShaders[0] ? "ok" : "-", ForwardShaders[1] ? "ok" : "-", ForwardShaders[2] ? "ok" : "-", ForwardShaders[3] ? "ok" : "-");
	return bLoaded;
}

void FTerrainMaterial::Release()
{
	SplatMap = nullptr;
	for (int32 i = 0; i < TerrainShaderSlot::LayerCount; ++i)
	{
		Albedo[i] = nullptr;
		Normal[i] = nullptr;
	}
	ConstantBuffer.reset();
	// 인스턴스 머티리얼은 만든 쪽이 지운다 (ParticleSubUVComponent와 같은 방식)
	delete RenderMaterial;
	RenderMaterial = nullptr;
	GBufferShader = nullptr;
	for (FShaderProgram*& Shader : ForwardShaders)
		Shader = nullptr;
	bLoaded = false;
}

const FTerrainChunkDrawKey* FTerrainMaterial::GetChunkDrawKey(int32 LODLevel, bool bShowLODColor, bool bWireframe)
{
	return &GChunkDrawKeys[std::clamp(LODLevel, 0, MaxKeyLOD - 1)][bShowLODColor ? 1 : 0][bWireframe ? 1 : 0];
}

bool FTerrainMaterial::IsTerrainShader(const FShaderProgram* Shader) const
{
	if (!Shader) return false;
	if (Shader == GBufferShader) return true;
	for (const FShaderProgram* Forward : ForwardShaders)
		if (Shader == Forward) return true;
	return false;
}

void FTerrainMaterial::ModifyBatch(FMeshDrawBatch& Batch, EMeshPassType Pass, ELightingModel LightingModel,
	const void* PacketData) const
{
	if (!bLoaded) return;

	// 셰이더를 바꾸는 패스는 둘뿐이다. 나머지(깊이, 그림자, World Normal 뷰)는 위치·노멀만 쓰므로 기본 셰이더 그대로 둔다.
	FShaderProgram* Shader = nullptr;
	if (Pass == EMeshPassType::GBuffer)
		Shader = GBufferShader;
	else if (Pass == EMeshPassType::Forward)
		Shader = ForwardShaders[std::clamp(static_cast<int32>(LightingModel), 0, 3)];
	if (!Shader) return;   // 셰이더 컴파일에 실패했으면 기본 머티리얼(흰 지형)로 그린다. Load 로그에 MISSING이 찍힌다

	Batch.Pipeline.Shader = Shader;
	// 레이어 텍스처는 반복(Wrap)해야 한다. SplatMap은 셰이더가 UV를 반 텍셀 안쪽으로 잘라 같은 샘플러로 읽는다.
	Batch.Sampler = ESamplerState::LinearWrap;
	Batch.PassOverride = this;
	Batch.PassOverrideData = PacketData;

	// Terrain Wireframe 디버그 뷰: 이 청크만 와이어프레임으로 그린다
	if (const FTerrainChunkDrawKey* Key = static_cast<const FTerrainChunkDrawKey*>(PacketData))
		Batch.bForceWireframe |= Key->bWireframe;
}

void FTerrainMaterial::BindForDraw(const FMeshDrawBatch& Batch) const
{
	// 깊이 프리패스·데칼은 배치를 복사해 셰이더만 바꾼다. 그때는 지형 리소스가 필요 없고, 데칼의 슬롯을 덮으면 안 된다.
	if (!bLoaded || !IsTerrainShader(Batch.Pipeline.Shader)) return;

	const FTerrainChunkDrawKey* Key = static_cast<const FTerrainChunkDrawKey*>(Batch.PassOverrideData);
	const int32 LOD = Key ? Key->LODLevel : 0;
	const bool bShowLOD = Key && Key->bShowLODColor;

	// 1) 상수: 청크마다 LOD 색이 다르므로 배치마다 갱신한다 (32바이트라 비용이 작다).
	//    타일링 UV를 정점 셰이더에서 계산하므로(TerrainSplat_TiledUV) VS와 PS 모두에 묶는다.
	FTerrainMaterialConstants Constants;
	Constants.Params0 = FVector4(TileScale, bShowLOD ? 1.0f : 0.0f, bHasNormalMaps ? 1.0f : 0.0f, 0.0f);
	Constants.LODColor = GetTerrainLODDebugColor(LOD);
	RenderCommand::UpdateBufferData(ConstantBuffer.get(), &Constants);
	RenderCommand::BindConstantBuffer(TerrainShaderSlot::ConstantBuffer, ConstantBuffer.get(),
		EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);

	// 2) 텍스처: SplatMap 1장 + albedo 4장 + normal 4장
	RenderCommand::BindShaderResource(TerrainShaderSlot::SplatMap, SplatMap, EShaderBindFlagBits::Pixel);
	for (unsigned i = 0; i < TerrainShaderSlot::LayerCount; ++i)
	{
		RenderCommand::BindShaderResource(TerrainShaderSlot::AlbedoFirst + i, Albedo[i], EShaderBindFlagBits::Pixel);
		RenderCommand::BindShaderResource(TerrainShaderSlot::NormalFirst + i, Normal[i], EShaderBindFlagBits::Pixel);
	}
}

void FTerrainMaterial::UnbindAfterDraw(const FMeshDrawBatch& Batch) const
{
	if (!bLoaded || !IsTerrainShader(Batch.Pipeline.Shader)) return;
	RenderCommand::UnbindShaderResources(TerrainShaderSlot::SplatMap, 1 + TerrainShaderSlot::LayerCount, EShaderBindFlagBits::Pixel);
	RenderCommand::UnbindShaderResources(TerrainShaderSlot::NormalFirst, TerrainShaderSlot::LayerCount, EShaderBindFlagBits::Pixel);
}

unsigned long long FTerrainMaterial::GetGPUBytes() const
{
	return ConstantBuffer ? sizeof(FTerrainMaterialConstants) : 0;
}
