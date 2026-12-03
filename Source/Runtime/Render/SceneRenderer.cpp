#include "EnginePCH.h"
#include "Render/SceneRenderer.h"
#include "Core/Misc/Paths.h"
#include "Render/Renderer.h"
#include "Render/SceneLightResources.h"
#include "Render/RenderGraph/RenderGraph.h"
#include "Render/SceneViewTargets.h"
#include "Render/SkyboxRenderer.h"
#include "Render/RenderResourceManager.h"
#include "Engine/World.h"
#include "Tasks/Tasks.h"
#include "Core/Stats/LightweightStats.h"
#include "Components/StaticMeshComponent.h"
#include "Components/ParticleSystemComponent.h"
#include "Particles/ParticleStats.h"
#include "Asset/LOD/StaticMeshLODSelector.h"
#include "Render/SkyLightEnvironment.h"
#include "Engine/SceneManagement.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Render/PostProcess/HeightFogRenderer.h"
#include "Render/PostProcess/CameraOverlayRenderer.h"
#include "Render/PostProcess/DepthOfFieldRenderer.h"
#include "Render/PostProcess/LensFlareRenderer.h"
#include "Render/PostProcess/ExposureMeterRenderer.h"
#include "Render/PostProcess/FXAARenderer.h"
#include "Render/PostProcess/ToneMapData.h"
#include "Render/DecalData.h"
#include "Text/TextRenderer.h"
#include "UObject/UObjectIterator.h"
#include "Render/GPUStats.h"

#include <cmath>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <utility>

DECLARE_CYCLE_STAT("Frustum Cull", STAT_FrustumCull);
DECLARE_CYCLE_STAT("Gather Elements", STAT_GatherElements);
DECLARE_CYCLE_STAT("Decal Pass", STAT_DecalPass);
DECLARE_CYCLE_STAT("Decal Gather Items", STAT_DecalGatherItems);
DECLARE_CYCLE_STAT("Decal Draw", STAT_DecalDraw);

namespace
{
	std::atomic<uint32> GCascadeCount{ 4 };
	std::atomic<float> GCascadeLogRatio{ 0.8f };

	struct FDecalItemRef {
		const FPrimitiveSceneProxy* Proxy;
		uint32 Batch;
		uint32 Item;
	};

	FRenderGraphRasterPassDesc MakeViewportPass(const std::string& Name, FRenderGraphTextureRef Color,
		FRenderGraphTextureRef DepthTarget = {},
		ERenderGraphLoadAction DepthLoad = ERenderGraphLoadAction::Load)
	{
		FRenderGraphRasterPassDesc Pass{};
		Pass.Name = Name;
		Pass.ColorAttachments = { { Color, ERenderGraphLoadAction::Load } };
		if (DepthTarget)
		{
			Pass.DepthAttachment = { DepthTarget, DepthLoad, 1.0f, 0 };
		}
		return Pass;
	}

	bool AddOverlayPass(FRenderGraphBuilder& Graph, const char* Name,
		FRenderGraphTextureRef Color, FRenderGraphTextureRef Depth,
		const std::function<void()>& Draw,
		ERenderGraphLoadAction DepthLoad = ERenderGraphLoadAction::Load)
	{
		return !Draw || Graph.AddRasterPass(MakeViewportPass(Name, Color, Depth, DepthLoad), Draw);
	}

	bool CompareDecalItemRef(const FDecalItemRef& A, const FDecalItemRef& B) {
		return std::less <const FPrimitiveSceneProxy*>()(A.Proxy, B.Proxy);
	}

	bool CompareDecalItemRefProxy(const FDecalItemRef& Ref, const FPrimitiveSceneProxy* Proxy) {
		return std::less <const FPrimitiveSceneProxy*>()(Ref.Proxy, Proxy);
	}
}

bool FSceneRenderer::SetCascadeCount(uint32 Count)
{
	if (Count < 1 || Count > FSceneRenderData::MaxCascadeShadowCount)
		return false;
	GCascadeCount.store(Count, std::memory_order_relaxed);
	return true;
}

uint32 FSceneRenderer::GetCascadeCount()
{
	return GCascadeCount.load(std::memory_order_relaxed);
}

bool FSceneRenderer::SetCascadeLogRatio(float Ratio)
{
	if (!std::isfinite(Ratio) || Ratio < 0.0f || Ratio > 1.0f)
		return false;
	GCascadeLogRatio.store(Ratio, std::memory_order_relaxed);
	return true;
}

float FSceneRenderer::GetCascadeLogRatio()
{
	return GCascadeLogRatio.load(std::memory_order_relaxed);
}

// 생성자
FSceneRenderer::FSceneRenderer(const FSceneViewFamily& InViewFamily, FSceneRenderData& InRenderData)
	: ViewFamily(InViewFamily), World(InViewFamily.World), View(*InViewFamily.Views[0]), RenderData(InRenderData)
{
	CachedViewContext = View.ToViewContext();
}

// 구체와 절두체 평면 교차 판별
bool FSceneRenderer::IntersectSphereFrustum(const FVector4& PositionRadius, const FPlane (&Planes)[6]) const
{
	const float Radius = PositionRadius.W;
	for (const FPlane& Plane : Planes)
	{
		const float Distance = Plane.Normal.X * PositionRadius.X +
			Plane.Normal.Y * PositionRadius.Y +
			Plane.Normal.Z * PositionRadius.Z + Plane.Distance;

		if (Distance < -Radius)
		{
			return false;
		}
	}
	return true;
}

// 아래 두 함수는 UEditorEngine의 같은 이름 함수 본문이다. TargetWorld·SceneView 대신 멤버 World·View를 쓴다.
bool FSceneRenderer::RenderHeightFog(FRenderer* Renderer, FTexture2D* DepthTarget, FTexture2D* ColorTarget)
{
	FHeightFogRenderer* FogRenderer = Renderer->GetHeightFog();
	if (!World || !FogRenderer || !DepthTarget || !ColorTarget || !View.bIsPerspective)
		return false;

	for (TObjectIterator<UExponentialHeightFogComponent> Fog; Fog; ++Fog)
	{
		if (!Fog || !Fog->IsRegistered() || !Fog->IsShown(View.bGameView) || !Fog->GetOwner() ||
			Fog->GetOwner()->GetWorld() != World)
			continue;

		FHeightFogSetting Setting;
		Setting.FogDensity = Fog->GetFogDensity();
		Setting.FogHeightFalloff = Fog->GetFogHeightFalloff();
		Setting.FogHeight = Fog->GetFogHeight();
		Setting.FogColor = Fog->GetFogColor();
		Setting.StartDistance = Fog->GetStartDistance();
		Setting.FogMaxOpacity = Fog->GetFogMaxOpacity();
		Setting.FogCutoffDistance = Fog->GetFogCutoffDistance();
		if (FogRenderer->OnRender(View, DepthTarget, ColorTarget, Setting))
			return true;
	}
	return false;
}

void FSceneRenderer::RenderSceneText(FRenderer* Renderer)
{
	FTextRenderer* TextRenderer = Renderer->GetSceneText();
	if (!World || !TextRenderer) return;
	for (TObjectIterator<UTextRenderComponent> Text; Text; ++Text)
	{
		if (!Text || !Text->IsRegistered() || !Text->GetFont() || !Text->IsShown(View.bGameView) ||
			!Text->GetOwner() || Text->GetOwner()->GetWorld() != World)
			continue;
		TextRenderer->OnRender(Text->GetText(), Text->GetWorldMatrix(), Text->GetTextSize(),
			*Text->GetFont(), View.ViewProjectionMatrix);
	}
}

// 가시성 검사 및 렌더 큐 수집
void FSceneRenderer::InitViews(FRenderer* Renderer)
{
	const FSceneRenderOptions& Options = ViewFamily.RenderOptions;
	bLightUploadSucceeded = false;
	if (!World)
	{
		RenderData.ResetFrame();
		return;
	}

	CachedViewContext.bShowSkeletalMesh = ViewFamily.EngineShowFlags.SkeletalMeshes;
	CachedViewContext.bShowParticles = ViewFamily.EngineShowFlags.Particles;
	CachedViewContext.bShowTerrainWireframe = ViewFamily.EngineShowFlags.TerrainWireframe;
	CachedViewContext.bShowTerrainLODColor = ViewFamily.EngineShowFlags.TerrainLODColor;

	// 월드 프리미티브 수집 및 절두체 컬링
	GatherRenderPackets(World->GetScene(), RenderData, CachedViewContext, &View.Frustum, Renderer);
	RenderData.AmbientLight = World->GetScene().GetSkyAmbientLight(View.bGameView);

	// 씬의 SkyLight에 커스텀 HDRI 파노라마가 지정돼 있으면 씬 전용 스카이박스 + IBL 큐브맵을 준비한다.
	if (const USkyLightComponent* PrimarySky = World->GetScene().GetPrimarySkyLight(View.bGameView))
	{
		if (PrimarySky->SkyPanorama && !PrimarySky->SkyPanorama->GetPath().empty())
		{
			const FString& RawPath = PrimarySky->SkyPanorama->GetPath();
			FString ResolvedPath;
			if (FPaths::IsEngineResourcePath(RawPath))
				ResolvedPath = FPaths::ResolveEngineResourcePath(RawPath);
			else
			{
				const fs::path P = FPaths::FromUtf8(RawPath);
				if (P.is_absolute())
					ResolvedPath = RawPath;
				else if (RawPath.rfind("Content/", 0) == 0 || RawPath.rfind("Content\\", 0) == 0)
					ResolvedPath = FPaths::ToUtf8(FPaths::ProjectDir() / P);
				else
					ResolvedPath = FPaths::ToUtf8(FPaths::ProjectContentDir() / P);
			}
			const FLinearColor Color(PrimarySky->GetLightColor());
			RenderData.bHasSkyLight = true;
			RenderData.SkyLight.ColorIntensity = FVector4(Color.R, Color.G, Color.B, PrimarySky->GetIntensity());
			RenderData.SkyLight.SourcePath = ResolvedPath;
			World->GetScene().PrepareSkyLight(RenderData.SkyLight);
			if (FSkyLightEnvironment* Pending = World->GetScene().FindPendingSkyLightEnvironment(ResolvedPath))
			{
				Pending->DispatchEnvironment(Renderer);
				Pending->DispatchIrradiance(Renderer);
				Pending->Complete();
			}
		}
	}

	// 모든 프록시가 같은 FLightRenderParameters를 채우고, 종류는 Type으로만 구분한다.
	auto AddVisibleLight = [this](const FLightSceneProxy* Light)
	{
		FLightRenderParameters Parameters{};
		Light->GetLightShaderParameters(Parameters);
		const int32 Index = RenderData.VisibleLights.Add(Parameters);
		RenderData.VisibleLightProxies.Add(Light);
		if (Light->GetLightComponent() == RenderData.PreviewLight) RenderData.PreviewLightIndex = Index;
	};

	const FScene& Scene = World->GetScene();
	for (const FDirectionalLightSceneProxy* Light : Scene.GetDirectionalLights())
	{
		if (!Light->IsEnabled() || !Light->IsShown(View.bGameView)) continue;
		AddVisibleLight(Light);
	}

	for (const FLocalLightSceneProxy* Light : Scene.GetLocalLights())
	{
		if (!Light->IsEnabled() || !Light->IsShown(View.bGameView)) continue;
		AddVisibleLight(Light);
	}

	// 파티클 라이트 (Light 모듈). 그림자 없는 점광원이라 레벨 광원처럼 프록시가 없다 → 프록시 자리는 nullptr
	if (ViewFamily.EngineShowFlags.Particles)
	{
		constexpr int32 MaxParticleLights = 128;   // 한 뷰에서 파티클이 만들 수 있는 광원 수 상한
		TArray<FLightRenderParameters> ParticleLights;
		for (TObjectIterator<UParticleSystemComponent> PSC; PSC; ++PSC)
		{
			if (!PSC || !PSC->IsRegistered() || PSC->GetWorld() != World || !PSC->IsShown(View.bGameView)) continue;
			PSC->GatherParticleLights(ParticleLights, MaxParticleLights);
		}
		for (const FLightRenderParameters& Light : ParticleLights)
		{
			RenderData.VisibleLights.Add(Light);
			RenderData.VisibleLightProxies.Add(nullptr);
		}
	}

	RenderData.Commit(bLightUploadSucceeded);

	InitDynamicShadows(Options);
	RenderData.ViewLightResources.CreateShadowDepthAtlasIfNeed(RenderData.ShadowAtlasSliceCount);
	// 그림자 맵이 생긴 광원에 마스크 채널을 주고 광원 데이터를 다시 올린다.
	FinalizeShadowLights(Options);
}

