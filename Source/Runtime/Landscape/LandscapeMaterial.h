// Source/Runtime/Landscape/LandscapeMaterial.h   (담당: B, A의 ALandscape·ULandscapeComponent가 사용)
// 지형 Splat 머티리얼: 텍스처 9장(SplatMap 1 + 레이어 albedo 4 + 레이어 normal 4)과 셰이더 상수를 한 묶음으로 관리한다.
//
// 왜 필요한가
//   A의 지형은 청크마다 FRenderPacket을 내서 엔진의 메시 패스로 그린다 (스태틱 메시와 같은 길).
//   메시 패스는 패스마다 정해진 셰이더 하나만 쓰므로, 지형만 Splat 셰이더와 텍스처 9장을 쓰게 하려면 끼어들 자리가 필요하다.
//   그 자리가 IMaterialPassOverride다. 이 클래스는
//     - 지형 전용 UMaterial 하나를 만들어 PassOverride에 자기 자신을 걸고 (A는 이 머티리얼을 패킷에 넣기만 한다)
//     - 배치를 만들 때 패스에 맞는 셰이더(GBuffer / Forward 조명 모델별)로 바꾸고
//     - 그리기 직전에 텍스처 9장과 b4 상수를 묶는다.
//   슬롯 표는 LandscapeSplat.hlsli와 이 파일 두 곳에만 있다. 한쪽에서만 바꾸면 화면이 검게 나오는데 컴파일 오류는 나지 않는다.
#pragma once

#include "Core/EngineString.h"
#include "Math/Vector4.h"
#include "Render/MaterialPassOverride.h"
#include "UObject/Class.h"
#include "LandscapeMaterial.generated.h"

class UTexture2D;
class FTexture2D;
class UMaterialInterface;
class FConstantBuffer;
class FShaderProgram;

// LandscapeSplat.hlsli의 register 표와 반드시 같아야 한다.
namespace TerrainShaderSlot
{
	constexpr unsigned ConstantBuffer = 4;   // b4  TerrainParams (b0~b3은 메시 패스와 UberLit이 쓴다)
	constexpr unsigned SplatMap       = 2;   // t2  (t0·t1은 머티리얼 기본 텍스처, t8~t13은 Forward 조명 전역 리소스)
	constexpr unsigned AlbedoFirst    = 3;   // t3~t6
	constexpr unsigned NormalFirst    = 16;  // t16~t19
	constexpr int LayerCount = 4;            // RGBA 한 장 = 4레이어
}

// HLSL cbuffer TerrainParams와 같은 배치 (float4 다섯 개 = 80바이트, 16바이트 정렬)
struct FLandscapeMaterialConstants
{
	FVector4 Params0;      // x: TileScale, y: LOD 컬러 켜짐(0/1), z: 레이어 노멀맵 사용(0/1), w: 사용 안 함
	FVector4 LODColor;     // rgb: 이 청크 LOD의 색
	FVector4 MorphCamera;  // [A] xyz: 카메라 월드 위치, w: LOD 모핑 켜짐(0/1)
	FVector4 MorphParams;  // [A] x: LOD0Distance, y: 모핑 구간 비율, z: 이 청크 LOD, w: 가장 거친 LOD
	FVector4 MorphGrid;    // [A] xy: SizeX-1, SizeY-1 (Splat UV → 격자 좌표)
};
static_assert(sizeof(FLandscapeMaterialConstants) == 80, "FLandscapeMaterialConstants must match HLSL cbuffer TerrainParams");

// [A] LOD 모핑에 쓰는 뷰 값. ALandscape::PrepareViewLODs가 청크 LOD를 고른 직후 넣는다
struct FLandscapeMorphView
{
	bool bEnabled = false;
	FVector CameraPosition = FVector::ZeroVector;
	float LOD0Distance = 0.0f;
	float Range = 0.3f;
	int32 MaxLOD = 0;
	int32 GridSizeX = 0;
	int32 GridSizeY = 0;
};

