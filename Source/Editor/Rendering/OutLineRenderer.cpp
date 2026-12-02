#include "EnginePCH.h"
#include "Core/Misc/Paths.h"
#include "Editor/Rendering/OutLineRenderer.h"
#include "Asset/AssetManager.h"
#include "Render/RenderCommand.h"
#include "Render/RenderResourceManager.h"
#include "Components/SkinnedMeshComponent.h"
#include "Render/SkeletalMeshObject.h"
#include "Landscape/Landscape.h"
#include "Landscape/LandscapeComponent.h"
#include "Render/SceneView.h"

// 스텐실 마스크·외곽선 두 패스의 Shader와 상수 버퍼를 준비한다.
// 두 패스 모두 깊이 테스트를 끄므로 다른 물체에 가려져도 외곽선이 보인다.
void FOutlineRenderer::Init(FRenderer* InRenderer)
{
	Renderer = InRenderer;
	Shader = FRenderResourceManager::GetShaderProgram(HITORI_ENGINE_SHADER("OutlineShader.hlsl"));

	// 1패스: 원본 크기 메시 영역을 색 없이 스텐실에만 기록한다.
	MaskPipelineState.Shader = Shader;
	MaskPipelineState.Topology = EPrimitiveTopology::TriangleList;
	MaskPipelineState.RasterizerState = ERasterizerState::SolidNone;
	MaskPipelineState.BlendState = EBlendState::NoColorWrite;
	MaskPipelineState.DepthStencilState = EDepthStencilState::StencilMask;

	// 2패스: 확장 메시를 스텐실이 비어 있는 곳에만 그려 테두리 띠만 남긴다.
	OutlinePipelineState.Shader = Shader;
	OutlinePipelineState.Topology = EPrimitiveTopology::TriangleList;
	OutlinePipelineState.RasterizerState = ERasterizerState::SolidNone;
	OutlinePipelineState.BlendState = EBlendState::Opaque;
	OutlinePipelineState.DepthStencilState = EDepthStencilState::StencilOutline;

	static_assert(sizeof(FOutlineData) == 208, "Outline constant buffer layout mismatch");
	ConstantBuffer = RenderCommand::CreateConstantBuffer(sizeof(FOutlineData));
}

// 외부에서 지정한 Mesh 참조를 저장한다.
void FOutlineRenderer::SetMesh(UStaticMesh* InMesh)
{
	Mesh = InMesh;
}

