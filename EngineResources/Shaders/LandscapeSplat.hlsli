// EngineResources/Shaders/LandscapeSplat.hlsli   (담당: B)
// 지형 멀티 레이어(Splat) 블렌딩 함수 모음. 두 셰이더가 include한다.
//   - LandscapeSplat.hlsl        : Forward 경로 (UberLit을 TERRAIN_SPLAT=1로 include). 게임 실행 파일 기본 경로
//   - LandscapeSplatGBuffer.hlsl : Deferred 경로 (GBuffer에 쓴다). 에디터 기본 경로
//
// 왜 필요한가
//   지형 한 장에 풀·흙·바위·모래를 섞어 칠하려면 "어디에 무엇을 얼마나"를 담은 SplatMap(RGBA = 레이어 4개의 가중치)과
//   레이어별 텍스처가 필요하다. 두 텍스처는 쓰는 UV가 다르다.
//     - Splat UV(0~1): 지형 전체를 한 번 덮는다. 가중치는 지형 어디서나 "한 장" 기준이어야 한다.
//     - 타일링 UV(월드 XY × TileScale): 풀 텍스처를 수십~수백 번 반복해야 가까이서 봐도 흐리지 않다.
//   하나의 UV로 둘 다 하면, 풀 텍스처 한 장이 지형 전체(수백 m)에 늘어나 뭉개지거나, 가중치가 반복돼 무늬가 된다.
//
// C++ 쪽 바인딩 표 (Source/Runtime/Terrain/TerrainMaterial.h의 TerrainShaderSlot과 같아야 한다)
//   b4      : TerrainParams (FLandscapeMaterialConstants)
//   t2      : SplatMap (RGBA8, 지형 전체 1장)
//   t3~t6   : 레이어 albedo 0~3 (R,G,B,A 순서)
//   t16~t19 : 레이어 normal 0~3 (탄젠트 공간, 선택)
//   s0      : 호스트 셰이더의 ColorSampler. 지형 배치는 LinearWrap으로 묶는다.
//             s2·s3은 Forward 그림자 샘플러(PointClamp, ShadowComparison)라 쓰면 안 된다.
//   정점의 UV(TEXCOORD) = Splat UV(0~1). A가 그리드 좌표 / (Size-1)로 채운다.
//
// include 전에 호스트 셰이더가 SamplerState ColorSampler : register(s0)를 선언해 두어야 한다.
#ifndef TERRAIN_SPLAT_HLSLI
#define TERRAIN_SPLAT_HLSLI

cbuffer TerrainParams : register(b4)
{
    // x: TileScale (월드 1유닛당 반복 횟수. 0.25면 4m마다 한 번)
    // y: LOD 컬러 디버그 뷰 (1이면 albedo에 TerrainLODColor를 곱한다)
    // z: 레이어 노멀맵 사용 (1이면 t16~t19를 섞어 쓴다)
    // w: 사용 안 함 (16바이트 정렬)
    float4 TerrainParams0;
    float4 TerrainLODColor;   // rgb: 이 청크 LOD의 색 (GetTerrainLODDebugColor)
};

Texture2D LandscapeSplatMap : register(t2);
Texture2D TerrainAlbedo0  : register(t3);   // R = 풀
Texture2D TerrainAlbedo1  : register(t4);   // G = 흙
Texture2D TerrainAlbedo2  : register(t5);   // B = 바위
Texture2D TerrainAlbedo3  : register(t6);   // A = 모래
Texture2D TerrainNormal0  : register(t16);
Texture2D TerrainNormal1  : register(t17);
Texture2D TerrainNormal2  : register(t18);
Texture2D TerrainNormal3  : register(t19);

float2 LandscapeSplat_TiledUV(float3 WorldPosition)
{
    return WorldPosition.xy * TerrainParams0.x;
}

