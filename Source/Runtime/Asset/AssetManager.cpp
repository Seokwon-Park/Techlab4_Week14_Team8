#include "EnginePCH.h"
#include "AssetManager.h"
#include "Render/Buffer.h"
#include "Render/Material.h"

#include "Render/Vertex.h"
#include "Render/Texture2D.h"
#include "Render/RenderCommand.h"

#include "Render/RenderResourceManager.h"

#include "Asset/ObjImporter/ObjImporter.h"
#include "Asset/FbxImporter/FbxMeshBake.h"
#include "Render/SkeletalMesh.h"

#include "Render/GeometryGenerator.h"
#include "UObject/UObjectGlobals.h"

#include "Engine/Classes/Sound/SoundWave.h"

#include "Animation/AnimSequence.h"
#include "Animation/AnimSequenceFile.h"
#include "Animation/Skeleton.h"
#include "Animation/BlendSpace1D.h"
#include "Animation/BlendSpace2D.h"
#include "Animation/AimOffsetBlendSpace.h"
#include "Animation/BlendSpaceFile.h"
#include "Asset/AssetUtils.h"

#include "Particles/ParticleSystem.h"
#include "Particles/ParticleSystemFile.h"
#include "Render/MaterialFile.h"

#include "Render/ImageLoader.h"
#include "Asset/AssetLoadProfiler.h"
#include "Core/Misc/Paths.h"
#include <cctype>
#include "Render/MaterialInstanceDynamic.h"
#include "Render/MaterialInstanceConstant.h"


namespace
{
	FString GetAssetExtension(const FString& Path) {
		const std::u8string UTF8Path{ Path.begin(), Path.end() };
		FString Extension{ std::filesystem::path{ UTF8Path }.extension().string() };
		for (char& Character : Extension) {
			Character = static_cast<char>(std::tolower(static_cast<unsigned char>(Character)));
		}
		return Extension;
	}

	EAssetType GetAssetTypeFromPath(const FString& Path) {
		const FString Extension{ GetAssetExtension(Path) };
		if (Extension == ".png" || Extension == ".dds" || Extension == ".hdr") {
			return EAssetType::Texture;
		}
		if (Extension == ".json") {
			return EAssetType::Font;
		}
		if (Extension == ".obj") {
			return EAssetType::StaticMesh;
		}
		if (Extension == ".mat") {
			return EAssetType::Material;
		}
		if (Extension == ".bin" && FFbxMeshBake::IsBakedPath(Path)) {
			// 파일을 읽지 않고 구분하도록 FFbxImporter의 저장 이름 규칙을 쓴다
			return Path.ends_with("_Static.fbx.bin") ? EAssetType::StaticMesh : EAssetType::SkeletalMesh;
		}
		return EAssetType::None;
	}

	// 저장된 씬에 "Content/..."와 "Models/..."가 섞여 있어 둘 다 같은 키로 바꾼다. 내장 에셋 이름은 그대로 남는다.
	FString MakeLookupKey(const FString& Path)
	{
		FString Key = Path;
		std::replace(Key.begin(), Key.end(), '\\', '/');
		if (Key.starts_with("./"))
		{
			Key.erase(0, 2);
		}
		const FString ContentPrefix = FPaths::ProjectContentPath() + "/";
		if (Key.starts_with(ContentPrefix))
		{
			Key.erase(0, ContentPrefix.size());
		}
		return Key;
	}

	UStaticMesh* CreateStaticMesh(const FStaticMeshData* MeshData)
	{
		if (!MeshData || !MeshData->Vertices.Num() || !MeshData->Indices.Num())
			return nullptr;

		FLoadStageTimer CopyTimer{ "Mesh/CopyData" };
		FStaticMeshData Optimized = *MeshData;
		CopyTimer.Stop();

		// Mesh에 MaterialSlot 없을 경우 Default Material 할당
		if (Optimized.MaterialSlots.IsEmpty())
		{
			FStaticMaterialSlot DefaultSlot;
			DefaultSlot.Name = "Default";
			Optimized.MaterialSlots.Add(DefaultSlot);
		}

		// Mesh에 Section이 없을 경우 전체 메쉬을 섹션 하나로 세팅
		if (Optimized.Sections.IsEmpty())
		{
			FStaticMeshSection DefaultSection;
			DefaultSection.StartIndex = 0;
			DefaultSection.IndexCount = static_cast<uint32>(Optimized.Indices.Num());
			DefaultSection.MaterialSlotIndex = 0;

			Optimized.Sections.Add(DefaultSection);
		}

		{
			FLoadStageTimer Timer{ "Mesh/BuildTangentSpace" };
			Optimized.BuildTangentSpace();
		}
		{
			FLoadStageTimer Timer{ "Mesh/OptimizeTriangleOrder" };
			Optimized.OptimizeTriangleOrderForVertexCache();
		}

		FLoadStageTimer BufferTimer{ "Mesh/CreateGPUBuffers" };
		TUniquePtr<FVertexBuffer> VB = RenderCommand::CreateStaticVertexBuffer(Optimized.Vertices.GetData(), sizeof(FVertex) * static_cast<uint32>(Optimized.Vertices.size()), sizeof(FVertex));
		TUniquePtr<FIndexBuffer> IB = RenderCommand::CreateStaticIndexBuffer(Optimized.Indices.GetData(), static_cast<uint32>(Optimized.Indices.size()));
		BufferTimer.Stop();
		if (VB == nullptr || IB == nullptr) return nullptr;

		UStaticMesh* Mesh = NewObject<UStaticMesh>();
		Mesh->MeshData = std::move(Optimized);

		// Vertex/Index GPU 업로드
		Mesh->VertexBuffer = std::move(VB);
		Mesh->IndexBuffer = std::move(IB);

		// 빈 슬롯이면 위에서 Default 슬롯을 넣었으므로 원본(MeshData)이 아니라 Mesh->MeshData를 쓴다
		FLoadStageTimer MaterialTimer{ "Mesh/BuildMaterials (includes texture loads)" };
		if (!UAssetManager::BuildMaterialsFromSlots(Mesh->MeshData.MaterialSlots, Mesh->Materials))
		{
			return nullptr;
		}
		MaterialTimer.Stop();

		{
			FLoadStageTimer Timer{ "Mesh/BuildTriangleBVH" };
			Mesh->MeshData.BuildTriangleBVH();
		}
		{
			FLoadStageTimer Timer{ "Mesh/BuildOBBTree" };
			Mesh->MeshData.BuildOBBTree();
		}
		{
			FLoadStageTimer Timer{ "Mesh/RebuildRenderData" };
			Mesh->RebuildRenderData();
		}

		return Mesh;
	}

