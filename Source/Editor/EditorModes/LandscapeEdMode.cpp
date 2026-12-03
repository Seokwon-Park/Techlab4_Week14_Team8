#include "EnginePCH.h"
#include "Editor/EditorModes/LandscapeEdMode.h"

#include "Editor/EditorModes/LandscapeModePanel.h"
#include "Editor/HitoriEd/EditorEngine.h"
#include "Editor/HitoriEd/EditorUndo.h"
#include "Collision/Ray.h"
#include "Debug/DrawDebugHelpers.h"
#include "Engine/World.h"
#include "Math/EngineMath.h"
#include "Landscape/Landscape.h"
#include "Landscape/LandscapeSubsystem.h"
#include "Landscape/HeightmapImporter.h"
#include "Landscape/HeightmapExporter.h"
#include "Render/ImageLoader.h"
#include "Core/Misc/Paths.h"
#include "AI/Navigation/NavigationSubsystem.h"
#include "UObject/UObjectIterator.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <format>

namespace
{
	// LandscapeModePanel의 SculptTools 순서
	enum ESculptTool : int { Sculpt = 0, Smooth = 2, Flatten = 3, Ramp = 4, Erosion = 5, Hydro = 6, Noise = 7 };

	// 위치에 따라 정해지는 값 노이즈 (0~1). 같은 자리는 늘 같은 값이라, 누르고 있어도 무늬가 흔들리지 않고 점점 깊어진다 (UE Noise 도구와 같다)
	float HashCell(int32 X, int32 Y)
	{
		uint32 H = static_cast<uint32>(X) * 374761393u + static_cast<uint32>(Y) * 668265263u;
		H = (H ^ (H >> 13)) * 1274126177u;
		H ^= H >> 16;
		return static_cast<float>(H & 0xFFFFFFu) / 16777215.0f;
	}

	float ValueNoise(float X, float Y)
	{
		const float FX = std::floor(X), FY = std::floor(Y);
		const int32 IX = static_cast<int32>(FX), IY = static_cast<int32>(FY);
		float TX = X - FX, TY = Y - FY;
		TX = TX * TX * (3.0f - 2.0f * TX);
		TY = TY * TY * (3.0f - 2.0f * TY);
		const float A = HashCell(IX, IY), B = HashCell(IX + 1, IY);
		const float C = HashCell(IX, IY + 1), D = HashCell(IX + 1, IY + 1);
		const float Bottom = A + (B - A) * TX;
		const float Top = C + (D - C) * TX;
		return Bottom + (Top - Bottom) * TY;
	}

	// 그리드 좌표의 노이즈. Scale이 클수록 혹이 크다 (기본 128 → 혹 하나가 샘플 약 32칸).
	// 결과: Mode 0 Both = -1~1, 1 Raise = 0~1, 2 Lower = -1~0
	float TerrainNoise(float GridX, float GridY, float Scale, int32 Mode)
	{
		const float Wavelength = std::max(Scale * 0.25f, 1.0f);
		float X = GridX / Wavelength, Y = GridY / Wavelength;
		float Sum = 0.0f, Amplitude = 0.5f, Total = 0.0f;
		for (int32 Octave = 0; Octave < 3; ++Octave)   // 큰 혹 + 잔 혹
		{
			Sum += ValueNoise(X + Octave * 17.31f, Y - Octave * 9.73f) * Amplitude;
			Total += Amplitude;
			X *= 2.0f;
			Y *= 2.0f;
			Amplitude *= 0.5f;
		}
		const float Signed = std::clamp((Sum / Total) * 2.0f - 1.0f, -1.0f, 1.0f);
		switch (Mode)
		{
		case 1: return (Signed + 1.0f) * 0.5f;
		case 2: return (Signed - 1.0f) * 0.5f;
		default: return Signed;
		}
	}

	// 브러시 중심에서의 거리 비율(0 = 중심, 1 = 가장자리)에 대한 세기 (0~1).
	// FalloffFraction만큼 바깥 띠에서 줄어들고, 그 안쪽은 1이다. UE 브러시 감쇠 모양 4가지.
	float BrushWeight(float Distance01, float FalloffFraction, int FalloffType)
	{
		if (Distance01 >= 1.0f)
			return 0.0f;
		const float Inner = 1.0f - std::clamp(FalloffFraction, 0.0f, 1.0f);
		if (Distance01 <= Inner || FalloffFraction <= 0.0f)
			return 1.0f;
		const float T = std::clamp((Distance01 - Inner) / (1.0f - Inner), 0.0f, 1.0f);   // 0 = 감쇠 시작, 1 = 가장자리
		switch (FalloffType)
		{
		case 1: return 1.0f - T;                                    // Linear
		case 2: return std::sqrt(std::max(0.0f, 1.0f - T * T));     // Spherical (둥근 어깨)
		case 3: return 1.0f - std::sqrt(std::max(0.0f, 1.0f - (1.0f - T) * (1.0f - T)));   // Tip (뾰족)
		default: return 1.0f - T * T * (3.0f - 2.0f * T);          // Smooth (smoothstep)
		}
	}

	const FVector4 BrushOuterColor(0.25f, 0.6f, 1.0f, 1.0f);
	const FVector4 BrushInnerColor(1.0f, 1.0f, 1.0f, 0.6f);

	// 브러시 획 하나의 실행 취소. 바뀐 사각형 범위의 전/후 높이만 들고 있다 (지형 전체가 아니라).
	// 지형은 이름으로 다시 찾는다 (다른 편집의 실행 취소로 액터가 다시 만들어져도 안전하게)
	class FLandscapeHeightUndoCommand : public IEditorUndoCommand
	{
	public:
		FLandscapeHeightUndoCommand(FName InActorName, int32 InMinX, int32 InMinY, int32 InMaxX, int32 InMaxY,
			TArray<uint16> InBefore, TArray<uint16> InAfter, const char* InDescription)
			: ActorName(InActorName), MinX(InMinX), MinY(InMinY), MaxX(InMaxX), MaxY(InMaxY)
			, Before(std::move(InBefore)), After(std::move(InAfter)), Description(InDescription) {}

		const char* GetDescription() const override { return Description; }
		void Undo(UEditorEngine& Editor) override { Apply(Editor, Before); }
		void Redo(UEditorEngine& Editor) override { Apply(Editor, After); }

	private:
		void Apply(UEditorEngine& Editor, const TArray<uint16>& Region) const
		{
			ALandscape* Terrain = Cast<ALandscape>(EditorUndoUtils::FindActorByName(Editor.GetEditorWorld(), ActorName));
			if (!Terrain || !Terrain->HasHeightData())
				return;
			const FLandscapeCoordinates Coords = Terrain->GetCoordinates();
			if (MaxX >= Coords.SizeX || MaxY >= Coords.SizeY)
				return;   // 그 사이에 지형 크기가 바뀌었다
			TArray<uint16>& Heights = Terrain->GetMutableHeights();
			const int32 Width = MaxX - MinX + 1;
			for (int32 Y = MinY; Y <= MaxY; ++Y)
				for (int32 X = MinX; X <= MaxX; ++X)
					Heights[Coords.SampleIndex(X, Y)] = Region[(Y - MinY) * Width + (X - MinX)];
			Terrain->RebuildChunksInRegion(MinX, MinY, MaxX, MaxY);
			Terrain->OnHeightEditFinished();
			Terrain->MarkHeightsModified();
			FLandscapeEdMode::RequestNavigationRebuild(*Terrain, MinX, MinY, MaxX, MaxY);
		}

		FName ActorName;
		int32 MinX, MinY, MaxX, MaxY;
		TArray<uint16> Before;
		TArray<uint16> After;
		const char* Description;
	};

	const char* StrokeDescription(int32 Tool)
	{
		switch (Tool)
		{
		case Smooth: return "Landscape Smooth";
		case Flatten: return "Landscape Flatten";
		case Erosion: return "Landscape Erosion";
		case Hydro: return "Landscape Hydro Erosion";
		case Noise: return "Landscape Noise";
		default: return "Landscape Sculpt";
		}
	}

	// Paint 탭 도구 (LandscapeModePanel의 PaintTools 순서)
	enum EPaintTool : int { PaintBrush = 0, PaintSmooth = 1, PaintFlatten = 2, PaintNoise = 3 };

	const char* PaintDescription(int32 Tool)
	{
		switch (Tool)
		{
		case PaintSmooth: return "Landscape Paint Smooth";
		case PaintFlatten: return "Landscape Paint Flatten";
		case PaintNoise: return "Landscape Paint Noise";
		default: return "Landscape Paint";
		}
	}

	// RGBA8 한 픽셀 → 합이 1인 가중치 4개. 전부 0이면 레이어 0(풀) 100% (LandscapeSplat_Weights와 같은 규칙)
	void PixelToWeights(const uint8* Pixel, float* OutWeights)
	{
		const float Sum = static_cast<float>(Pixel[0]) + Pixel[1] + Pixel[2] + Pixel[3];
		for (int32 C = 0; C < 4; ++C)
			OutWeights[C] = Sum > 0.0f ? Pixel[C] / Sum : (C == 0 ? 1.0f : 0.0f);
	}

	void WeightsToPixel(const float* Weights, uint8* OutPixel)
	{
		for (int32 C = 0; C < 4; ++C)
			OutPixel[C] = static_cast<uint8>(std::clamp(std::lround(Weights[C] * 255.0f), 0L, 255L));
	}

	// 레이어 Layer의 가중치를 NewValue로 바꾸고, 나머지 레이어는 지금 비율대로 줄이거나 늘려 합을 1로 맞춘다 (UE Paint와 같은 생각)
	void SetLayerWeight(float* Weights, int32 Layer, float NewValue)
	{
		NewValue = std::clamp(NewValue, 0.0f, 1.0f);
		const float OthersBefore = 1.0f - Weights[Layer];
		const float OthersAfter = 1.0f - NewValue;
		for (int32 C = 0; C < 4; ++C)
		{
			if (C == Layer)
				continue;
			Weights[C] = OthersBefore > 1e-5f ? Weights[C] * (OthersAfter / OthersBefore) : OthersAfter / 3.0f;
		}
		Weights[Layer] = NewValue;
	}