// SplatMap에서 레이어 4개의 가중치를 읽고 합이 1이 되게 맞춘다.
// 샘플러가 Wrap이라 UV를 반 텍셀 안쪽으로 잘라 읽는다. 자르지 않으면 지형 가장자리에서 반대편 가장자리 가중치가 섞여 들어온다.
// 그림 도구로 만든 SplatMap은 합이 정확히 1이 아닌 경우가 많다. 합이 1보다 크면 밝아지고 작으면 어두워지므로 나눠 준다.
// 네 값이 모두 0인 곳(칠하지 않은 곳)은 첫 레이어(풀)로 채운다.
float4 LandscapeSplat_Weights(float2 SplatUV)
{
    float2 Size;
    LandscapeSplatMap.GetDimensions(Size.x, Size.y);
    const float2 HalfTexel = 0.5f / max(Size, 1.0f);
    const float4 W = LandscapeSplatMap.Sample(ColorSampler, clamp(SplatUV, HalfTexel, 1.0f - HalfTexel));
    const float Sum = W.r + W.g + W.b + W.a;
    return Sum > 1.0e-4f ? W / Sum : float4(1.0f, 0.0f, 0.0f, 0.0f);
}

// albedo는 sRGB → 선형으로 바꾼 뒤에 섞는다. 섞은 뒤에 바꾸면 경계가 어둡게 뜬다.
float3 LandscapeSplat_Albedo(float4 W, float2 TiledUV)
{
    const float3 C0 = pow(max(TerrainAlbedo0.Sample(ColorSampler, TiledUV).rgb, 0.0f), 2.2f);
    const float3 C1 = pow(max(TerrainAlbedo1.Sample(ColorSampler, TiledUV).rgb, 0.0f), 2.2f);
    const float3 C2 = pow(max(TerrainAlbedo2.Sample(ColorSampler, TiledUV).rgb, 0.0f), 2.2f);
    const float3 C3 = pow(max(TerrainAlbedo3.Sample(ColorSampler, TiledUV).rgb, 0.0f), 2.2f);
    float3 Albedo = W.r * C0 + W.g * C1 + W.b * C2 + W.a * C3;

    // LOD 컬러 뷰는 곱한다. 덮어쓰지 않아야 크랙 위치를 텍스처와 함께 볼 수 있다.
    if (TerrainParams0.y > 0.5f)
        Albedo *= TerrainLODColor.rgb;
    return Albedo;
}

float3 LandscapeSplat_DecodeNormal(Texture2D Tex, float2 UV)
{
    return Tex.Sample(ColorSampler, UV).xyz * 2.0f - 1.0f;
}

// 노멀은 탄젠트 공간에서 가중치로 섞고, 다시 정규화한 뒤 TBN으로 월드에 옮긴다.
float3 LandscapeSplat_WorldNormal(float4 W, float2 TiledUV, float3 VertexNormal, float4 VertexTangent)
{
    float3 N = normalize(VertexNormal);
    if (TerrainParams0.z < 0.5f)
        return N;

    float3 Blended = W.r * LandscapeSplat_DecodeNormal(TerrainNormal0, TiledUV)
                   + W.g * LandscapeSplat_DecodeNormal(TerrainNormal1, TiledUV)
                   + W.b * LandscapeSplat_DecodeNormal(TerrainNormal2, TiledUV)
                   + W.a * LandscapeSplat_DecodeNormal(TerrainNormal3, TiledUV);
    const float BlendedLengthSq = dot(Blended, Blended);
    if (BlendedLengthSq < 1.0e-8f)
        return N;
    Blended *= rsqrt(BlendedLengthSq);

    // 정점 탄젠트(+X)를 노멀에 수직이 되게 다듬는다 (그람-슈미트)
    float3 T = VertexTangent.xyz - N * dot(N, VertexTangent.xyz);
    const float TangentLengthSq = dot(T, T);
    if (TangentLengthSq < 1.0e-8f)
        return N;
    T *= rsqrt(TangentLengthSq);
    const float3 B = cross(N, T) * (VertexTangent.w < 0.0f ? -1.0f : 1.0f);
    return normalize(T * Blended.x + B * Blended.y + N * Blended.z);
}

#endif