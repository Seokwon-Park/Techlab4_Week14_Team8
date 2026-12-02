// EngineResources/Shaders/LandscapeMorph.hlsli   (담당: A)
// 지형 LOD 모핑 (UE Landscape의 LOD 모핑과 같은 역할). LandscapeSplat.hlsli의 TerrainParams cbuffer 뒤에서 include한다.
//
// 왜 필요한가
//   Geomipmapping은 거리 기준선을 넘는 순간 인덱스 구간만 바꾼다. 그때 사라지는 정점(홀수 정점)이
//   한 프레임에 이웃 평균 높이로 순간 이동해 "팝핑"이 보인다.
//   전환 거리 직전 구간에서 그 정점을 미리 목표 높이로 옮겨 두면, 전환 순간에는 이미 다음 LOD 모양이라 변화가 없다.
//
// 입력
//   정점 Color = (목표까지의 높이 차, 목표 노멀 xyz). ALandscape::BuildChunk의 ComputeMorphTarget이 채운다.
//   정점 UV    = Splat UV(0~1) = 격자 좌표 / (Size-1). 여기서 다시 격자 좌표를 얻는다.
#ifndef LANDSCAPE_MORPH_HLSLI
#define LANDSCAPE_MORPH_HLSLI

void LandscapeMorph_Apply(float2 SplatUV, float4 MorphTarget, inout float3 WorldPosition, inout float3 WorldNormal)
{
    if (MorphCamera.w < 0.5f)
        return;
    // 목표가 비어 있으면 모핑하지 않는 정점이다 (청크 테두리, 지형 가장자리). 노멀을 0으로 섞지 않게 먼저 거른다
    if (dot(MorphTarget.yzw, MorphTarget.yzw) < 0.5f)
        return;
    const int ChunkLOD = (int)(MorphParams.z + 0.5f);
    if (ChunkLOD >= (int)(MorphParams.w + 0.5f))
        return;   // 가장 거친 LOD는 다음 단계가 없다

    // 이 정점이 사라지는 단계 L = min(X, Y의 끝 0비트 수). 이번 청크 LOD에서 사라질 정점만 움직인다
    const uint2 Grid = (uint2)round(SplatUV * MorphGrid.xy);
    const uint Bits = Grid.x | Grid.y;
    if (Bits == 0 || (int)firstbitlow(Bits) != ChunkLOD)
        return;

    // 청크를 고른 것과 같은 기준 거리. 정점 거리 ≥ 청크 박스 최단 거리라서
    // 청크가 다음 LOD로 바뀌는 순간 그 청크의 모든 정점은 이미 Alpha = 1이다
    const float Threshold = MorphParams.x * exp2((float)ChunkLOD);
    const float Start = Threshold * (1.0f - MorphParams.y);
    const float Distance = length(WorldPosition - MorphCamera.xyz);
    const float Alpha = saturate((Distance - Start) / max(Threshold - Start, 1e-3f));

    WorldPosition.z += MorphTarget.x * Alpha;
    WorldNormal = lerp(WorldNormal, MorphTarget.yzw, Alpha);
}

#endif
