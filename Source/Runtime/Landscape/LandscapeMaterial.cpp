#include "EnginePCH.h"
#include "Landscape/LandscapeMaterial.h"

#include "Asset/AssetManager.h"
#include "Core/Misc/Paths.h"
#include "Debug/DrawDebugHelpers.h"
#include "Render/Material.h"
#include "Render/MeshPassProcessor.h"
#include "Render/RenderCommand.h"
#include "Render/RenderResourceManager.h"
#include "Render/Texture2D.h"

#include <format>
#include "Render/MaterialInstanceDynamic.h"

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
	FLandscapeChunkDrawKey GChunkDrawKeys[MaxKeyLOD][2][2];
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

const FString& FLandscapeMaterialDesc::GetAlbedo(int32 Layer) const
{
	const FString* Paths[] = { &Albedo0, &Albedo1, &Albedo2, &Albedo3 };
	return *Paths[std::clamp(Layer, 0, TerrainShaderSlot::LayerCount - 1)];
}

const FString& FLandscapeMaterialDesc::GetNormal(int32 Layer) const
{
	const FString* Paths[] = { &Normal0, &Normal1, &Normal2, &Normal3 };
	return *Paths[std::clamp(Layer, 0, TerrainShaderSlot::LayerCount - 1)];
}

FLandscapeMaterial::FLandscapeMaterial() = default;

FLandscapeMaterial::~FLandscapeMaterial()
{
	Release();
}

bool FLandscapeMaterial::Load(const FLandscapeMaterialDesc& Desc)
{
	// Details에서 TileScale 등을 바꿔 다시 읽어도, SplatMap 경로가 같으면 저장 안 한 칠하기(CPU 사본)를 버리지 않는다
	const bool bKeepSplatEdit = bSplatEditable && Desc.SplatMap == SplatEditPath;
	TArray<uint8> KeptPixels;
	TUniquePtr<FTexture2D> KeptPlaySplatTexture;
	const int32 KeptWidth = SplatWidth, KeptHeight = SplatHeight;
	const uint32 KeptMips = SplatMipLevels;
	if (bKeepSplatEdit)
	{
		KeptPixels = std::move(SplatPixels);
		KeptPlaySplatTexture = std::move(PlaySplatTexture);
	}

	Release();

	// SplatMap이 없으면 흰색(1,1,1,1) → 네 레이어가 같은 비율로 섞인다. "칠하지 않은 지형"이 회색 섞임으로 보여 바로 티가 난다.
	SplatMap = LoadOrFallback(Desc.SplatMap, "WhiteTexture", "splat map");
	if (bKeepSplatEdit)
	{
		SplatPixels = std::move(KeptPixels);
		PlaySplatTexture = std::move(KeptPlaySplatTexture);
		SplatWidth = KeptWidth;
		SplatHeight = KeptHeight;
		SplatMipLevels = KeptMips;
		SplatEditPath = Desc.SplatMap;
		bSplatEditable = true;
	}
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
	GBufferShader = FRenderResourceManager::GetShaderProgramVariant(HITORI_ENGINE_SHADER("LandscapeSplatGBuffer.hlsl"), nullptr);
	for (int32 i = 0; i < 4; ++i)
		ForwardShaders[i] = FRenderResourceManager::GetShaderProgramVariant(HITORI_ENGINE_SHADER("LandscapeSplat.hlsl"), LightingMacro(i));

	ConstantBuffer = RenderCommand::CreateConstantBuffer(sizeof(FLandscapeMaterialConstants));

	// 지형 전용 머티리얼. DefaultMaterial의 사본이라 셰이더를 바꾸지 않는 패스(깊이 프리패스, World Normal 뷰 등)는 기본 머티리얼처럼 그린다.
	UMaterialInstanceDynamic* TerrainInstance = UMaterialInstanceDynamic::Create(UAssetManager::GetAssetByPath<UMaterialInterface>("DefaultMaterial"));
	RenderMaterial = TerrainInstance;
	if (TerrainInstance)
	{
		// 흙·풀은 거의 반사가 없다. Deferred는 Roughness/Metallic, Forward(Phong 등)는 SpecularColor/Shininess를 쓴다.
		// DefaultMaterial 그대로(스페큘러 1)면 Forward에서 지형이 젖은 것처럼 번쩍인다.
		TerrainInstance->SetScalarParameterValue("Roughness", 0.9f);
		TerrainInstance->SetScalarParameterValue("Metallic", 0.0f);
		TerrainInstance->SetVectorParameterValue("SpecularColor", FVector4(0.04f, 0.04f, 0.04f, 1.0f));
		TerrainInstance->SetScalarParameterValue("Shininess", 8.0f);
		TerrainInstance->PassOverride = this;
	}

	bLoaded = ConstantBuffer != nullptr && RenderMaterial != nullptr;
	HTR_LOG(Info, "TerrainMaterial: loaded (GBuffer shader {}, Forward shaders {}/{}/{}/{})",
		GBufferShader ? "ok" : "MISSING",
		ForwardShaders[0] ? "ok" : "-", ForwardShaders[1] ? "ok" : "-", ForwardShaders[2] ? "ok" : "-", ForwardShaders[3] ? "ok" : "-");
	return bLoaded;
}

