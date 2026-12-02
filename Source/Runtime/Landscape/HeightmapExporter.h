// Source/Runtime/Landscape/HeightmapExporter.h   (담당: B, Landscape 모드 저장)
// FHeightmapImporter의 반대: 16bit 높이 배열을 하이트맵 파일로 쓴다. 읽는 쪽과 같은 형식만 쓴다.
//   .png        : 16bit 그레이스케일 PNG (빅 엔디언, 압축 없는 deflate 블록). stb_image가 그대로 읽는다.
//   .r16 / .raw : 헤더 없는 16bit 리틀 엔디언
// 경로 규칙도 FHeightmapImporter와 같다 (ALandscape::HeightmapPath를 그대로 넘긴다).
#pragma once

#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "Core/Types.h"

class FHeightmapExporter
{
public:
	static bool Export(const FString& Path, int32 SizeX, int32 SizeY, const TArray<uint16>& Heights, FString& OutError);
	// Landscape Paint 저장: 8bit RGBA PNG (SplatMap). Pixels는 행 우선 RGBA, Width * Height * 4 바이트
	static bool ExportRGBA8Png(const FString& Path, int32 Width, int32 Height, const TArray<uint8>& Pixels, FString& OutError);

private:
	static bool WriteRaw16(const FString& Path, const TArray<uint16>& Heights, FString& OutError);
	static bool WritePng16(const FString& Path, int32 SizeX, int32 SizeY, const TArray<uint16>& Heights, FString& OutError);
};