	void RequestSplatNavigationRebuild(const ALandscape& Terrain, int32 Width, int32 Height, int32 MinX, int32 MinY, int32 MaxX, int32 MaxY)
	{
		if (Width <= 0 || Height <= 0)
		{
			return;
		}

		const FLandscapeCoordinates Coords = Terrain.GetCoordinates();
		const float CellsPerPixelX = static_cast<float>(Coords.SizeX - 1) / Width;
		const float CellsPerPixelY = static_cast<float>(Coords.SizeY - 1) / Height;
		const int32 FirstX = static_cast<int32>(std::floor(MinX * CellsPerPixelX));
		const int32 FirstY = static_cast<int32>(std::floor(MinY * CellsPerPixelY));
		const int32 LastX = static_cast<int32>(std::ceil((MaxX + 1) * CellsPerPixelX));
		const int32 LastY = static_cast<int32>(std::ceil((MaxY + 1) * CellsPerPixelY));
		FLandscapeEdMode::RequestNavigationRebuild(Terrain, FirstX, FirstY, LastX, LastY);
	}

	// Paint 획 하나의 실행 취소. 바뀐 픽셀 사각형의 전/후만 들고 있다
	class FLandscapeSplatUndoCommand : public IEditorUndoCommand
	{
	public:
		FLandscapeSplatUndoCommand(FName InActorName, int32 InMinX, int32 InMinY, int32 InMaxX, int32 InMaxY,
			TArray<uint8> InBefore, TArray<uint8> InAfter, const char* InDescription)
			: ActorName(InActorName), MinX(InMinX), MinY(InMinY), MaxX(InMaxX), MaxY(InMaxY)
			, Before(std::move(InBefore)), After(std::move(InAfter)), Description(InDescription) {}

		const char* GetDescription() const override { return Description; }
		void Undo(UEditorEngine& Editor) override { Apply(Editor, Before); }
		void Redo(UEditorEngine& Editor) override { Apply(Editor, After); }

	private:
		void Apply(UEditorEngine& Editor, const TArray<uint8>& Region) const
		{
			ALandscape* Terrain = Cast<ALandscape>(EditorUndoUtils::FindActorByName(Editor.GetEditorWorld(), ActorName));
			FString Error;
			if (!Terrain || !Terrain->BeginSplatEdit(Error))
				return;
			int32 Width = 0, Height = 0;
			TArray<uint8>* Pixels = Terrain->GetSplatPixels(Width, Height);
			if (!Pixels || MaxX >= Width || MaxY >= Height)
				return;   // 그 사이 SplatMap이 바뀌었다
			const int32 RegionWidth = MaxX - MinX + 1;
			for (int32 Y = MinY; Y <= MaxY; ++Y)
				std::memcpy(Pixels->GetData() + (static_cast<size_t>(Y) * Width + MinX) * 4,
					Region.GetData() + static_cast<size_t>(Y - MinY) * RegionWidth * 4, static_cast<size_t>(RegionWidth) * 4);
			Terrain->UpdateSplatRegion(MinX, MinY, MaxX, MaxY);
			Terrain->MarkSplatModified();
			RequestSplatNavigationRebuild(*Terrain, Width, Height, MinX, MinY, MaxX, MaxY);
		}

		FName ActorName;
		int32 MinX, MinY, MaxX, MaxY;
		TArray<uint8> Before;
		TArray<uint8> After;
		const char* Description;
	};
}

ALandscape* FLandscapeEdMode::CreateLandscape(UWorld* World, const FNewLandscapeDesc& Desc, FString& OutError)
{
	if (!World)
	{
		OutError = "No editor world";
		return nullptr;
	}
	if (FindTerrain(World))
	{
		OutError = "This level already has a landscape (one per level)";
		return nullptr;
	}
	for (TObjectIterator<ALandscape> It; It; ++It)
		if (It->GetWorld() == World)
		{
			OutError = "This level already has a landscape actor (one per level)";
			return nullptr;
		}

	FLandscapeCoordinates Coords;
	Coords.CellSize = std::max(Desc.CellSizeCm, 1.0f);
	Coords.ZScale = std::max(Desc.ZScale, 1.0f);
	Coords.ChunkQuads = Desc.ChunkQuads;

	FString HeightPath;
	if (Desc.bImport)
	{
		// 놓기 전에 파일을 먼저 읽어 본다 (실패하면 빈 액터를 남기지 않게)
		HeightPath = Desc.HeightmapPath;
		FHeightmapImportData Data;
		if (!FHeightmapImporter::Import(HeightPath, Desc.ChunksX * Desc.ChunkQuads + 1, Desc.ChunksY * Desc.ChunkQuads + 1, Data, OutError) ||
			!FHeightmapImporter::ValidateSize(Data.SizeX, Data.SizeY, Desc.ChunkQuads, OutError))
			return nullptr;
		Coords.SizeX = Data.SizeX;
		Coords.SizeY = Data.SizeY;
	}
	else
	{
		Coords.SizeX = Desc.ChunksX * Desc.ChunkQuads + 1;
		Coords.SizeY = Desc.ChunksY * Desc.ChunkQuads + 1;
		if (!FHeightmapImporter::ValidateSize(Coords.SizeX, Coords.SizeY, Desc.ChunkQuads, OutError))
			return nullptr;

		// 새 폴더 Content/Terrain/Landscape, 있으면 Landscape_1, _2 ...
		FString Folder;
		for (int32 Suffix = 0; Suffix < 1000; ++Suffix)
		{
			const FString Candidate = Suffix == 0 ? FString("Content/Terrain/Landscape") : std::format("Content/Terrain/Landscape_{}", Suffix);
			if (!std::filesystem::exists(FPaths::FromUtf8(Candidate)))
			{
				Folder = Candidate;
				break;
			}
		}
		std::error_code Error;
		if (Folder.empty() || !std::filesystem::create_directories(FPaths::FromUtf8(Folder), Error))
		{
			OutError = std::format("Cannot create a folder under Content/Terrain ({})", Error.message());
			return nullptr;
		}

		// 평평한 지형: 모든 샘플이 TERRAIN_HEIGHT_MID = 높이 0 (액터 위치의 Z)
		TArray<uint16> Flat;
		Flat.SetNum(Coords.SizeX * Coords.SizeY);
		std::fill(Flat.begin(), Flat.end(), static_cast<uint16>(TERRAIN_HEIGHT_MID));
		HeightPath = Folder + "/Height.png";
		if (!FHeightmapExporter::Export(HeightPath, Coords.SizeX, Coords.SizeY, Flat, OutError))
			return nullptr;
	}

	FTransform Transform = FTransform::Identity;
	Transform.Location = Desc.LocationCm * CmToWorld;
	ALandscape* Terrain = Cast<ALandscape>(World->SpawnActor(ALandscape::StaticClass(), NAME_None, &Transform));
	if (!Terrain)
	{
		OutError = "SpawnActor(ALandscape) failed";
		return nullptr;
	}
	if (!Terrain->InitializeLandscape(HeightPath, Coords, Desc.bImport ? Desc.SplatMapPath : FString()))
	{
		OutError = std::format("Cannot load '{}' (see Output Log)", HeightPath);
		return Terrain;   // 액터는 남는다. Details에서 경로를 고치거나 지우면 된다
	}
	HTR_LOG(Info, "Landscape created: {} ({}x{} samples, '{}')", Terrain->GetName(), Coords.SizeX, Coords.SizeY, HeightPath);
	return Terrain;
}

ALandscape* FLandscapeEdMode::FindTerrain(UWorld* World)
{
	if (!World)
		return nullptr;
	// 레벨을 읽을 때 등록된 지형을 먼저 쓰고, 그 뒤에 놓은 지형은 월드에서 찾는다
	if (FLandscapeSubsystem* Subsystem = World->GetSubsystem<FLandscapeSubsystem>())
		if (ALandscape* Terrain = Subsystem->GetTerrain(); Terrain && Terrain->HasHeightData())
			return Terrain;
	for (TObjectIterator<ALandscape> It; It; ++It)
		if (It->GetWorld() == World && It->HasHeightData())
			return *It;
	return nullptr;
}

bool FLandscapeEdMode::TraceTerrain(const ALandscape& Terrain, const FRay& Ray, FVector& OutHit)
{
	// 지형은 이동만 있고 회전·스케일이 없다 (계약 1 규칙 2). 로컬 레이 = 시작점에서 액터 위치를 뺀 것
	const FVector Origin = Terrain.GetActorLocation();
	FRay LocalRay;
	LocalRay.Origin = Ray.Origin - Origin;
	LocalRay.Direction = Ray.Direction;
	float T = FLT_MAX;
	if (!Terrain.LineTraceLocal(LocalRay, T))
		return false;
	OutHit = Ray.Origin + Ray.Direction * T;
	return true;
}

float FLandscapeEdMode::StartHeightAt(const FLandscapeCoordinates& Coords, float GridX, float GridY) const
{
	const float GX = std::clamp(GridX, 0.0f, static_cast<float>(Coords.SizeX - 1));
	const float GY = std::clamp(GridY, 0.0f, static_cast<float>(Coords.SizeY - 1));
	const int32 X0 = std::min(static_cast<int32>(GX), Coords.SizeX - 2);
	const int32 Y0 = std::min(static_cast<int32>(GY), Coords.SizeY - 2);
	const float FX = GX - X0;
	const float FY = GY - Y0;
	auto H = [&](int32 SX, int32 SY) { return Coords.DecodeHeight(StartHeights[Coords.SampleIndex(SX, SY)]); };
	const float Bottom = H(X0, Y0) + (H(X0 + 1, Y0) - H(X0, Y0)) * FX;
	const float Top = H(X0, Y0 + 1) + (H(X0 + 1, Y0 + 1) - H(X0, Y0 + 1)) * FX;
	return Bottom + (Top - Bottom) * FY;
}