bool FSceneRenderer::BindDeferredLighting(FRenderer* Renderer, uint32 Width, uint32 Height, int32 SingleLightIndex)
{
	FSceneLightResources& LightResources = RenderData.ViewLightResources;

	FConstantBuffer* DefferedConstants = LightResources.GetDeferredConstants();

	if (!bLightUploadSucceeded || !DefferedConstants)
	{
		return false;
	}

	FDeferredLightConstants Constants{};
	Constants.bSingleLightPass = SingleLightIndex >= 0 ? 1u : 0u;
	Constants.SingleLightIndex = SingleLightIndex >= 0 ? static_cast<uint32>(SingleLightIndex) : 0u;
	Constants.InverseViewProjection = View.ViewProjectionMatrix.Inverse();
	Constants.CameraPosition = FVector4(View.ViewLocation.X, View.ViewLocation.Y, View.ViewLocation.Z, View.bIsPerspective ? 1.0f : 0.0f);
	Constants.CameraForward = FVector4(View.ViewForward.X, View.ViewForward.Y, View.ViewForward.Z, 0.0f);
	
	const FSkyLightEnvironment* Sky = RenderData.bHasSkyLight ? World->GetScene().FindSkyLightEnvironment(RenderData.SkyLight.SourcePath) : nullptr;
	Constants.Ambient = Sky ? FAmbientLightRenderData{ FVector4(0.0f) } : RenderData.AmbientLight; // 지금 환경광 계산이 ambient + skylight로 되어있어서 sky 잇으면 ambient 0으로 해줘야됨
	Constants.SkyColorIntensity = Sky ? RenderData.SkyLight.ColorIntensity : FVector4(0.f);
	const FTextureCube* EnvCube = Sky ? Sky->GetEnvironmentCube() : nullptr;
	Constants.bHasEnvironmentCube = EnvCube ? 1u : 0u;

	std::memcpy(Constants.LightCounts, RenderData.LightParameterCounts, sizeof(RenderData.LightParameterCounts));
	std::memcpy(Constants.LightOffsets, RenderData.LightParameterOffsets, sizeof(RenderData.LightParameterOffsets)); // LightOffset은 각 조명별로 시작하는 위치

	Constants.ViewportSize = FVector4(static_cast<float>(Width), static_cast<float>(Height), 0.0f, 0.0f);
	RenderCommand::UpdateBufferData(DefferedConstants, &Constants, sizeof(Constants));
	RenderCommand::BindConstantBuffer(0, DefferedConstants, EShaderBindFlagBits::Pixel);
	// t0~t3은 패스의 ReadTextures(BaseColor, Normal, Depth, ScreenShadowMask)가 묶는다.
	RenderCommand::BindShaderResource(4, RenderData.HasLights() ? LightResources.GetSceneLights() : nullptr, EShaderBindFlagBits::Pixel);
	RenderCommand::BindShaderResource(5, EnvCube, EShaderBindFlagBits::Pixel);
	RenderCommand::BindSamplerState(0, ESamplerState::LinearClamp, EShaderBindFlagBits::Pixel);

	return true;
}

bool FSceneRenderer::BindForwardLighting(FRenderer* Renderer, const FSceneRenderOptions& Options, FTexture2D* ShadowMask)
{
	FSceneLightResources& LightResources = RenderData.ViewLightResources;

	FConstantBuffer* ForwardConstants = LightResources.GetForwardConstants();

	if (!bLightUploadSucceeded || !ForwardConstants)
	{
		return false;
	}
	
	FPipelineState* BasePSO = FRenderResourceManager::GetPSO(EPSOType::StaticMesh_Forward);
	FShaderProgram* Program = FRenderResourceManager::GetForwardShaderProgram(Options.LightingModel);
	if (!BasePSO || !Program)
	{
		return false;
	}

	FForwardLightingConstants Constants{};

	const FSkyLightEnvironment* Sky = RenderData.bHasSkyLight ? World->GetScene().FindSkyLightEnvironment(RenderData.SkyLight.SourcePath) : nullptr;
	Constants.Ambient = Sky ? FAmbientLightRenderData{ FVector4(0.0f) } : RenderData.AmbientLight;
	Constants.SkyColorIntensity = Sky ? RenderData.SkyLight.ColorIntensity : FVector4(0.f);
	Constants.CameraPosition = FVector4(View.ViewLocation.X, View.ViewLocation.Y, View.ViewLocation.Z, 1.0f);

	std::memcpy(Constants.LightCounts, RenderData.LightParameterCounts, sizeof(RenderData.LightParameterCounts));
	std::memcpy(Constants.LightOffsets, RenderData.LightParameterOffsets, sizeof(RenderData.LightParameterOffsets)); // LightOffset은 각 조명별로 시작하는 위치

	RenderCommand::UpdateBufferData(ForwardConstants, &Constants, sizeof(Constants));
	RenderCommand::BindConstantBuffer(1, ForwardConstants, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
	RenderCommand::BindShaderResource(11, Sky ? Sky->GetIrradianceCube() : nullptr, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
	// 광원 채널(ShadowMapChannel)로 읽는 그림자 마스크. 없으면 셰이더가 그림자 없음(1)으로 본다.
	RenderCommand::BindShaderResource(13, ShadowMask, EShaderBindFlagBits::Pixel);

	FForwardLightTileGrid& Tiles = LightResources.GetTiles();
	Tiles.PreparePixelShader(Renderer, bTilesBuilt);
	RenderCommand::BindConstantBuffer(3, Tiles.GetPixelConstants(), EShaderBindFlagBits::Pixel);
	const std::array<FStructuredBuffer*, 3> TileBuffers = Tiles.GetPixelResources();
	RenderCommand::BindShaderResource(9, TileBuffers[0], EShaderBindFlagBits::Pixel);
	RenderCommand::BindShaderResource(10, TileBuffers[1], EShaderBindFlagBits::Pixel);
	RenderCommand::BindShaderResource(12, TileBuffers[2], EShaderBindFlagBits::Pixel);
	RenderCommand::BindShaderResource(8, RenderData.HasLights() && LightResources.GetSceneLights() && LightResources.GetSceneLights()->GetSRV() ? LightResources.GetSceneLights() : nullptr, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);

	RenderCommand::BindSamplerState(1, ESamplerState::LinearClamp, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);

	return true;
}

void FSceneRenderer::UnbindForwardLighting(FRenderer* Renderer)
{
	RenderCommand::UnbindShaderResources(9, 2, EShaderBindFlagBits::Pixel);
	RenderCommand::BindConstantBuffer(3, nullptr, EShaderBindFlagBits::Pixel);
	RenderCommand::UnbindShaderResources(12, 2, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
	RenderData.ViewLightResources.GetTiles().ResetPixelState();
	RenderCommand::UnbindShaderResources(8, 1, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
	RenderCommand::UnbindShaderResources(11, 1, EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel);
}

bool FSceneRenderer::AddWorldNormalPass(FRenderGraphBuilder& Graph, FRenderer* Renderer,
	FSceneViewTargets& Targets, const FSceneRenderOptions& Options)
{
	const FRenderGraphTextureRef SceneColor = Graph.ImportTexture(Targets.SceneColor.get(), "SceneColor");
	const FRenderGraphTextureRef Depth = Graph.ImportTexture(Targets.Depth.get(), "SceneDepth");
	if (!SceneColor || !Depth) return false;

	FRenderGraphRasterPassDesc Pass{};
	Pass.Name = "WorldNormal";
	Pass.ColorAttachments = { { SceneColor, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 1.0f } } };
	Pass.DepthAttachment = { Depth, ERenderGraphLoadAction::Clear, 1.0f, 0 };
	return Graph.AddRasterPass(std::move(Pass), [this, Renderer, bDrawPrimitives = ViewFamily.EngineShowFlags.Rendering]
		{ ExecuteWorldNormalPass(Renderer, bDrawPrimitives); });
}

void FSceneRenderer::ExecuteWorldNormalPass(FRenderer* Renderer, bool bDrawPrimitives)
{
	if (!bDrawPrimitives) return;
	FMeshPassProcessor Processor;
	TArray<FMeshDrawBatch> Batches;
	bCorePassSucceeded = Processor.Build(View, RenderData.RenderQueue,
		&RenderData, EMeshPassType::WorldNormal, Batches);
	if (bCorePassSucceeded)
		Renderer->DrawMeshes(Batches);
}

bool FSceneRenderer::AddCorePasses(FRenderGraphBuilder& Graph, FRenderer* Renderer, FSceneViewTargets& Targets,
	const FSceneRenderOptions& Options, FSkyboxRenderer* Skybox, FRenderGraphTextureRef& OutLightingHDR)
{
	OutLightingHDR = {};
	if (!World || !Renderer || !Targets.SceneColor || !Targets.Depth)
		return false;
	const uint32 Width = Targets.SceneColor->GetWidth();
	const uint32 Height = Targets.SceneColor->GetHeight();
	if (!Width || !Height || !Targets.IsValidFor(Width, Height))
		return false;

	bCorePassSucceeded = true;
	bTilesBuilt = false;
	if (ViewFamily.ViewMode == VMI_WorldNormal)
		return AddWorldNormalPass(Graph, Renderer, Targets, Options);

	const FRenderGraphTextureRef SceneColor = Graph.ImportTexture(Targets.SceneColor.get(), "SceneColor"); // Texture Handle 리턴 해줌
	const FRenderGraphTextureRef Depth = Graph.ImportTexture(Targets.Depth.get(), "SceneDepth");
	if (!SceneColor || !Depth)
		return false;

	const FRenderGraphTextureDesc HDRDesc{ Width, Height, ETextureFormat::R16G16B16A16_Float };
	const FRenderGraphTextureRef LightingHDR = Graph.CreateTexture(HDRDesc, "LightingHDR");
	if (!LightingHDR)
		return false;
	
	// 패스 함수들이 주고받을 텍스처 묶음. 아래에서 텍스처가 생길 때마다 채운다.
	FSceneTextures SceneTextures;
	SceneTextures.Extent = FIntPoint(static_cast<int32>(Width), static_cast<int32>(Height));
	SceneTextures.Color = LightingHDR;
	SceneTextures.Depth = Depth;

	PrepareDrawData(Renderer, RenderData);

	// HDR 파노라마를 물체보다 먼저 그려 두고, 최종 ToneMap에서 함께 인코딩한다.
	FRenderGraphRasterPassDesc Sky{};
	Sky.Name = "Skybox";
	Sky.ColorAttachments = {
		{ LightingHDR, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 1.0f } }
	};
	if (!Graph.AddRasterPass(std::move(Sky), [this, Skybox] { ExecuteSkyboxPass(Skybox); })) return false;

	// 언리얼 RenderShadowDepthMaps: 할당된 그림자 맵마다 Caster 깊이를 아틀라스에 그린다.
	FTexture2D* ShadowDepthAtlas = RenderData.ViewLightResources.GetShadowDepthAtlas();
	const bool bAnyShadowAllocated = std::any_of(RenderData.ProjectedShadows.begin(), RenderData.ProjectedShadows.end(),
		[](const TUniquePtr<FProjectedShadowInfo>& Shadow) { return Shadow->bAllocated; });
	FRenderGraphTextureRef ShadowAtlasRef{};   // Projection 패스가 읽는다
	if (ShadowDepthAtlas && bAnyShadowAllocated)
	{
		const FRenderGraphTextureRef AtlasRef = Graph.ImportTexture(ShadowDepthAtlas, "ShadowDepthAtlas");
		if (!AtlasRef) return false;
		ShadowAtlasRef = AtlasRef;
		SceneTextures.ShadowDepthAtlas = AtlasRef;

		FRenderGraphRasterPassDesc ShadowDepths{};
		ShadowDepths.Name = "ShadowDepths";
		ShadowDepths.DepthAttachment = { AtlasRef, ERenderGraphLoadAction::Clear, 1.0f, 0 };   // 단계 8에서 Load로
		if (!Graph.AddRasterPass(std::move(ShadowDepths), [this, Renderer, &Graph, AtlasRef]
			{ ExecuteShadowDepthsPass(Renderer, static_cast<FTexture2DArray*>(Graph.Resolve(AtlasRef))); })) return false;
	}

	if (Options.RenderingPath == ERenderingPath::Deferred) // Deferred rendering
	{
		const FRenderGraphTextureDesc GBufferDesc{ Width, Height, ETextureFormat::R8G8B8A8_UNorm };
		const FRenderGraphTextureRef BaseColor = Graph.CreateTexture(GBufferDesc, "BaseColorMetallic"); // 임시 텍스쳐 생성
		const FRenderGraphTextureRef Normal = Graph.CreateTexture(HDRDesc, "NormalRoughness");
		if (!BaseColor || !Normal)
			return false;
		SceneTextures.BaseColorMetallic = BaseColor;
		SceneTextures.NormalRoughness = Normal;

		if (ViewFamily.EngineShowFlags.Rendering)
		{
			// 불투명 물체의 표면 정보를 GBuffer에 쓴 뒤, 그 정보로 조명을 계산해 Color에 더한다.
			if (!RenderBasePass(Graph, Renderer, Options, SceneTextures, false)) return false;
			if (!RenderLights(Graph, Renderer, SceneTextures)) return false;

			// Shadow Mask 뷰 모드: 그림자 광원을 최대 4개까지 채널 하나씩 그려 조명 대신 보여 준다.
			if (ViewFamily.ViewMode == VMI_ShadowMask && ShadowAtlasRef)
			{
				const FRenderGraphTextureRef ShadowMask = Graph.CreateTexture({ Width, Height, ETextureFormat::R8G8B8A8_UNorm }, "ShadowMaskVisualization");
				if (!ShadowMask) return false;

				FRenderGraphRasterPassDesc Projection{};
				Projection.Name = "ShadowProjection";
				Projection.ReadTextures = { Depth, ShadowAtlasRef };   // t0 장면 깊이, t1 깊이 아틀라스
				Projection.ColorAttachments = { { ShadowMask, ERenderGraphLoadAction::Clear, { 1.0f, 1.0f, 1.0f, 1.0f } } };
				if (!Graph.AddRasterPass(std::move(Projection), [this, Width, Height]
					{ RenderShadowMaskVisualizationProjections(Width, Height); })) return false;

				FRenderGraphRasterPassDesc Visualize{};
				Visualize.Name = "ShadowMaskVisualization";
				Visualize.ReadTextures = { ShadowMask };
				Visualize.ColorAttachments = { { LightingHDR, ERenderGraphLoadAction::Load } };
				if (!Graph.AddRasterPass(std::move(Visualize), [this] { ExecuteShadowMaskVisualizePass(); })) return false;
			}
		}
		else
		{
			FRenderGraphRasterPassDesc ClearDepth{};
			ClearDepth.Name = "ClearSceneDepth";
			ClearDepth.DepthAttachment = { Depth, ERenderGraphLoadAction::Clear, 1.0f, 0 };
			if (!Graph.AddRasterPass(std::move(ClearDepth), [] {})) return false;
		}
	}
	else // Forward Rendering
	{
		ForwardBatches.Reset();
		if (ViewFamily.EngineShowFlags.Rendering)
		{
			FMeshPassProcessor Processor;
			if (!Processor.Build(View, RenderData.RenderQueue, &RenderData,
				EMeshPassType::Forward, ForwardBatches, Options.LightingModel)) return false;
		}
		// 현재 업로드된 광원 정보를 기존 그리드에 전달한다.
		FForwardLightTileGrid& Tiles = RenderData.ViewLightResources.GetTiles();
		FStructuredBuffer* SceneLights = RenderData.ViewLightResources.GetSceneLights();
		FForwardLightingConstants GridLighting{};
		std::memcpy(GridLighting.LightCounts, RenderData.LightParameterCounts, sizeof(RenderData.LightParameterCounts));
		std::memcpy(GridLighting.LightOffsets, RenderData.LightParameterOffsets, sizeof(RenderData.LightParameterOffsets));

		// 픽셀 조명 경로에서만 목록을 사용한다.
		const ELightCullingMode CullingMode = !View.bIsWireframe && Options.LightingModel != ELightingModel::Gouraud &&
			Options.LightingModel != ELightingModel::Unlit ? Options.LightCullingMode : ELightCullingMode::Off;

		// Off도 이번 프레임의 화면 정보와 입력 광원 개수를 갱신한다.
		bool bUseDepthPrepass = false;
		const bool bGridPrepared = ViewFamily.EngineShowFlags.Rendering && bLightUploadSucceeded &&
			Tiles.PrepareBuild(View, GridLighting, SceneLights, Targets.Depth.get(), CullingMode);

		const bool bNeedsLightCulling = bGridPrepared && CullingMode != ELightCullingMode::Off && (RenderData.HasSpotLights() || RenderData.HasPointLights());
		// 그림자 마스크는 장면 깊이로 Projection하므로 프리패스가 필요하다. Gouraud는 FinalizeShadowLights가 채널을 주지 않는다.
		const bool bForwardShadows = ViewFamily.EngineShowFlags.Rendering && ShadowAtlasRef && !ShadowedLights.IsEmpty();
		if (bNeedsLightCulling || bForwardShadows)
		{
			// 조명보다 먼저 깊이만 그려 둔다. 라이트 컬링과 그림자 투영이 이 깊이를 읽는다.
			if (!RenderPrePass(Graph, Renderer, SceneTextures)) return false;
			bUseDepthPrepass = true;
		}

		// 그림자 광원마다 배정된 채널(R~A)에 Projection한다. 한 픽셀에서 겹치는 그림자 광원은 서로 다른 채널을 받는다.
		if (bForwardShadows && !RenderForwardShadowProjections(Graph, SceneTextures)) return false;

		// 화면을 칸으로 나눠 칸마다 영향을 주는 광원 목록을 만든다.
		if (bNeedsLightCulling && !ComputeLightGrid(Graph, Renderer, Targets, CullingMode)) return false;

		// 불투명 물체를 조명까지 계산해 Color에 바로 그린다.
		if (!RenderBasePass(Graph, Renderer, Options, SceneTextures, bUseDepthPrepass)) return false;
	}
	if (ViewFamily.EngineShowFlags.Rendering && ViewFamily.EngineShowFlags.Decals && !World->GetScene().Decals.IsEmpty() &&
		(Options.RenderingPath == ERenderingPath::Forward || ViewFamily.ViewMode == VMI_Lit) &&
		!RenderDecals(Graph, Renderer, Options, SceneTextures)) return false;
	if (ViewFamily.ViewMode == VMI_Lit && ViewFamily.EngineShowFlags.Rendering && ViewFamily.EngineShowFlags.Decals &&
		!RenderTireMarks(Graph, Renderer, SceneTextures)) return false;

	OutLightingHDR = LightingHDR;
	return true;
}

void FSceneRenderer::ExecuteSkyboxPass(FSkyboxRenderer* Skybox)
{
	if (bCorePassSucceeded && Skybox)
		Skybox->OnRender(View.ViewProjectionMatrix, View.ViewLocation);
}

void FSceneRenderer::ExecuteShadowDepthsPass(FRenderer* Renderer, FTexture2DArray* Atlas)
{
	SCOPED_GPU_STAT(GPUStats::STAT_GPU_ShadowDepths);
	RenderShadowDepthMaps(Renderer, Atlas);
}

void FSceneRenderer::ExecuteShadowMaskVisualizePass()
{
	if (!bCorePassSucceeded) return;
	FPipelineState* Pipeline = FRenderResourceManager::GetPSO(EPSOType::ShadowMaskVisualize);
	if (!Pipeline || !Pipeline->Shader || !Pipeline->Shader->VertexShader || !Pipeline->Shader->PixelShader) return;
	RenderCommand::BindPipelineState(*Pipeline);
	RenderCommand::BindVertexBuffer(nullptr);
	RenderCommand::Draw(3);
}

// 안개·반투명·DOF·렌즈 플레어까지 HDR에서 끝난 장면을 한 번에 노출·톤맵해서 화면 색(SceneColor)으로 바꾼다.
bool FSceneRenderer::AddToneMapPasses(FRenderGraphBuilder& Graph, FRenderer* Renderer, const FSceneRenderOptions& Options,
	FRenderGraphTextureRef LightingHDR, FRenderGraphTextureRef SceneColor)
{
	FPostProcessSettings PP = View.FinalPostProcessSettings;
	PP.bAutoExposure = PP.bAutoExposure && ViewFamily.EngineShowFlags.EyeAdaptation;

	if (PP.NeedsExposureMeter())
	{
		if (FExposureMeterRenderer* Meter = Renderer->GetExposureMeter(); Meter && Meter->GetTarget())
		{
			FRenderGraphRasterPassDesc Metering{};
			Metering.Name = "ExposureMeter";
			Metering.ReadTextures = { LightingHDR };
			Metering.ColorAttachments = { { Graph.ImportTexture(Meter->GetTarget(), "ExposureMeterTarget"), ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } } };
			if (!Graph.AddRasterPass(std::move(Metering), [this, Meter, &Graph, LightingHDR]
				{ ExecuteExposureMeterPass(Meter, Graph.Resolve(LightingHDR)); })) return false;
		}
	}

	FExposureMeterRenderer::SetDisplayGamma(Options.bGammaCorrection ? std::max(Options.DisplayGamma, 0.01f) : 1.0f);
	const float AdaptedEV100 = PP.bAutoExposure ? FExposureMeterRenderer::UpdateAdaptedEV100(PP) : 0.0f;

	FRenderGraphRasterPassDesc ToneMap{};
	ToneMap.Name = "ToneMap";
	ToneMap.ReadTextures = { LightingHDR };
	ToneMap.ColorAttachments = { { SceneColor, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 1.0f } } };
	if (!Graph.AddRasterPass(std::move(ToneMap), [this, Renderer, bGamma = Options.bGammaCorrection, DisplayGamma = Options.DisplayGamma,
		ExposureEV = Options.ExposureCompensation, CameraExposure = PP.GetExposureScale(AdaptedEV100)]
		{ ExecuteToneMapPass(Renderer, bGamma, DisplayGamma, ExposureEV, CameraExposure); })) return false;

	return true;
}

