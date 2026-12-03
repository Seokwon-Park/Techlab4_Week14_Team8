#pragma once

#include "UObject/Object.h"
#include "UObject/Property.h"
#include "Render/Renderer.h"
#include "Asset/LOD/StaticMeshLODGenerator.h"

#include <filesystem>
#include <functional>

#include "AssetManager.generated.h"

enum class EAssetType
{
	None,
	Texture,
	Font,
	StaticMesh,
	SkeletalMesh,
	Material   // .mat (MaterialFile)
};

class UStaticMesh;
class USoundWave;
class UAnimSequence;
class USkeleton;
class UBlendSpace1D;
class UBlendSpace2D;
class UParticleSystem;
struct FSkeletalMaterialSlot;

namespace fs = std::filesystem;

UCLASS()
class UAssetManager : public UObject
{
	GENERATED_BODY()
private:
	UAssetManager() = default;

	UAssetManager(const UAssetManager& src) =  delete;
	UAssetManager& operator= (const UAssetManager& src) = delete;

	using FAssetLoadProgress = std::function<void(int32 Loaded, int32 Total, const FString& Path)>;
public:
	static UAssetManager& Get();
	static void Init(const FAssetLoadProgress& OnProgress = nullptr);
	static void Shutdown();

	// KeyPrefix가 있으면 키와 경로를 KeyPrefix + 상대 경로로 등록한다 (엔진 리소스의 "Engine/").
	void ScanAssets(const fs::path& AssetRoot, const FAssetLoadProgress& OnProgress, const FString& KeyPrefix = {});
	void LoadAsset(const FString& Key, const FString& Path);

	void CreateDefaultTextures();
	void CreateDefaultMeshes();
	void CreateDefaultMaterial();
	void CreateBillboardMaterial();
	void CreateParticleMaterial();
	void CreateEditorArrowMaterial();

	// 경로는 "Content/Models/a.obj"와 "Models/a.obj"를 같은 에셋으로 본다.
	// 아직 로드되지 않았으면 여기서 로드하므로 GPU 자원을 만들 수 있는 메인 스레드에서만 부른다.
	template <typename T>
	static T* GetAssetByPath(const FString& Path)
	{
		URenderAsset* Asset = Get().FindOrLoadAsset(Path);

		if (Asset == nullptr || !Asset->IsA<T>())
		{
			return nullptr;
		}
		return Cast<T>(Asset);
	}

	// 로드를 일으키지 않고 이미 로드된 에셋만 찾는다
	static URenderAsset* FindLoadedAsset(const FString& Path);

	// 스캔으로 등록됐지만 아직 로드되지 않은 에셋의 타입. 그 외에는 None
	static EAssetType GetUnloadedAssetType(const FString& Path);
	static TArray<FString> GetUnloadedAssetPaths(EAssetType Type);

	void RegisterAsset(const FString& Key, URenderAsset* Asset);

	// 콘텐츠 드로어에서 파일/폴더를 옮기거나 지운 뒤 부른다 (Content 기준 경로 또는 "Content/..." 경로).
	// OldPath(폴더면 그 아래 전부)의 미로드 등록을 지우고, NewPath가 있으면 그 아래 파일을 다시 등록한다.
	// 옮긴 경우 이미 로드된 에셋은 새 키로 옮기고 GetPath()도 새 경로로 바꾼다 (지운 경우는 쓰는 곳이 있을 수 있어 그대로 둔다).
	static void RefreshAssetPaths(const fs::path& OldPath, const fs::path& NewPath = {});

	//UStaticMesh* GetMesh(FString InName);
	//UStaticMesh* GetMesh(EPrimitiveType Type); // 오버로드(수정 중)

	UTexture2D* LoadTexture(const FString& InPath, bool bGenerateMips = true);
	UFont* LoadFontAtlas(const FString& JsonPath, const FString& AtlasTexturePath);
	USoundWave* LoadSound(const FString& Path);
	static UStaticMesh* LoadObjStaticMesh(const FString& Path);
	static URenderAsset* LoadFbxMesh(const FString& Path, FString& OutError);
	static UAnimSequence* LoadAnimSequence(const FString& Path);
	static USkeleton* LoadSkeleton(const FString& Path);
	// .skeleton 파일이 새로 생겼을 때, 이미 로드된 메시와 애니메이션의 스켈레톤 연결을 다시 찾는다
	static void RelinkSkeletons();
	static UBlendSpace1D* LoadBlendSpace(const FString& Path);
	// .blendspace2d와 .aimoffset. 확장자가 .aimoffset이면 UAimOffsetBlendSpace를 만든다
	static UBlendSpace2D* LoadBlendSpace2D(const FString& Path);
	static UParticleSystem* LoadParticleSystem(const FString& Path);
	// .mat 머티리얼 에셋. 한 번 읽으면 경로 키로 등록되어 씬의 머티리얼 참조(Asset)로 찾을 수 있다
	UMaterialInterface* LoadMaterial(const FString& Path);
	// 머티리얼을 .mat(JSON)으로 저장한다. Path는 Content 기준 경로 또는 절대 경로
	static bool SaveMaterial(UMaterialInterface& Material, const FString& Path, FString& OutError);
	// 로드된 파티클 시스템의 키(Content 기준 경로). 로드된 적이 없으면 빈 문자열
	static FString FindParticleSystemPath(const UParticleSystem* System);

	FLODGenerateResult GenerateStaticMeshLODs(UStaticMesh& Mesh,const FLODGenerateRequest& Request);

	// 원본 좌표축이 엔진과 다른 메시를 로드 후 돌린다 (정점·법선·AABB·삼각형 BVH·GPU 정점 버퍼를 다시 만든다).
	// LOD는 LOD0에서 만들어지므로 LOD를 만들기 전에만 부를 수 있다. Rotate는 회전(길이·손잡이 보존)이어야 한다.
	static bool ReorientStaticMesh(UStaticMesh& Mesh, const std::function<FVector(const FVector&)>& Rotate);

	// OBJ 스태틱 메시(키가 .obj로 끝나는 것)마다 부른다. 아직 로드되지 않은 메시는 먼저 로드한다. 기본 도형·기즈모 메시는 제외된다.
	static void ForEachObjStaticMesh(const std::function<void(const FString& Key, UStaticMesh& Mesh)>& Func);
	static bool BuildMaterialsFromSlots(const TArray<FStaticMaterialSlot>& Slots, TArray<UMaterialInterface*>& OutMaterials);
	static bool BuildMaterialsFromSlots(const TArray<FSkeletalMaterialSlot>& Slots, TArray<UMaterialInterface*>& OutMaterials);

private:
	URenderAsset* FindOrLoadAsset(const FString& Path);

	// 키는 Content 기준 상대 경로. 로드 가능한 파일의 키 -> 실제 파일 경로
	TMap<FString, FString> AssetPathMap;
	TMap<FString, URenderAsset*> AssetMap;
	TMap<FString, USoundWave*> SoundMap;
	TMap<FString, UAnimSequence*> AnimSequenceMap;
	TMap<FString, USkeleton*> SkeletonMap;
	TMap<FString, UBlendSpace1D*> BlendSpaceMap;
	TMap<FString, UBlendSpace2D*> BlendSpace2DMap;
	TMap<FString, UParticleSystem*> ParticleSystemMap;

	//TMap<FString, UStaticMesh*> MeshMap;	// KEY: FILE NAME OR 쉐입 첫글자 대문자
	TMap<FString, TUniquePtr<FShader>> ShaderMap;	// KEY: FILE NAME

	//TMap<FString, UTexture2D*> TextureMap;
};