// 카메라 거리 대신 View별 픽셀 크기와 고정 확장량으로 선택 Outline을 그린다.
void FOutlineRenderer::OnRender(const FOutline& InOutline, const FMatrix& InViewProj, const FViewportSettings& Viewport)
{
	if (!InOutline.GetTarget() || Viewport.Width == 0 || Viewport.Height == 0)
	{
		return;
	}

	// 지형은 메시 에셋이 없고 청크 VB 여러 개 + 공유 IB라서 따로 그린다 (UE도 선택된 Landscape는 경로를 바꿔 그린다)
	// 액터 선택 시 대상은 "루트 또는 첫 번째 프리미티브"라서 TerrainComponent가 아닐 수도 있다. 지형 액터면 무조건 지형으로 그린다
	if (const ALandscape* Terrain = Cast<ALandscape>(InOutline.GetTarget()->GetOwner()))
	{
		RenderTerrain(*Terrain, InOutline.GetWorldMatrix(), InViewProj, Viewport);
		return;
	}

	FVertexBuffer* VertexBuffer = nullptr;
	FIndexBuffer* IndexBuffer = nullptr;
	const FStructuredBuffer* BoneBuffer = nullptr;
	if (UStaticMesh* StaticMesh = InOutline.GetMesh())
	{
		VertexBuffer = StaticMesh->GetVertexBuffer(0);
		IndexBuffer = StaticMesh->GetIndexBuffer(0);
	}
	else if (USkinnedMeshComponent* Skinned = Cast<USkinnedMeshComponent>(InOutline.GetTarget()))
	{
		// CPU 경로는 현재 포즈가 들어 있는 인스턴스 VB, GPU 경로는 공유 VB와 본 버퍼로 그린다
		if (FSkeletalMeshObject* MeshObject = Skinned->GetMeshObject())
		{
			VertexBuffer = MeshObject->GetVertexBuffer(0);
			IndexBuffer = MeshObject->GetIndexBuffer(0);
			BoneBuffer = MeshObject->GetBoneMatrixBuffer();
		}
	}

	// 메시 없는 컴포넌트(텍스트 등)는 아웃라인을 그리지 않는다
	if (!VertexBuffer || !IndexBuffer)
	{
		return;
	}

	FPipelineState MaskPipeline = MaskPipelineState;
	FPipelineState OutlinePipeline = OutlinePipelineState;
	if (BoneBuffer)
	{
		FShaderProgram* Skinned = FRenderResourceManager::GetShaderProgram(Shader->Name + "#GPU_SKIN");
		if (!Skinned) return;
		MaskPipeline.Shader = OutlinePipeline.Shader = Skinned;
		RenderCommand::BindShaderResource(BoneMatrixBufferSlot, BoneBuffer, EShaderBindFlagBits::Vertex);
	}

	RenderCommand::BindVertexBuffer(VertexBuffer);
	RenderCommand::BindIndexBuffer(IndexBuffer);
	RenderCommand::BindConstantBuffer(0, ConstantBuffer.get(), EShaderBindFlagBits::Vertex);

	const FMatrix OriginalWorld = InOutline.GetWorldMatrix();
    const FMatrix& World = OriginalWorld;
    const FMatrix NormalMatrix = OriginalWorld.Inverse().GetTransposed();
    const FMatrix& ViewProj = InViewProj;
	const float ViewportWidth = static_cast<float>(Viewport.Width);
	const float ViewportHeight = static_cast<float>(Viewport.Height);
	const uint32 IndexCount = IndexBuffer->GetIndexCount();

	// 1패스: 두께 0(확장 없음)으로 선택 메시 영역을 스텐실에 찍는다.
	FOutlineData MaskConst = { World, NormalMatrix, ViewProj, FVector4(ViewportWidth, ViewportHeight, 0.0f, 0.0f) };
	RenderCommand::BindPipelineState(MaskPipeline);
	RenderCommand::UpdateBufferData(ConstantBuffer.get(), &MaskConst, sizeof(MaskConst));
	RenderCommand::DrawIndexed(IndexCount);

	// 2패스: 확장 메시 중 스텐실 바깥 부분만 노란색으로 그린다.
	FOutlineData OutlineConst = { World, NormalMatrix, ViewProj, FVector4(ViewportWidth, ViewportHeight, 2.0f, 0.0f) };
	RenderCommand::BindPipelineState(OutlinePipeline);
	RenderCommand::UpdateBufferData(ConstantBuffer.get(), &OutlineConst, sizeof(OutlineConst));
	RenderCommand::DrawIndexed(IndexCount);

	// 이후 패스(Gizmo 등)에 스텐실·블렌드 상태가 새지 않도록 기본값으로 되돌린다.
	RenderCommand::SetBlendState(EBlendState::Opaque);
	RenderCommand::SetDepthStencilState(EDepthStencilState::Default);
}