	FString MakeAssetKey(const FString& Path)
	{
		return fs::relative(Path, FPaths::ProjectContentDir()).generic_string();
	}
}

UAssetManager& UAssetManager::Get()
{
	static UAssetManager* Instance = NewObject<UAssetManager>();
	return *Instance;
}

void UAssetManager::Init(const FAssetLoadProgress& OnProgress)
{
	{
		FLoadStageTimer Timer{ "Init/Defaults before scan" };
		FGeometryGenerator::CreateDefaultMeshDatas();
		// 머티리얼이 참조하므로 반드시 먼저 만든다
		Get().CreateDefaultTextures();
		Get().CreateDefaultMaterial();
	}
	{
		FLoadStageTimer Timer{ "Init/ScanAssets" };
		Get().ScanAssets(FPaths::ProjectContentDir(), OnProgress);
		// 엔진 리소스는 엔진 폴더에 있고 키는 "Engine/..."이다.
		Get().ScanAssets(FPaths::EngineResourcesDir(), OnProgress, FPaths::EngineResourcePrefix);
	}
	FLoadStageTimer DefaultsTimer{ "Init/Defaults after scan" };
	Get().CreateDefaultMeshes();
	Get().CreateBillboardMaterial();
	Get().CreateParticleMaterial();
	Get().CreateEditorArrowMaterial();
}

void UAssetManager::ScanAssets(const fs::path& AssetRoot, const FAssetLoadProgress& OnProgress, const FString& KeyPrefix)
{
	if (!fs::exists(AssetRoot))
	{
		HTR_LOG(Error, "Asset root not found: {}", AssetRoot.generic_string());
		return;
	}

	FLoadStageTimer EnumerateTimer{ "Scan/EnumerateFiles" };
	TArray<fs::path> Files;
	for (const fs::directory_entry& Entry : fs::recursive_directory_iterator(AssetRoot))
	{
		if (Entry.is_regular_file())
		{
			Files.Add(Entry.path());
		}
	}
	EnumerateTimer.Stop();

	const int32 Total = Files.Num();
	for (int32 i = 0; i < Total; ++i)
	{
		FString Key = fs::relative(Files[i], AssetRoot).generic_string();
		FString Path = Files[i].generic_string();
		if (!KeyPrefix.empty())
		{
			// 엔진 리소스는 경로도 "Engine/..." 그대로 둔다. 파일을 열 때 FPaths::ResolveEngineResourcePath로 바꾼다.
			// 이렇게 해야 로드 뒤 RegisterAsset이 같은 키로 등록하고, 씬에도 "Engine/..."으로 저장된다.
			Key = KeyPrefix + FPaths::ToUtf8(Files[i].lexically_relative(AssetRoot));
			Path = Key;
		}

		// 경로만 등록한다. 실제 로드는 처음 찾을 때 FindOrLoadAsset에서 한다.
		if (GetAssetTypeFromPath(Path) != EAssetType::None)
		{
			AssetPathMap.Add(Key, Path);
		}

		if (OnProgress)
		{
			FLoadStageTimer Timer{ "Scan/OnProgress (splash)" };
			OnProgress(i + 1, Total, Key);
		}
	}
}

void UAssetManager::LoadAsset(const FString& Key, const FString& Path) {
	// FBX Asset은 원본 .fbx 대신 Import로 저장한 .fbx.bin만 로드한다.
	// 원본 해석과 변경 여부 비교는 FFbxImporter::ImportToAssets에서만 수행하며,
	// 이 로드 경로는 원본 파일이나 FBX SDK 없이 저장된 데이터로 렌더 자원을 만든다.
	if (FFbxMeshBake::IsBakedPath(Path)) {
		FString Error;
		if (!LoadFbxMesh(Path, Error)) HTR_LOG(Error, "{}", Error);
		return;
	}

	switch (GetAssetTypeFromPath(Path)) {
	case EAssetType::Texture:
		LoadTexture(Path);
		break;
	case EAssetType::Font:
		LoadFontAtlas(Path, fs::path{ Path }.replace_extension(".png").string());
		break;
	case EAssetType::StaticMesh:
		LoadObjStaticMesh(Path);
		break;
	case EAssetType::Material:
		LoadMaterial(Path);
		break;
	default:
		break;
	}
}

URenderAsset* UAssetManager::FindOrLoadAsset(const FString& Path)
{
	// 렌더링 중에도 불리는 내장 에셋("DefaultMaterial" 등)은 키를 만들지 않고 바로 찾는다
	if (URenderAsset** Found = AssetMap.Find(Path))
	{
		return *Found;
	}

	const FString Key = MakeLookupKey(Path);
	if (URenderAsset** Found = AssetMap.Find(Key))
	{
		return *Found;
	}

	const FString* FoundSource = AssetPathMap.Find(Key);
	if (FoundSource == nullptr)
	{
		return nullptr;
	}
	const FString SourcePath = *FoundSource;

	const uint64 LoadStart = FPlatformTime::GetCycles64();
	LoadAsset(Key, SourcePath);
	const double LoadMs = FPlatformTime::ToMilliseconds64(FPlatformTime::GetCycles64() - LoadStart);
	FAssetLoadProfiler::AddFile(SourcePath, LoadMs);
	FAssetLoadProfiler::AddStage("Lazy/LoadAsset " + GetAssetExtension(SourcePath), LoadMs);

	URenderAsset** Loaded = AssetMap.Find(Key);
	if (Loaded == nullptr)
	{
		// 찾을 때마다 파일을 다시 읽지 않도록 등록을 지운다
		HTR_LOG(Warning, "Asset load failed: {}", SourcePath);
		AssetPathMap.Remove(Key);
		return nullptr;
	}
	return *Loaded;
}

URenderAsset* UAssetManager::FindLoadedAsset(const FString& Path)
{
	URenderAsset** Found = Get().AssetMap.Find(MakeLookupKey(Path));
	return Found ? *Found : nullptr;
}