// 지형 머티리얼을 정하는 경로들. ALandscape(A)이 UPROPERTY로 들고 .scene에 저장하므로 레벨마다 다른 텍스처를 쓸 수 있다.
// 경로는 HeightmapPath와 같은 규칙 (예: "Content/Terrain/Layers/Grass_Albedo.png").
// 비어 있거나 읽지 못하면 기본 텍스처(흰색 / 평평한 노멀)를 쓰고 경고를 한 줄 남긴다.
// 기본값은 Setup/Tools/GenerateTerrainSamples.py가 만든 공용 레이어 텍스처다. SplatMap은 지형마다 다르므로 비워 둔다.
USTRUCT()
struct FLandscapeMaterialDesc
{
	GENERATED_BODY()

	UPROPERTY(EditAnywhere) FString SplatMap;
	// R = 풀, G = 흙, B = 바위, A = 모래
	UPROPERTY(EditAnywhere) FString Albedo0 = "Content/Terrain/Layers/Grass_Albedo.png";
	UPROPERTY(EditAnywhere) FString Albedo1 = "Content/Terrain/Layers/Dirt_Albedo.png";
	UPROPERTY(EditAnywhere) FString Albedo2 = "Content/Terrain/Layers/Rock_Albedo.png";
	UPROPERTY(EditAnywhere) FString Albedo3 = "Content/Terrain/Layers/Sand_Albedo.png";
	// 비워 두면 그 레이어는 평평한 노멀
	UPROPERTY(EditAnywhere) FString Normal0 = "Content/Terrain/Layers/Grass_Normal.png";
	UPROPERTY(EditAnywhere) FString Normal1 = "Content/Terrain/Layers/Dirt_Normal.png";
	UPROPERTY(EditAnywhere) FString Normal2 = "Content/Terrain/Layers/Rock_Normal.png";
	UPROPERTY(EditAnywhere) FString Normal3 = "Content/Terrain/Layers/Sand_Normal.png";
	UPROPERTY(EditAnywhere) float TileScale = 0.25f;   // 월드 1m당 반복 횟수 (0.25 = 4m마다 한 번)

	// 리플렉션은 C 배열을 모르므로 칸마다 따로 두고, 코드에서는 번호로 꺼낸다
	const FString& GetAlbedo(int32 Layer) const;
	const FString& GetNormal(int32 Layer) const;
};

// 청크 패킷 하나가 MaterialParamData로 싣는 값. 정적 표의 한 칸을 가리키므로 수명을 신경 쓰지 않아도 된다.
struct FLandscapeChunkDrawKey
{
	int32 LODLevel = 0;
	bool bShowLODColor = false;
	bool bWireframe = false;
};

class FLandscapeMaterial : public IMaterialPassOverride
{
public:
	FLandscapeMaterial();
	~FLandscapeMaterial() override;

	FLandscapeMaterial(const FLandscapeMaterial&) = delete;
	FLandscapeMaterial& operator=(const FLandscapeMaterial&) = delete;

	// 텍스처를 읽고 상수 버퍼와 지형 전용 UMaterial을 만든다. ALandscape::BuildRenderResources(A)에서 부른다.
	// 텍스처를 하나도 못 읽어도 기본 텍스처로 채우므로 false는 "상수 버퍼나 머티리얼을 못 만들었다"는 뜻뿐이다.
	bool Load(const FLandscapeMaterialDesc& Desc);

	// ALandscape::Release에서 부른다. 텍스처는 에셋 매니저가 소유하므로 참조만 놓고, 상수 버퍼와 UMaterial은 해제한다.
	void Release();

	bool IsLoaded() const { return bLoaded; }

	// A의 ULandscapeComponent가 청크 패킷의 Material에 넣는다. Load 전이면 nullptr (그때는 DefaultMaterial로 그린다)
	UMaterialInterface* GetRenderMaterial() const { return RenderMaterial; }

	// 청크 패킷의 MaterialParamData에 넣을 값. 정적 표의 칸이라 프레임이 끝나도 살아 있다.
	static const FLandscapeChunkDrawKey* GetChunkDrawKey(int32 LODLevel, bool bShowLODColor, bool bWireframe);

	// 5일차 누수 검사용: 이 머티리얼이 쥔 GPU 상수 버퍼 바이트 (텍스처는 에셋 매니저 소유라 세지 않는다)
	unsigned long long GetGPUBytes() const;

