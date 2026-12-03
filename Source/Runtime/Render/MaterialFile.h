#pragma once

#include <filesystem>

#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "Core/Types.h"

class UMaterialInterface;

// .mat JSON 머티리얼 에셋 파일 입출력.
// 같은 확장자에 UMaterial과 UMaterialInstanceConstant가 함께 들어간다. "MaterialClass" 필드로 나눈다 (없으면 Material)
namespace MaterialFile
{
	enum class EFileClass : uint8
	{
		Material,
		MaterialInstanceConstant
	};

	bool SaveToBytes(UMaterialInterface& Material, TArray<uint8>& OutBytes, FString& OutError);
	bool LoadFromBytes(const TArray<uint8>& Bytes, UMaterialInterface& Material, FString& OutError);

	bool ReadBytes(const std::filesystem::path& Path, TArray<uint8>& OutBytes, FString& OutError);
	// 객체를 만들기 전에 파일이 어떤 클래스인지 본다
	EFileClass PeekClass(const TArray<uint8>& Bytes);

	bool Read(const std::filesystem::path& Path, UMaterialInterface& Material, FString& OutError);
	bool Write(const std::filesystem::path& Path, UMaterialInterface& Material, FString& OutError);

	bool IsMaterialPath(const FString& Path);
}