void UAssetManager::RefreshAssetPaths(const fs::path& OldPath, const fs::path& NewPath)
{
	UAssetManager& Self = Get();
	const FString OldKey = MakeLookupKey(OldPath.generic_string());
	if (!OldKey.empty())
	{
		TArray<FString> Stale;
		for (const auto& [Key, Path] : Self.AssetPathMap)
		{
			if (Key == OldKey || Key.starts_with(OldKey + "/"))
				Stale.Add(Key);
		}
		for (const FString& Key : Stale)
			Self.AssetPathMap.Remove(Key);
	}

	// 이미 로드된 에셋은 새 키로 옮기고 경로 표기도 바꾼다. 씬을 저장할 때 GetPath()를 그대로 쓰기 때문이다.
	const FString NewKey = NewPath.empty() ? FString() : MakeLookupKey(NewPath.generic_string());
	if (!OldKey.empty() && !NewKey.empty())
	{
		// Key가 OldKey 자신이거나 그 아래면 NewKey로 바꾼 키, 아니면 빈 문자열
		auto MapKey = [&OldKey, &NewKey](const FString& Key) -> FString
		{
			if (Key == OldKey) return NewKey;
			if (Key.starts_with(OldKey + "/")) return NewKey + Key.substr(OldKey.size());
			return FString();
		};
		auto RekeyMap = [&MapKey](auto& Map, auto&& OnMoved)
		{
			TArray<std::pair<FString, FString>> Moves;
			for (const auto& [Key, Value] : Map)
			{
				FString Moved = MapKey(Key);
				if (!Moved.empty())
					Moves.Add({ Key, std::move(Moved) });
			}
			for (const auto& [From, To] : Moves)
			{
				auto Value = *Map.Find(From);
				Map.Remove(From);
				OnMoved(Value);
				Map.Add(To, Value);
			}
		};

		const FString ContentPrefix = FPaths::ProjectContentPath() + "/";
		RekeyMap(Self.AssetMap, [&](URenderAsset* Asset)
		{
			if (!Asset) return;
			// 원래 표기("Content/Models/a.png" 또는 "Models/a.png")를 지킨다
			const FString& Path = Asset->GetPath();
			const bool bContentForm = Path.starts_with(ContentPrefix);
			const FString Moved = MapKey(bContentForm ? Path.substr(ContentPrefix.size()) : Path);
			if (!Moved.empty())
				Asset->SetPath(bContentForm ? ContentPrefix + Moved : Moved);
		});
		auto NoOp = [](auto*) {};
		RekeyMap(Self.AnimSequenceMap, NoOp);
		RekeyMap(Self.SkeletonMap, [&MapKey](USkeleton* Skeleton)
		{
			const FString Moved = MapKey(Skeleton->GetAssetPath());
			if (!Moved.empty())
				Skeleton->SetAssetPath(Moved);
		});
		RekeyMap(Self.BlendSpaceMap, NoOp);
		RekeyMap(Self.BlendSpace2DMap, NoOp);
		RekeyMap(Self.ParticleSystemMap, NoOp);
	}

	std::error_code Error;
	if (NewPath.empty() || !fs::exists(NewPath, Error))
		return;

	auto Register = [&Self](const fs::path& File)
	{
		const FString Path = File.generic_string();
		const FString Key = MakeLookupKey(Path);
		if (GetAssetTypeFromPath(Path) != EAssetType::None && !Self.AssetMap.Contains(Key))
			Self.AssetPathMap.Add(Key, Path);
	};
	if (fs::is_directory(NewPath, Error))
	{
		for (fs::recursive_directory_iterator It(NewPath, Error), End; !Error && It != End; It.increment(Error))
		{
			std::error_code TypeError;
			if (It->is_regular_file(TypeError))
				Register(It->path());
		}
	}
	else
	{
		Register(NewPath);
	}
}

EAssetType UAssetManager::GetUnloadedAssetType(const FString& Path)
{
	const FString Key = MakeLookupKey(Path);
	if (Get().AssetMap.Contains(Key) || !Get().AssetPathMap.Contains(Key))
	{
		return EAssetType::None;
	}
	return GetAssetTypeFromPath(Key);
}

TArray<FString> UAssetManager::GetUnloadedAssetPaths(EAssetType Type)
{
	TArray<FString> Paths;
	for (const auto& [Key, Path] : Get().AssetPathMap)
	{
		if (GetAssetTypeFromPath(Key) == Type && !Get().AssetMap.Contains(Key))
		{
			Paths.Add(Path);
		}
	}
	return Paths;
}