bool FLandscapeEdMode::TraceStrokeStart(const FLandscapeCoordinates& Coords, const FRay& Ray, FVector& OutHit) const
{
	if (Coords.SizeX < 2 || Coords.SizeY < 2 || StartHeights.Num() != Coords.SizeX * Coords.SizeY)
		return false;

	// 1) 지형 상자(XY 범위 × 획 시작 높이 범위)로 레이를 자른다
	const float Cell = Coords.GetWorldCellSize();
	const float BoxMin[3] = { Coords.Origin.X, Coords.Origin.Y, StartMinZ - Cell };
	const float BoxMax[3] = { Coords.Origin.X + (Coords.SizeX - 1) * Cell, Coords.Origin.Y + (Coords.SizeY - 1) * Cell, StartMaxZ + Cell };
	const float O[3] = { Ray.Origin.X, Ray.Origin.Y, Ray.Origin.Z };
	const float D[3] = { Ray.Direction.X, Ray.Direction.Y, Ray.Direction.Z };
	float TEnter = 0.0f, TExit = FLT_MAX;
	for (int32 Axis = 0; Axis < 3; ++Axis)
	{
		if (std::fabs(D[Axis]) < 1e-8f)
		{
			if (O[Axis] < BoxMin[Axis] || O[Axis] > BoxMax[Axis])
				return false;
			continue;
		}
		float T0 = (BoxMin[Axis] - O[Axis]) / D[Axis];
		float T1 = (BoxMax[Axis] - O[Axis]) / D[Axis];
		if (T0 > T1)
			std::swap(T0, T1);
		TEnter = std::max(TEnter, T0);
		TExit = std::min(TExit, T1);
		if (TEnter > TExit)
			return false;
	}

	// 2) 레이 높이 - 지형 높이가 처음 0 아래로 내려가는 곳을 찾는다 (셀의 1/4 간격으로 걷고, 찾으면 이분법으로 좁힌다)
	auto Gap = [&](float T)
	{
		const FVector P = Ray.Origin + Ray.Direction * T;
		const FVector2 Grid = Coords.WorldToGrid(P);
		return P.Z - StartHeightAt(Coords, Grid.X, Grid.Y);
	};
	const float Step = Cell * 0.25f;
	float PrevT = TEnter;
	if (Gap(PrevT) < 0.0f)
		return false;   // 카메라가 획 시작 지형 아래에 있다
	for (float T = TEnter + Step; ; T += Step)
	{
		const float CurT = std::min(T, TExit);
		if (Gap(CurT) <= 0.0f)
		{
			float Lo = PrevT, Hi = CurT;
			for (int32 Iter = 0; Iter < 16; ++Iter)
			{
				const float Mid = (Lo + Hi) * 0.5f;
				(Gap(Mid) > 0.0f ? Lo : Hi) = Mid;
			}
			OutHit = Ray.Origin + Ray.Direction * Hi;
			return true;
		}
		if (CurT >= TExit)
			return false;
		PrevT = CurT;
	}
}

bool FLandscapeEdMode::SampleHeight(const ALandscape& Terrain, float X, float Y, float& OutZ)
{
	const FLandscapeCoordinates Coords = Terrain.GetCoordinates();
	const FVector2 Grid = Coords.WorldToGrid(FVector(X, Y, 0.0f));
	if (!Coords.IsInside(Grid))
		return false;
	const TArray<uint16>& Heights = Terrain.GetHeights();
	const int32 X0 = std::min(static_cast<int32>(Grid.X), Coords.SizeX - 2);
	const int32 Y0 = std::min(static_cast<int32>(Grid.Y), Coords.SizeY - 2);
	const float FX = Grid.X - X0;
	const float FY = Grid.Y - Y0;
	auto H = [&](int32 SX, int32 SY) { return Coords.DecodeHeight(Heights[Coords.SampleIndex(SX, SY)]); };
	const float Bottom = H(X0, Y0) + (H(X0 + 1, Y0) - H(X0, Y0)) * FX;
	const float Top = H(X0, Y0 + 1) + (H(X0 + 1, Y0 + 1) - H(X0, Y0 + 1)) * FX;
	OutZ = Bottom + (Top - Bottom) * FY;
	return true;
}

void FLandscapeEdMode::DrawBrush(UWorld* World, const ALandscape& Terrain, const FVector& Center, float Radius, float FalloffRadius,
	bool bSquare, float Angle) const
{
	// 지형 표면을 따라가는 원 (Alpha 브러시면 돌린 정사각형). 지형에 묻히지 않게 살짝 띄운다
	constexpr int32 Segments = 64;
	const float Lift = 0.05f;
	const float CosA = std::cos(Angle), SinA = std::sin(Angle);
	auto DrawRing = [&](float R, const FVector4& Color)
	{
		if (R <= 0.0f)
			return;
		FVector Prev;
		bool bHasPrev = false;
		for (int32 I = 0; I <= Segments; ++I)
		{
			float LX, LY;
			if (bSquare)
			{
				// 둘레를 네 변으로 나눠 걷는다 (변마다 Segments/4 칸)
				const float T = static_cast<float>(I) / Segments * 4.0f;
				const int32 Side = std::min(static_cast<int32>(T), 3);
				const float F = T - Side;
				const float Corners[5][2] = { { -1, -1 }, { 1, -1 }, { 1, 1 }, { -1, 1 }, { -1, -1 } };
				LX = (Corners[Side][0] + (Corners[Side + 1][0] - Corners[Side][0]) * F) * R;
				LY = (Corners[Side][1] + (Corners[Side + 1][1] - Corners[Side][1]) * F) * R;
			}
			else
			{
				const float A = 2.0f * 3.14159265f * static_cast<float>(I) / Segments;
				LX = std::cos(A) * R;
				LY = std::sin(A) * R;
			}
			const float X = Center.X + LX * CosA - LY * SinA;
			const float Y = Center.Y + LX * SinA + LY * CosA;
			float Z = 0.0f;
			if (!SampleHeight(Terrain, X, Y, Z))
			{
				bHasPrev = false;
				continue;
			}
			const FVector Point(X, Y, Z + Lift);
			if (bHasPrev)
				DrawDebugLine(World, Prev, Point, Color);
			Prev = Point;
			bHasPrev = true;
		}
	};
	DrawRing(Radius, BrushOuterColor);
	if (FalloffRadius < Radius - 1e-3f)
		DrawRing(FalloffRadius, BrushInnerColor);
	DrawDebugLine(World, Center + FVector(0.0f, 0.0f, Lift), Center + FVector(0.0f, 0.0f, Lift + Radius * 0.15f), BrushOuterColor);
}

bool FLandscapeEdMode::BeginStroke(ALandscape& Terrain, const FVector& Hit, const FLandscapeModePanel& Panel)
{
	const bool bPaint = Panel.GetTab() == FLandscapeModePanel::ETab::Paint;
	if (bPaint)
	{
		// SplatMap을 칠할 수 있게 준비 (없으면 하이트맵 옆에 새로 만든다)
		FString Error;
		if (!Terrain.BeginSplatEdit(Error))
		{
			HTR_LOG(Warning, "Landscape Paint: {}", Error);
			return false;
		}
		int32 Width = 0, Height = 0;
		const TArray<uint8>* Pixels = Terrain.GetSplatPixels(Width, Height);
		if (!Pixels || Width <= 0 || Height <= 0)
			return false;

		StartSplat = *Pixels;
		WorkWeights.SetNum(Width * Height * 4);
		for (int32 I = 0; I < Width * Height; ++I)
			PixelToWeights(Pixels->GetData() + I * 4, WorkWeights.GetData() + I * 4);
		PaintLayer = std::clamp(Panel.GetPaintLayer(), 0, 3);
		StrokeTool = Panel.GetPaintTool();

		// Flatten 목표 = 획을 시작한 자리의 가중치
		const FLandscapeCoordinates Coords = Terrain.GetCoordinates();
		const FVector2 Grid = Coords.WorldToGrid(Hit);
		const int32 PX = std::clamp(static_cast<int32>(std::lround(Grid.X * Width / static_cast<float>(Coords.SizeX - 1) - 0.5f)), 0, Width - 1);
		const int32 PY = std::clamp(static_cast<int32>(std::lround(Grid.Y * Height / static_cast<float>(Coords.SizeY - 1) - 0.5f)), 0, Height - 1);
		for (int32 C = 0; C < 4; ++C)
			FlattenWeights[C] = WorkWeights[(PY * Width + PX) * 4 + C];

		StrokeTerrain = &Terrain;
		bStroking = true;
		bPaintStroke = true;
		bTouched = false;
		LastHit = Hit;
		return true;
	}

	StrokeTerrain = &Terrain;
	bStroking = true;
	bPaintStroke = false;
	LastHit = Hit;

	const TArray<uint16>& Heights = Terrain.GetHeights();
	StartHeights = Heights;
	{
		const FLandscapeCoordinates StartCoords = Terrain.GetCoordinates();
		uint16 MinRaw = 0xFFFF, MaxRaw = 0;
		for (const uint16 Raw : StartHeights)
		{
			MinRaw = std::min(MinRaw, Raw);
			MaxRaw = std::max(MaxRaw, Raw);
		}
		StartMinZ = StartCoords.DecodeHeight(MinRaw);
		StartMaxZ = StartCoords.DecodeHeight(MaxRaw);
	}
	bTouched = false;
	StrokeTool = Panel.GetSculptTool();
	WorkHeights.SetNum(Heights.Num());
	for (int32 I = 0; I < Heights.Num(); ++I)
		WorkHeights[I] = static_cast<float>(Heights[I]);

	// Flatten 목표: 고정 높이를 켰으면 그 값(cm), 아니면 획을 시작한 자리의 높이
	const FLandscapeCoordinates Coords = Terrain.GetCoordinates();
	const float TargetWorldZ = Panel.UsesFlattenTarget() ? Panel.GetFlattenTargetHeight() * CmToWorld : Hit.Z;
	FlattenTargetRaw = (TargetWorldZ - Coords.Origin.Z) / Coords.GetWorldHeightScale() + TERRAIN_HEIGHT_MID;
	return true;
}

