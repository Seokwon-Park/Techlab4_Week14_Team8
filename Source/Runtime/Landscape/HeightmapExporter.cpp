#include "EnginePCH.h"
#include "Landscape/HeightmapExporter.h"
#include "Core/Misc/Paths.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <format>
#include <fstream>

namespace
{
	FString LowerExtension(const FString& Path)
	{
		FString Ext = std::filesystem::path(FPaths::FromUtf8(Path)).extension().string();
		std::transform(Ext.begin(), Ext.end(), Ext.begin(), [](unsigned char C) { return static_cast<char>(std::tolower(C)); });
		return Ext;
	}

	// 같은 폴더에 임시 파일로 쓴 뒤 바꿔 끼운다. 쓰다가 실패해도 원래 파일이 망가지지 않는다.
	bool WriteFileAtomic(const FString& Path, const std::vector<uint8>& Bytes, FString& OutError)
	{
		const std::filesystem::path Target = FPaths::FromUtf8(Path);
		std::filesystem::path Temp = Target;
		Temp += ".tmp";
		{
			std::ofstream File(Temp, std::ios::binary | std::ios::trunc);
			if (!File || !File.write(reinterpret_cast<const char*>(Bytes.data()), static_cast<std::streamsize>(Bytes.size())))
			{
				OutError = std::format("Cannot write '{}'", Temp.string());
				return false;
			}
		}
		std::error_code Error;
		std::filesystem::rename(Temp, Target, Error);
		if (Error)
		{
			std::filesystem::remove(Temp, Error);
			OutError = std::format("Cannot replace '{}'", Path);
			return false;
		}
		return true;
	}

	uint32 Crc32(const uint8* Data, size_t Size, uint32 Crc = 0xFFFFFFFFu)
	{
		static uint32 Table[256];
		static const bool bTableReady = []
		{
			for (uint32 N = 0; N < 256; ++N)
			{
				uint32 C = N;
				for (int K = 0; K < 8; ++K)
					C = (C & 1) ? 0xEDB88320u ^ (C >> 1) : C >> 1;
				Table[N] = C;
			}
			return true;
		}();
		(void)bTableReady;
		for (size_t I = 0; I < Size; ++I)
			Crc = Table[(Crc ^ Data[I]) & 0xFF] ^ (Crc >> 8);
		return Crc;
	}

	void PutBE32(std::vector<uint8>& Out, uint32 V)
	{
		Out.push_back(static_cast<uint8>(V >> 24));
		Out.push_back(static_cast<uint8>(V >> 16));
		Out.push_back(static_cast<uint8>(V >> 8));
		Out.push_back(static_cast<uint8>(V));
	}

	void PutChunk(std::vector<uint8>& Out, const char Type[4], const std::vector<uint8>& Data)
	{
		PutBE32(Out, static_cast<uint32>(Data.size()));
		const size_t TypeStart = Out.size();
		Out.insert(Out.end(), Type, Type + 4);
		Out.insert(Out.end(), Data.begin(), Data.end());
		PutBE32(Out, Crc32(Out.data() + TypeStart, Out.size() - TypeStart) ^ 0xFFFFFFFFu);
	}

	// zlib 스트림. 압축하지 않은 deflate 블록(최대 65535바이트)으로 나눠 담는다.
	std::vector<uint8> ZlibStore(const std::vector<uint8>& Raw)
	{
		std::vector<uint8> Out;
		Out.reserve(Raw.size() + Raw.size() / 65535 * 5 + 16);
		Out.push_back(0x78);
		Out.push_back(0x01);
		size_t Pos = 0;
		do
		{
			const size_t Len = std::min<size_t>(65535, Raw.size() - Pos);
			const bool bLast = Pos + Len == Raw.size();
			Out.push_back(bLast ? 1 : 0);
			Out.push_back(static_cast<uint8>(Len & 0xFF));
			Out.push_back(static_cast<uint8>(Len >> 8));
			Out.push_back(static_cast<uint8>(~Len & 0xFF));
			Out.push_back(static_cast<uint8>((~Len >> 8) & 0xFF));
			Out.insert(Out.end(), Raw.begin() + Pos, Raw.begin() + Pos + Len);
			Pos += Len;
		} while (Pos < Raw.size());

		uint32 A = 1, B = 0;   // Adler-32
		for (uint8 V : Raw)
		{
			A = (A + V) % 65521;
			B = (B + A) % 65521;
		}
		PutBE32(Out, (B << 16) | A);
		return Out;
	}
}