bool FLandscapeMaterial::BeginSplatEdit(const FString& Path, FString& OutError)
{
	if (bSplatEditable && SplatEditPath == Path)
		return true;
	if (Path.empty())
	{
		OutError = "SplatMap path is empty";
		return false;
	}

	UTexture2D* Texture = UAssetManager::Get().LoadTexture(Path);
	FTexture2D* Resource = Texture ? Texture->GetResource() : nullptr;
	if (!Resource || !Resource->GetRawPtr())
	{
		OutError = std::format("cannot load '{}'", Path);
		return false;
	}

	D3D11_TEXTURE2D_DESC Desc{};
	static_cast<ID3D11Texture2D*>(Resource->GetRawPtr())->GetDesc(&Desc);
	if (Desc.Usage != D3D11_USAGE_DEFAULT || Desc.Format != DXGI_FORMAT_R8G8B8A8_UNORM)
	{
		OutError = std::format("'{}' is not an editable RGBA8 texture (use a .png)", Path);
		return false;
	}

	FImageData Image = ImageLoader::Load(FPaths::ResolveEngineResourcePath(Path));
	if (!Image.IsValid() || Image.Width != Desc.Width || Image.Height != Desc.Height)
	{
		OutError = std::format("cannot read pixels of '{}'", Path);
		return false;
	}

	SplatPixels = std::move(Image.Pixels);
	SplatWidth = static_cast<int32>(Desc.Width);
	SplatHeight = static_cast<int32>(Desc.Height);
	SplatMipLevels = Desc.MipLevels;
	SplatEditPath = Path;
	SplatMap = Texture;
	PlaySplatTexture.reset();
	bSplatEditable = true;

	// 저장 안 한 칠하기가 GPU 캐시에만 남아 있을 수 있으니 파일 내용으로 한 번 맞춘다 (CPU 사본 = 화면 = 저장될 내용)
	UploadSplatRegion(0, 0, SplatWidth - 1, SplatHeight - 1);
	return true;
}

bool FLandscapeMaterial::CopySplatForPlay(const FLandscapeMaterial& Source, const FString& Path)
{
	FRenderDevice* Device = FRenderDevice::Get();
	if (!Device || !Source.bSplatEditable || Source.SplatEditPath != Path)
	{
		return false;
	}

	D3D11_TEXTURE2D_DESC Desc{};
	Desc.Width = static_cast<UINT>(Source.SplatWidth);
	Desc.Height = static_cast<UINT>(Source.SplatHeight);
	Desc.MipLevels = Source.SplatMipLevels;
	Desc.ArraySize = 1;
	Desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
	Desc.SampleDesc.Count = 1;
	Desc.Usage = D3D11_USAGE_DEFAULT;
	Desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
	if (Desc.MipLevels > 1)
	{
		Desc.BindFlags |= D3D11_BIND_RENDER_TARGET;
		Desc.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
	}

	auto Texture = Device->CreateTexture2D(Desc, Source.SplatPixels.GetData());
	if (!Texture || !Texture->GetSRV())
	{
		return false;
	}

	PlaySplatTexture = std::move(Texture);
	SplatPixels = Source.SplatPixels;
	SplatWidth = Source.SplatWidth;
	SplatHeight = Source.SplatHeight;
	SplatMipLevels = Source.SplatMipLevels;
	SplatEditPath = Path;
	bSplatEditable = true;
	return true;
}