void UAssetManager::CreateDefaultTextures() {
	// 텍스처가 지정되지 않은 머티리얼이 검게 나오지 않도록 하는 1x1 흰색 텍스처.
	// 셰이더에서 곱해도 결과가 변하지 않으므로 "텍스처 없음"의 기본값으로 쓴다.
	const uint32 WhitePixel{ 0xFFFFFFFF };

	FTextureDesc Desc{};
	Desc.Width = 1;
	Desc.Height = 1;
	Desc.Format = ETextureFormat::R8G8B8A8_UNorm;
	Desc.Usage = ETextureUsage::Immutable;
	Desc.BindFlags = ETextureBindFlags::ShaderResource;

	TUniquePtr<FTexture2D> Resource{ RenderCommand::CreateTexture2D(Desc, &WhitePixel) };
	if (!Resource) {
		return;
	}

	UTexture2D* WhiteTexture{ NewObject<UTexture2D>() };
	WhiteTexture->SetResource(std::move(Resource));
	WhiteTexture->SetPath("WhiteTexture");

	AssetMap["WhiteTexture"] = WhiteTexture;

	const FVector4 NormalPixel{ 0.5f, 0.5f, 1.0f, 1.0f };
	Desc.Format = ETextureFormat::R32G32B32A32_Float;
	TUniquePtr<FTexture2D> NormalResource{ RenderCommand::CreateTexture2D(Desc, &NormalPixel) };
	if (!NormalResource) {
		return;
	}

	UTexture2D* FlatNormalTexture{ NewObject<UTexture2D>() };
	FlatNormalTexture->SetResource(std::move(NormalResource));
	FlatNormalTexture->SetPath("FlatNormalTexture");
	AssetMap["FlatNormalTexture"] = FlatNormalTexture;

	// 차량 테일라이트 리본용 HDR 크림슨 레드 글로우 텍스처 (U=꼬리→머리, V=폭)
	{
		constexpr uint32 Width = 64;
		constexpr uint32 Height = 128;
		std::vector<FVector4> Pixels(Width * Height);
		auto SmoothStep = [](float Edge0, float Edge1, float X) -> float
		{
			const float T = std::clamp((X - Edge0) / (Edge1 - Edge0), 0.0f, 1.0f);
			return T * T * (3.0f - 2.0f * T);
		};

		for (uint32 Y = 0; Y < Height; ++Y)
		{
			const float V = (static_cast<float>(Y) + 0.5f) / static_cast<float>(Height);
			const float Dist = std::abs(V - 0.5f) * 2.0f; // 0 = 중심 코어, 1 = 가장자리

			const float Core = std::exp(-std::pow(Dist / 0.28f, 2.2f));
			const float MidGlow = std::exp(-std::pow(Dist / 0.56f, 2.0f));
			const float OuterGlow = std::exp(-std::pow(Dist / 0.85f, 2.0f));
			const float EdgeFade = 1.0f - SmoothStep(0.76f, 1.0f, Dist);
			// 이니셜D 스타일: 선명하고 굵은 진홍색 코어 + 부드러운 붉은 외곽 글로우
			const float BroadCore = 1.0f - SmoothStep(0.18f, 0.52f, Dist);
			const float CrossAlpha = std::clamp((0.68f * BroadCore + 0.28f * MidGlow + 0.18f * OuterGlow) * EdgeFade, 0.0f, 0.95f);

			for (uint32 X = 0; X < Width; ++X)
			{
				const float U = (static_cast<float>(X) + 0.5f) / static_cast<float>(Width); // 0 = 꼬리, 1 = 머리(테일라이트)
				const float TailFade = SmoothStep(0.0f, 0.30f, U);
				const float HeadFade = SmoothStep(0.0f, 0.05f, 1.0f - U); // 머리 끝 직각 절단면 방지
				const float HeadBoost = 1.0f + 0.45f * SmoothStep(0.65f, 1.0f, U);

				// 분홍/보라 기운을 뺀 강렬하고 깊은 순수 크림슨 레드
				const float R = (0.90f * OuterGlow + 1.45f * MidGlow + 2.10f * BroadCore) * HeadBoost;
				const float G = (0.002f * OuterGlow + 0.006f * MidGlow + 0.018f * BroadCore) * HeadBoost;
				const float B = (0.003f * OuterGlow + 0.008f * MidGlow + 0.022f * BroadCore) * HeadBoost;
				const float A = CrossAlpha * TailFade * HeadFade;

				Pixels[Y * Width + X] = FVector4(R, G, B, A);
			}
		}

		FTextureDesc RibbonDesc{};
		RibbonDesc.Width = Width;
		RibbonDesc.Height = Height;
		RibbonDesc.Format = ETextureFormat::R32G32B32A32_Float;
		RibbonDesc.Usage = ETextureUsage::Immutable;
		RibbonDesc.BindFlags = ETextureBindFlags::ShaderResource;

		if (TUniquePtr<FTexture2D> RibbonResource = RenderCommand::CreateTexture2D(RibbonDesc, Pixels.data()))
		{
			UTexture2D* RibbonTexture = NewObject<UTexture2D>();
			RibbonTexture->SetResource(std::move(RibbonResource));
			RegisterAsset("VehicleTailRibbonTexture", RibbonTexture);
		}
	}
}

void UAssetManager::CreateDefaultMeshes()
{
	// 메시 데이터 업로드
	FStaticMeshData* CubeData = FGeometryGenerator::GetMeshData("Cube");
	RegisterAsset("Cube", CreateStaticMesh(CubeData));

	FStaticMeshData* ConeData = FGeometryGenerator::GetMeshData("Cone");
	RegisterAsset("Cone", CreateStaticMesh(ConeData));

	FStaticMeshData* SphereData = FGeometryGenerator::GetMeshData("Sphere");
	RegisterAsset("Sphere", CreateStaticMesh(SphereData));

	FStaticMeshData* CylinderData = FGeometryGenerator::GetMeshData("Cylinder");
	RegisterAsset("Cylinder", CreateStaticMesh(CylinderData));

	FStaticMeshData* PlaneData = FGeometryGenerator::GetMeshData("Plane");
	RegisterAsset("Plane", CreateStaticMesh(PlaneData));

	FStaticMeshData* ArrowMeshData = FGeometryGenerator::GetMeshData("Arrow");
	RegisterAsset("Arrow", CreateStaticMesh(ArrowMeshData));

	FStaticMeshData* RingMeshData = FGeometryGenerator::GetMeshData("Ring");
	RegisterAsset("Ring", CreateStaticMesh(RingMeshData));

	FStaticMeshData* ScaleBarData = FGeometryGenerator::GetMeshData("ScaleBar");
	RegisterAsset("ScaleBar", CreateStaticMesh(ScaleBarData));

	FStaticMeshData* GizmoSphereData = FGeometryGenerator::GetMeshData("GizmoSphere");
	RegisterAsset("GizmoSphere", CreateStaticMesh(GizmoSphereData));

	for (const char* GizmoMeshName : { "GizmoArrow", "GizmoScaleHandle", "GizmoRing", "GizmoScreenRing",
		"GizmoCenterSphere", "GizmoCenterCube", "GizmoDisc", "GizmoQuad",
		"UnitSphere", "PhysicsHemisphere", "PhysicsCylinder", "PhysicsFan" })
	{
		RegisterAsset(GizmoMeshName, CreateStaticMesh(FGeometryGenerator::GetMeshData(GizmoMeshName)));
	}

	const FParticleVertex Vertices[] =
	{
		{ FVector(0.0f, -0.5f,  0.5f), FVector2(0.0f, 0.0f) },
		{ FVector(0.0f, 0.5f,  0.5f), FVector2(1.0f, 0.0f) },
		{ FVector(0.0f, 0.5f, -0.5f), FVector2(1.0f, 1.0f) },
		{ FVector(0.0f, -0.5f, -0.5f), FVector2(0.0f, 1.0f) }
	};

	const uint32 Indices[] =
	{
		0, 1, 2,
		0, 2, 3
	};

	UStaticMesh* Mesh = NewObject<UStaticMesh>();
	Mesh->VertexBuffer = RenderCommand::CreateStaticVertexBuffer(
		Vertices,
		sizeof(Vertices), sizeof(FParticleVertex));
	Mesh->IndexBuffer = RenderCommand::CreateStaticIndexBuffer(
		Indices,
		ARRAYSIZE(Indices));

	FVertex Vertex{};
	Vertex.Position = FVector(0.0f, -0.5f, 0.5f);
	Mesh->MeshData.Vertices.Add(Vertex);
	Vertex.Position = FVector(0.0f, 0.5f, 0.5f);
	Mesh->MeshData.Vertices.Add(Vertex);
	Vertex.Position = FVector(0.0f, 0.5f, -0.5f);
	Mesh->MeshData.Vertices.Add(Vertex);
	Vertex.Position = FVector(0.0f, -0.5f, -0.5f);
	Mesh->MeshData.Vertices.Add(Vertex);

	Mesh->MeshData.Indices = { 0, 1, 2, 0, 2, 3, 0,2,1, 0,3,2 };

	Mesh->MeshData.AABB.Min = FVector(-0.001f, -0.5, -0.5);
	Mesh->MeshData.AABB.Max = FVector(0.001f, 0.5, 0.5);
	Mesh->RebuildRenderData();

	RegisterAsset("ParticleQuad", Mesh);
}