void FSceneRenderer::ExecuteExposureMeterPass(FExposureMeterRenderer* Meter, FTexture2D* LightingHDR)
{
	if (bCorePassSucceeded)
		Meter->Render(LightingHDR);
}

void FSceneRenderer::ExecuteToneMapPass(FRenderer* Renderer, bool bGamma, float DisplayGamma, float ExposureEV, float CameraExposure)
{
	if (!bCorePassSucceeded) return;
	FPipelineState* Pipeline = FRenderResourceManager::GetPSO(EPSOType::ToneMap);
	if (!Pipeline || !Pipeline->Shader || !Pipeline->Shader->VertexShader || !Pipeline->Shader->PixelShader) return;

	FToneMapData Data{};
	Data.InvGamma = 1.0f / std::max(DisplayGamma, 0.01f);
	Data.bGammaCorretion = bGamma ? 1.0f : 0.0f;
	Data.Exposure = std::exp2(ExposureEV) * CameraExposure;
	FConstantBuffer* Constants = Renderer->GetToneMapConstants();
	RenderCommand::UpdateBufferData(Constants, &Data, sizeof(Data));

	RenderCommand::BindPipelineState(*Pipeline);
	RenderCommand::BindConstantBuffer(0, Constants, EShaderBindFlagBits::Pixel);
	RenderCommand::BindVertexBuffer(nullptr);
	RenderCommand::Draw(3);
}

// 불투명 물체를 그린다. UE의 FDeferredShadingSceneRenderer::RenderBasePass와 같은 자리다.
// Deferred는 표면 정보(색, 노멀)를 GBuffer에 쓰고, Forward는 조명까지 계산해 Color에 바로 그린다.
// bUseDepthPrepass는 Forward에서만 쓴다. true면 RenderPrePass가 그려 둔 깊이를 다시 쓰지 않고 읽기만 한다.
bool FSceneRenderer::RenderBasePass(FRenderGraphBuilder& Graph, FRenderer* Renderer, const FSceneRenderOptions& Options,
	const FSceneTextures& SceneTextures, bool bUseDepthPrepass)
{
	const FRenderGraphTextureRef Depth = SceneTextures.Depth;

	if (Options.RenderingPath == ERenderingPath::Deferred)
	{
		const FRenderGraphTextureRef BaseColor = SceneTextures.BaseColorMetallic;
		const FRenderGraphTextureRef Normal = SceneTextures.NormalRoughness;

		FRenderGraphRasterPassDesc GBuffer{};
		GBuffer.Name = "GBuffer";
		GBuffer.ColorAttachments = {
			{ BaseColor, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } },
			{ Normal, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } }
		}; // GBuffer Pass 에는 BaseColor 와 Normal Texture가 Clear된 상태로 필요하다

		GBuffer.DepthAttachment = { Depth, ERenderGraphLoadAction::Clear, 1.0f, 0 }; // GBuffer Pass 에는 Depth Texture가 Clear된 상태로 필요하다

		if (!Graph.AddRasterPass(std::move(GBuffer), [this, Renderer] { ExecuteGBufferPass(Renderer); })) return false;
	}
	else
	{
		const FRenderGraphTextureRef LightingHDR = SceneTextures.Color;
		const FRenderGraphTextureRef ForwardShadowMask = SceneTextures.ScreenShadowMask;

		FRenderGraphRasterPassDesc Forward{};
		Forward.Name = "ForwardOpaque";
		Forward.ColorAttachments = {
			{ LightingHDR, ERenderGraphLoadAction::Load }
		};
		Forward.DepthAttachment = { Depth, bUseDepthPrepass ? ERenderGraphLoadAction::Load : ERenderGraphLoadAction::Clear, 1.0f, 0 };
		if (!Graph.AddRasterPass(std::move(Forward), [this, Renderer, &Graph, LightingOptions = Options, bUseDepthPrepass, ForwardShadowMask]
			{ ExecuteForwardOpaquePass(Renderer, LightingOptions, bUseDepthPrepass, ForwardShadowMask ? Graph.Resolve(ForwardShadowMask) : nullptr); }))
			return false;
	}
	return true;
}

void FSceneRenderer::ExecuteGBufferPass(FRenderer* Renderer)
{
	TArray<FMeshDrawBatch> Batches;
	FMeshPassProcessor Processor;
	bCorePassSucceeded = Processor.Build(View, RenderData.RenderQueue,
		&RenderData, EMeshPassType::GBuffer, Batches);
	if (bCorePassSucceeded)
	{
		Renderer->UploadViewMatrix(View.ViewProjectionMatrix);
		Renderer->DrawMeshes(Batches);
	}
}

void FSceneRenderer::ExecuteForwardOpaquePass(FRenderer* Renderer, const FSceneRenderOptions& LightingOptions,
	bool bUseDepthPrepass, FTexture2D* ShadowMask)
{
	if (!ViewFamily.EngineShowFlags.Rendering) return;
	bCorePassSucceeded = BindForwardLighting(Renderer, LightingOptions, ShadowMask);
	if (!bCorePassSucceeded) return;
	if (bUseDepthPrepass)
	{
		for (FMeshDrawBatch& Batch : ForwardBatches)
		{
			Batch.Pipeline.DepthStencilState = EDepthStencilState::PrepassReadOnly;
		}
	}
	SCOPED_GPU_STAT(GPUStats::STAT_GPU_ForwardOpaque);
	Renderer->DrawMeshes(ForwardBatches);
	UnbindForwardLighting(Renderer);
}

// Deferred 조명. GBuffer를 읽어 광원의 빛을 Color에 더한다. UE의 FDeferredShadingSceneRenderer::RenderLights와 같은 자리다.
bool FSceneRenderer::RenderLights(FRenderGraphBuilder& Graph, FRenderer* Renderer, const FSceneTextures& SceneTextures)
{
	const uint32 Width = static_cast<uint32>(SceneTextures.Extent.X);
	const uint32 Height = static_cast<uint32>(SceneTextures.Extent.Y);
	const FRenderGraphTextureRef Depth = SceneTextures.Depth;
	const FRenderGraphTextureRef ShadowAtlasRef = SceneTextures.ShadowDepthAtlas;

	// 언리얼 RenderLights: 그림자 없는 광원은 한 번에 그리고, 그림자 광원은 광원마다
	// 마스크를 지우고 → 그 광원의 그림자를 Projection하고 → 그 광원만 가산 블렌드로 더한다. 마스크 한 장을 계속 재사용한다.
	const FRenderGraphTextureRef ShadowMask = ShadowAtlasRef && !ShadowedLights.IsEmpty()
		? Graph.CreateTexture({ Width, Height, ETextureFormat::R8G8B8A8_UNorm }, "ScreenShadowMask") : FRenderGraphTextureRef{};
	if (!AddDeferredLightPass(Graph, Renderer, SceneTextures, ShadowMask, "DeferredLighting", -1)) return false;

	if (ShadowMask)
	{
		for (const FShadowedLight& Light : ShadowedLights)
		{
			FRenderGraphRasterPassDesc Projection{};
			Projection.Name = "ShadowProjection";
			Projection.ReadTextures = { Depth, ShadowAtlasRef };   // t0 장면 깊이, t1 깊이 아틀라스
			Projection.ColorAttachments = { { ShadowMask, ERenderGraphLoadAction::Clear, { 1.0f, 1.0f, 1.0f, 1.0f } } };
			if (!Graph.AddRasterPass(std::move(Projection), [this, Width, Height, LightId = Light.LightId]
				{ ExecuteDeferredShadowProjectionPass(LightId, Width, Height); })) return false;

			if (!AddDeferredLightPass(Graph, Renderer, SceneTextures, ShadowMask, "DeferredShadowedLight", Light.VisibleLightIndex)) return false;
		}
	}
	return true;
}

