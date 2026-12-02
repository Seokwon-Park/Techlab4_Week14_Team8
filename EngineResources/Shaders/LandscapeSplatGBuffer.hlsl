// EngineResources/Shaders/LandscapeSplatGBuffer.hlsl   (담당: B)
// Deferred 경로(에디터 기본)의 지형 셰이더. StaticMeshGBufferShader.hlsl과 같은 GBuffer를 쓰고,
// 표면 색과 노멀만 LandscapeSplat.hlsli의 Splat 블렌딩으로 바꾼다.
//
// 왜 따로 있는가
//   Deferred는 물체마다 조명을 계산하지 않는다. GBuffer(색·노멀·거칠기)만 쓰고, 조명은 DeferredLightingShader가 화면 단위로 한다.
//   그래서 Forward용 LandscapeSplat.hlsl(UberLit 기반)을 쓸 수 없고, GBuffer 출력 형식이 같은 셰이더가 따로 필요하다.
//   출력 형식(SV_Target0/1의 의미)은 StaticMeshGBufferShader.hlsl과 반드시 같아야 한다. 저쪽이 바뀌면 여기도 바꾼다.
//
// 레지스터: b0 VP, b1 MaterialParams, b2 오브젝트는 메시 패스가 묶는다 (StaticMeshGBufferShader와 같다).
//           b4, t2~t6, t16~t19는 FLandscapeMaterial::BindForDraw가 묶는다. s0은 배치가 LinearWrap으로 묶는다.
// 사용: FRenderResourceManager::GetShaderProgramVariant(HITORI_ENGINE_SHADER("LandscapeSplatGBuffer.hlsl"), nullptr)
#pragma pack_matrix(row_major)
#include "VertexFactory.hlsli"

cbuffer ViewConstants : register(b0)
{
    matrix VP;
};

cbuffer WorldConstants : register(b2)
{
    matrix World;
    matrix NormalMatrix;
    float4 ShadowFlags; // x: bReceiveShadow
};

// FStaticMeshMaterialParams와 같은 배치. 지형은 BaseColor(색 보정)와 MaskParams.z/w(Metallic/Roughness)만 쓴다
cbuffer MaterialParams : register(b1)
{
    float4 BaseColor;
    float2 UVOffset;
    float2 TextureFlags;
    float4 MaskParams;
};

SamplerState ColorSampler : register(s0);   // LandscapeSplat.hlsli가 이 이름을 쓴다
#include "LandscapeSplat.hlsli"

struct PS_INPUT
{
    float4 Position : SV_POSITION;
    float3 WorldNormal : NORMAL;
    float4 WorldTangent : TANGENT;
    float2 SplatUV : TEXCOORD0;
    float2 TiledUV : TEXCOORD1;
    nointerpolation float ReceiveShadow : TEXCOORD2;
};

struct GBUFFER_OUTPUT
{
    float4 BaseColorMetallic : SV_Target0;
    float4 NormalRoughness : SV_Target1;
};

PS_INPUT mainVS(FVertexFactoryInput Input)
{
    PS_INPUT Output;
    FVFIntermediates VF = VF_GetIntermediates(Input, World, NormalMatrix);
    // [A] LOD 모핑: 다음 LOD에서 사라질 정점을 전환 거리 직전에 미리 목표 높이로 옮긴다
    LandscapeMorph_Apply(VF.UV, VF.Color, VF.WorldPosition, VF.WorldNormal);

    Output.Position = mul(float4(VF.WorldPosition, 1.0f), VP);
    Output.WorldNormal = VF.WorldNormal;
    Output.WorldTangent = VF.WorldTangent;
    Output.SplatUV = VF.UV;                                   // 지형 전체 0~1 (머티리얼 UV 이동을 적용하지 않는다)
    Output.TiledUV = LandscapeSplat_TiledUV(VF.WorldPosition);  // 월드 XY × TileScale
    Output.ReceiveShadow = ShadowFlags.x;
    return Output;
}

GBUFFER_OUTPUT mainPS(PS_INPUT Input)
{
    GBUFFER_OUTPUT Output;
    const float4 Weights = LandscapeSplat_Weights(Input.SplatUV);
    const float3 Albedo = LandscapeSplat_Albedo(Weights, Input.TiledUV) * BaseColor.rgb;
    const float3 Normal = LandscapeSplat_WorldNormal(Weights, Input.TiledUV, Input.WorldNormal, Input.WorldTangent);

    const float Metallic = saturate(MaskParams.z);
    const float Roughness = clamp(MaskParams.w > 0.0f ? MaskParams.w : 0.9f, 0.03f, 1.0f);
    Output.BaseColorMetallic = float4(Albedo, Metallic);
    // bReceiveShadow가 꺼진 물체는 w를 음수(-Roughness - 1)로 저장한다 (StaticMeshGBufferShader와 같은 규칙)
    Output.NormalRoughness = float4(Normal, Input.ReceiveShadow > 0.5f ? Roughness : -Roughness - 1.0f);
    return Output;
}