void FLandscapeEdMode::EndPaintStroke()
{
	if (!StrokeTerrain || !bTouched)
	{
		return;
	}

	int32 Width = 0;
	int32 Height = 0;
	const TArray<uint8>* Pixels = StrokeTerrain->GetSplatPixels(Width, Height);
	if (!Pixels || StartSplat.Num() != Pixels->Num())
	{
		return;
	}

	RequestSplatNavigationRebuild(*StrokeTerrain, Width, Height, TouchedMinX, TouchedMinY, TouchedMaxX, TouchedMaxY);
	if (!UndoHistory || !UndoHistory->CanRecord())
	{
		return;
	}

	// 바뀐 픽셀 사각형의 전/후를 실행 취소 한 단계로 쌓는다
	const int32 RowBytes = (TouchedMaxX - TouchedMinX + 1) * 4;
	TArray<uint8> Before, After;
	Before.Reserve(RowBytes * (TouchedMaxY - TouchedMinY + 1));
	After.Reserve(RowBytes * (TouchedMaxY - TouchedMinY + 1));
	for (int32 Y = TouchedMinY; Y <= TouchedMaxY; ++Y)
	{
		const size_t Offset = (static_cast<size_t>(Y) * Width + TouchedMinX) * 4;
		for (int32 B = 0; B < RowBytes; ++B)
		{
			Before.Add(StartSplat[Offset + B]);
			After.Add((*Pixels)[Offset + B]);
		}
	}
	UndoHistory->Push(MakeUnique<FLandscapeSplatUndoCommand>(FName(StrokeTerrain->GetName()),
		TouchedMinX, TouchedMinY, TouchedMaxX, TouchedMaxY, std::move(Before), std::move(After), PaintDescription(StrokeTool)));
}

void FLandscapeEdMode::EndStroke()
{
	if (bStroking && bPaintStroke)
	{
		EndPaintStroke();
	}
	else if (bStroking && StrokeTerrain && bTouched)
	{
		StrokeTerrain->OnHeightEditFinished();   // 충돌을 새 높이로
		// NavMesh도 새 높이로 (잠깐 뒤에, 이번 획이 바꾼 범위의 타일만)
		RequestNavigationRebuild(*StrokeTerrain, TouchedMinX, TouchedMinY, TouchedMaxX, TouchedMaxY);

		// 바뀐 범위의 전/후 높이를 실행 취소 한 단계로 쌓는다
		if (UndoHistory && UndoHistory->CanRecord())
		{
			const FLandscapeCoordinates Coords = StrokeTerrain->GetCoordinates();
			const TArray<uint16>& Now = StrokeTerrain->GetHeights();
			TArray<uint16> Before, After;
			const int32 Count = (TouchedMaxX - TouchedMinX + 1) * (TouchedMaxY - TouchedMinY + 1);
			Before.Reserve(Count);
			After.Reserve(Count);
			for (int32 Y = TouchedMinY; Y <= TouchedMaxY; ++Y)
				for (int32 X = TouchedMinX; X <= TouchedMaxX; ++X)
				{
					Before.Add(StartHeights[Coords.SampleIndex(X, Y)]);
					After.Add(Now[Coords.SampleIndex(X, Y)]);
				}
			UndoHistory->Push(MakeUnique<FLandscapeHeightUndoCommand>(FName(StrokeTerrain->GetName()),
				TouchedMinX, TouchedMinY, TouchedMaxX, TouchedMaxY, std::move(Before), std::move(After), StrokeDescription(StrokeTool)));
		}
	}
	bStroking = false;
	bPaintStroke = false;
	bTouched = false;
	StrokeTerrain = nullptr;
	WorkHeights.Empty();
	StartHeights.Empty();
	WorkWeights.Empty();
	StartSplat.Empty();
}

void FLandscapeEdMode::ApplyPaintStroke(ALandscape& Terrain, const FVector& Hit, bool bInvert, float DeltaTime, const FLandscapeModePanel& Panel)
{
	int32 Width = 0, Height = 0;
	TArray<uint8>* Pixels = Terrain.GetSplatPixels(Width, Height);
	if (!Pixels || WorkWeights.Num() != Width * Height * 4)
		return;

	const FLandscapeModePanel::FBrushSettings& Brush = Panel.GetBrush();
	const FLandscapeCoordinates Coords = Terrain.GetCoordinates();
	const float Cell = Coords.GetWorldCellSize();
	const float Radius = std::max(Brush.BrushSize * 0.5f * CmToWorld, Cell);

	// 정점 UV = 그리드 / (Size-1)이고, 픽셀 P의 가운데는 UV (P+0.5)/Width. 그래서 픽셀 P ↔ 그리드 (P+0.5) × (Size-1) / Width
	const float PixelsPerCellX = Width / static_cast<float>(Coords.SizeX - 1);
	const float PixelsPerCellY = Height / static_cast<float>(Coords.SizeY - 1);
	const FVector2 CenterGrid = Coords.WorldToGrid(Hit);
	const float CenterPX = CenterGrid.X * PixelsPerCellX - 0.5f;
	const float CenterPY = CenterGrid.Y * PixelsPerCellY - 0.5f;
	const float RadiusPX = Radius * BrushExtent(Panel) / Cell * PixelsPerCellX;
	const float RadiusPY = Radius * BrushExtent(Panel) / Cell * PixelsPerCellY;
	const int32 MinX = std::max(0, static_cast<int32>(std::floor(CenterPX - RadiusPX)));
	const int32 MinY = std::max(0, static_cast<int32>(std::floor(CenterPY - RadiusPY)));
	const int32 MaxX = std::min(Width - 1, static_cast<int32>(std::ceil(CenterPX + RadiusPX)));
	const int32 MaxY = std::min(Height - 1, static_cast<int32>(std::ceil(CenterPY + RadiusPY)));
	if (MinX > MaxX || MinY > MaxY)
		return;

	// 세기: 초당 목표로 다가가는 비율 (Sculpt의 Smooth·Flatten과 같은 규칙)
	const float Blend = std::clamp(std::clamp(Brush.ToolStrength, 0.0f, 1.0f) * DeltaTime * 8.0f, 0.0f, 1.0f);
	const int32 Kernel = std::clamp(Panel.GetSmoothKernelRadius() / 2, 1, 8);
	TArray<float> Snapshot;
	if (StrokeTool == PaintSmooth)
		Snapshot = WorkWeights;   // 이번 프레임 시작 값으로 평균 (앞에서 고친 픽셀이 섞이지 않게)

	for (int32 Y = MinY; Y <= MaxY; ++Y)
	{
		for (int32 X = MinX; X <= MaxX; ++X)
		{
			const float DX = ((X + 0.5f) / PixelsPerCellX - CenterGrid.X) * Cell;
			const float DY = ((Y + 0.5f) / PixelsPerCellY - CenterGrid.Y) * Cell;
			const float Weight = BrushWeightAt(DX, DY, Hit.X + DX, Hit.Y + DY, Radius, Panel);
			if (Weight <= 0.0f)
				continue;
			const float Amount = Blend * Weight;
			const int32 Index = Y * Width + X;
			float* W = WorkWeights.GetData() + Index * 4;

			switch (StrokeTool)
			{
			case PaintBrush:
			{
				const float Target = bInvert ? 0.0f : 1.0f;   // Shift = 지우기
				SetLayerWeight(W, PaintLayer, W[PaintLayer] + (Target - W[PaintLayer]) * Amount);
				break;
			}
			case PaintSmooth:
			{
				float Sum[4] = {};
				int32 Count = 0;
				for (int32 KY = std::max(0, Y - Kernel); KY <= std::min(Height - 1, Y + Kernel); ++KY)
					for (int32 KX = std::max(0, X - Kernel); KX <= std::min(Width - 1, X + Kernel); ++KX)
					{
						const float* N = Snapshot.GetData() + (KY * Width + KX) * 4;
						for (int32 C = 0; C < 4; ++C)
							Sum[C] += N[C];
						++Count;
					}
				for (int32 C = 0; C < 4; ++C)
					W[C] += (Sum[C] / Count - W[C]) * Amount;
				break;
			}
			case PaintFlatten:
				for (int32 C = 0; C < 4; ++C)
					W[C] += (FlattenWeights[C] - W[C]) * Amount;
				break;
			case PaintNoise:
			{
				// 고른 레이어를 노이즈 무늬대로 올리고 내린다 (픽셀 가운데의 그리드 좌표로 샘플해 해상도와 상관없이 같은 무늬)
				const float N = TerrainNoise((X + 0.5f) / PixelsPerCellX, (Y + 0.5f) / PixelsPerCellY, Panel.GetNoiseScale(), Panel.GetNoiseMode());
				SetLayerWeight(W, PaintLayer, W[PaintLayer] + N * Amount);
				break;
			}
			default:
				break;
			}
			WeightsToPixel(W, Pixels->GetData() + Index * 4);
		}
	}

	Terrain.UpdateSplatRegion(MinX, MinY, MaxX, MaxY);
	Terrain.MarkSplatModified();

	if (!bTouched)
	{
		TouchedMinX = MinX; TouchedMinY = MinY; TouchedMaxX = MaxX; TouchedMaxY = MaxY;
		bTouched = true;
	}
	else
	{
		TouchedMinX = std::min(TouchedMinX, MinX); TouchedMinY = std::min(TouchedMinY, MinY);
		TouchedMaxX = std::max(TouchedMaxX, MaxX); TouchedMaxY = std::max(TouchedMaxY, MaxY);
	}
}