// 조명 패스 하나를 등록한다. SingleLightIndex가 -1이면 그림자 없는 광원 전체, 0 이상이면 그 광원 하나만 ShadowMask(t3)와 함께 더한다.
bool FSceneRenderer::AddDeferredLightPass(FRenderGraphBuilder& Graph, FRenderer* Renderer, const FSceneTextures& SceneTextures,
	FRenderGraphTextureRef ShadowMask, const char* Name, int32 SingleLightIndex)
{
	const uint32 Width = static_cast<uint32>(SceneTextures.Extent.X);
	const uint32 Height = static_cast<uint32>(SceneTextures.Extent.Y);
	FRenderGraphRasterPassDesc LightingPass{};
	LightingPass.Name = Name;
	LightingPass.ReadTextures = { SceneTextures.BaseColorMetallic, SceneTextures.NormalRoughness, SceneTextures.Depth };
	if (SingleLightIndex >= 0) LightingPass.ReadTextures.push_back(ShadowMask);   // t3
	LightingPass.ColorAttachments = { { SceneTextures.Color, ERenderGraphLoadAction::Load } };
	return Graph.AddRasterPass(std::move(LightingPass), [this, Renderer, Width, Height, SingleLightIndex]
		{ ExecuteDeferredLightPass(Renderer, Width, Height, SingleLightIndex); });
}

void FSceneRenderer::ExecuteDeferredLightPass(FRenderer* Renderer, uint32 Width, uint32 Height, int32 SingleLightIndex)
{
	if (!bCorePassSucceeded) return;
	if (!BindDeferredLighting(Renderer, Width, Height, SingleLightIndex))
	{
		bCorePassSucceeded = false;
		return;
	}

	// 단일 광원 패스는 같은 셰이더에 가산 블렌드 상태를 쓴다.
	FPipelineState* Pipeline = FRenderResourceManager::GetPSO(SingleLightIndex >= 0 ? EPSOType::DeferredPointLighting : EPSOType::DeferredLighting);
	if (Pipeline && Pipeline->Shader && Pipeline->Shader->VertexShader && Pipeline->Shader->PixelShader)
	{
		RenderCommand::BindPipelineState(*Pipeline);
		RenderCommand::BindVertexBuffer(nullptr);
		RenderCommand::Draw(3);
	}
	else
	{
		bCorePassSucceeded = false;
	}
	RenderCommand::UnbindShaderResources(3, 3, EShaderBindFlagBits::Pixel);
}

void FSceneRenderer::ExecuteDeferredShadowProjectionPass(int32 LightId, uint32 Width, uint32 Height)
{
	if (!bCorePassSucceeded) return;
	RenderShadowProjectionsForLight(RenderData.VisibleLightInfos[LightId], 0, Width, Height);
	RenderCommand::BindConstantBuffer(0, nullptr, EShaderBindFlagBits::Pixel);
}

// 조명보다 먼저 불투명 물체의 깊이만 그린다. Forward 경로에서 쓴다. UE의 FDeferredShadingSceneRenderer::RenderPrePass와 같은 자리다.
bool FSceneRenderer::RenderPrePass(FRenderGraphBuilder& Graph, FRenderer* Renderer, const FSceneTextures& SceneTextures)
{
	FPipelineState* DepthPipeline = FRenderResourceManager::GetPSO(EPSOType::StaticMesh_DepthOnly);
	if (!DepthPipeline || !DepthPipeline->Shader || !DepthPipeline->Shader->PixelShader) return false;
	// 기존 프리패스를 유지해 ForwardOpaque에서 깊이를 재사용한다.
	FRenderGraphRasterPassDesc Prepass{};
	Prepass.Name = "DepthPrepass";
	Prepass.DepthAttachment = { SceneTextures.Depth, ERenderGraphLoadAction::Clear, 1.0f, 0 };
	if (!Graph.AddRasterPass(std::move(Prepass), [this, Renderer, DepthPipeline]
		{ ExecuteDepthPrepass(Renderer, DepthPipeline); })) return false;
	return true;
}

void FSceneRenderer::ExecuteDepthPrepass(FRenderer* Renderer, FPipelineState* DepthPipeline)
{
	if (ForwardBatches.IsEmpty()) return;

	// 실제 메시 패스와 같은 VS를 사용해 깊이 계산을 일치시킨다.
	// Masked 머티리얼은 알파로 픽셀을 버리는 깊이 PS를 쓴다. 없으면 일반 깊이 PS로 대신한다
	const FShaderProgram* MaskedDepth = FRenderResourceManager::GetShaderProgram(HITORI_ENGINE_SHADER("DepthPrepassMasked.hlsl"));
	FPixelShader* MaskedDepthPS = MaskedDepth && MaskedDepth->PixelShader ? MaskedDepth->PixelShader : DepthPipeline->Shader->PixelShader;

	// 배치마다 VS(정점 타입, 조명 변형)와 PS(Masked 여부) 조합이 다르므로 프로그램을 배치 수만큼 만든다
	TArray<FMeshDrawBatch> DepthBatches = ForwardBatches;
	TArray<FShaderProgram> DepthPrograms;
	DepthPrograms.Reserve(DepthBatches.Num());
	for (FMeshDrawBatch& Batch : DepthBatches)
	{
		// 실제 메시 패스와 같은 VS를 사용해 깊이 계산을 일치시킨다.
		FShaderProgram& Program = DepthPrograms.Emplace_GetRef(Batch.Pipeline.Shader->VertexShader,
			Batch.bIsMasked ? MaskedDepthPS : DepthPipeline->Shader->PixelShader);
		Batch.Pipeline = *DepthPipeline;
		Batch.Pipeline.Shader = &Program;
	}
	SCOPED_GPU_STAT(GPUStats::STAT_GPU_DepthPrepass);
	Renderer->DrawMeshes(DepthBatches);
}

// Forward 경로의 그림자. 그림자 광원을 화면 크기의 마스크(ScreenShadowMask)에 그려 두면 RenderBasePass가 읽는다.
// UE의 FSceneRenderer::RenderForwardShadowProjections와 같은 자리다.
bool FSceneRenderer::RenderForwardShadowProjections(FRenderGraphBuilder& Graph, FSceneTextures& SceneTextures)
{
	const uint32 Width = static_cast<uint32>(SceneTextures.Extent.X);
	const uint32 Height = static_cast<uint32>(SceneTextures.Extent.Y);
	const FRenderGraphTextureRef Depth = SceneTextures.Depth;
	const FRenderGraphTextureRef ShadowAtlasRef = SceneTextures.ShadowDepthAtlas;
	FRenderGraphTextureRef& ForwardShadowMask = SceneTextures.ScreenShadowMask;

	ForwardShadowMask = Graph.CreateTexture({ Width, Height, ETextureFormat::R8G8B8A8_UNorm }, "ScreenShadowMask");
	if (!ForwardShadowMask) return false;

	FRenderGraphRasterPassDesc Projection{};
	Projection.Name = "ShadowProjection";
	Projection.ReadTextures = { Depth, ShadowAtlasRef };   // t0 장면 깊이, t1 깊이 아틀라스
	Projection.ColorAttachments = { { ForwardShadowMask, ERenderGraphLoadAction::Clear, { 1.0f, 1.0f, 1.0f, 1.0f } } };
	if (!Graph.AddRasterPass(std::move(Projection), [this, Width, Height]
		{ ExecuteForwardShadowProjectionPass(Width, Height); })) return false;
	return true;
}

void FSceneRenderer::ExecuteForwardShadowProjectionPass(uint32 Width, uint32 Height)
{
	if (!bCorePassSucceeded) return;
	for (const FShadowedLight& Light : ShadowedLights)
		RenderShadowProjectionsForLight(RenderData.VisibleLightInfos[Light.LightId], Light.Channel, Width, Height);
	RenderCommand::BindConstantBuffer(0, nullptr, EShaderBindFlagBits::Pixel);
}

// 화면을 칸(타일 또는 클러스터)으로 나눠 칸마다 영향을 주는 광원 목록을 만든다. Forward 경로에서 쓴다.
// UE의 FSceneRenderer::ComputeLightGrid와 같은 자리다.
bool FSceneRenderer::ComputeLightGrid(FRenderGraphBuilder& Graph, FRenderer* Renderer, FSceneViewTargets& Targets,
	ELightCullingMode CullingMode)
{
	FForwardLightTileGrid& Tiles = RenderData.ViewLightResources.GetTiles();
	FStructuredBuffer* SceneLights = RenderData.ViewLightResources.GetSceneLights();

	// 선택한 알고리즘에 맞는 컴퓨트 패스를 등록한다.
	FRenderGraphComputePassDesc Culling{};
	Culling.Name = CullingMode == ELightCullingMode::Clustered
		? "ClusterLightCulling" : "TileLightCulling";
	Culling.ReadResources = { SceneLights->GetBuffer() };
	if (CullingMode == ELightCullingMode::Tiled25D)
		Culling.ReadResources.push_back(Targets.Depth->GetRawPtr());

	const std::array<ID3D11Resource*, 4> Writes = Tiles.GetWriteResources();
	Culling.WriteResources.assign(Writes.begin(), Writes.end());
	if (!Graph.AddComputePass(std::move(Culling),
		[this, Renderer, SceneLights, DepthTexture = Targets.Depth.get()]
		{ ExecuteLightGridPass(Renderer, DepthTexture, SceneLights); }))
		return false;
	return true;
}

void FSceneRenderer::ExecuteLightGridPass(FRenderer* Renderer, FTexture2D* DepthTexture, FStructuredBuffer* SceneLights)
{
	if (bCorePassSucceeded)
		bTilesBuilt = RenderData.ViewLightResources.GetTiles().ExecuteBuild(Renderer, DepthTexture, SceneLights);
}

// 조명 계산을 끝낸 불투명 표면 위에 깊이 테스트를 사용해 데칼을 덧그린다.
bool FSceneRenderer::RenderDecals(FRenderGraphBuilder& Graph, FRenderer* Renderer, const FSceneRenderOptions& Options,
	const FSceneTextures& SceneTextures)
{
	const FRenderGraphTextureRef LightingHDR = SceneTextures.Color;
	const FRenderGraphTextureRef Depth = SceneTextures.Depth;

	FRenderGraphRasterPassDesc Decal{};
	Decal.Name = "Decal";
	Decal.ColorAttachments = { { LightingHDR, ERenderGraphLoadAction::Load,{ 0.0f, 0.0f, 0.0f, 1.0f } } };
	Decal.DepthAttachment = { Depth, ERenderGraphLoadAction::Load, 1.0f, 0 };
	Decal.ReadTextures = {};
	Decal.Viewport = {};
	if (!Graph.AddRasterPass(std::move(Decal), [this, Renderer, bDecalCulling = Options.bDecalCulling,
		bDecalNarrowCulling = Options.bDecalNarrowCulling, bDecalBVHCulling = Options.bDecalBVHCulling,
		bDecalOBBTree = Options.bDecalOBBTree, bDeferred = Options.RenderingPath == ERenderingPath::Deferred]
		{ ExecuteDecalPass(Renderer, bDecalCulling, bDecalNarrowCulling, bDecalBVHCulling, bDecalOBBTree, bDeferred); }))
		return false;
	return true;
}