void UAssetManager::CreateDefaultMaterial() {
	UMaterial* DefaultMat{ NewObject<UMaterial>() };
	DefaultMat->Shader = FRenderResourceManager::GetShaderProgram(HITORI_ENGINE_SHADER("UberLit.hlsl"));
	DefaultMat->Textures.Add(GetAssetByPath<UTexture2D>("WhiteTexture"));
	DefaultMat->Textures.Add(GetAssetByPath<UTexture2D>("FlatNormalTexture"));
	DefaultMat->ParamLayout = EMaterialParamLayout::StaticMesh;
	DefaultMat->ParamBuffer = RenderCommand::CreateConstantBuffer(sizeof(FStaticMeshMaterialParams));
	RegisterAsset("DefaultMaterial", DefaultMat);
}

void UAssetManager::CreateBillboardMaterial()
{
	UMaterial* BillboardMat = NewObject<UMaterial>();
	BillboardMat->PSOType = EPSOType::Billboard;
	BillboardMat->Textures.Add(GetAssetByPath<UTexture2D>("WhiteTexture"));
	BillboardMat->BlendState = EBlendState::AlphaBlend;
	// 셰이더가 투명한 픽셀을 clip하므로 깊이를 쓴다 (에디터 그리드가 아이콘 위로 그려지지 않게).
	BillboardMat->DepthStencilState = EDepthStencilState::Default;
	BillboardMat->SamplerState = ESamplerState::LinearClamp;
	BillboardMat->ParamLayout = EMaterialParamLayout::ParticleSubUV;
	RegisterAsset("BillboardMaterial", BillboardMat);
}

void UAssetManager::CreateParticleMaterial()
{
	UMaterial* ParticleMat = NewObject<UMaterial>();
	ParticleMat->PSOType = EPSOType::Particle_AlphaBlend;
	ParticleMat->Shader = FRenderResourceManager::GetShaderProgram(HITORI_ENGINE_SHADER("ParticleSubUVShader.hlsl"));
	ParticleMat->Textures.Add(GetAssetByPath<UTexture2D>("Engine/SubUV/StarParticle.png"));
	ParticleMat->BlendState = EBlendState::AlphaBlend;
	ParticleMat->DepthStencilState = EDepthStencilState::ReadOnly;
	ParticleMat->ParamLayout = EMaterialParamLayout::ParticleSubUV;
	ParticleMat->ParamBuffer = RenderCommand::CreateConstantBuffer(256);
	RegisterAsset("SubUVMaterial", ParticleMat);
}

void UAssetManager::CreateEditorArrowMaterial() {
	UMaterialInterface* BaseMaterial{ GetAssetByPath<UMaterialInterface>("DefaultMaterial") };
	UMaterialInstanceDynamic* ArrowMaterial{ UMaterialInstanceDynamic::Create(BaseMaterial) };
	ArrowMaterial->SetVectorParameterValue("BaseColor", FVector4{ 1.0f, 1.0f, 1.0f, 1.0f });
	// UE 라이트 방향 화살표처럼 조명을 받지 않는다 (빛 반대쪽에서 봐도 검게 되지 않게)
	FMaterialInstanceBasePropertyOverrides ArrowOverrides;
	ArrowOverrides.bOverride_ShadingModel = true;
	ArrowOverrides.ShadingModel = EMaterialShadingModel::Unlit;
	ArrowMaterial->SetBasePropertyOverrides(ArrowOverrides);
	RegisterAsset("EditorArrowMaterial", ArrowMaterial);
}

void UAssetManager::Shutdown()
{
	Get().AssetMap.Empty();
	Get().SoundMap.Empty();
	Get().AnimSequenceMap.Empty();
	Get().SkeletonMap.Empty();
	Get().BlendSpaceMap.Empty();
	Get().BlendSpace2DMap.Empty();
}


void UAssetManager::RegisterAsset(const FString& Key, URenderAsset* Asset)
{
	// 경로 표기는 씬 저장 형식이 바뀌지 않도록 받은 그대로 둔다
	Asset->SetPath(Key);
	AssetMap[MakeLookupKey(Key)] = Asset;
}

UTexture2D* UAssetManager::LoadTexture(const FString& InPath, bool GenerateMips) {
	const FString Key = MakeLookupKey(InPath);
	if (URenderAsset** Found{ AssetMap.Find(Key) }) {
		return Cast<UTexture2D>(*Found);
	}

	FLoadStageTimer DecodeTimer{ "Texture/Decode" };
	const FImageData Data = ImageLoader::LoadAuto(FPaths::ResolveEngineResourcePath(InPath));
	DecodeTimer.Stop();
	if (!Data.IsValid())
	{
		return nullptr;
	}

	const bool bUseDDSLevels = Data.MipRowPitches.Num() > 0;
	// BC 압축 DDS와 HDR 파노라마는 GPU mip 생성 대상에서 제외한다.
	const bool bGenerateGPUmips = GenerateMips && !bUseDDSLevels && Data.BytesPerPixel != 0 &&
		Data.Format != DXGI_FORMAT_R32G32B32A32_FLOAT;

	FTextureDesc Desc{};
	Desc.Width = Data.Width;
	Desc.Height = Data.Height;
	Desc.MipLevels = bGenerateGPUmips ? 0 : Data.MipLevels;
	Desc.Usage = bGenerateGPUmips ? ETextureUsage::Default : ETextureUsage::Immutable;
	Desc.BindFlags = ETextureBindFlags::ShaderResource |
		(bGenerateGPUmips ? ETextureBindFlags::RenderTarget : ETextureBindFlags::None);
	Desc.bGenerateMips = bGenerateGPUmips;

	FLoadStageTimer CreateTimer{ "Texture/CreateTexture2D" };
	TUniquePtr<FTexture2D> Resource = RenderCommand::CreateTexture2D(Desc, Data);
	CreateTimer.Stop();

	if (!Resource || !Resource->GetSRV()) {
		return nullptr;
	}

	UTexture2D* Asset{ NewObject<UTexture2D>() };
	Asset->SetResource(std::move(Resource));
	RegisterAsset(InPath, Asset);

	return Asset;
}

