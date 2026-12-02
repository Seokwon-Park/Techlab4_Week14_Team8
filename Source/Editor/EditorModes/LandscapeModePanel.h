// Source/Editor/EditorModes/LandscapeModePanel.h
// UE5 Landscape 모드 툴킷 패널 (Shift+2). 값만 들고, 실제 편집은 FLandscapeEdMode가 한다.
// 동작하는 것: Manage > New(Create/Import), Sculpt(Sculpt/Smooth/Flatten/Ramp/Erosion/Hydro/Noise/Mirror), Paint(Paint/Smooth/Flatten/Noise),
// 브러시 모양 Circle/Alpha/Pattern.
// 나머지는 UI만.
// 탭 구성은 UE5와 같다: Manage(새 지형·컴포넌트 관리) / Sculpt(높이 브러시) / Paint(Splat 레이어 칠하기).
#pragma once

#include "Editor/EditorModes/ModeToolkitUI.h"

class FLandscapeModePanel : public ModeToolkitUI::FModePanelBase
{
public:
	FLandscapeModePanel() : FModePanelBase(EEditorModeID::Landscape) {}
	const char* GetPanelName() const override { return "Landscape"; }

	enum class ETab : int { Manage, Sculpt, Paint };

	// 이후 브러시 구현이 읽을 값들. UE와 같은 이름·기본값·단위(cm)를 쓴다.
	struct FBrushSettings
	{
		int BrushType = 0;          // 0 Circle, 1 Alpha, 2 Pattern, 3 Component
		int FalloffType = 0;        // 0 Smooth, 1 Linear, 2 Spherical, 3 Tip
		float ToolStrength = 0.3f;
		float BrushSize = 2048.0f;  // 지름 (cm)
		float BrushFalloff = 0.5f;  // 0 = 단단한 가장자리, 1 = 가운데부터 감쇠
		bool bUseClayBrush = false;
		bool bApplyWithoutMoving = true;
		// Alpha(텍스처 도장)·Pattern(월드에 깔린 텍스처) 브러시
		FString AlphaTexture;        // Content/Terrain/Brushes 아래 이미지. 비어 있으면 Circle처럼 동작
		int AlphaChannel = 0;        // 0 R, 1 G, 2 B, 3 A
		float AlphaRotation = 0.0f;  // 도
		bool bAlphaAutoRotate = true;   // Alpha: 브러시를 끄는 방향으로 돌린다
		float PatternScale = 4096.0f;   // Pattern: 텍스처 한 장이 덮는 크기 (cm)
	};

	ETab GetTab() const { return static_cast<ETab>(Tab); }
	int GetSculptTool() const { return SculptTool; }
	int GetPaintTool() const { return PaintTool; }
	int GetPaintLayer() const { return PaintLayer; }
	const FBrushSettings& GetBrush() const { return Brush; }
	int GetSmoothKernelRadius() const { return SmoothKernelRadius; }
	int GetFlattenMode() const { return FlattenMode; }                // 0 Both, 1 Raise, 2 Lower
	bool UsesFlattenTarget() const { return bFlattenTarget; }
	float GetFlattenTargetHeight() const { return FlattenTargetHeight; } // cm
	// Noise (Sculpt·Paint 공용). 0 Both, 1 Raise, 2 Lower
	int GetNoiseMode() const { return NoiseMode; }
	float GetNoiseScale() const { return NoiseScale; }
	// Ramp
	float GetRampWidth() const { return RampWidth; }            // cm
	float GetRampSideFalloff() const { return RampSideFalloff; }

	// Erosion (열 침식). 높이 단위는 하이트맵 원본 단위(uint16, UE와 같다)
	struct FErosionSettings
	{
		int Threshold = 64;
		int SurfaceThickness = 256;
		int Iterations = 28;
		int NoiseMode = 0;
		float NoiseScale = 60.0f;
	};
	FErosionSettings GetErosion() const
	{
		return { ErosionThreshold, ErosionSurfaceThickness, ErosionIterations, ErosionNoiseMode, ErosionNoiseScale };
	}