void FSceneRenderer::ExecuteDecalPass(FRenderer* Renderer, bool bDecalCulling, bool bDecalNarrowCulling,
	bool bDecalBVHCulling, bool bDecalOBBTree, bool bDeferred)
{
	SCOPE_CYCLE_COUNTER(STAT_DecalPass);
	if (!bCorePassSucceeded) return;
	// 데칼 VS는 World, View, Projection을 b0에서 읽으므로 두 경로 모두 Forward 배치 형식을 사용한다.
	TArray<FMeshDrawBatch> DeferredReceivers;
	if (bDeferred)
	{
		FMeshPassProcessor Processor;
		if (!Processor.Build(View, RenderData.RenderQueue, &RenderData, EMeshPassType::Forward, DeferredReceivers)) return;
	}
	const TArray<FMeshDrawBatch>& Receivers = bDeferred ? DeferredReceivers : ForwardBatches;
	if (Receivers.IsEmpty()) return;

	FPipelineState* DecalPipeline = FRenderResourceManager::GetPSO(EPSOType::Decal);
	FPipelineState* DecalAdditivePipeline = FRenderResourceManager::GetPSO(EPSOType::DecalAdditive);
	if (!DecalPipeline || !DecalPipeline->Shader) return;
	if (!DecalAdditivePipeline || !DecalAdditivePipeline->Shader) return;

	// 여기부터 패스 끝까지가 GPU 측정 구간이다. 위의 조기 return은 잴 것이 없으므로 제외한다.
	SCOPED_GPU_STAT(GPUStats::STAT_GPU_Decal);

	FConstantBuffer* Constants = Renderer->GetDecalConstants();
	TArray<FMeshDrawBatch> DecalBatches;
	DecalBatches.Reserve(Receivers.Num());
	FDecalData Data{};

	const FScene& Scene = World->GetScene();
	RenderData.RenderStats.DecalCount = Scene.Decals.Num();

	TArray <UDecalComponent*> SortedDecals = Scene.Decals;
	std::sort(SortedDecals.begin(), SortedDecals.end(), CompareDecalSortOrder);

	TArray <FMeshDrawBatch> DecalHeaders;
	DecalHeaders.Reserve(Receivers.Num());
	TArray <FDecalItemRef> ItemRefs;

	TArray <uint32> TouchedBatches;

	for (int32 BatchIndex = 0; BatchIndex < Receivers.Num(); ++BatchIndex)
	{
		const FMeshDrawBatch& Src = Receivers[BatchIndex];
		DecalHeaders.Add(Src);
		FMeshDrawBatch& Header = DecalHeaders.Last();
		Header.Items.Reset();
		Header.Sampler = ESamplerState::LinearClamp;

		for (uint32 ItemIndex = 0; ItemIndex < static_cast<uint32>(Src.Items.Num()); ItemIndex++)
		{
			const FMeshDrawBatch::FItem& Item = Src.Items[ItemIndex];
			if (!Item.bReceivesDecals) continue;
			ItemRefs.Add({ Item.Proxy, static_cast<uint32>(BatchIndex), ItemIndex });
		}
	}

	std::sort(ItemRefs.begin(), ItemRefs.end(), CompareDecalItemRef);

	for (auto Decal : SortedDecals) {
		if (Decal->GetDecalTexture() == nullptr) continue;
		RenderData.RenderStats.DecalsRendered++;

		Decal->SetDecalViewProj();
		Data.Fade = Decal->GetFade();
		Data.bAdditive = Decal->IsAdditive() ? 1.0f : 0.0f;
		Data.VP = Decal->GetDecalVP();

		RenderCommand::UpdateBufferData(Constants, &Data, sizeof(Data));
		RenderCommand::BindConstantBuffer(1, Constants, EShaderBindFlagBits::Pixel);

		DecalBatches.Reset();
		TouchedBatches.Reset();
		uint32 ReceiverItems = 0;
		const FAABB DecalAABB = Decal->GetWorldAABB();
		const FOBB DecalOBB = Decal->GetWorldOBB();

		const FBox DecalBox{ DecalAABB.Center - DecalAABB.Extent, DecalAABB.Center + DecalAABB.Extent };

		// 아이템 하나 검사 
		const auto ConsiderItem = [&](const FDecalItemRef& Ref)
			{
				const FMeshDrawBatch::FItem& Item = Receivers[Ref.Batch].Items[Ref.Item];
				RenderData.RenderStats.DecalItemsTested++;

				if (!bDecalBVHCulling && bDecalCulling) {
					RenderData.RenderStats.DecalBroadTests++;
					if (!IntersectAABB(DecalAABB, Item.Bounds)) return;
				}

				RenderData.RenderStats.DecalNarrowTested++;
				if (bDecalNarrowCulling && !IntersectOBBAABB(DecalOBB, Item.Bounds)) return;

				if (bDecalNarrowCulling && bDecalOBBTree && Item.Proxy && Item.Proxy->GetMesh()) {
					const FStaticMeshData& MeshData = Item.Proxy->GetMesh()->GetMeshData();
					FMatrix LocalToWorld = Item.Proxy->GetLocalToWorld();
					if (MeshData.OBBTree) {
						RenderData.RenderStats.DecalOBBTreeTested++;
						if (!MeshData.OBBTree->Intersects(DecalOBB, LocalToWorld)) return;
					}

				}

				FMeshDrawBatch& Header = DecalHeaders[Ref.Batch];
				if (Header.Items.IsEmpty()) TouchedBatches.Add(Ref.Batch);
				Header.Items.Add(Item);
			};

		// BVH 질의 후 index 하나씩 돌며 검사
		{
			SCOPE_CYCLE_COUNTER(STAT_DecalGatherItems);
			if (bDecalBVHCulling) {
				Scene.BVH.Query(
					[&](const FBox& Bounds) {
						RenderData.RenderStats.DecalBroadTests++;
						return UWorld::AreAABBsOverlapping(DecalBox, Bounds);
					},
					[&](FPrimitiveSceneProxy* Proxy) { 
						// BVH에서 얻은 Proxy를 ItemRefs에서 찾아서 ConsiderItem 호출
						auto it = std::lower_bound(ItemRefs.begin(), ItemRefs.end(), Proxy, CompareDecalItemRefProxy);
						while (it != ItemRefs.end() && it->Proxy == Proxy) {
							ConsiderItem(*it);
							++it;
						}
					});
			}
			else {
				for (const FDecalItemRef& Ref : ItemRefs) {
					ConsiderItem(Ref);
				}
			}
		}

		if (TouchedBatches.IsEmpty()) continue;
		std::sort(TouchedBatches.begin(), TouchedBatches.end());

		for (uint32 BatchIndex : TouchedBatches) {
			FMeshDrawBatch& Header = DecalHeaders[BatchIndex];
			Header.Pipeline = Decal->IsAdditive() ? *DecalAdditivePipeline : *DecalPipeline;
			// 받는 쪽 정점 타입(GPU 스킨, 메시 파티클)에 맞는 데칼 셰이더 변형을 쓴다
			const EVertexFactoryType ReceiverVF = Header.GetVertexFactoryType();
			if (ReceiverVF == EVertexFactoryType::MeshParticle)
				Header.MeshParticleFallbackVS = Header.Pipeline.Shader->VertexShader;
			if (FShaderProgram* Resolved = FRenderResourceManager::ResolveShader(Header.Pipeline.Shader, ReceiverVF))
				Header.Pipeline.Shader = Resolved;
			Header.Textures = { { Decal->GetDecalTexture(), EShaderBindFlagBits::Pixel } };
			ReceiverItems += Header.Items.Num();
			DecalBatches.Add(std::move(Header));
		}

		{
			SCOPE_CYCLE_COUNTER(STAT_DecalDraw);
			Renderer->DrawMeshes(DecalBatches);
		}
		RenderData.RenderStats.DecalDrawCalls += ReceiverItems;

		for (uint32 Index = 0; Index < static_cast<uint32>(TouchedBatches.Num()); ++Index) {
			FMeshDrawBatch& Header = DecalHeaders[TouchedBatches[Index]];
			Header = std::move(DecalBatches[Index]);
			Header.Items.Reset();
		}

	}
}

bool FSceneRenderer::RenderTireMarks(FRenderGraphBuilder& Graph, FRenderer* Renderer, const FSceneTextures& SceneTextures)
{
	const FScene& Scene = World->GetScene();
	if (Scene.GetTireMarks().IsEmpty() || !Scene.TireMarkTexture) return true;
	FConstantBuffer* ViewBuffer = Renderer->GetTireMarkViewConstants();
	FStructuredBuffer* MarkBuffer = Renderer->GetTireMarkBuffer();
	FShaderProgram* Shader = FRenderResourceManager::GetShaderProgram(HITORI_ENGINE_SHADER("TireMarkShader.hlsl"));
	if (!ViewBuffer || !MarkBuffer || !Shader || !Shader->VertexShader || !Shader->PixelShader) return true;

	FRenderGraphRasterPassDesc Pass = MakeViewportPass("TireMarks", SceneTextures.Color);
	Pass.ReadTextures = { SceneTextures.Depth };
	return Graph.AddRasterPass(std::move(Pass), [this, &Scene, Shader, ViewBuffer, MarkBuffer, Extent = SceneTextures.Extent]
		{ ExecuteTireMarksPass(Scene, Shader, ViewBuffer, MarkBuffer, Extent); });
}

void FSceneRenderer::ExecuteTireMarksPass(const FScene& Scene, FShaderProgram* Shader, FConstantBuffer* ViewBuffer,
	FStructuredBuffer* MarkBuffer, FIntPoint Extent)
{
	if (!bCorePassSucceeded) return;
	SCOPED_GPU_STAT(GPUStats::STAT_GPU_Decal);
	FTireMark Visible[FTireMark::MaxCount];
	uint32 Count = 0;
	for (const FTireMark& Mark : Scene.GetTireMarks())
	{
		const FVector Center(Mark.CenterAndDepth.X, Mark.CenterAndDepth.Y, Mark.CenterAndDepth.Z);
		const float DistanceSquared = (Center - View.ViewLocation).SizeSquared();
		const float Opacity = FMath::Clamp((75.0f * 75.0f - DistanceSquared) / (75.0f * 75.0f - 55.0f * 55.0f), 0.0f, 1.0f);
		const FVector HalfBounds(Mark.CenterAndDepth.W + Mark.AlongAndLength.W + Mark.AcrossAndWidth.W);
		if (Opacity <= 0.0f || !IsAABBInFrustum({ Center, HalfBounds }, View.Frustum)) continue;
		Visible[Count] = Mark;
		Visible[Count++].NormalAndOpacity.W = Mark.NormalAndOpacity.W * Opacity;
	}
	RenderData.RenderStats.DecalCount += Scene.GetTireMarks().Num();
	if (!Count) return;

	const FTireMarkViewData Data{ View.ViewProjectionMatrix, View.ViewProjectionMatrix.Inverse(),
		FVector4(1.0f / Extent.X, 1.0f / Extent.Y, 0.0f, 0.0f) };
	RenderCommand::UpdateBufferData(ViewBuffer, &Data, sizeof(Data));
	RenderCommand::UpdateBufferData(MarkBuffer, Visible, Count * sizeof(FTireMark));
	const auto Stages = EShaderBindFlagBits::Vertex | EShaderBindFlagBits::Pixel;
	RenderCommand::BindConstantBuffer(0, ViewBuffer, Stages);
	RenderCommand::BindShaderResource(1, Scene.TireMarkTexture, EShaderBindFlagBits::Pixel);
	RenderCommand::BindShaderResource(2, MarkBuffer, Stages);
	RenderCommand::BindSamplerState(0, ESamplerState::LinearClamp, EShaderBindFlagBits::Pixel);
	FPipelineState Pipeline;
	Pipeline.Shader = Shader;
	Pipeline.Topology = EPrimitiveTopology::TriangleList;
	Pipeline.RasterizerState = ERasterizerState::SolidNone;
	Pipeline.BlendState = EBlendState::AlphaBlend;
	Pipeline.DepthStencilState = EDepthStencilState::Disabled;
	RenderCommand::BindPipelineState(Pipeline);
	RenderCommand::BindVertexBuffer(nullptr);
	RenderCommand::Draw(Count * 6);
	RenderCommand::UnbindShaderResources(0, 3, Stages);
	RenderData.RenderStats.DecalsRendered += Count;
	++RenderData.RenderStats.DecalDrawCalls;
}

