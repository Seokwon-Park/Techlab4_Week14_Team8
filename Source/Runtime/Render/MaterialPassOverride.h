// Source/Runtime/Render/MaterialPassOverride.h   (Week14 B, 렌더 공용)
// 머티리얼이 자기 셰이더와 추가 리소스를 메시 패스에 끼워 넣는 창구. UE의 FMaterialShaderMap + 머티리얼별 셰이더 바인딩 자리를 아주 작게 줄인 것이다.
//
// 왜 필요한가
//   메시 패스(MeshPassProcessor)는 머티리얼과 상관없이 패스마다 정해진 셰이더(GBuffer = StaticMeshGBufferShader, Forward = UberLit)를 쓴다.
//   지형 Splat처럼 텍스처가 9장이고 상수도 따로 있는 머티리얼은 이 틀에 들어가지 않는다.
//   그래서 머티리얼이 이 인터페이스를 달고 있으면
//     1) 배치를 만들 때(CPU) ModifyBatch로 셰이더·샘플러를 바꾸고,
//     2) 배치를 그리기 직전(GPU) BindForDraw로 추가 텍스처·상수를 묶고, 그린 뒤 UnbindAfterDraw로 푼다.
//   달고 있지 않은 머티리얼(지금까지의 모든 머티리얼)은 아무것도 바뀌지 않는다.
#pragma once

#include "Render/RenderEnums.h"

struct FMeshDrawBatch;
enum class EMeshPassType : uint8;

class IMaterialPassOverride
{
public:
	virtual ~IMaterialPassOverride() = default;

	// BuildBatch 끝에서 부른다. 바꿀 패스가 아니면 아무것도 하지 않는다.
	// PacketData는 FRenderPacket::MaterialParamData 그대로다. 프레임이 끝날 때까지 살아 있어야 한다.
	virtual void ModifyBatch(FMeshDrawBatch& Batch, EMeshPassType Pass, ELightingModel LightingModel,
		const void* PacketData) const = 0;

	// FRenderer::DrawMeshes가 BindBatch 다음, 첫 드로우 전에 부른다.
	// 깊이 프리패스·데칼처럼 배치를 복사해 셰이더만 바꾼 경우에도 불리므로, 자기 셰이더인지 먼저 확인해야 한다.
	virtual void BindForDraw(const FMeshDrawBatch& Batch) const = 0;

	// 이 배치를 다 그린 뒤 부른다. BindForDraw가 묶은 슬롯을 비운다 (다음 배치의 셰이더가 엉뚱한 텍스처를 읽지 않게).
	virtual void UnbindAfterDraw(const FMeshDrawBatch& Batch) const = 0;
};