UFont* UAssetManager::LoadFontAtlas(const FString& JsonPath, const FString& AtlasTexturePath)
{
	UFont* Font = NewObject<UFont>();

	if (!Font->LoadFontAtlasJson(FPaths::ResolveEngineResourcePath(JsonPath)))
	{
		return nullptr;
	}

	Font->AtlasTexture = LoadTexture(AtlasTexturePath, false);
	if (!Font->AtlasTexture)
	{
		return nullptr;
	}

	RegisterAsset(JsonPath, Font);
	return Font;
}

USoundWave* UAssetManager::LoadSound(const FString& Path)
{
	if (USoundWave** Found = SoundMap.Find(Path)) return *Found;

	USoundWave* Wave = NewObject<USoundWave>();
	if (!Wave->LoadFromFile(Path))
	{
		// 실패한 객체는 텍스처 로드 실패 때와 같은 방식으로 정리
		return nullptr;
	}
	SoundMap[Path] = Wave;
	return Wave;
}

UStaticMesh* UAssetManager::LoadObjStaticMesh(const FString& Path)
{
	const FString Key = MakeAssetKey(Path);
	// GetAssetByPath는 여기로 다시 들어오므로 쓰지 않는다
	if (URenderAsset* Cached = FindLoadedAsset(Key))
	{
		return Cast<UStaticMesh>(Cached);
	}

	FLoadStageTimer ReadTimer{ "Mesh/ReadBakedOrCook" };
	TUniquePtr<FStaticMeshData> Data = FObjImporter::LoadStaticMeshData(Path);
	ReadTimer.Stop();
	UStaticMesh* Mesh = CreateStaticMesh(Data.get());   // Data가 nullptr이면 nullptr 반환
	if (!Mesh)
	{
		return nullptr;
	}

	Get().RegisterAsset(Key, Mesh);
	return Mesh;
}

URenderAsset* UAssetManager::LoadFbxMesh(const FString& Path, FString& OutError)
{
	OutError.clear();
	const FString Key = MakeAssetKey(Path);
	// GetAssetByPath는 여기로 다시 들어오므로 쓰지 않는다
	if (URenderAsset* Cached = FindLoadedAsset(Key)) return Cached;
	FFbxBakedMesh Data;
	if (!FFbxMeshBake::IsBakedPath(Path) || !FFbxMeshBake::Read(Path, Data, OutError))
	{
		if (OutError.empty()) OutError = "FBX binary: expected .fbx.bin: " + Path;
		return nullptr;
	}
	URenderAsset* Asset = nullptr;
	if (Data.Kind == EFbxMeshKind::Static) Asset = CreateStaticMesh(&Data.StaticMesh);
	else
	{
		auto* Mesh = NewObject<USkeletalMesh>();
		if (!Mesh->Build(std::move(Data.SkeletalMesh), OutError)) return nullptr;
		Mesh->SetPath(Key);
		Mesh->ResolveSkeleton();
		Asset = Mesh;
	}
	if (!Asset) { OutError = "FBX binary: mesh resource creation failed: " + Path; return nullptr; }
	Get().RegisterAsset(Key, Asset);
	return Asset;
}

UAnimSequence* UAssetManager::LoadAnimSequence(const FString& Path)
{
	const FString Key = MakeLookupKey(Path);
	if (UAnimSequence** Found = Get().AnimSequenceMap.Find(Key))
	{
		return *Found;
	}

	const FString FilePath = FAssetUtils::ResolveAssetFilePath(Path);
	UAnimSequence* Sequence = NewObject<UAnimSequence>();
	FString Error;
	if (!AnimSequenceFile::Read(std::filesystem::path(FilePath.empty() ? Path : FilePath), *Sequence, Error))
	{
		HTR_LOG(Warning, "Failed to load animation sequence: {} ({})", Path, Error);
		delete Sequence;    // 캐시에 넣지 않은 객체는 아무도 지우지 않으므로 여기서 지운다
		return nullptr;
	}

	Get().AnimSequenceMap[Key] = Sequence;
	return Sequence;
}

USkeleton* UAssetManager::LoadSkeleton(const FString& Path)
{
	// 절대 경로로 불러도 같은 객체를 돌려준다
	const FString Key = FAssetUtils::GetAssetKey(Path);
	if (USkeleton** Found = Get().SkeletonMap.Find(Key))
	{
		return *Found;
	}

	const FString FilePath = FAssetUtils::ResolveAssetFilePath(Path);
	USkeleton* Skeleton = NewObject<USkeleton>();
	FString Error;
	if (!SkeletonFile::Read(FPaths::FromUtf8(FilePath.empty() ? Path : FilePath), *Skeleton, Error))
	{
		HTR_LOG(Warning, "Failed to load skeleton: {} ({})", Path, Error);
		delete Skeleton;
		return nullptr;
	}

	Get().SkeletonMap[Key] = Skeleton;
	return Skeleton;
}

void UAssetManager::RelinkSkeletons()
{
	for (const auto& [Key, Asset] : Get().AssetMap)
	{
		if (USkeletalMesh* Mesh = Cast<USkeletalMesh>(Asset))
			Mesh->ResolveSkeleton();
	}
	for (const auto& [Key, Sequence] : Get().AnimSequenceMap)
	{
		Sequence->ResolveSkeleton();
	}
}