bool FSceneRenderer::AddViewportPasses(FRenderGraphBuilder& Graph, FRenderer* Renderer,
	FSceneViewTargets& Targets, const FSceneRenderOptions& Options, FSkyboxRenderer* Skybox,
	const FScenePassCallbacks& Callbacks) // 뷰포트에 그려져야 되는 패스들을 옵션에 따라 정해진 순서로 Graph에 등록
{
	FSceneRenderOptions CoreOptions = Options;
	if (ViewFamily.ViewMode == VMI_LightCulling)
	{
		// 디버그 보기에서 현재 뷰의 실제 타일 목록을 생성한다.
		CoreOptions.RenderingPath = ERenderingPath::Forward;
		CoreOptions.LightingModel = ELightingModel::Lambert;
	}
	else if (Options.LightingModel == ELightingModel::Unlit)
	{
		// Deferred 조명 패스는 Unlit 변형이 없다. 조명이 필요 없으므로 Uber Shader의 Unlit 변형으로 바로 그린다.
		CoreOptions.RenderingPath = ERenderingPath::Forward;
	}
	bVisualizingDOF = false;
	FRenderGraphTextureRef LightingHDR;
	if (!AddCorePasses(Graph, Renderer, Targets, CoreOptions, Skybox, LightingHDR)) // 기본적으로 그려져야 되는 Core Pass 들
		return false;

	const FRenderGraphTextureRef SceneColor = Graph.ImportTexture(Targets.SceneColor.get(), "SceneColor");
	const FRenderGraphTextureRef Depth = Graph.ImportTexture(Targets.Depth.get(), "SceneDepth");
	if (!SceneColor || !Depth) return false;
	bHasFog = false;
	bFXAAPassSucceeded = true;
	bUseFXAA = false;

	const uint32 ViewWidth = Targets.SceneColor->GetWidth();
	const uint32 ViewHeight = Targets.SceneColor->GetHeight();
	const bool bDepthOfField = LightingHDR && ViewFamily.ViewMode == VMI_Lit && ViewFamily.EngineShowFlags.Rendering &&
		ViewFamily.EngineShowFlags.DepthOfField && View.bIsPerspective &&
		View.FinalPostProcessSettings.DepthOfFieldFocalDistance > 0.0f;
	bVisualizingDOF = bDepthOfField && ViewFamily.EngineShowFlags.VisualizeDOF;

	// 월드에 속한 것(안개·반투명·DOF·월드 텍스트·렌즈 플레어)은 불투명 물체와 같은 노출·톤맵을 받도록 HDR(LightingHDR)에 그린다.
	if (LightingHDR && ViewFamily.EngineShowFlags.Rendering && ViewFamily.EngineShowFlags.Fog &&
		!RenderFog(Graph, Renderer, Targets, LightingHDR, Depth)) return false;

	if (LightingHDR && ViewFamily.ViewMode == VMI_Lit && ViewFamily.EngineShowFlags.Rendering)
	{
		const FRenderQueue& Queue = RenderData.RenderQueue;
		const bool bHasBeforeDOF = std::any_of(Queue.begin() + Queue.GetFirstTranslucentIndex(), Queue.end(),
			[](const FRenderPacket& Packet) { return Packet.Material && Packet.Material->ShouldRenderBeforeDOF(); });
		if (bHasBeforeDOF && !RenderTranslucency(Graph, Renderer, LightingHDR, Depth, EMeshPassType::TranslucentBeforeDOF))
			return false;
	}

	FRenderGraphTextureRef CoC;
	if (bDepthOfField)
	{
		CoC = Graph.CreateTexture({ ViewWidth, ViewHeight, ETextureFormat::R16_Float }, "DOFCoC");
		if (!CoC) return false;

		FRenderGraphRasterPassDesc Setup{};
		Setup.Name = "DOFSetup";
		Setup.ReadTextures = { Depth };
		Setup.ColorAttachments = { { CoC, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } } };
		if (!Graph.AddRasterPass(std::move(Setup), [this, Renderer, &Graph, Depth]
			{ ExecuteDOFSetupPass(Renderer, Graph.Resolve(Depth)); })) return false;
	}

	if (bDepthOfField && !bVisualizingDOF)
	{
		const FRenderGraphTextureRef SceneCopy = Graph.CreateTexture({ ViewWidth, ViewHeight, ETextureFormat::R16G16B16A16_Float }, "DOFSceneColorCopy");
		const uint32 HalfWidth = std::max(ViewWidth / 2, 1u);
		const uint32 HalfHeight = std::max(ViewHeight / 2, 1u);
		const FRenderGraphTextureRef HalfRes = Graph.CreateTexture({ HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float }, "DOFHalfRes");
		const FRenderGraphTextureRef HalfFar = Graph.CreateTexture({ HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float }, "DOFHalfFar");
		const FRenderGraphTextureRef HalfNear = Graph.CreateTexture({ HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float }, "DOFHalfNear");
		const FRenderGraphTextureRef HalfFarFiltered = Graph.CreateTexture({ HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float }, "DOFHalfFarFiltered");
		const FRenderGraphTextureRef HalfNearFiltered = Graph.CreateTexture({ HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float }, "DOFHalfNearFiltered");
		if (!SceneCopy || !HalfRes || !HalfFar || !HalfNear || !HalfFarFiltered || !HalfNearFiltered) return false;

		FRenderGraphRasterPassDesc Downsample{};
		Downsample.Name = "DOFDownsample";
		Downsample.ReadTextures = { LightingHDR, CoC };
		Downsample.ColorAttachments = { { HalfRes, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } } };
		if (!Graph.AddRasterPass(std::move(Downsample), [this, Renderer, &Graph, CoC, SceneCopy, LightingHDR]
			{ ExecuteDOFDownsamplePass(Renderer, Graph.Resolve(SceneCopy), Graph.Resolve(LightingHDR), Graph.Resolve(CoC)); })) return false;

		FRenderGraphRasterPassDesc Gather{};
		Gather.Name = "DOFGather";
		Gather.ReadTextures = { HalfRes };
		Gather.ColorAttachments = {
			{ HalfFar, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } },
			{ HalfNear, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } }
		};
		if (!Graph.AddRasterPass(std::move(Gather), [this, Renderer, &Graph, HalfRes]
			{ ExecuteDOFGatherPass(Renderer, Graph.Resolve(HalfRes)); })) return false;

		FRenderGraphRasterPassDesc PostFilter{};
		PostFilter.Name = "DOFPostFilter";
		PostFilter.ReadTextures = { HalfFar, HalfNear };
		PostFilter.ColorAttachments = {
			{ HalfFarFiltered, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } },
			{ HalfNearFiltered, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } }
		};
		if (!Graph.AddRasterPass(std::move(PostFilter), [this, Renderer, &Graph, HalfFar, HalfNear]
			{ ExecuteDOFPostFilterPass(Renderer, Graph.Resolve(HalfFar), Graph.Resolve(HalfNear)); })) return false;

		FRenderGraphRasterPassDesc Composite = MakeViewportPass("DOFComposite", LightingHDR);
		Composite.ReadTextures = { SceneCopy, CoC, HalfFarFiltered, HalfNearFiltered };
		if (!Graph.AddRasterPass(std::move(Composite), [this, Renderer, &Graph, SceneCopy, CoC, HalfFarFiltered, HalfNearFiltered]
			{
				ExecuteDOFCompositePass(Renderer, Graph.Resolve(SceneCopy), Graph.Resolve(CoC),
					Graph.Resolve(HalfFarFiltered), Graph.Resolve(HalfNearFiltered));
			})) return false;
	}

	// AfterDOF 반투명(또는 비-Lit 모드 전체 반투명)도 HDR에서 처리해 동일한 노출/톤맵을 받는다.
	const EMeshPassType TranslucencyPass = ViewFamily.ViewMode == VMI_Lit
		? EMeshPassType::TranslucentAfterDOF : EMeshPassType::Translucent;
	if (LightingHDR && ViewFamily.EngineShowFlags.Rendering &&
		!RenderTranslucency(Graph, Renderer, LightingHDR, Depth, TranslucencyPass)) return false;

	// 월드에 놓인 글자(UTextRenderComponent)를 그린다.
	if (LightingHDR &&
		!Graph.AddRasterPass(MakeViewportPass("SceneText", LightingHDR, Depth), [this, Renderer] { RenderSceneText(Renderer); }))
		return false;

	// 노출 적용 전 HDR 밝기에서 Lens Flare를 추출해 LightingHDR에 가산한다.
	if (LightingHDR && ViewFamily.ViewMode == VMI_Lit && ViewFamily.EngineShowFlags.Rendering &&
		ViewFamily.EngineShowFlags.LensFlares && View.FinalPostProcessSettings.LensFlareIntensity > 0.0f &&
		!bVisualizingDOF)
	{
		const uint32 HalfWidth = std::max(ViewWidth / 2, 1u);
		const uint32 HalfHeight = std::max(ViewHeight / 2, 1u);
		const FRenderGraphTextureRef Bright = Graph.CreateTexture({ HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float }, "LensFlareBright");
		const FRenderGraphTextureRef Shaped = Graph.CreateTexture({ HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float }, "LensFlareBokeh");
		const FRenderGraphTextureRef Ghost = Graph.CreateTexture({ HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float }, "LensFlareGhost");
		const FRenderGraphTextureRef BlurTemp = Graph.CreateTexture({ HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float }, "LensFlareBlurTemp");
		const FRenderGraphTextureRef Blurred = Graph.CreateTexture({ HalfWidth, HalfHeight, ETextureFormat::R16G16B16A16_Float }, "LensFlareBlurred");
		if (!Bright || !Shaped || !Ghost || !BlurTemp || !Blurred) return false;

		FRenderGraphRasterPassDesc BrightPass{};
		BrightPass.Name = "LensFlareBright";
		BrightPass.ReadTextures = { LightingHDR };
		BrightPass.ColorAttachments = { { Bright, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } } };
		if (!Graph.AddRasterPass(std::move(BrightPass), [this, Renderer, &Graph, LightingHDR]
			{ ExecuteLensFlareBrightPass(Renderer, Graph.Resolve(LightingHDR)); })) return false;

		FRenderGraphRasterPassDesc BokehPass{};
		BokehPass.Name = "LensFlareBokeh";
		BokehPass.ReadTextures = { Bright };
		BokehPass.ColorAttachments = { { Shaped, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } } };
		if (!Graph.AddRasterPass(std::move(BokehPass), [this, Renderer, &Graph, Bright]
			{ ExecuteLensFlareBokehPass(Renderer, Graph.Resolve(Bright)); })) return false;

		FRenderGraphRasterPassDesc GhostPass{};
		GhostPass.Name = "LensFlareGhost";
		GhostPass.ReadTextures = { Shaped, Bright };
		GhostPass.ColorAttachments = { { Ghost, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } } };
		if (!Graph.AddRasterPass(std::move(GhostPass), [this, Renderer, &Graph, Shaped, Bright]
			{ ExecuteLensFlareGhostPass(Renderer, Graph.Resolve(Shaped), Graph.Resolve(Bright)); })) return false;

		FRenderGraphRasterPassDesc BlurHPass{};
		BlurHPass.Name = "LensFlareBlurH";
		BlurHPass.ReadTextures = { Ghost };
		BlurHPass.ColorAttachments = { { BlurTemp, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } } };
		if (!Graph.AddRasterPass(std::move(BlurHPass), [this, Renderer, &Graph, Ghost]
			{ ExecuteLensFlareBlurPass(Renderer, Graph.Resolve(Ghost), 1.0f, 0.0f); })) return false;

		FRenderGraphRasterPassDesc BlurVPass{};
		BlurVPass.Name = "LensFlareBlurV";
		BlurVPass.ReadTextures = { BlurTemp };
		BlurVPass.ColorAttachments = { { Blurred, ERenderGraphLoadAction::Clear, { 0.0f, 0.0f, 0.0f, 0.0f } } };
		if (!Graph.AddRasterPass(std::move(BlurVPass), [this, Renderer, &Graph, BlurTemp]
			{ ExecuteLensFlareBlurPass(Renderer, Graph.Resolve(BlurTemp), 0.0f, 1.0f); })) return false;

		FRenderGraphRasterPassDesc Composite = MakeViewportPass("LensFlareComposite", LightingHDR);
		Composite.ReadTextures = { Blurred };
		if (!Graph.AddRasterPass(std::move(Composite), [this, Renderer, &Graph, Blurred]
			{ ExecuteLensFlareCompositePass(Renderer, Graph.Resolve(Blurred)); })) return false;
	}

	// 단일 노출·톤매핑 패스 (LightingHDR -> SceneColor)
	if (LightingHDR && !AddToneMapPasses(Graph, Renderer, CoreOptions, LightingHDR, SceneColor))
		return false;

	// DOF 시각화 디버그 색은 톤맵이 끝난 SceneColor 위에 덮는다.
	if (bVisualizingDOF && CoC)
	{
		const FRenderGraphTextureRef SceneCopy = Graph.CreateTexture({ ViewWidth, ViewHeight, ETextureFormat::R8G8B8A8_UNorm }, "DOFSceneColorCopy");
		if (!SceneCopy) return false;

		FRenderGraphRasterPassDesc Visualize = MakeViewportPass("DOFVisualize", SceneColor);
		Visualize.ReadTextures = { CoC, SceneCopy };
		if (!Graph.AddRasterPass(std::move(Visualize), [this, Renderer, &Graph, CoC, SceneCopy, SceneColorTarget = Targets.SceneColor.get()]
			{ ExecuteDOFVisualizePass(Renderer, Graph.Resolve(CoC), Graph.Resolve(SceneCopy), SceneColorTarget); })) return false;
	}

	// 씬을 다 그린 뒤 화면 전체에 적용하는 처리. FXAA를 거치면 FinalColor가 FXAA 결과 텍스처로 바뀐다.
	FRenderGraphTextureRef FinalColor = SceneColor;
	if (!AddPostProcessingPasses(Graph, Renderer, Targets, Options, Callbacks, SceneColor, Depth, FinalColor)) return false;

	// 에디터 요소와 게임 UI는 후처리가 끝난 화면 위에 올린다.
	const FSceneOverlayCallbacks& Overlay = Callbacks.Overlays;
	if (!AddOverlayPass(Graph, "EditorLines", FinalColor, Depth, Overlay.EditorLines) ||
		!AddOverlayPass(Graph, "EditorGrid", FinalColor, Depth, Overlay.EditorGrid) ||
		!AddOverlayPass(Graph, "EditorOutline", FinalColor, Depth, Overlay.EditorOutline) ||
		!AddOverlayPass(Graph, "EditorGizmo", FinalColor, Depth, Overlay.EditorGizmo, ERenderGraphLoadAction::Clear))
		return false;
	if (Overlay.bClearEditorDepth)
	{
		FRenderGraphRasterPassDesc ClearDepth{};
		ClearDepth.Name = "EditorClearDepth";
		ClearDepth.DepthAttachment = { Depth, ERenderGraphLoadAction::Clear, 1.0f, 0 };
		if (!Graph.AddRasterPass(std::move(ClearDepth), [] {})) return false;
	}
	if (!AddOverlayPass(Graph, "EditorUUID", FinalColor, Depth, Overlay.EditorUUID)) return false;
	if (!AddOverlayPass(Graph, "GameUI", FinalColor, Depth, Overlay.GameUI)) return false;
	return true;
}


// 불투명 물체 위에 높이 안개를 입힌다. UE의 FDeferredShadingSceneRenderer::RenderFog와 같은 자리다.
// 안개를 실제로 그렸는지를 bHasFog에 남긴다. 뒤의 반투명 패스가 이 값을 보고 반투명 물체에도 안개를 입힌다.
bool FSceneRenderer::RenderFog(FRenderGraphBuilder& Graph, FRenderer* Renderer, FSceneViewTargets& Targets,
	FRenderGraphTextureRef SceneColor, FRenderGraphTextureRef Depth)
{
	FRenderGraphRasterPassDesc Pass = MakeViewportPass("HeightFog", SceneColor);
	Pass.ReadTextures = { Depth };
	if (!Graph.AddRasterPass(std::move(Pass),
		[this, Renderer, DepthTarget = Targets.Depth.get(), ColorTarget = Targets.SceneColor.get()]
		{ bHasFog = RenderHeightFog(Renderer, DepthTarget, ColorTarget); })) return false;
	return true;
}

// 반투명 물체를 그린다. UE의 FDeferredShadingSceneRenderer::RenderTranslucency와 같은 자리다.
// 실제 드로우는 RenderTranslucent가 하고, 여기서는 그 일을 렌더 그래프의 패스로 등록한다.
bool FSceneRenderer::RenderTranslucency(FRenderGraphBuilder& Graph, FRenderer* Renderer, FRenderGraphTextureRef SceneColor,
	FRenderGraphTextureRef Depth, EMeshPassType Pass)
{
	const bool bBeforeDOF = Pass == EMeshPassType::TranslucentBeforeDOF;
	return Graph.AddRasterPass(MakeViewportPass(bBeforeDOF ? "Translucent.BeforeDOF" : "Translucent", SceneColor, Depth),
		[this, Renderer, Pass, bBeforeDOF] { ExecuteTranslucencyPass(Renderer, Pass, bBeforeDOF); });
}