void FLandscapeEdMode::ApplyStroke(ALandscape& Terrain, const FVector& Hit, bool bInvert, float DeltaTime, const FLandscapeModePanel& Panel)
{
	const FLandscapeModePanel::FBrushSettings& Brush = Panel.GetBrush();
	const int32 Tool = Panel.GetSculptTool();
	const FLandscapeCoordinates Coords = Terrain.GetCoordinates();
	const float Cell = Coords.GetWorldCellSize();
	const float Radius = std::max(Brush.BrushSize * 0.5f * CmToWorld, Cell);
	const float RawPerMeter = 1.0f / Coords.GetWorldHeightScale();

	// 브러시가 덮는 그리드 범위
	const FVector2 CenterGrid = Coords.WorldToGrid(Hit);
	const float RadiusCells = Radius * BrushExtent(Panel) / Cell;
	const int32 MinX = std::max(0, static_cast<int32>(std::floor(CenterGrid.X - RadiusCells)));
	const int32 MinY = std::max(0, static_cast<int32>(std::floor(CenterGrid.Y - RadiusCells)));
	const int32 MaxX = std::min(Coords.SizeX - 1, static_cast<int32>(std::ceil(CenterGrid.X + RadiusCells)));
	const int32 MaxY = std::min(Coords.SizeY - 1, static_cast<int32>(std::ceil(CenterGrid.Y + RadiusCells)));
	if (MinX > MaxX || MinY > MaxY)
		return;

	// Smooth는 이번 프레임 시작 값을 읽어야 앞에서 고친 칸이 뒤 칸의 평균에 섞이지 않는다
	TArray<float> Snapshot;
	const int32 Kernel = std::clamp(Panel.GetSmoothKernelRadius() / 2, 1, 8);
	if (Tool == Smooth)
		Snapshot = WorkHeights;

	// 세기: Sculpt는 초당 (Strength × 브러시 반지름) m, Smooth·Flatten은 초당 목표로 다가가는 비율
	const float Strength = std::clamp(Brush.ToolStrength, 0.0f, 1.0f);
	const float SculptRaw = Strength * Radius * RawPerMeter * DeltaTime * (bInvert ? -1.0f : 1.0f);
	const float Blend = std::clamp(Strength * DeltaTime * 8.0f, 0.0f, 1.0f);

	if (Tool == Erosion || Tool == Hydro)
	{
		// 시뮬레이션은 이웃 칸끼리 주고받아서 칸마다 따로 계산할 수 없다. 브러시 세기만 먼저 구해 넘긴다
		TArray<float> BrushWeights;
		BrushWeights.SetNum((MaxX - MinX + 1) * (MaxY - MinY + 1));
		for (int32 Y = MinY; Y <= MaxY; ++Y)
			for (int32 X = MinX; X <= MaxX; ++X)
			{
				const float DX = (X - CenterGrid.X) * Cell;
				const float DY = (Y - CenterGrid.Y) * Cell;
				BrushWeights[(Y - MinY) * (MaxX - MinX + 1) + (X - MinX)] =
					BrushWeightAt(DX, DY, Hit.X + DX, Hit.Y + DY, Radius, Panel);
			}
		if (Tool == Erosion)
			ApplyErosion(Coords, MinX, MinY, MaxX, MaxY, BrushWeights, Blend, Panel);
		else
			ApplyHydroErosion(Coords, MinX, MinY, MaxX, MaxY, BrushWeights, Blend, Panel);
	}
	else for (int32 Y = MinY; Y <= MaxY; ++Y)
	{
		for (int32 X = MinX; X <= MaxX; ++X)
		{
			const float DX = (X - CenterGrid.X) * Cell;
			const float DY = (Y - CenterGrid.Y) * Cell;
			const float Weight = BrushWeightAt(DX, DY, Hit.X + DX, Hit.Y + DY, Radius, Panel);
			if (Weight <= 0.0f)
				continue;

			float& H = WorkHeights[Coords.SampleIndex(X, Y)];
			switch (Tool)
			{
			case Sculpt:
				H += SculptRaw * Weight;
				break;
			case Smooth:
			{
				float Sum = 0.0f;
				int32 Count = 0;
				for (int32 KY = std::max(0, Y - Kernel); KY <= std::min(Coords.SizeY - 1, Y + Kernel); ++KY)
					for (int32 KX = std::max(0, X - Kernel); KX <= std::min(Coords.SizeX - 1, X + Kernel); ++KX)
					{
						Sum += Snapshot[Coords.SampleIndex(KX, KY)];
						++Count;
					}
				H += (Sum / Count - H) * Blend * Weight;
				break;
			}
			case Flatten:
			{
				const float Diff = FlattenTargetRaw - H;
				const int32 Mode = Panel.GetFlattenMode();
				if ((Mode == 1 && Diff < 0.0f) || (Mode == 2 && Diff > 0.0f))
					break;   // Raise만 / Lower만
				H += Diff * Blend * Weight;
				break;
			}
			case Noise:
				// Sculpt 속도의 절반 × 노이즈. Shift면 무늬를 뒤집는다
				H += TerrainNoise(static_cast<float>(X), static_cast<float>(Y), Panel.GetNoiseScale(), Panel.GetNoiseMode()) * SculptRaw * 0.5f * Weight;
				break;
			default:
				break;
			}
			H = std::clamp(H, 0.0f, 65535.0f);
		}
	}

	// float 사본 → uint16 원본, 바뀐 범위의 청크만 다시 만든다
	TArray<uint16>& Heights = Terrain.GetMutableHeights();
	for (int32 Y = MinY; Y <= MaxY; ++Y)
		for (int32 X = MinX; X <= MaxX; ++X)
		{
			const int32 Index = Coords.SampleIndex(X, Y);
			Heights[Index] = static_cast<uint16>(std::lround(WorkHeights[Index]));
		}
	Terrain.RebuildChunksInRegion(MinX, MinY, MaxX, MaxY);
	Terrain.MarkHeightsModified();

	// 이번 획이 바꾼 범위를 넓힌다 (실행 취소에 이 범위만 담는다)
	if (!bTouched)
	{
		TouchedMinX = MinX; TouchedMinY = MinY; TouchedMaxX = MaxX; TouchedMaxY = MaxY;
		bTouched = true;
	}
	else
	{
		TouchedMinX = std::min(TouchedMinX, MinX); TouchedMinY = std::min(TouchedMinY, MinY);
		TouchedMaxX = std::max(TouchedMaxX, MaxX); TouchedMaxY = std::max(TouchedMaxY, MaxY);
	}
}

namespace
{
	// 8방향 이웃 (대각선은 거리 √2라 기울기를 그만큼 나눠 본다)
	constexpr int32 NeighborX[8] = { -1, 0, 1, -1, 1, -1, 0, 1 };
	constexpr int32 NeighborY[8] = { -1, -1, -1, 0, 0, 1, 1, 1 };
	constexpr float NeighborDistance[8] = { 1.41421356f, 1.0f, 1.41421356f, 1.0f, 1.0f, 1.41421356f, 1.0f, 1.41421356f };
}

void FLandscapeEdMode::ApplyErosion(const FLandscapeCoordinates& Coords, int32 MinX, int32 MinY, int32 MaxX, int32 MaxY,
	const TArray<float>& BrushWeights, float Blend, const FLandscapeModePanel& Panel)
{
	// 열 침식 (UE Erosion): 이웃보다 Threshold 넘게 높은 칸은 넘는 만큼의 절반을 가장 낮은 이웃으로 흘려보낸다.
	// 가파른 비탈이 무너져 Threshold 기울기로 눕는다. 한 번에 옮기는 양은 Surface Thickness로 제한한다.
	const FLandscapeModePanel::FErosionSettings Settings = Panel.GetErosion();
	const int32 Width = MaxX - MinX + 1;
	const int32 Height = MaxY - MinY + 1;
	if (Width < 2 || Height < 2)
		return;

	TArray<float> Local;
	TArray<float> NoiseFactor;   // 칸마다 옮기는 양에 곱한다 (0~1). 침식이 고르지 않고 결이 생긴다
	Local.SetNum(Width * Height);
	NoiseFactor.SetNum(Width * Height);
	for (int32 Y = 0; Y < Height; ++Y)
		for (int32 X = 0; X < Width; ++X)
		{
			Local[Y * Width + X] = WorkHeights[Coords.SampleIndex(MinX + X, MinY + Y)];
			NoiseFactor[Y * Width + X] = 0.5f + 0.5f * TerrainNoise(static_cast<float>(MinX + X), static_cast<float>(MinY + Y), Settings.NoiseScale, 0);
		}

	const float Threshold = static_cast<float>(std::max(Settings.Threshold, 0));
	const float MaxMove = std::max(Settings.SurfaceThickness, 1) / 16.0f;
	const bool bRemove = Settings.NoiseMode != 1;   // Raise면 쌓기만
	const bool bDeposit = Settings.NoiseMode != 2;  // Lower면 깎기만
	for (int32 Iteration = 0; Iteration < std::clamp(Settings.Iterations, 1, 300); ++Iteration)
	{
		for (int32 Y = 0; Y < Height; ++Y)
			for (int32 X = 0; X < Width; ++X)
			{
				const int32 Index = Y * Width + X;
				if (BrushWeights[Index] <= 0.0f)
					continue;
				int32 Lowest = -1;
				float LowestDrop = Threshold;
				for (int32 N = 0; N < 8; ++N)
				{
					const int32 NX = X + NeighborX[N], NY = Y + NeighborY[N];
					if (NX < 0 || NY < 0 || NX >= Width || NY >= Height)
						continue;
					const float Drop = (Local[Index] - Local[NY * Width + NX]) / NeighborDistance[N];
					if (Drop > LowestDrop)
					{
						LowestDrop = Drop;
						Lowest = NY * Width + NX;
					}
				}
				if (Lowest < 0)
					continue;
				const float Move = std::min((LowestDrop - Threshold) * 0.5f, MaxMove) * NoiseFactor[Index];
				if (bRemove)
					Local[Index] -= Move;
				if (bDeposit)
					Local[Lowest] += Move;
			}
	}

	for (int32 Y = 0; Y < Height; ++Y)
		for (int32 X = 0; X < Width; ++X)
		{
			float& H = WorkHeights[Coords.SampleIndex(MinX + X, MinY + Y)];
			H = std::clamp(H + (Local[Y * Width + X] - H) * Blend * BrushWeights[Y * Width + X], 0.0f, 65535.0f);
		}
}