FTexture2D* FLandscapeMaterial::GetSplatResource() const
{
	return PlaySplatTexture ? PlaySplatTexture.get() : (SplatMap ? SplatMap->GetResource() : nullptr);
}

void FLandscapeMaterial::UploadSplatRegion(int32 MinX, int32 MinY, int32 MaxX, int32 MaxY)
{
	FTexture2D* Resource = GetSplatResource();
	if (!bSplatEditable || !Resource || !FRenderDevice::Get())
		return;
	MinX = std::max(MinX, 0);
	MinY = std::max(MinY, 0);
	MaxX = std::min(MaxX, SplatWidth - 1);
	MaxY = std::min(MaxY, SplatHeight - 1);
	if (MinX > MaxX || MinY > MaxY)
		return;

	ID3D11DeviceContext* Context = FRenderDevice::Get()->GetContext();
	const D3D11_BOX Box{ static_cast<UINT>(MinX), static_cast<UINT>(MinY), 0, static_cast<UINT>(MaxX + 1), static_cast<UINT>(MaxY + 1), 1 };
	const uint8* Source = SplatPixels.GetData() + (static_cast<size_t>(MinY) * SplatWidth + MinX) * 4;
	Context->UpdateSubresource(Resource->GetRawPtr(), 0, &Box, Source, static_cast<UINT>(SplatWidth * 4), 0);
	// 멀리서 보는 mip도 새 가중치로 (에셋 매니저가 GENERATE_MIPS로 만들었다)
	if (SplatMipLevels > 1 && Resource->GetSRV())
		Context->GenerateMips(Resource->GetSRV());
}