void FSceneRenderer::ExecuteTranslucencyPass(FRenderer* Renderer, EMeshPassType Pass, bool bBeforeDOF)
{
	if (bBeforeDOF && !bCorePassSucceeded) return;
	FHeightFogRenderer* Fog = Renderer->GetHeightFog();
	RenderTranslucent(Renderer, Fog ? Fog->GetTranslucentFogConstants(bHasFog) : nullptr, Pass);
}

// 씬을 다 그린 뒤 화면 전체에 적용하는 처리를 순서대로 등록한다. UE의 AddPostProcessingPasses와 같은 자리다.
// 깊이 시각화, 카메라 오버레이(비네트 등), FXAA, 라이트 컬링 디버그, 캐스케이드 시각화 순서다.
// FXAA를 거치면 FinalColor를 FXAA 결과 텍스처로 바꿔 돌려준다. 뒤의 패스는 FinalColor에 그려야 한다.
bool FSceneRenderer::AddPostProcessingPasses(FRenderGraphBuilder& Graph, FRenderer* Renderer, FSceneViewTargets& Targets,
	const FSceneRenderOptions& Options, const FScenePassCallbacks& Callbacks,
	FRenderGraphTextureRef SceneColor, FRenderGraphTextureRef Depth, FRenderGraphTextureRef& FinalColor)
{
	if (ViewFamily.ViewMode == VMI_SceneDepth && Callbacks.DepthVisualization)
	{
		FRenderGraphRasterPassDesc Pass = MakeViewportPass("SceneDepthVisualization", SceneColor);
		Pass.ReadTextures = { Depth };
		if (!Graph.AddRasterPass(std::move(Pass), Callbacks.DepthVisualization)) return false;
	}

	if (ViewFamily.ViewMode != VMI_WorldNormal && ViewFamily.ViewMode != VMI_SceneDepth && !bVisualizingDOF &&
		View.NeedsCameraOverlay(ViewFamily.EngineShowFlags.Vignette, ViewFamily.EngineShowFlags.CameraOverlay))
	{
		const uint32 Width = Targets.SceneColor->GetWidth();
		const uint32 Height = Targets.SceneColor->GetHeight();
		if (!Graph.AddRasterPass(MakeViewportPass("CameraOverlay", SceneColor),
			[this, Renderer, Width, Height,
			bVignette = ViewFamily.EngineShowFlags.Vignette, bOverlay = ViewFamily.EngineShowFlags.CameraOverlay]
			{ ExecuteCameraOverlayPass(Renderer, Width, Height, bVignette, bOverlay); })) return false;
	}

	FinalColor = SceneColor;
	// FXAA는 SceneColor를 읽어 자기 출력 텍스처에 쓴다. 깊이와 노멀을 보여 주는 뷰 모드에서는 쓰지 않는다.
	// 썼는지를 bUseFXAA에 남긴다. Render가 그래프를 실행한 뒤 이 값을 보고 SceneColor와 FXAA 출력을 맞바꾼다.
	FFXAARenderer* FXAA = Renderer->GetFXAA();
	FTexture2D* ColorTarget = Targets.SceneColor.get();
	bUseFXAA = ViewFamily.EngineShowFlags.AntiAliasing && ViewFamily.ViewMode != VMI_SceneDepth && ViewFamily.ViewMode != VMI_WorldNormal && !bVisualizingDOF &&
		FXAA && FXAA->PrepareOutput(ColorTarget);
	if (bUseFXAA)
	{
		FinalColor = Graph.ImportTexture(FXAA->GetOutputTarget().get(), "FXAAOutput");
		if (!FinalColor) return false;
		FRenderGraphRasterPassDesc Pass = MakeViewportPass("FXAA", FinalColor);
		Pass.ReadTextures = { SceneColor };
		if (!Graph.AddRasterPass(std::move(Pass), [this, FXAA, ColorTarget]
			{ bFXAAPassSucceeded = FXAA->OnRender(ColorTarget); })) return false;
	}

	if (ViewFamily.ViewMode == VMI_LightCulling && ViewFamily.EngineShowFlags.Rendering)
	{
		FRenderGraphRasterPassDesc Debug = MakeViewportPass("LightCullingDebug", FinalColor);
		Debug.ReadTextures = { Depth };
		if (!Graph.AddRasterPass(std::move(Debug), [this, Renderer] { ExecuteLightCullingDebugPass(Renderer); })) return false;
	}

	if (ViewFamily.ViewMode == VMI_Cascade && Callbacks.CascadeVisualization)
	{
		FRenderGraphRasterPassDesc Pass = MakeViewportPass("CascadeFloorVisualization", FinalColor);
		Pass.ReadTextures = { Depth };
		if (!Graph.AddRasterPass(std::move(Pass), Callbacks.CascadeVisualization)) return false;
	}
	return true;
}

void FSceneRenderer::ExecuteLightCullingDebugPass(FRenderer* Renderer)
{
	if (!bCorePassSucceeded) return;
	FPipelineState* Pipeline = FRenderResourceManager::GetPSO(EPSOType::LightCullingDebug);
	if (!Pipeline || !Pipeline->Shader || !Pipeline->Shader->VertexShader || !Pipeline->Shader->PixelShader)
	{
		bCorePassSucceeded = false;
		return;
	}
	FForwardLightTileGrid& Tiles = RenderData.ViewLightResources.GetTiles();
	Tiles.PreparePixelShader(Renderer, bTilesBuilt);
	RenderCommand::BindConstantBuffer(3, Tiles.GetPixelConstants(), EShaderBindFlagBits::Pixel);
	RenderCommand::BindShaderResource(9, Tiles.GetPixelResources()[0], EShaderBindFlagBits::Pixel);
	RenderCommand::BindPipelineState(*Pipeline);
	RenderCommand::BindVertexBuffer(nullptr);
	RenderCommand::Draw(3);
	RenderCommand::UnbindShaderResources(9, 1, EShaderBindFlagBits::Pixel);
	RenderCommand::BindConstantBuffer(3, nullptr, EShaderBindFlagBits::Pixel);
	Tiles.ResetPixelState();
}

void FSceneRenderer::ExecuteCameraOverlayPass(FRenderer* Renderer, uint32 Width, uint32 Height, bool bVignette, bool bOverlay)
{
	if (FCameraOverlayRenderer* Overlay = Renderer->GetCameraOverlay())
		Overlay->OnRender(View, Width, Height, bVignette, bOverlay);
}

void FSceneRenderer::ExecuteDOFSetupPass(FRenderer* Renderer, FTexture2D* Depth)
{
	SCOPED_GPU_STAT(GPUStats::STAT_GPU_DepthOfField);
	if (FDepthOfFieldRenderer* DOF = Renderer->GetDepthOfField())
		DOF->RenderSetup(View, Depth);
}

void FSceneRenderer::ExecuteDOFDownsamplePass(FRenderer* Renderer, FTexture2D* SceneCopy, FTexture2D* LightingHDR, FTexture2D* CoC)
{
	SCOPED_GPU_STAT(GPUStats::STAT_GPU_DepthOfField);
	RenderCommand::CopyTexture(SceneCopy, LightingHDR);
	if (FDepthOfFieldRenderer* DOF = Renderer->GetDepthOfField())
		DOF->RenderDownsample(SceneCopy, CoC);
}

void FSceneRenderer::ExecuteDOFGatherPass(FRenderer* Renderer, FTexture2D* HalfRes)
{
	SCOPED_GPU_STAT(GPUStats::STAT_GPU_DepthOfField);
	if (FDepthOfFieldRenderer* DOF = Renderer->GetDepthOfField())
		DOF->RenderGather(View, HalfRes);
}

void FSceneRenderer::ExecuteDOFPostFilterPass(FRenderer* Renderer, FTexture2D* HalfFar, FTexture2D* HalfNear)
{
	SCOPED_GPU_STAT(GPUStats::STAT_GPU_DepthOfField);
	if (FDepthOfFieldRenderer* DOF = Renderer->GetDepthOfField())
		DOF->RenderPostFilter(HalfFar, HalfNear);
}

void FSceneRenderer::ExecuteDOFCompositePass(FRenderer* Renderer, FTexture2D* SceneCopy, FTexture2D* CoC,
	FTexture2D* HalfFarFiltered, FTexture2D* HalfNearFiltered)
{
	SCOPED_GPU_STAT(GPUStats::STAT_GPU_DepthOfField);
	if (FDepthOfFieldRenderer* DOF = Renderer->GetDepthOfField())
		DOF->RenderComposite(SceneCopy, CoC, HalfFarFiltered, HalfNearFiltered);
}

void FSceneRenderer::ExecuteDOFVisualizePass(FRenderer* Renderer, FTexture2D* CoC, FTexture2D* SceneCopy, FTexture2D* SceneColorTarget)
{
	SCOPED_GPU_STAT(GPUStats::STAT_GPU_DepthOfField);
	RenderCommand::CopyTexture(SceneCopy, SceneColorTarget);
	if (FDepthOfFieldRenderer* DOF = Renderer->GetDepthOfField())
		DOF->RenderVisualize(CoC, SceneCopy);
}

void FSceneRenderer::ExecuteLensFlareBrightPass(FRenderer* Renderer, FTexture2D* LightingHDR)
{
	if (FLensFlareRenderer* Flare = Renderer->GetLensFlare())
		Flare->RenderBrightPass(View, LightingHDR);
}

void FSceneRenderer::ExecuteLensFlareBokehPass(FRenderer* Renderer, FTexture2D* Bright)
{
	if (FLensFlareRenderer* Flare = Renderer->GetLensFlare())
		Flare->RenderBokeh(View, Bright);
}

void FSceneRenderer::ExecuteLensFlareGhostPass(FRenderer* Renderer, FTexture2D* Shaped, FTexture2D* Bright)
{
	if (FLensFlareRenderer* Flare = Renderer->GetLensFlare())
		Flare->RenderGhosts(View, Shaped, Bright);
}

void FSceneRenderer::ExecuteLensFlareBlurPass(FRenderer* Renderer, FTexture2D* Source, float DirectionX, float DirectionY)
{
	if (FLensFlareRenderer* Flare = Renderer->GetLensFlare())
		Flare->RenderBlur(Source, DirectionX, DirectionY);
}

void FSceneRenderer::ExecuteLensFlareCompositePass(FRenderer* Renderer, FTexture2D* Blurred)
{
	if (FLensFlareRenderer* Flare = Renderer->GetLensFlare())
		Flare->RenderComposite(View, Blurred);
}

bool FSceneRenderer::Render(FRenderer* Renderer, const std::function<void(FScenePassCallbacks&)>& ExtraPasses)
{
	if (!ViewFamily.RenderTarget) return false;
	FSceneViewTargets& Targets = *ViewFamily.RenderTarget;
	const FSceneRenderOptions& Options = ViewFamily.RenderOptions;
	FTexture2D* ColorTarget = Targets.SceneColor.get();
	FTexture2D* DepthTarget = Targets.Depth.get();
	if (!World || !Renderer || !ColorTarget || !DepthTarget)
		return false;
	const uint32 Width = ColorTarget->GetWidth();
	const uint32 Height = ColorTarget->GetHeight();
	if (!Width || !Height || !Targets.IsValidFor(Width, Height))
		return false;

	// 씬 위에 더 그릴 것이 있는 쪽(뷰포트 클라이언트)이 Callbacks를 채운다. 씬 자체의 패스는 렌더러가 스스로 등록한다.
	FScenePassCallbacks Callbacks;
	if (ExtraPasses) ExtraPasses(Callbacks);

	FSkyboxRenderer* ActiveSkybox = (RenderData.bHasSkyLight && !RenderData.SkyLight.SourcePath.empty())
		? Renderer->GetOrCreateSkybox(RenderData.SkyLight.SourcePath)
		: Renderer->GetSkybox();

	FRenderGraphBuilder Graph;
	if (!AddViewportPasses(Graph, Renderer, Targets, Options, ActiveSkybox, Callbacks) ||
		!Graph.Execute() || !DidCorePassSucceed() || !DidFXAAPassSucceed())
		return false;
	// FXAA를 썼으면 결과가 FXAA의 출력 텍스처에 있다. SceneColor와 맞바꿔 뷰포트의 색상 텍스처가 최종 화면이 되게 한다.
	if (bUseFXAA && !Targets.SwapSceneColorAndBind(Renderer->GetFXAA()->GetOutputTarget()))
		return false;

	RenderCommand::EndRenderPass();
	return true;
}

// 반투명 렌더링
void FSceneRenderer::RenderTranslucent(FRenderer* Renderer, FConstantBuffer* FogConstants, EMeshPassType Pass)
{
	if (!Renderer)
	{
		return;
	}

	RenderCommand::BindConstantBuffer(3, FogConstants, EShaderBindFlagBits::Pixel);
	PrepareDrawData(Renderer, RenderData);
	TArray<FMeshDrawBatch> Batches;
	FMeshPassProcessor Processor;
	if (Processor.Build(View, RenderData.RenderQueue, &RenderData, Pass, Batches))
	{
		Renderer->UploadViewMatrix(View.ViewProjectionMatrix);
		Renderer->DrawMeshes(Batches);
	}
	RenderCommand::BindConstantBuffer(3, nullptr, EShaderBindFlagBits::Pixel);
}

