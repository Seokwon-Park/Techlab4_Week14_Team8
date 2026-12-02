// 지형 청크용 셰이더. UberLit(포워드 조명)을 그대로 쓰고, 표면 색과 노멀만 Splat 블렌딩으로 바꾼다.
//
// 왜 UberLit을 재사용하는가
//   조명(타일 라이트, 그림자 마스크, 스카이라이트)은 스태틱 메시와 똑같아야 지형만 어둡거나 밝게 뜨지 않는다.
//   조명 코드를 복사하면 UberLit이 바뀔 때마다 두 곳을 고쳐야 하므로, TERRAIN_SPLAT 매크로로 UberLit 안의
//   "표면 색·노멀을 구하는 두 곳"만 갈아 끼운다.
//
// 엔진의 셰이더 스캐너(FRenderResourceManager::ScanShaders)는 이 파일 텍스트에 mainVS(와 mainPS(가 있어야 컴파일한다.
// 그래서 진입점을 여기 두고, UberLit 쪽 진입점은 TERRAIN_SPLAT일 때 빠지게 했다.
// 사용: FRenderResourceManager::GetShaderProgram(HITORI_ENGINE_SHADER("LandscapeSplat.hlsl"))
#define TERRAIN_SPLAT 1
#include "UberLit.hlsl"

VS_OUT mainVS(FVertexFactoryInput Input)
{
    return Uber_VS(Input);
}

FUberOutput mainPS(VS_OUT Input)
{
    return Uber_PS(Input);

}