void FLandscapeMaterial::Release()
{
	SplatMap = nullptr;
	PlaySplatTexture.reset();
	SplatPixels.Empty();
	SplatWidth = SplatHeight = 0;
	SplatMipLevels = 1;
	SplatEditPath.clear();
	bSplatEditable = false;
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

const FLandscapeChunkDrawKey* FLandscapeMaterial::GetChunkDrawKey(int32 LODLevel, bool bShowLODColor, bool bWireframe)
{
	return &GChunkDrawKeys[std::clamp(LODLevel, 0, MaxKeyLOD - 1)][bShowLODColor ? 1 : 0][bWireframe ? 1 : 0];
}

bool FLandscapeMaterial::IsTerrainShader(const FShaderProgram* Shader) const
{
	if (!Shader) return false;
	if (Shader == GBufferShader) return true;
	for (const FShaderProgram* Forward : ForwardShaders)
		if (Shader == Forward) return true;
	return false;
}

void FLandscapeMaterial::ModifyBatch(FMeshDrawBatch& Batch, EMeshPassType Pass, ELightingModel LightingModel,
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
	if (const FLandscapeChunkDrawKey* Key = static_cast<const FLandscapeChunkDrawKey*>(PacketData))
		Batch.bForceWireframe |= Key->bWireframe;
}

bool FLandscapeMaterial::IsTerrainVertexShader(const FShaderProgram* Shader) const
{
	if (!Shader || !Shader->VertexShader) return false;
	if (GBufferShader && Shader->VertexShader == GBufferShader->VertexShader) return true;
	for (const FShaderProgram* Forward : ForwardShaders)
		if (Forward && Shader->VertexShader == Forward->VertexShader) return true;
	return false;
}

void FLandscapeMaterial::UpdateConstants(int32 LOD, bool bShowLOD) const
{
	// 청크마다 LOD 색과 모핑 LOD가 다르므로 배치마다 갱신한다 (80바이트라 비용이 작다).
	// 타일링 UV와 LOD 모핑을 정점 셰이더에서 계산하므로 VS와 PS 모두에 묶는다.
	FLandscapeMaterialConstants Constants;
	Constants.Params0 = FVector4(TileScale, bShowLOD ? 1.0f : 0.0f, bHasNormalMaps ? 1.0f : 0.0f, 0.0f);
	Constants.LODColor = GetTerrainLODDebugColor(LOD);
	const FVector& Camera = MorphView.CameraPosition;
	Constants.MorphCamera = FVector4(Camera.X, Camera.Y, Camera.Z, MorphView.bEnabled ? 1.0f : 0.0f);
	Constants.MorphParams = FVector4(MorphView.LOD0Distance, MorphView.Range,
		static_cast<float>(LOD), static_cast<float>(MorphView.MaxLOD));
	Constants.MorphGrid = FVector4(static_cast<float>(MorphView.GridSizeX), static_cast<float>(MorphView.GridSizeY), 0.0f, 0.0f);
	RenderCommand::UpdateBufferData(ConstantBuffer.get(), &Constants);
	RenderCommand::BindConstantBuffer(TerrainShaderSlot::ConstantBuffer, ConstantBuffer.get(),
		EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
}

bool FLandscapeMaterial::BindMorphConstants(int32 LOD) const
{
	if (!bLoaded || !ConstantBuffer)
		return false;
	UpdateConstants(LOD, false);
	return true;
}

void FLandscapeMaterial::BindForDraw(const FMeshDrawBatch& Batch) const
{
	if (!bLoaded) return;

	const FLandscapeChunkDrawKey* Key = static_cast<const FLandscapeChunkDrawKey*>(Batch.PassOverrideData);
	const int32 LOD = Key ? Key->LODLevel : 0;
	const bool bShowLOD = Key && Key->bShowLODColor;

	// 깊이 프리패스·데칼은 배치를 복사해 셰이더만 바꾼다. 데칼의 슬롯을 덮으면 안 되므로 텍스처는 묶지 않는다.
	// 다만 깊이 프리패스는 지형 VS를 그대로 쓰므로, 모핑 상수를 같이 넣어야 메인 패스와 깊이가 같다.
	if (!IsTerrainShader(Batch.Pipeline.Shader))
	{
		if (IsTerrainVertexShader(Batch.Pipeline.Shader))
			UpdateConstants(LOD, bShowLOD);
		return;
	}

	// 1) 상수
	UpdateConstants(LOD, bShowLOD);

	// 2) 텍스처: SplatMap 1장 + albedo 4장 + normal 4장
	RenderCommand::BindShaderResource(TerrainShaderSlot::SplatMap, GetSplatResource(), EShaderBindFlagBits::Pixel);
	for (unsigned i = 0; i < TerrainShaderSlot::LayerCount; ++i)
	{
		RenderCommand::BindShaderResource(TerrainShaderSlot::AlbedoFirst + i, Albedo[i], EShaderBindFlagBits::Pixel);
		RenderCommand::BindShaderResource(TerrainShaderSlot::NormalFirst + i, Normal[i], EShaderBindFlagBits::Pixel);
	}
}

void FLandscapeMaterial::UnbindAfterDraw(const FMeshDrawBatch& Batch) const
{
	if (!bLoaded || !IsTerrainShader(Batch.Pipeline.Shader)) return;
	RenderCommand::UnbindShaderResources(TerrainShaderSlot::SplatMap, 1 + TerrainShaderSlot::LayerCount, EShaderBindFlagBits::Pixel);
	RenderCommand::UnbindShaderResources(TerrainShaderSlot::NormalFirst, TerrainShaderSlot::LayerCount, EShaderBindFlagBits::Pixel);
}

unsigned long long FLandscapeMaterial::GetGPUBytes() const
{
	return ConstantBuffer ? sizeof(FLandscapeMaterialConstants) : 0;
}