void FSceneRenderer::GatherRenderPackets(FScene& Scene, FSceneRenderData& Data,
	const FViewContext& View, const FFrustumPlanes* Frustum, FRenderer* Renderer) //여기서 꼭 renderer를 매개변수로 받아야 할까?
{
	Data.ResetFrame();
	FRenderQueue& RenderQueue = Data.RenderQueue;
	FRenderStats& RenderStats = Data.RenderStats;
	auto& VisibleProxies = Data.VisibleProxies;
	auto& LODInputs = Data.LODInputs;
	auto& SelectedLODs = Data.SelectedLODs;
	auto& GatherChunks = Data.GatherChunks;
	using FGatherChunk = FSceneRenderData::FGatherChunk;

	{
		SCOPE_CYCLE_COUNTER(STAT_FrustumCull);
		// 표시 상태는 프록시 캐시로 판정해 오클루전과 드로우 수집 전에 제외한다.
		const auto Visit = [&](FPrimitiveSceneProxy* Proxy)
		{
			if (Proxy->IsShown(View.bGameView)) VisibleProxies.Add(Proxy);
		};

		if (Frustum)
		{
			Scene.BVH.QueryCull(
				FrustumAllPlanesMask,
				[Frustum](const FBox& Bounds, uint32& Mask)
				{
					return static_cast<EBVHCullResult>(ClassifyBoxInFrustum(Bounds, *Frustum, Mask));
				},
				Visit);
		}
		else
		{
			Scene.BVH.QueryCull(0, [](const FBox&, uint32&) { return EBVHCullResult::Inside; }, Visit);
		}
	}

	RenderStats.TotalPrimitives = Scene.PrimitiveSceneProxies.Num();

	// GPU 오클루전: 프러스텀을 통과한 물체를 GPU에서 가림 판정한다. 비동기 모드(기본)는 이미 끝난 지난 판정을 기다리지 않고 받아 온다.
	// Cull이 켜져 있으면 가려진 물체를 목록에서 빼서 이후 Gather·정렬·드로우를 모두 건너뛴다.
	// 꺼져 있으면(검증 모드) 목록은 그대로 두고 패킷에 판정만 표시한다.
	const uint8* OccludedMask = nullptr;
	if (Renderer && Renderer->GetGPUOcclusion().GetSettings().bEnabled)
	{
		FGPUOcclusion& Occlusion = Renderer->GetGPUOcclusion();
		if (Occlusion.Run(VisibleProxies.GetData(), VisibleProxies.Num(), View))
		{
			const auto& Occluded = Occlusion.GetOccluded();
			if (Occlusion.GetSettings().bCull)
			{
				uint32 Kept = 0;
				for (uint32 i = 0; i < VisibleProxies.Num(); ++i)
					if (!Occluded[i])
						VisibleProxies[Kept++] = VisibleProxies[i];
				VisibleProxies.SetNum(Kept);
			}
			else
			{
				OccludedMask = Occluded.data();
			}
		}
	}

	RenderStats.VisiblePrimitives = VisibleProxies.Num();

	constexpr uint32 ExtraSlots = 4096;
	const uint32 VisibleCount = VisibleProxies.Num();
	const uint32 MaxSlots = VisibleCount + ExtraSlots;
	if (Renderer) Data.ObjectConstants.SetNum(MaxSlots);
	const bool bPrepareObjectSlots = Renderer != nullptr;
	uint32 NextExtraSlot = VisibleCount;

	// 조각 수 = 스레드 수 × 4. 잘게 나눠야 먼저 끝난 스레드가 남은 조각을 가져가서 부하가 고르게 된다.
	const uint32 NumThreads = Tasks::FTaskScheduler::Get().GetNumWorkers() + 1;
	const uint32 ChunkCount = FMath::Clamp(VisibleCount, 1u, NumThreads * 4);

	if (GatherChunks.Num() < ChunkCount)
		GatherChunks.SetNum(ChunkCount);     // 늘릴 때만. 줄이지 않아야 배열 용량이 계속 재사용된다.

	// Renderer가 있으면 불투명 스태틱 메시는 패킷 대신 조각별 묶음에 작은 항목으로 넣는다.
	// 동일 바인딩의 개별 드로우를 묶어 패킷 복사와 항목별 정렬을 줄인다.
	const bool bStaticGroups = Renderer != nullptr;

	{
		SCOPE_CYCLE_COUNTER(STAT_GatherElements);

		LODInputs.Reset();
		LODInputs.Reserve(VisibleProxies.Num());
		for (const FPrimitiveSceneProxy* Proxy : VisibleProxies)
			LODInputs.Add({Proxy->GetLODSphere(), Proxy->GetRenderState()});
		SelectLODs(LODInputs, View, SelectedLODs);
		Tasks::ParallelForChunks(VisibleCount, ChunkCount, [&](uint32 Begin, uint32 End, uint32 ChunkIndex)
			{
				FGatherChunk& Out = GatherChunks[ChunkIndex];      // 이 조각 전용. 다른 스레드는 절대 안 건드림
				// (머티리얼, 메시, LOD) 묶음 찾기. 조합이 몇 개뿐이라 선형 탐색이면 충분하고, 바로 전 묶음을 먼저 본다.
				const auto FindGroup = [&Out](UMaterialInterface* Material, UStaticMesh* Mesh, uint8 LOD) -> FStaticDrawGroup&
					{
						if (Out.LastGroup < Out.Groups.size())
						{
							FStaticDrawGroup& Last = Out.Groups[Out.LastGroup];
							if (Last.Material == Material && Last.Mesh == Mesh && Last.LODIndex == LOD)
								return Last;
						}
						for (uint32 g = 0; g < Out.Groups.size(); ++g)
						{
							FStaticDrawGroup& Group = Out.Groups[g];
							if (Group.Material == Material && Group.Mesh == Mesh && Group.LODIndex == LOD)
							{
								Out.LastGroup = g;
								return Group;
							}
						}
						Out.LastGroup = static_cast<uint32>(Out.Groups.size());
						FStaticDrawGroup& Group = Out.Groups.emplace_back();
						Group.Material = Material;
						Group.Mesh = Mesh;
						Group.LODIndex = LOD;
						return Group;
					};

				for (uint32 VisibleIndex = Begin; VisibleIndex < End; ++VisibleIndex)
				{
					FPrimitiveSceneProxy* Proxy = VisibleProxies[VisibleIndex];   // 읽기만
					if (!Proxy->IsVisible()) continue;

					UStaticMesh* Mesh = Proxy->GetMesh();
					// 뷰마다 크기가 바뀌는 에디터 아이콘 메시도 고정 행렬을 못 쓰므로 느린 경로로 보낸다
					if (!Mesh || Proxy->bScreenSizeScaledIcon)
					{
						Out.SlowPathIndices.Add(VisibleIndex);     // 컴포넌트를 건드리는 경로는 메인이 나중에
						continue;
					}

					const uint32 LOD = SelectedLODs[VisibleIndex];
					const FCachedMeshLOD& CachedLOD = Proxy->GetLOD(LOD);
					++Out.LODCounts[LOD];                          // RenderStats 대신 조각 전용 통계

					uint32 Slot = InvalidObjectSlot;
					if (bPrepareObjectSlots)
					{
						// 칸 VisibleIndex는 이 반복만 쓴다 → 스레드끼리 겹치지 않음
						const FPerObjectConstants Constants =
							MakePerObjectConstants(Proxy->GetLocalToWorld(), Proxy->bReceiveShadow);

						Data.ObjectConstants[VisibleIndex] = Constants;

						Slot = VisibleIndex;
					}

					const bool bOccludedByGpu = OccludedMask && OccludedMask[VisibleIndex];
					for (uint32 i = 0; i < CachedLOD.NumSections; ++i)
					{
						const FCachedMeshSection& Section = Proxy->GetSection(CachedLOD.FirstSection + i);
						Out.LODTriangles[LOD] += Section.IndexCount / 3;

						if (bStaticGroups && Section.Material && Section.Material->PSOType == EPSOType::StaticMesh_Opaque)
						{
							FStaticDrawGroup& Group = FindGroup(Section.Material, Mesh, static_cast<uint8>(LOD));
							Group.Items.push_back({ Proxy, Slot, Section.StartIndex, Section.IndexCount, bOccludedByGpu ? 1u : 0u });
							++Out.StaticDrawCount;
							continue;
						}

						FRenderPacket& Packet = Out.Packets.AddDefaulted_GetRef();   // 조각 전용 배열에 추가
						Packet.Proxy = Proxy;
						Packet.Mesh = Mesh;
						Packet.Material = Section.Material;
						Packet.StartIndex = Section.StartIndex;
						Packet.IndexCount = Section.IndexCount;
						Packet.LODIndex = static_cast<uint8>(LOD);
						Packet.Slot = Slot;
						Packet.bOccludedByGpu = bOccludedByGpu;
					}
				}
			});

	// 이 뷰의 스태틱 드로우 수를 세고, 실제 렌더링할 때에만 해당 묶음을 바인딩한다.
		uint32 StaticDraws = 0;
		if (Renderer)
		{
			for (uint32 c = 0; c < ChunkCount; ++c)
			{
				StaticDraws += GatherChunks[c].StaticDrawCount;
			}
		}

		uint32 TotalPackets = 0;
		for (uint32 c = 0; c < ChunkCount; ++c)
			TotalPackets += GatherChunks[c].Packets.Num();

		RenderQueue.Reserve(TotalPackets + 256);             // 느린 경로 몫 약간 여유
		for (uint32 c = 0; c < ChunkCount; ++c)
			if (GatherChunks[c].Packets.Num() > 0)
				RenderQueue.Append(GatherChunks[c].Packets);  // 조각 순서대로 이어 붙이기

		for (uint32 c = 0; c < ChunkCount; ++c)
		{
			for (uint32 VisibleIndex : GatherChunks[c].SlowPathIndices)
			{
				FPrimitiveSceneProxy* Proxy = VisibleProxies[VisibleIndex];
				UPrimitiveComponent* Primitive = Proxy->GetComponent();
				if (!Primitive || !Primitive->IsVisible())
					continue;

				if (Proxy->IsSkinned() && !View.bShowSkeletalMesh)
					continue;

				const UParticleSystemComponent* ParticleComponent = Cast<UParticleSystemComponent>(Primitive);
				if (ParticleComponent && !View.bShowParticles)
					continue;

				const uint32 FirstNew = RenderQueue.Num();

				// 프록시 캐시가 없는 스태틱 메시는 기존처럼 LOD를 골라 제출하고, 그 외는 컴포넌트에 맡긴다.
				UStaticMeshComponent* StaticMeshComponent = Cast<UStaticMeshComponent>(Primitive);
				if (StaticMeshComponent && Proxy->bScreenSizeScaledIcon)
				{
					StaticMeshComponent->SubmitScreenSizedIcon(RenderQueue, View);
				}
				else if (StaticMeshComponent && StaticMeshComponent->GetStaticMesh())
				{
					const uint32 LOD = SelectedLODs[VisibleIndex];
					StaticMeshComponent->SubmitToRenderQueue(RenderQueue, LOD);
				}
				else if (ParticleComponent)
				{
					// stat particles: 이 뷰에서 파티클이 만든 패킷 수 = 드로우 콜 (Mesh 인스턴싱은 섹션당 1)
					{
						SCOPE_CYCLE_COUNTER(ParticleStats::STAT_ParticleRenderData);
						Proxy->GetDynamicMeshElements(RenderQueue, View);
					}
					++RenderStats.ParticleSystems;
					RenderStats.ParticleDrawCalls += RenderQueue.Num() - FirstNew;
					for (const FDynamicEmitterDataBase* Emitter : ParticleComponent->EmitterRenderData)
					{
						if (!Emitter || !Emitter->bValid) continue;
						++RenderStats.ParticleEmitters;
						RenderStats.ParticleCount += static_cast<uint32>(Emitter->GetSource().ActiveParticleCount);
					}
				}
				else
				{
					Proxy->GetDynamicMeshElements(RenderQueue, View);
				}

				// continue 없이 항상 여기까지 와서 새 패킷에 여유 칸을 배정한다.
				for (uint32 p = FirstNew; p < RenderQueue.Num(); ++p)
				{
					if (!bPrepareObjectSlots || NextExtraSlot >= MaxSlots) break;
					FRenderPacket& Packet = RenderQueue[p];
					const FMatrix& Model = Packet.Proxy ? Packet.Proxy->GetLocalToWorld() : Packet.Model ? *Packet.Model : FMatrix::Identity;
					Data.ObjectConstants[NextExtraSlot] = MakePerObjectConstants(Model);
					Packet.Slot = NextExtraSlot++;
				}
			}
		}

		for (uint32 c = 0; c < ChunkCount; ++c)
			for (uint32 L = 0; L < 4; ++L)
			{
				RenderStats.LODCounts[L] += GatherChunks[c].LODCounts[L];
				RenderStats.LODTriangles[L] += GatherChunks[c].LODTriangles[L];
			}

		if (bPrepareObjectSlots) Data.ObjectConstants.SetNum(NextExtraSlot);
		RenderStats.DrawCalls = RenderQueue.Num() + StaticDraws;
		for (uint64 T : RenderStats.LODTriangles) RenderStats.Triangles += T;
	}
}


void FSceneRenderer::PrepareDrawData(FRenderer* Renderer, const FSceneRenderData& Data)
{
	if (!Renderer) return;
	if (uint8* Destination = Renderer->BeginObjectConstants(static_cast<uint32>(Data.ObjectConstants.Num())))
	{
		for (int32 Index = 0; Index < Data.ObjectConstants.Num(); ++Index)
			std::memcpy(Destination + static_cast<size_t>(Index) * ObjectSlotBytes,
				&Data.ObjectConstants[Index], sizeof(FPerObjectConstants));
		Renderer->EndObjectConstants();
	}
}


bool FSceneRenderer::CompareDecalSortOrder(const UDecalComponent* A, const UDecalComponent* B) {
	return A->GetSortOrder() < B->GetSortOrder();
}