void FLandscapeEdMode::ApplyHydroErosion(const FLandscapeCoordinates& Coords, int32 MinX, int32 MinY, int32 MaxX, int32 MaxY,
	const TArray<float>& BrushWeights, float Blend, const FLandscapeModePanel& Panel)
{
	// 물 침식 (UE Hydro Erosion을 줄인 격자 모델). 반복마다
	//   1) 물이 땅을 녹여 퇴적물로 싣는다 (싣는 양 = 물 × Sediment Capacity까지)
	//   2) 물과 퇴적물이 (땅 + 물) 높이가 낮은 이웃으로 흐른다
	//   3) 물이 증발하고, 실을 수 있는 양을 넘는 퇴적물은 그 자리에 쌓인다
	// 그래서 비탈 위는 파이고 골짜기·비탈 아래에 흙이 쌓인다.
	const FLandscapeModePanel::FHydroSettings Settings = Panel.GetHydro();
	const int32 Width = MaxX - MinX + 1;
	const int32 Height = MaxY - MinY + 1;
	if (Width < 2 || Height < 2)
		return;
	const int32 Count = Width * Height;

	TArray<float> Ground, Water, Sediment, DeltaWater, DeltaSediment;
	Ground.SetNum(Count);
	Water.SetNum(Count);
	Sediment.SetNum(Count);
	DeltaWater.SetNum(Count);
	DeltaSediment.SetNum(Count);
	const float Rain = static_cast<float>(std::max(Settings.RainAmount, 1));
	for (int32 Y = 0; Y < Height; ++Y)
		for (int32 X = 0; X < Width; ++X)
		{
			const int32 Index = Y * Width + X;
			Ground[Index] = WorkHeights[Coords.SampleIndex(MinX + X, MinY + Y)];
			Water[Index] = Rain * (Settings.InitialRain == 1 ? BrushWeights[Index] : 1.0f);
			Sediment[Index] = 0.0f;
		}

	constexpr float DissolveRate = 0.02f;   // 반복마다 물 양에 대해 녹이는 비율
	constexpr float Evaporation = 0.04f;
	const float Capacity = std::clamp(Settings.SedimentCapacity, 0.01f, 1.0f);
	for (int32 Iteration = 0; Iteration < std::clamp(Settings.Iterations, 1, 300); ++Iteration)
	{
		for (int32 Index = 0; Index < Count; ++Index)
		{
			const float Dissolve = std::min(DissolveRate * Water[Index], std::max(0.0f, Capacity * Water[Index] - Sediment[Index]));
			Ground[Index] -= Dissolve;
			Sediment[Index] += Dissolve;
			DeltaWater[Index] = 0.0f;
			DeltaSediment[Index] = 0.0f;
		}

		for (int32 Y = 0; Y < Height; ++Y)
			for (int32 X = 0; X < Width; ++X)
			{
				const int32 Index = Y * Width + X;
				if (Water[Index] <= 1e-4f)
					continue;
				const float Level = Ground[Index] + Water[Index];
				float Diffs[8] = {};
				int32 Lower[8] = {};
				int32 LowerCount = 0;
				float DiffSum = 0.0f;
				for (int32 N = 0; N < 8; ++N)
				{
					const int32 NX = X + NeighborX[N], NY = Y + NeighborY[N];
					if (NX < 0 || NY < 0 || NX >= Width || NY >= Height)
						continue;
					const int32 NIndex = NY * Width + NX;
					const float Diff = Level - (Ground[NIndex] + Water[NIndex]);
					if (Diff > 0.0f)
					{
						Diffs[LowerCount] = Diff;
						Lower[LowerCount++] = NIndex;
						DiffSum += Diff;
					}
				}
				if (LowerCount == 0)
					continue;
				// 자기와 낮은 이웃들의 평균 수면까지만 내보낸다 (넘치게 보내면 출렁인다)
				const float MoveWater = std::min(Water[Index], DiffSum / (LowerCount + 1));
				const float MoveSediment = Sediment[Index] * (MoveWater / Water[Index]);
				for (int32 L = 0; L < LowerCount; ++L)
				{
					const float Share = Diffs[L] / DiffSum;
					DeltaWater[Lower[L]] += MoveWater * Share;
					DeltaSediment[Lower[L]] += MoveSediment * Share;
				}
				DeltaWater[Index] -= MoveWater;
				DeltaSediment[Index] -= MoveSediment;
			}

		for (int32 Index = 0; Index < Count; ++Index)
		{
			Water[Index] = std::max(0.0f, Water[Index] + DeltaWater[Index]) * (1.0f - Evaporation);
			Sediment[Index] = std::max(0.0f, Sediment[Index] + DeltaSediment[Index]);
			const float Excess = Sediment[Index] - Capacity * Water[Index];
			if (Excess > 0.0f)
			{
				Ground[Index] += Excess;
				Sediment[Index] -= Excess;
			}
		}
	}

	for (int32 Y = 0; Y < Height; ++Y)
		for (int32 X = 0; X < Width; ++X)
		{
			const int32 Index = Y * Width + X;
			float& H = WorkHeights[Coords.SampleIndex(MinX + X, MinY + Y)];
			const float Result = Ground[Index] + Sediment[Index];   // 남은 퇴적물은 마지막에 그 자리에 내려놓는다
			H = std::clamp(H + (Result - H) * Blend * BrushWeights[Index], 0.0f, 65535.0f);
		}
}

bool FLandscapeEdMode::GetLandscapeCenterCm(UWorld* World, float& OutXCm, float& OutYCm)
{
	const ALandscape* Terrain = FindTerrain(World);
	if (!Terrain)
		return false;
	const FLandscapeCoordinates Coords = Terrain->GetCoordinates();
	const float Cell = Coords.GetWorldCellSize();
	OutXCm = (Coords.Origin.X + (Coords.SizeX - 1) * Cell * 0.5f) / CmToWorld;
	OutYCm = (Coords.Origin.Y + (Coords.SizeY - 1) * Cell * 0.5f) / CmToWorld;
	return true;
}

bool FLandscapeEdMode::ApplyMirror(UWorld* World, float PointXCm, float PointYCm, int32 Op, FEditorUndoHistory* History, FString& OutMessage)
{
	ALandscape* Terrain = FindTerrain(World);
	if (!Terrain)
	{
		OutMessage = "No landscape in this level";
		return false;
	}
	const FLandscapeCoordinates Coords = Terrain->GetCoordinates();
	const FVector2 MirrorGrid = Coords.WorldToGrid(FVector(PointXCm * CmToWorld, PointYCm * CmToWorld, 0.0f));
	const bool bAlongX = Op == 0 || Op == 1;
	const bool bToPositive = Op == 0 || Op == 2;   // -X → +X: 음수 쪽을 원본으로 양수 쪽을 덮는다
	const float Mirror = bAlongX ? MirrorGrid.X : MirrorGrid.Y;
	const int32 AxisSize = bAlongX ? Coords.SizeX : Coords.SizeY;

	const TArray<uint16> Before = Terrain->GetHeights();
	TArray<uint16>& Heights = Terrain->GetMutableHeights();
	int32 MinChanged = INT32_MAX, MaxChanged = -1;
	for (int32 Y = 0; Y < Coords.SizeY; ++Y)
		for (int32 X = 0; X < Coords.SizeX; ++X)
		{
			const int32 C = bAlongX ? X : Y;
			if (bToPositive ? C <= Mirror : C >= Mirror)
				continue;
			const float Source = 2.0f * Mirror - C;   // 기준선 건너편의 같은 거리
			if (Source < 0.0f || Source > AxisSize - 1)
				continue;   // 건너편이 지형 밖
			const int32 S0 = std::min(static_cast<int32>(Source), AxisSize - 2);
			const float F = Source - S0;
			const uint16 A = Before[bAlongX ? Coords.SampleIndex(S0, Y) : Coords.SampleIndex(X, S0)];
			const uint16 B = Before[bAlongX ? Coords.SampleIndex(S0 + 1, Y) : Coords.SampleIndex(X, S0 + 1)];
			Heights[Coords.SampleIndex(X, Y)] = static_cast<uint16>(std::clamp(std::lround(A + (B - A) * F), 0L, 65535L));
			MinChanged = std::min(MinChanged, C);
			MaxChanged = std::max(MaxChanged, C);
		}
	if (MaxChanged < 0)
	{
		OutMessage = "Nothing to mirror: the mirror point is outside the landscape";
		return false;
	}

	const int32 MinX = bAlongX ? MinChanged : 0;
	const int32 MaxX = bAlongX ? MaxChanged : Coords.SizeX - 1;
	const int32 MinY = bAlongX ? 0 : MinChanged;
	const int32 MaxY = bAlongX ? Coords.SizeY - 1 : MaxChanged;
	Terrain->RebuildChunksInRegion(MinX, MinY, MaxX, MaxY);
	Terrain->MarkHeightsModified();
	Terrain->OnHeightEditFinished();
	RequestNavigationRebuild(*Terrain, MinX, MinY, MaxX, MaxY);

	if (History && History->CanRecord())
	{
		TArray<uint16> RegionBefore, RegionAfter;
		RegionBefore.Reserve((MaxX - MinX + 1) * (MaxY - MinY + 1));
		RegionAfter.Reserve((MaxX - MinX + 1) * (MaxY - MinY + 1));
		for (int32 Y = MinY; Y <= MaxY; ++Y)
			for (int32 X = MinX; X <= MaxX; ++X)
			{
				RegionBefore.Add(Before[Coords.SampleIndex(X, Y)]);
				RegionAfter.Add(Heights[Coords.SampleIndex(X, Y)]);
			}
		History->Push(MakeUnique<FLandscapeHeightUndoCommand>(FName(Terrain->GetName()), MinX, MinY, MaxX, MaxY,
			std::move(RegionBefore), std::move(RegionAfter), "Landscape Mirror"));
	}
	OutMessage = std::format("Mirrored {} {} of heights", MaxChanged - MinChanged + 1, bAlongX ? "columns" : "rows");
	return true;
}

float FLandscapeEdMode::BrushExtent(const FLandscapeModePanel& Panel) const
{
	return (Panel.GetBrush().BrushType == 1 && !BrushAlpha.Values.IsEmpty()) ? 1.41421356f : 1.0f;
}