	// Hydro (물 침식)
	struct FHydroSettings
	{
		int RainAmount = 128;
		float SedimentCapacity = 0.3f;
		int Iterations = 75;
		int InitialRain = 0;   // 0 Everywhere(브러시 사각형 전체), 1 Brush(브러시 세기만큼)
	};
	FHydroSettings GetHydro() const { return { HydroRainAmount, HydroSedimentCapacity, HydroIterations, HydroInitialRain }; }

protected:
	void DrawContents() override;

private:
	void DrawManageTab();
	void DrawSculptTab();
	void DrawPaintTab();

	void DrawBrushSections(bool bShowClay);
	// Manage > New의 Create / Import 버튼
	void CreateLandscape();
	void DrawSculptToolSettings();
	// Mirror > Apply / Recenter
	void ApplyMirror();
	void RecenterMirror();
	void DrawEditLayers();
	void DrawTargetLayerItem(const char* Id, EEditorIcon Icon, ImU32 Tint, const char* Name, const char* Detail, bool bSelected);

	int Tab = static_cast<int>(ETab::Sculpt);
	int ManageTool = 0;
	int SculptTool = 0;
	int PaintTool = 0;
	int PaintLayer = 0;   // 0 풀(R), 1 흙(G), 2 바위(B), 3 모래(A)
	FBrushSettings Brush;

	// 도구별 설정 (UE 기본값)
	int SmoothKernelRadius = 4;
	bool bSmoothDetail = false;
	int FlattenMode = 0;         // 0 Both, 1 Raise, 2 Lower
	bool bUseSlopeFlatten = false;
	bool bFlattenTarget = false;
	float FlattenTargetHeight = 0.0f;
	float RampWidth = 2000.0f;
	float RampSideFalloff = 0.4f;
	int ErosionThreshold = 64;
	int ErosionSurfaceThickness = 256;
	int ErosionIterations = 28;
	int ErosionNoiseMode = 0;    // 0 Both, 1 Raise, 2 Lower
	float ErosionNoiseScale = 60.0f;
	int HydroRainAmount = 128;
	float HydroSedimentCapacity = 0.3f;
	int HydroIterations = 75;
	int HydroInitialRain = 0;    // 0 Everywhere, 1 Brush
	int NoiseMode = 0;
	float NoiseScale = 128.0f;
	int MirrorOp = 0;            // 0 -X to +X, 1 +X to -X, 2 -Y to +Y, 3 +Y to -Y
	float MirrorPointX = 0.0f;   // 월드 cm
	float MirrorPointY = 0.0f;
	bool bMirrorCentered = false;   // 처음 Mirror 탭을 열 때 지형 가운데로 맞춘다
	FString SculptStatus;           // Mirror 결과 한 줄
	bool bSculptStatusError = false;
	float EraseStrength = 1.0f;

	// Manage > New Landscape (우리 지형 규칙: 청크 = 64쿼드, 해상도 = 청크 수 × 64 + 1)
	int NewSource = 0;           // 0 Create New, 1 Import from File
	float NewLocation[3] = { 0.0f, 0.0f, 0.0f };
	float NewScale[3] = { 100.0f, 100.0f, 100.0f };   // CellSize, CellSize, ZScale (cm)
	int NewSectionSizeIndex = 2; // 16, 32, 64, 128 쿼드
	int NewComponentCount[2] = { 8, 8 };
	char ImportPath[260] = "Content/Terrain/TerrainA/Height.png";
	char ImportSplatPath[260] = "Content/Terrain/TerrainA/Splat.png";

	bool bEditLayersOpen = false;

	// Create / Import 결과 한 줄 (성공 초록, 실패 빨강)
	FString ManageStatus;
	bool bManageStatusError = false;
};
