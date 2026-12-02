// EngineResources/Shaders/LandscapeParams.hlsli   (A·B 공용)
// 지형 상수 버퍼 TerrainParams(b4) 선언과 LOD 모핑 함수.
//   - LandscapeSplat.hlsli : Forward·Deferred 지형 셰이더 (Splat 블렌딩 + 모핑)
//   - OutlineShader.hlsl   : 선택 윤곽선 (지형일 때 모핑만)
// 선언을 한 곳에만 둬서 셰이더끼리, 그리고 C++의 FLandscapeMaterialConstants와 배치가 어긋나지 않게 한다.
#ifndef LANDSCAPE_PARAMS_HLSLI
#define LANDSCAPE_PARAMS_HLSLI

cbuffer TerrainParams : register(b4)
{
    // x: TileScale (월드 1유닛당 반복 횟수. 0.25면 4m마다 한 번)
    // y: LOD 컬러 디버그 뷰 (1이면 albedo에 TerrainLODColor를 곱한다)
    // z: 레이어 노멀맵 사용 (1이면 t16~t19를 섞어 쓴다)
    // w: 사용 안 함 (16바이트 정렬)
    float4 TerrainParams0;
    float4 TerrainLODColor;   // rgb: 이 청크 LOD의 색 (GetTerrainLODDebugColor)
    // [A] LOD 모핑 (LandscapeMorph.hlsli). FLandscapeMaterialConstants와 같은 순서
    float4 MorphCamera;       // xyz: 카메라 월드 위치, w: 모핑 켜짐(0/1)
    float4 MorphParams;       // x: LOD0Distance, y: 모핑 구간 비율, z: 이 청크 LOD, w: 가장 거친 LOD
    float4 MorphGrid;         // xy: SizeX-1, SizeY-1
};

#include "LandscapeMorph.hlsli"

#endif