bool FHeightmapExporter::Export(const FString& Path, int32 SizeX, int32 SizeY, const TArray<uint16>& Heights, FString& OutError)
{
	if (Path.empty())
	{
		OutError = "HeightmapPath is empty";
		return false;
	}
	if (SizeX <= 1 || SizeY <= 1 || static_cast<int32>(Heights.Num()) != SizeX * SizeY)
	{
		OutError = std::format("Height data {} does not match size {}x{}", Heights.Num(), SizeX, SizeY);
		return false;
	}
	const FString Ext = LowerExtension(Path);
	if (Ext == ".r16" || Ext == ".raw")
		return WriteRaw16(Path, Heights, OutError);
	if (Ext == ".png")
		return WritePng16(Path, SizeX, SizeY, Heights, OutError);
	OutError = std::format("Unsupported extension '{}' (use .r16, .raw or .png)", Ext);
	return false;
}

bool FHeightmapExporter::WriteRaw16(const FString& Path, const TArray<uint16>& Heights, FString& OutError)
{
	std::vector<uint8> Bytes;
	Bytes.reserve(Heights.Num() * 2);
	for (uint16 H : Heights)
	{
		Bytes.push_back(static_cast<uint8>(H & 0xFF));   // 리틀 엔디언
		Bytes.push_back(static_cast<uint8>(H >> 8));
	}
	return WriteFileAtomic(Path, Bytes, OutError);
}

bool FHeightmapExporter::WritePng16(const FString& Path, int32 SizeX, int32 SizeY, const TArray<uint16>& Heights, FString& OutError)
{
	// 행마다 필터 바이트 0(None) + 픽셀(빅 엔디언 16bit). 행 0 = 샘플 Y 0 (FHeightmapImporter와 같은 순서)
	std::vector<uint8> Raw;
	Raw.reserve(static_cast<size_t>(SizeY) * (1 + SizeX * 2));
	for (int32 Y = 0; Y < SizeY; ++Y)
	{
		Raw.push_back(0);
		for (int32 X = 0; X < SizeX; ++X)
		{
			const uint16 H = Heights[Y * SizeX + X];
			Raw.push_back(static_cast<uint8>(H >> 8));
			Raw.push_back(static_cast<uint8>(H & 0xFF));
		}
	}

	std::vector<uint8> Png = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
	std::vector<uint8> Header;
	PutBE32(Header, static_cast<uint32>(SizeX));
	PutBE32(Header, static_cast<uint32>(SizeY));
	Header.insert(Header.end(), { 16, 0, 0, 0, 0 });   // 16bit, 그레이스케일, deflate, 필터 0, 인터레이스 없음
	PutChunk(Png, "IHDR", Header);
	PutChunk(Png, "IDAT", ZlibStore(Raw));
	PutChunk(Png, "IEND", {});
	return WriteFileAtomic(Path, Png, OutError);
}

bool FHeightmapExporter::ExportRGBA8Png(const FString& Path, int32 Width, int32 Height, const TArray<uint8>& Pixels, FString& OutError)
{
	if (Path.empty())
	{
		OutError = "SplatMap path is empty";
		return false;
	}
	if (Width <= 0 || Height <= 0 || static_cast<int64>(Pixels.Num()) != static_cast<int64>(Width) * Height * 4)
	{
		OutError = std::format("Pixel data {} does not match size {}x{}", Pixels.Num(), Width, Height);
		return false;
	}

	// 행마다 필터 바이트 0(None) + RGBA. 행 0 = 이미지 맨 위 = 텍스처 V 0 (stb_image가 읽는 순서)
	std::vector<uint8> Raw;
	Raw.reserve(static_cast<size_t>(Height) * (1 + Width * 4));
	for (int32 Y = 0; Y < Height; ++Y)
	{
		Raw.push_back(0);
		const uint8* Row = Pixels.GetData() + static_cast<size_t>(Y) * Width * 4;
		Raw.insert(Raw.end(), Row, Row + static_cast<size_t>(Width) * 4);
	}

	std::vector<uint8> Png = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n' };
	std::vector<uint8> Header;
	PutBE32(Header, static_cast<uint32>(Width));
	PutBE32(Header, static_cast<uint32>(Height));
	Header.insert(Header.end(), { 8, 6, 0, 0, 0 });   // 8bit, RGBA, deflate, 필터 0, 인터레이스 없음
	PutChunk(Png, "IHDR", Header);
	PutChunk(Png, "IDAT", ZlibStore(Raw));
	PutChunk(Png, "IEND", {});
	return WriteFileAtomic(Path, Png, OutError);
}