bool FLandscapeEdMode::UpdateBrushAlpha(const FLandscapeModePanel& Panel)
{
	const FLandscapeModePanel::FBrushSettings& Brush = Panel.GetBrush();
	if (Brush.BrushType != 1 && Brush.BrushType != 2)
		return false;
	const int32 Channel = std::clamp(Brush.AlphaChannel, 0, 3);
	if (Brush.AlphaTexture != BrushAlpha.Path || Channel != BrushAlpha.Channel)
	{
		// 패널에서 고른 이미지를 CPU로 한 번 읽어 고른 채널만 0~1로 들고 있는다 (못 읽으면 Circle처럼 동작)
		BrushAlpha = FBrushAlpha{};
		BrushAlpha.Path = Brush.AlphaTexture;
		BrushAlpha.Channel = Channel;
		if (!Brush.AlphaTexture.empty())
		{
			const FImageData Image = ImageLoader::Load(FPaths::ResolveEngineResourcePath(Brush.AlphaTexture));
			if (Image.IsValid() && Image.BytesPerPixel == 4 && Image.Width > 0 && Image.Height > 0)
			{
				BrushAlpha.Width = static_cast<int32>(Image.Width);
				BrushAlpha.Height = static_cast<int32>(Image.Height);
				BrushAlpha.Values.SetNum(BrushAlpha.Width * BrushAlpha.Height);
				for (int32 I = 0; I < BrushAlpha.Values.Num(); ++I)
					BrushAlpha.Values[I] = Image.Pixels[I * 4 + Channel] / 255.0f;
			}
			else
			{
				HTR_LOG(Warning, "Landscape brush: cannot read '{}'", Brush.AlphaTexture);
			}
		}
	}
	return !BrushAlpha.Values.IsEmpty();
}

float FLandscapeEdMode::SampleBrushAlpha(float U, float V, bool bWrap) const
{
	// 쌍선형. U, V는 0~1 (V = 0이 이미지 위). Wrap이면 반복, 아니면 가장자리 값
	if (BrushAlpha.Values.IsEmpty())
		return 1.0f;
	if (bWrap)
	{
		U -= std::floor(U);
		V -= std::floor(V);
	}
	const int32 W = BrushAlpha.Width, H = BrushAlpha.Height;
	const float PX = std::clamp(U * W - 0.5f, 0.0f, static_cast<float>(W - 1));
	const float PY = std::clamp(V * H - 0.5f, 0.0f, static_cast<float>(H - 1));
	const int32 X0 = static_cast<int32>(PX), Y0 = static_cast<int32>(PY);
	const int32 X1 = bWrap ? (X0 + 1) % W : std::min(X0 + 1, W - 1);
	const int32 Y1 = bWrap ? (Y0 + 1) % H : std::min(Y0 + 1, H - 1);
	const float FX = PX - X0, FY = PY - Y0;
	auto At = [&](int32 X, int32 Y) { return BrushAlpha.Values[Y * W + X]; };
	const float Top = At(X0, Y0) + (At(X1, Y0) - At(X0, Y0)) * FX;
	const float Bottom = At(X0, Y1) + (At(X1, Y1) - At(X0, Y1)) * FX;
	return Top + (Bottom - Top) * FY;
}

float FLandscapeEdMode::BrushWeightAt(float DX, float DY, float WorldX, float WorldY, float Radius, const FLandscapeModePanel& Panel) const
{
	const FLandscapeModePanel::FBrushSettings& Brush = Panel.GetBrush();
	const bool bTexture = (Brush.BrushType == 1 || Brush.BrushType == 2) && !BrushAlpha.Values.IsEmpty();
	const float Rotation = Brush.AlphaRotation * 3.14159265f / 180.0f;

	if (bTexture && Brush.BrushType == 1)
	{
		// Alpha: 브러시 크기의 정사각형에 텍스처 한 장을 도장처럼 찍는다. 감쇠는 정사각형 가장자리 쪽으로
		const float Angle = Rotation + (Brush.bAlphaAutoRotate ? StrokeAngle : 0.0f);
		const float C = std::cos(Angle), S = std::sin(Angle);
		const float LX = (DX * C + DY * S) / Radius;    // -1~1
		const float LY = (-DX * S + DY * C) / Radius;
		const float Edge = std::max(std::fabs(LX), std::fabs(LY));
		if (Edge >= 1.0f)
			return 0.0f;
		const float Falloff = BrushWeight(Edge, Brush.BrushFalloff, Brush.FalloffType);
		return Falloff * SampleBrushAlpha(LX * 0.5f + 0.5f, 0.5f - LY * 0.5f, false);   // 이미지 위쪽 = 브러시 +Y
	}

	const float Falloff = BrushWeight(std::sqrt(DX * DX + DY * DY) / Radius, Brush.BrushFalloff, Brush.FalloffType);
	if (!bTexture || Falloff <= 0.0f)
		return Falloff;

	// Pattern: 텍스처가 월드에 PatternScale 간격으로 깔려 있고, 브러시는 그 무늬를 따라 칠한다 (브러시를 옮겨도 무늬는 그대로)
	const float Tile = std::max(Brush.PatternScale, 1.0f) * CmToWorld;
	const float C = std::cos(Rotation), S = std::sin(Rotation);
	const float U = (WorldX * C + WorldY * S) / Tile;
	const float V = (-WorldX * S + WorldY * C) / Tile;
	return Falloff * SampleBrushAlpha(U, -V, true);
}

void FLandscapeEdMode::DrawRamp(UWorld* World, const FLandscapeModePanel& Panel) const
{
	// 찍은 점 (세로 막대 + 작은 구), 두 점이면 비탈의 가운데 선·양옆 가장자리·감쇠 시작선
	const FVector4 PointColor(1.0f, 0.85f, 0.2f, 1.0f);
	const float HalfWidth = std::max(Panel.GetRampWidth() * 0.5f * CmToWorld, 0.01f);
	const float Marker = std::max(HalfWidth * 0.08f, 0.2f);
	for (int32 I = 0; I < RampPointCount; ++I)
	{
		DrawDebugSphere(World, RampPoints[I], Marker, 12, PointColor);
		DrawDebugLine(World, RampPoints[I], RampPoints[I] + FVector(0.0f, 0.0f, Marker * 6.0f), PointColor);
	}
	if (RampPointCount < 2)
		return;
	const FVector A = RampPoints[0], B = RampPoints[1];
	const float DX = B.X - A.X, DY = B.Y - A.Y;
	const float Length = std::sqrt(DX * DX + DY * DY);
	if (Length < 1e-4f)
		return;
	const FVector Side(-DY / Length, DX / Length, 0.0f);   // 비탈 방향에 수직 (XY)
	const float Inner = HalfWidth * (1.0f - std::clamp(Panel.GetRampSideFalloff(), 0.0f, 1.0f));
	const FVector Lift(0.0f, 0.0f, 0.05f);
	DrawDebugLine(World, A + Lift, B + Lift, PointColor);
	for (int32 SideIndex = 0; SideIndex < 2; ++SideIndex)
	{
		const float Sign = SideIndex == 0 ? -1.0f : 1.0f;
		DrawDebugLine(World, A + Side * (HalfWidth * Sign) + Lift, B + Side * (HalfWidth * Sign) + Lift, BrushOuterColor);
		if (Inner < HalfWidth - 1e-3f)
			DrawDebugLine(World, A + Side * (Inner * Sign) + Lift, B + Side * (Inner * Sign) + Lift, BrushInnerColor);
	}
	DrawDebugLine(World, A - Side * HalfWidth + Lift, A + Side * HalfWidth + Lift, BrushOuterColor);
	DrawDebugLine(World, B - Side * HalfWidth + Lift, B + Side * HalfWidth + Lift, BrushOuterColor);
}

bool FLandscapeEdMode::ApplyRamp(UWorld* World, float WidthCm, float SideFalloff, FString& OutMessage)
{
	ALandscape* Terrain = FindTerrain(World);
	if (!Terrain)
	{
		OutMessage = "No landscape in this level";
		return false;
	}
	if (RampPointCount < 2)
	{
		OutMessage = "Click two points on the landscape first";
		return false;
	}
	EndStroke();

	const FLandscapeCoordinates Coords = Terrain->GetCoordinates();
	const float Cell = Coords.GetWorldCellSize();
	const FVector2 GA = Coords.WorldToGrid(RampPoints[0]);
	const FVector2 GB = Coords.WorldToGrid(RampPoints[1]);
	const float DX = GB.X - GA.X, DY = GB.Y - GA.Y;
	const float Length2 = DX * DX + DY * DY;
	if (Length2 < 1.0f)
	{
		OutMessage = "The two points are too close (less than one cell apart)";
		return false;
	}

	// 폭은 그리드 칸 단위로. 가운데 Inner까지는 비탈 높이 그대로, 그 바깥은 원래 지형으로 부드럽게 돌아간다
	const float HalfWidth = std::max(WidthCm * 0.5f * CmToWorld / Cell, 1.0f);
	const float Inner = HalfWidth * (1.0f - std::clamp(SideFalloff, 0.0f, 1.0f));
	const float RawA = (RampPoints[0].Z - Coords.Origin.Z) / Coords.GetWorldHeightScale() + TERRAIN_HEIGHT_MID;
	const float RawB = (RampPoints[1].Z - Coords.Origin.Z) / Coords.GetWorldHeightScale() + TERRAIN_HEIGHT_MID;

	const int32 MinX = std::max(0, static_cast<int32>(std::floor(std::min(GA.X, GB.X) - HalfWidth)));
	const int32 MinY = std::max(0, static_cast<int32>(std::floor(std::min(GA.Y, GB.Y) - HalfWidth)));
	const int32 MaxX = std::min(Coords.SizeX - 1, static_cast<int32>(std::ceil(std::max(GA.X, GB.X) + HalfWidth)));
	const int32 MaxY = std::min(Coords.SizeY - 1, static_cast<int32>(std::ceil(std::max(GA.Y, GB.Y) + HalfWidth)));
	if (MinX > MaxX || MinY > MaxY)
	{
		OutMessage = "The ramp is outside the landscape";
		return false;
	}

	TArray<uint16>& Heights = Terrain->GetMutableHeights();
	TArray<uint16> Before, After;
	Before.Reserve((MaxX - MinX + 1) * (MaxY - MinY + 1));
	After.Reserve((MaxX - MinX + 1) * (MaxY - MinY + 1));
	int32 Changed = 0;
	for (int32 Y = MinY; Y <= MaxY; ++Y)
		for (int32 X = MinX; X <= MaxX; ++X)
		{
			const int32 Index = Coords.SampleIndex(X, Y);
			Before.Add(Heights[Index]);
			// 선분 위 가장 가까운 점까지의 거리. 선분 양 끝 밖은 건드리지 않는다
			const float T = ((X - GA.X) * DX + (Y - GA.Y) * DY) / Length2;
			if (T >= 0.0f && T <= 1.0f)
			{
				const float CX = GA.X + DX * T - X, CY = GA.Y + DY * T - Y;
				const float Distance = std::sqrt(CX * CX + CY * CY);
				if (Distance < HalfWidth)
				{
					float Weight = 1.0f;
					if (Distance > Inner)
					{
						const float F = (Distance - Inner) / std::max(HalfWidth - Inner, 1e-4f);
						Weight = 1.0f - F * F * (3.0f - 2.0f * F);
					}
					const float Target = RawA + (RawB - RawA) * T;
					const float Current = Heights[Index];
					const uint16 New = static_cast<uint16>(std::clamp(std::lround(Current + (Target - Current) * Weight), 0L, 65535L));
					Changed += New != Heights[Index] ? 1 : 0;
					Heights[Index] = New;
				}
			}
			After.Add(Heights[Index]);
		}
	if (Changed == 0)
	{
		OutMessage = "The terrain already matches the ramp";
		return true;
	}

	Terrain->RebuildChunksInRegion(MinX, MinY, MaxX, MaxY);
	Terrain->MarkHeightsModified();
	Terrain->OnHeightEditFinished();
	RequestNavigationRebuild(*Terrain, MinX, MinY, MaxX, MaxY);
	if (UndoHistory && UndoHistory->CanRecord())
		UndoHistory->Push(MakeUnique<FLandscapeHeightUndoCommand>(FName(Terrain->GetName()), MinX, MinY, MaxX, MaxY,
			std::move(Before), std::move(After), "Landscape Ramp"));
	OutMessage = std::format("Ramp added ({} samples changed)", Changed);
	return true;
}