bool UAssetManager::ReorientStaticMesh(UStaticMesh& Mesh, const std::function<FVector(const FVector&)>& Rotate)
{
	if (Mesh.GetLODCount() > 1 || Mesh.MeshData.Vertices.IsEmpty())
		return false;   // LOD가 이미 옛 방향으로 만들어졌으면 서로 어긋난다

	FStaticMeshData& Data = Mesh.MeshData;
	FBox Bounds{ FVector(FLT_MAX, FLT_MAX, FLT_MAX), FVector(-FLT_MAX, -FLT_MAX, -FLT_MAX) };
	for (FVertex& Vertex : Data.Vertices)
	{
		Vertex.Position = Rotate(Vertex.Position);
		Vertex.Normal = Rotate(Vertex.Normal);
		Bounds.Min = FVector(std::min(Bounds.Min.X, Vertex.Position.X), std::min(Bounds.Min.Y, Vertex.Position.Y), std::min(Bounds.Min.Z, Vertex.Position.Z));
		Bounds.Max = FVector(std::max(Bounds.Max.X, Vertex.Position.X), std::max(Bounds.Max.Y, Vertex.Position.Y), std::max(Bounds.Max.Z, Vertex.Position.Z));
	}
	Data.AABB = Bounds;
	Data.BuildTangentSpace();

	// 인덱스는 그대로다 (회전은 삼각형 감기 방향을 바꾸지 않는다). 정점 버퍼만 다시 올린다.
	TUniquePtr<FVertexBuffer> VB = RenderCommand::CreateStaticVertexBuffer(Data.Vertices.GetData(),
		sizeof(FVertex) * static_cast<uint32>(Data.Vertices.Num()), sizeof(FVertex));
	if (!VB)
		return false;
	Mesh.VertexBuffer = std::move(VB);

	Data.BuildTriangleBVH();   // 피킹용 삼각형 BVH도 새 좌표로
	Data.BuildOBBTree();
	return true;
}

void UAssetManager::ForEachObjStaticMesh(const std::function<void(const FString& Key, UStaticMesh& Mesh)>& Func)
{
	for (const FString& Path : GetUnloadedAssetPaths(EAssetType::StaticMesh))
	{
		if (!FFbxMeshBake::IsBakedPath(Path))
		{
			GetAssetByPath<UStaticMesh>(Path);
		}
	}

	for (auto& [Key, Asset] : Get().AssetMap)
	{
		if (!Asset || !Asset->IsA<UStaticMesh>() || !fs::path(Key).extension().string().ends_with(".obj"))
			continue;
		Func(Key, *Cast<UStaticMesh>(Asset));
	}
}

FLODGenerateResult UAssetManager::GenerateStaticMeshLODs(UStaticMesh& Mesh, const FLODGenerateRequest& Request)
{
	TArray<FStaticMeshData> Generated;
	FLODGenerateResult Result = FStaticMeshLODGenerator::Generate(Mesh.GetMeshData(), Generated);

	if (!Result.bSuccess) return Result;

	if (!(Request.ScreenThresholds[0] >
		Request.ScreenThresholds[1] &&
		Request.ScreenThresholds[1] >
		Request.ScreenThresholds[2] &&
		Request.ScreenThresholds[2] > 0.0f))
	{
		Result.bSuccess = false;
		Result.FailureReason = "Screen thresholds must descend";
		return Result;
	}

	TArray<FStaticMeshLODResource> NewResources;

	for (FStaticMeshData& Data : Generated)
	{
		FStaticMeshLODResource Resource;
		Resource.Data = std::move(Data);

		Resource.Data.BuildTangentSpace();
		Resource.Data.OptimizeTriangleOrderForVertexCache();

		Resource.VertexBuffer = RenderCommand::CreateStaticVertexBuffer(
			Resource.Data.Vertices.GetData(),
			sizeof(FVertex) *
			static_cast<uint32>(Resource.Data.Vertices.Num()),
			sizeof(FVertex));

		Resource.IndexBuffer = RenderCommand::CreateStaticIndexBuffer(
			Resource.Data.Indices.GetData(),
			static_cast<uint32>(Resource.Data.Indices.Num()));

		if (!Resource.VertexBuffer || !Resource.IndexBuffer)
		{
			Result.bSuccess = false;
			Result.FailureReason = "LOD GPU buffer creation failed";
			return Result;
		}

		NewResources.Add(std::move(Resource));
	}

	// bSaveToAsset이면 이 지점에서 파일 저장.
	// 저장 실패 시 기존 Mesh.AdditionalLODs는 그대로 둔다.

	Mesh.AdditionalLODs = std::move(NewResources);
	Mesh.ScreenThresholds = Request.ScreenThresholds;
	Mesh.RebuildRenderData();
	return Result;
}

namespace
{
	template<typename TSlot>
	bool BuildMaterialsFromSlotsImpl(const TArray<TSlot>& Slots, TArray<UMaterialInterface*>& OutMaterials)
	{
		// MaterialSlots를 실제 UMaterial로 변환
		UMaterialInterface* DefaultMaterial = UAssetManager::GetAssetByPath<UMaterialInterface>("DefaultMaterial");
		if (!DefaultMaterial)
		{
			return false;
		}

		for (const TSlot& Slot : Slots)
		{
			// 메시 슬롯마다 DefaultMaterial의 인스턴스를 만들고 임포트한 색·텍스처를 파라미터로 덮어쓴다
			UMaterialInstanceDynamic* Material = UMaterialInstanceDynamic::Create(DefaultMaterial);
			if (!Material)
			{
				return false;
			}
			Material->SetVectorParameterValue("BaseColor", Slot.BaseColor);
			// 예전 동작 그대로: 알파가 있으면 블렌드 상태만 바꾼다 (PSO는 불투명 유지, 렌더 상태 직접 수정)
			if (Material->BaseColor.W < 1.0f)
			{
				Material->BlendState = EBlendState::AlphaBlend;
				Material->DepthStencilState = EDepthStencilState::ReadOnly;
			}

			if (!Slot.DiffuseTexturePath.empty())
			{
				UTexture2D* Texture = UAssetManager::Get().LoadTexture(Slot.DiffuseTexturePath);

				if (Texture)
				{
					Material->SetTextureParameterValue("BaseColorTexture", Texture);
				}
			}

			if (!Slot.NormalTexturePath.empty())
			{
				if (UTexture2D* NormalTexture = UAssetManager::Get().LoadTexture(Slot.NormalTexturePath))
				{
					Material->SetTextureParameterValue("NormalTexture", NormalTexture);
				}
			}

			OutMaterials.Add(Material);
		}
		return true;
	}

}

bool UAssetManager::BuildMaterialsFromSlots(const TArray<FStaticMaterialSlot>& Slots, TArray<UMaterialInterface*>& OutMaterials)
{
	return BuildMaterialsFromSlotsImpl(Slots, OutMaterials);
}

bool UAssetManager::BuildMaterialsFromSlots(const TArray<FSkeletalMaterialSlot>& Slots, TArray<UMaterialInterface*>& OutMaterials)
{
	return BuildMaterialsFromSlotsImpl(Slots, OutMaterials);
}