	// [B] Landscape Paint. SplatMap을 브러시로 고칠 수 있게 준비한다.
	//   Path(.png)를 CPU로 다시 읽어 픽셀 사본을 들고, 이 머티리얼이 그리는 텍스처(에셋 매니저가 캐시한 것)를 그 사본으로 맞춘다.
	//   PNG로 읽은 텍스처는 GPU mip 생성 때문에 Default 사용이라 UpdateSubresource로 고칠 수 있다. DDS 등 못 고치면 false.
	//   캐시된 텍스처를 직접 고치므로 같은 파일을 쓰는 다른 지형에도 바로 보인다 (파일을 공유하는 것과 같은 뜻).
	//   이미 같은 경로로 준비돼 있으면 바로 true.
	bool BeginSplatEdit(const FString& Path, FString& OutError);
	bool CopySplatForPlay(const FLandscapeMaterial& Source, const FString& Path);
	bool IsSplatEditable() const { return bSplatEditable; }
	TArray<uint8>& GetSplatPixels() { return SplatPixels; }   // 행 우선 RGBA8, 행 0 = V 0
	int32 GetSplatWidth() const { return SplatWidth; }
	int32 GetSplatHeight() const { return SplatHeight; }
	// 픽셀 사각형 [MinX..MaxX] x [MinY..MaxY]를 GPU 텍스처에 올리고 mip을 다시 만든다
	void UploadSplatRegion(int32 MinX, int32 MinY, int32 MaxX, int32 MaxY);

	// [A] LOD 모핑 기준(카메라, LOD 거리). 다음 그리기부터 BindForDraw가 상수 버퍼에 싣는다
	void SetMorphView(const FLandscapeMorphView& InView) { MorphView = InView; }
	// [A] 청크 하나를 지형 VS가 아닌 셰이더(선택 윤곽선)로 그릴 때 b4에 모핑 상수만 묶는다. 안 읽혔으면 false
	bool BindMorphConstants(int32 LOD) const;

	// IMaterialPassOverride
	void ModifyBatch(FMeshDrawBatch& Batch, EMeshPassType Pass, ELightingModel LightingModel,
		const void* PacketData) const override;
	void BindForDraw(const FMeshDrawBatch& Batch) const override;
	void UnbindAfterDraw(const FMeshDrawBatch& Batch) const override;

private:
	bool IsTerrainShader(const FShaderProgram* Shader) const;
	// 깊이 프리패스는 지형 VS에 깊이 PS를 붙인 프로그램을 따로 만든다. VS가 같으면 모핑 상수도 같아야 깊이가 맞는다
	bool IsTerrainVertexShader(const FShaderProgram* Shader) const;
	void UpdateConstants(int32 LOD, bool bShowLOD) const;
	FTexture2D* GetSplatResource() const;

	FLandscapeMorphView MorphView;

	UTexture2D* SplatMap = nullptr;
	TUniquePtr<FTexture2D> PlaySplatTexture;
	// Landscape Paint용 CPU 사본 (BeginSplatEdit 뒤에만 채워진다)
	TArray<uint8> SplatPixels;
	int32 SplatWidth = 0;
	int32 SplatHeight = 0;
	uint32 SplatMipLevels = 1;
	FString SplatEditPath;
	bool bSplatEditable = false;
	UTexture2D* Albedo[TerrainShaderSlot::LayerCount] = {};
	UTexture2D* Normal[TerrainShaderSlot::LayerCount] = {};
	float TileScale = 0.25f;
	bool bHasNormalMaps = false;
	bool bLoaded = false;
	TUniquePtr<FConstantBuffer> ConstantBuffer;
	UMaterialInterface* RenderMaterial = nullptr;   // 이 객체가 만들고 지운다 (UMaterialInstanceDynamic::Create)

	// 패스별 셰이더. 셰이더 매니저가 소유한다.
	FShaderProgram* GBufferShader = nullptr;
	FShaderProgram* ForwardShaders[4] = {};   // ELightingModel 순서 (Gouraud, Lambert, Phong, Unlit)
};