// 지형 아웃라인. 청크마다 화면과 같은 LOD·모서리 마스크 구간으로 그려 실루엣을 화면 지형에 맞춘다.
// 같은 Stitching 인덱스를 쓰므로 LOD가 다른 청크 사이에도 틈이 없다.
// 청크마다 마스크/외곽선을 번갈아 그리면 옆 청크가 아직 스텐실에 없어서 청크 경계에 선이 생긴다.
// 그래서 모든 청크의 마스크 패스를 먼저 끝내고 외곽선 패스를 그린다
void FOutlineRenderer::RenderTerrain(const ALandscape& Terrain, const FMatrix& World, const FMatrix& InViewProj, const FViewportSettings& Viewport)
{
	const FMatrix NormalMatrix = World.Inverse().GetTransposed();
	const float ViewportWidth = static_cast<float>(Viewport.Width);
	const float ViewportHeight = static_cast<float>(Viewport.Height);
	// w = 1: 셰이더가 LOD 모핑을 적용한다. 모핑 상수(b4)는 지형 머티리얼이 읽혀 있을 때만 묶을 수 있다
	const FLandscapeMaterial& TerrainMaterial = Terrain.GetTerrainMaterial();
	const float MorphFlag = TerrainMaterial.IsLoaded() ? 1.0f : 0.0f;
	const FOutlineData MaskConst = { World, NormalMatrix, InViewProj, FVector4(ViewportWidth, ViewportHeight, 0.0f, MorphFlag) };
	const FOutlineData OutlineConst = { World, NormalMatrix, InViewProj, FVector4(ViewportWidth, ViewportHeight, 2.0f, MorphFlag) };

	RenderCommand::BindConstantBuffer(0, ConstantBuffer.get(), EShaderBindFlagBits::Vertex);

	auto DrawChunks = [&]()
	{
		const TArray<FLandscapeChunk>& Chunks = Terrain.GetChunks();
		for (int32 ChunkIndex = 0; ChunkIndex < Chunks.Num(); ++ChunkIndex)
		{
			const FLandscapeChunk& Chunk = Chunks[ChunkIndex];
			if (!Chunk.VertexFactory.IsValid())
				continue;
			const int32 LOD = Terrain.GetChunkLOD(ChunkIndex);
			const FLandscapeIndexRange Range = Terrain.GetIndexRange(LOD, Terrain.ComputeEdgeMask(ChunkIndex));
			if (Range.Count == 0)
				continue;
			if (MorphFlag > 0.5f)
				TerrainMaterial.BindMorphConstants(LOD);   // 청크마다 LOD가 달라 모핑 대상 정점도 다르다
			RenderCommand::BindVertexBuffer(Chunk.VertexFactory.GetVertexBuffer());
			RenderCommand::BindIndexBuffer(Chunk.VertexFactory.GetIndexBuffer());
			RenderCommand::DrawIndexed(Range.Count, Range.Start);
		}
	};

	// 1패스: 모든 청크를 스텐실에 찍는다
	RenderCommand::BindPipelineState(MaskPipelineState);
	RenderCommand::UpdateBufferData(ConstantBuffer.get(), &MaskConst, sizeof(MaskConst));
	DrawChunks();

	// 2패스: 확장한 지형 중 스텐실 바깥만 노랗게 그린다
	RenderCommand::BindPipelineState(OutlinePipelineState);
	RenderCommand::UpdateBufferData(ConstantBuffer.get(), &OutlineConst, sizeof(OutlineConst));
	DrawChunks();

	RenderCommand::SetBlendState(EBlendState::Opaque);
	RenderCommand::SetDepthStencilState(EDepthStencilState::Default);
}

// 그리는 도구를 만들고 셰이더와 상수 버퍼를 준비한다. FOutlineRenderer::Init의 렌더러 인자는 쓰이지 않는다.
FOutline::FOutline()
{
	Renderer = MakeUnique<FOutlineRenderer>();
	Renderer->Init(nullptr);
}

// FOutlineRenderer가 완전한 타입인 이 파일에서 소멸자를 정의해야 TUniquePtr가 지울 수 있다.
FOutline::~FOutline() = default;

void FOutline::Render(const FSceneView* View, const FViewportSettings& Viewport) const
{
	const UPrimitiveComponent* First = Target;
	for (UPrimitiveComponent* Each : Targets)
	{
		Target = Each;
		Renderer->OnRender(*this, View->ViewProjectionMatrix, Viewport);
	}
	Target = const_cast<UPrimitiveComponent*>(First);
}