UBlendSpace1D* UAssetManager::LoadBlendSpace(const FString& Path)
{
	const FString Key = MakeLookupKey(Path);
	if (UBlendSpace1D** Found = Get().BlendSpaceMap.Find(Key))
	{
		return *Found;
	}

	const FString FilePath = FAssetUtils::ResolveAssetFilePath(Path);
	UBlendSpace1D* BlendSpace = NewObject<UBlendSpace1D>();

	FString Error;
	if (!BlendSpaceFile::Read(std::filesystem::path(FilePath.empty() ? Path : FilePath), *BlendSpace, Error))
	{
		HTR_LOG(Warning, "Failed to load BlendSpace: {} ({})", Path, Error);
		delete BlendSpace;
		return nullptr;
	}

	Get().BlendSpaceMap[Key] = BlendSpace;
	return BlendSpace;
}

UBlendSpace2D* UAssetManager::LoadBlendSpace2D(const FString& Path)
{
	const FString Key = MakeLookupKey(Path);
	if (UBlendSpace2D** Found = Get().BlendSpace2DMap.Find(Key))
	{
		return *Found;
	}

	const FString FilePath = FAssetUtils::ResolveAssetFilePath(Path);
	UBlendSpace2D* BlendSpace = BlendSpaceFile::IsAimOffsetPath(Path)
		? NewObject<UAimOffsetBlendSpace>()
		: NewObject<UBlendSpace2D>();

	FString Error;
	if (!BlendSpaceFile::Read(std::filesystem::path(FilePath.empty() ? Path : FilePath), *BlendSpace, Error))
	{
		HTR_LOG(Warning, "Failed to load BlendSpace 2D: {} ({})", Path, Error);
		delete BlendSpace;
		return nullptr;
	}

	Get().BlendSpace2DMap[Key] = BlendSpace;
	return BlendSpace;
}

UParticleSystem* UAssetManager::LoadParticleSystem(const FString& Path)
{
	const FString& Key = MakeLookupKey(Path);
	if (UParticleSystem** Found = Get().ParticleSystemMap.Find(Key))
	{
		return *Found;
	}

	const FString FilePath = FAssetUtils::ResolveAssetFilePath(Path);
	UParticleSystem* System = NewObject<UParticleSystem>();

	FString Error;
	if (!ParticleSystemFile::Read(std::filesystem::path(FilePath.empty() ? Path : FilePath), *System, Error))
	{
		HTR_LOG(Warning, "Failed to load ParticleSystem: {} ({})", Path, Error);
		System->DeleteEmitters();   // 소멸자는 자식을 지우지 않는다
		delete System;
		return nullptr;
	}

	Get().ParticleSystemMap.FindOrAdd(Key) = System;
	return System;
}

FString UAssetManager::FindParticleSystemPath(const UParticleSystem* System)
{
	if (!System) return FString();
	for (const auto& [Key, Loaded] : Get().ParticleSystemMap)
	{
		if (Loaded == System) return Key;
	}
	return FString();
}

UMaterialInterface* UAssetManager::LoadMaterial(const FString& Path)
{
	const FString Key = MakeLookupKey(Path);
	if (URenderAsset** Found = AssetMap.Find(Key))
	{
		return Cast<UMaterialInterface>(*Found);
	}

	// 인스턴스의 부모를 읽다가 같은 파일로 돌아오는 고리를 막는다
	static TArray<FString> LoadingKeys;
	if (LoadingKeys.Find(Key) != INDEX_NONE)
	{
		HTR_LOG(Warning, "Failed to load material: {} (circular parent reference)", Path);
		return nullptr;
	}

	const FString FilePath = FAssetUtils::ResolveAssetFilePath(Path);
	const std::filesystem::path DiskPath(FPaths::FromUtf8(FilePath.empty() ? Path : FilePath));

	FString Error;
	TArray<uint8> Bytes;
	if (!MaterialFile::ReadBytes(DiskPath, Bytes, Error))
	{
		HTR_LOG(Warning, "Failed to load material: {} ({})", Path, Error);
		return nullptr;
	}

	LoadingKeys.Add(Key);
	UMaterialInterface* Result = nullptr;
	if (MaterialFile::PeekClass(Bytes) == MaterialFile::EFileClass::MaterialInstanceConstant)
	{
		// 부모 + 덮어쓴 값만 들어 있다. Serialize가 부모를 찾아 렌더 상태를 만든다
		UMaterialInstanceConstant* Instance = NewObject<UMaterialInstanceConstant>();
		if (MaterialFile::LoadFromBytes(Bytes, *Instance, Error))
			Result = Instance;
		else
			delete Instance;
	}
	else
	{
		// DefaultMaterial과 같은 기본값으로 만든 뒤 파일 값으로 덮는다
		UMaterial* Material = NewObject<UMaterial>();
		Material->Shader = FRenderResourceManager::GetShaderProgram(HITORI_ENGINE_SHADER("UberLit.hlsl"));
		Material->ParamLayout = EMaterialParamLayout::StaticMesh;
		Material->ParamBuffer = RenderCommand::CreateConstantBuffer(sizeof(FStaticMeshMaterialParams));

		if (MaterialFile::LoadFromBytes(Bytes, *Material, Error))
		{
			// 비어 있는 색/노멀 칸은 DefaultMaterial처럼 흰색/평평한 노멀로 채운다
			if (!Material->GetTexture(0))
				Material->SetTexture(0, GetAssetByPath<UTexture2D>("WhiteTexture"));
			if (!Material->GetTexture(1))
				Material->SetTexture(1, GetAssetByPath<UTexture2D>("FlatNormalTexture"));
			Result = Material;
		}
		else
		{
			delete Material;
		}
	}
	LoadingKeys.RemoveLast();   // 재귀라 마지막에 넣은 것이 이 키다

	if (!Result)
	{
		HTR_LOG(Warning, "Failed to load material: {} ({})", Path, Error);
		return nullptr;
	}

	RegisterAsset(Path, Result);
	return Result;
}

bool UAssetManager::SaveMaterial(UMaterialInterface& Material, const FString& Path, FString& OutError)
{
	const FString FilePath = FAssetUtils::ResolveAssetFilePath(Path);
	return MaterialFile::Write(std::filesystem::path(FPaths::FromUtf8(FilePath.empty() ? Path : FilePath)), Material, OutError);
}