void FLandscapeEdMode::RequestNavigationRebuild(const ALandscape& Terrain, int32 MinX, int32 MinY, int32 MaxX, int32 MaxY)
{
	// 샘플 → 월드 XY. 바뀐 샘플에 닿는 삼각형까지 들어가게 한 칸씩 넓힌다
	const FLandscapeCoordinates Coords = Terrain.GetCoordinates();
	const float Cell = Coords.GetWorldCellSize();
	const FVector Min(Coords.Origin.X + (MinX - 1) * Cell, Coords.Origin.Y + (MinY - 1) * Cell, 0.0f);
	const FVector Max(Coords.Origin.X + (MaxX + 1) * Cell, Coords.Origin.Y + (MaxY + 1) * Cell, 0.0f);
	if (NavRebuildDelay < 0.0f)
	{
		NavDirtyMin = Min;
		NavDirtyMax = Max;
	}
	else
	{
		NavDirtyMin = FVector(std::min(NavDirtyMin.X, Min.X), std::min(NavDirtyMin.Y, Min.Y), 0.0f);
		NavDirtyMax = FVector(std::max(NavDirtyMax.X, Max.X), std::max(NavDirtyMax.Y, Max.Y), 0.0f);
	}
	NavRebuildDelay = NavRebuildIdleSeconds;
}

void FLandscapeEdMode::TickNavigationRebuild(UWorld* World, float DeltaTime)
{
	if (NavRebuildDelay < 0.0f)
		return;
	if (bStroking)
	{
		NavRebuildDelay = NavRebuildIdleSeconds;   // 칠하는 중에는 미룬다
		return;
	}
	NavRebuildDelay -= DeltaTime;
	if (NavRebuildDelay > 0.0f)
		return;
	NavRebuildDelay = -1.0f;

	// 이미 NavMesh가 있는 레벨만 다시 만든다. 한 번도 빌드하지 않은 레벨은 사용자가 Build Navigation을 누를 때까지 둔다.
	// 다시 만들지 않으면 조각 전 높이의 NavMesh가 언덕 속에 묻혀 오버레이가 안 보이고, 경로도 옛 지형을 따른다.
	// 전체가 아니라 바뀐 범위에 걸친 타일(브러시 하나면 보통 1~4개)만 다시 만든다.
	FNavigationSubsystem* Navigation = World ? World->GetSubsystem<FNavigationSubsystem>() : nullptr;
	if (Navigation && Navigation->GetDebugGeometry())
		Navigation->RebuildTilesInBounds(FBox{ NavDirtyMin, NavDirtyMax });
}

bool FLandscapeEdMode::Tick(UWorld* World, const FRay& Ray, bool bLeftDown, bool bShiftDown, float DeltaTime, const FLandscapeModePanel& Panel)
{
	const bool bPressed = bLeftDown && !bWasLeftDown;
	bWasLeftDown = bLeftDown;
	UpdateBrushAlpha(Panel);   // 고른 텍스처가 바뀌었으면 다시 읽는다

	ALandscape* Terrain = FindTerrain(World);
	if (!Terrain || (bStroking && Terrain != StrokeTerrain))
	{
		EndStroke();
		return false;
	}

	FVector Hit;
	// 조각 획 동안에는 획 시작 때의 지형에 쏜다. 마우스를 가만히 두면 브러시가 처음 자리에 머물러 그 자리가 계속 솟는다
	const bool bHit = (bStroking && !bPaintStroke && bLeftDown)
		? TraceStrokeStart(Terrain->GetCoordinates(), Ray, Hit)
		: TraceTerrain(*Terrain, Ray, Hit);
	const bool bSculptTab = Panel.GetTab() == FLandscapeModePanel::ETab::Sculpt;
	const bool bPaintTab = Panel.GetTab() == FLandscapeModePanel::ETab::Paint;
	const bool bBrushTab = bSculptTab || bPaintTab;
	const int32 Tool = Panel.GetSculptTool();
	const int32 PaintTool = Panel.GetPaintTool();
	// Ramp: 브러시 대신 클릭으로 두 점을 찍는다. 세 번째 클릭은 처음부터 다시. 적용은 패널의 Add Ramp
	if (bSculptTab && Tool == Ramp)
	{
		EndStroke();
		DrawRamp(World, Panel);
		if (bHit)
			DrawDebugLine(World, Hit, Hit + FVector(0.0f, 0.0f, Terrain->GetCoordinates().GetWorldCellSize() * 2.0f), BrushOuterColor);
		if (bPressed && bHit)
		{
			if (RampPointCount >= 2)
				RampPointCount = 0;
			RampPoints[RampPointCount++] = Hit;
		}
		return bLeftDown && (bHit || bStroking);
	}

	const bool bToolImplemented =
		(bSculptTab && (Tool == Sculpt || Tool == Smooth || Tool == Flatten || Tool == Erosion || Tool == Hydro || Tool == Noise))
		|| (bPaintTab && (PaintTool == PaintBrush || PaintTool == PaintSmooth || PaintTool == PaintFlatten || PaintTool == PaintNoise));

	if (bHit && bBrushTab)
	{
		const FLandscapeModePanel::FBrushSettings& Brush = Panel.GetBrush();
		const float Radius = Brush.BrushSize * 0.5f * CmToWorld;
		const bool bAlpha = Brush.BrushType == 1 && UpdateBrushAlpha(Panel);
		const float Angle = Brush.AlphaRotation * 3.14159265f / 180.0f + (Brush.bAlphaAutoRotate ? StrokeAngle : 0.0f);
		DrawBrush(World, *Terrain, Hit, Radius, Radius * (1.0f - std::clamp(Brush.BrushFalloff, 0.0f, 1.0f)), bAlpha, bAlpha ? Angle : 0.0f);
	}

	if (!bLeftDown)
		bStrokeRejected = false;
	// 획 도중 탭을 바꾸면 그 획을 끝낸다 (Sculpt 획과 Paint 획은 담는 것이 다르다)
	if (!bLeftDown || !bToolImplemented || (bStroking && bPaintStroke != bPaintTab))
	{
		EndStroke();
		return bLeftDown && bBrushTab;   // 아직 없는 도구로 누른 클릭도 선택으로 넘기지 않는다
	}

	if (!bStroking)
	{
		if (!bHit)
			return false;   // 지형 밖에서 누른 클릭은 평소처럼 선택으로
		if (bStrokeRejected)
			return true;
		if (!BeginStroke(*Terrain, Hit, Panel))
		{
			bStrokeRejected = true;   // 칠할 수 없는 SplatMap. 버튼을 놓을 때까지 다시 시도하지 않는다
			return true;
		}
	}

	if (bHit)
	{
		// Apply Without Moving이 꺼져 있으면 마우스가 움직였을 때만 칠한다
		const bool bMoved = (Hit - LastHit).Length() > 1e-3f;
		// Alpha Auto-Rotate: 끄는 방향으로 도장을 돌린다 (조금만 움직였을 때 흔들리지 않게 브러시 반지름의 5%를 넘을 때만)
		const float DragX = Hit.X - RotateAnchor.X, DragY = Hit.Y - RotateAnchor.Y;
		if (std::sqrt(DragX * DragX + DragY * DragY) > Panel.GetBrush().BrushSize * 0.5f * CmToWorld * 0.05f)
		{
			StrokeAngle = std::atan2(DragY, DragX);
			RotateAnchor = Hit;
		}
		if (Panel.GetBrush().bApplyWithoutMoving || bMoved)
		{
			if (bPaintStroke)
				ApplyPaintStroke(*Terrain, Hit, bShiftDown, DeltaTime, Panel);
			else
				ApplyStroke(*Terrain, Hit, bShiftDown, DeltaTime, Panel);
		}
		LastHit = Hit;
	}
	return true;
}
