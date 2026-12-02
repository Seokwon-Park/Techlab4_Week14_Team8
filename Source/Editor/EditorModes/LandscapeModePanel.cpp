#include "EnginePCH.h"
#include "Editor/EditorModes/LandscapeModePanel.h"

#include "Editor/EditorModes/LandscapeEdMode.h"
#include "Editor/Details/PropertyEditor.h"
#include "Editor/HitoriEd/Editor.h"
#include "Editor/HitoriEd/EditorEngine.h"
#include "Editor/HitoriEd/LevelUndoHistory.h"
#include "Landscape/Landscape.h"

#include <format>
#include "Editor/EditorUI/EditorStyle.h"

using namespace ModeToolkitUI;

namespace
{
	enum ESculptTool : int { Sculpt, Erase, Smooth, Flatten, Ramp, Erosion, Hydro, Noise, Visibility, Mirror, Copy, Select };

	constexpr FModeToolEntry SculptTools[] = {
		{ EEditorIcon::ToolSculpt,  "Sculpt",     "Raise the terrain under the brush (Shift: lower)" },
		{ EEditorIcon::ToolErase,   "Erase",      "Erase edits on the current edit layer" },
		{ EEditorIcon::ToolSmooth,  "Smooth",     "Smooth out bumps under the brush" },
		{ EEditorIcon::ToolFlatten, "Flatten",    "Flatten toward the height where the stroke started" },
		{ EEditorIcon::ToolRamp,    "Ramp",       "Build a straight slope between two points" },
		{ EEditorIcon::ToolErosion, "Erosion",    "Thermal erosion: soil slides off steep slopes" },
		{ EEditorIcon::ToolHydro,   "Hydro",      "Hydraulic erosion: rain carries sediment downhill" },
		{ EEditorIcon::ToolNoise,   "Noise",      "Add random bumps" },
		{ EEditorIcon::Eye,         "Visibility", "Paint holes in the terrain" },
		{ EEditorIcon::ToolMirror,  "Mirror",     "Mirror one half of the terrain onto the other" },
		{ EEditorIcon::ToolCopy,    "Copy",       "Copy and paste a region of heights" },
		{ EEditorIcon::ToolRegion,  "Select",     "Select a region to limit other tools" },
	};

	constexpr FModeToolEntry PaintTools[] = {
		{ EEditorIcon::ToolSculpt,  "Paint",   "Paint the selected layer (Shift: erase)" },
		{ EEditorIcon::ToolSmooth,  "Smooth",  "Smooth layer weights" },
		{ EEditorIcon::ToolFlatten, "Flatten", "Flatten layer weights to the starting value" },
		{ EEditorIcon::ToolNoise,   "Noise",   "Add noise to layer weights" },
	};

	constexpr FModeToolEntry ManageTools[] = {
		{ EEditorIcon::Plus,         "New",    "Create a new landscape" },
		{ EEditorIcon::Select,       "Select", "Select landscape chunks" },
		{ EEditorIcon::Grid,         "Add",    "Add chunks at the edge" },
		{ EEditorIcon::Trash,        "Delete", "Delete selected chunks" },
		{ EEditorIcon::Translate,    "Move",   "Move selected chunks to another level" },
		{ EEditorIcon::ToolResize,   "Resize", "Change chunk size or count" },
	};

	constexpr EEditorIcon BrushTypeIcons[] = { EEditorIcon::BrushCircle, EEditorIcon::BrushAlpha, EEditorIcon::BrushPattern, EEditorIcon::BrushComponent };
	constexpr const char* BrushTypeTips[] = { "Circle", "Alpha (stamp a texture)", "Pattern (tile a texture)", "Component (whole chunks)" };
	constexpr EEditorIcon FalloffIcons[] = { EEditorIcon::FalloffSmooth, EEditorIcon::FalloffLinear, EEditorIcon::FalloffSpherical, EEditorIcon::FalloffTip };
	constexpr const char* FalloffTips[] = { "Smooth", "Linear", "Spherical", "Tip" };

	// Paint 탭 대상 레이어 = SplatMap 채널 (공유 계약 6)
	struct FPaintLayer { const char* Name; const char* Channel; ImU32 Color; };
	constexpr FPaintLayer PaintLayers[] = {
		{ "Grass", "R", IM_COL32(86, 140, 52, 255) },
		{ "Dirt",  "G", IM_COL32(120, 92, 60, 255) },
		{ "Rock",  "B", IM_COL32(128, 128, 132, 255) },
		{ "Sand",  "A", IM_COL32(205, 180, 130, 255) },
	};

	const char* const RaiseLowerModes[] = { "Both", "Raise", "Lower" };

	void IntRow(const char* Label, int& Value, int Min, int Max, const char* Tip = nullptr)
	{
		RowLabel(Label, Tip);
		ImGui::SliderInt(std::format("##{}", Label).c_str(), &Value, Min, Max);
	}

	void FloatRow(const char* Label, float& Value, float Min, float Max, const char* Format = "%.1f", const char* Tip = nullptr)
	{
		RowLabel(Label, Tip);
		SliderValue(std::format("##{}", Label).c_str(), Value, Min, Max, Format);
	}

	void CheckRow(const char* Label, bool& Value, const char* Tip = nullptr)
	{
		RowLabel(Label, Tip);
		EditorStyle::Checkbox(std::format("##{}", Label).c_str(), &Value);
	}

	void ComboRow(const char* Label, int& Value, std::span<const char* const> Items)
	{
		RowLabel(Label);
		ImGui::Combo(std::format("##{}", Label).c_str(), &Value, Items.data(), static_cast<int>(Items.size()));
	}

	// 아직 동작이 없는 버튼을 누르면 보여 줄 말
	void NotImplementedTooltip()
	{
		ImGui::SetItemTooltip("UI only for now: not connected to the terrain yet");
	}
}

void FLandscapeModePanel::DrawContents()
{
	const float S = EditorIcons::GetScale();
	ImGui::Dummy(ImVec2(0.0f, 4.0f * S));
	constexpr const char* TabLabels[] = { "Manage", "Sculpt", "Paint" };
	SegmentedTabs("##LandscapeTabs", TabLabels, Tab);
	ImGui::Dummy(ImVec2(0.0f, 4.0f * S));

	switch (static_cast<ETab>(Tab))
	{
	case ETab::Manage: DrawManageTab(); break;
	case ETab::Sculpt: DrawSculptTab(); break;
	case ETab::Paint:  DrawPaintTab(); break;
	}
}

void FLandscapeModePanel::DrawManageTab()
{
	ToolPalette("##ManageTools", ManageTools, ManageTool);

	if (ManageTool != 0)
	{
		if (SectionHeader("Landscape Editor"))
		{
			ImGui::Indent();
			ImGui::TextDisabled("Select a landscape in the viewport, then use %s.", ManageTools[ManageTool].Label);
			ImGui::Unindent();
		}
		return;
	}

	if (SectionHeader("New Landscape"))
	{
		const float S = EditorIcons::GetScale();
		ImGui::Dummy(ImVec2(0.0f, 2.0f * S));
		ImGui::Indent(8.0f * S);
		ImGui::RadioButton("Create New", &NewSource, 0);
		ImGui::SameLine();
		ImGui::RadioButton("Import from File", &NewSource, 1);
		ImGui::Unindent(8.0f * S);

		if (BeginRows("##NewLandscapeRows"))
		{
			if (NewSource == 1)
			{
				RowLabel("Heightmap File", "16-bit grayscale PNG or .r16/.raw (size = chunks x 64 + 1)");
				ImGui::InputText("##HeightmapFile", ImportPath, sizeof(ImportPath));
				RowLabel("Splat Map File", "RGBA PNG: R grass, G dirt, B rock, A sand");
				ImGui::InputText("##SplatFile", ImportSplatPath, sizeof(ImportSplatPath));
			}
			RowLabel("Location");
			ImGui::DragFloat3("##Location", NewLocation, 10.0f, 0.0f, 0.0f, "%.1f");
			RowLabel("Scale", "X = cell size (cm, Y uses the same), Z = height scale. Same as ALandscape Coordinates");
			ImGui::DragFloat3("##Scale", NewScale, 1.0f, 1.0f, 10000.0f, "%.1f");

			constexpr const char* SectionSizes[] = { "16x16 Quads", "32x32 Quads", "64x64 Quads", "128x128 Quads" };
			ComboRow("Section Size", NewSectionSizeIndex, SectionSizes);
			RowLabel("Number of Components", "Chunks along X and Y");
			ImGui::DragInt2("##Components", NewComponentCount, 0.2f, 1, 32);

			const int Quads = 16 << NewSectionSizeIndex;
			const int ResX = NewComponentCount[0] * Quads + 1;
			const int ResY = NewComponentCount[1] * Quads + 1;
			RowLabel("Overall Resolution", "Heightmap samples = chunks x quads + 1");
			ImGui::Text("%d x %d", ResX, ResY);
			RowLabel("Total Components");
			ImGui::Text("%d", NewComponentCount[0] * NewComponentCount[1]);
			RowLabel("Size");
			ImGui::Text("%.1f m x %.1f m", (ResX - 1) * NewScale[0] * 0.01f, (ResY - 1) * NewScale[1] * 0.01f);
			EndRows();
		}

		ImGui::Dummy(ImVec2(0.0f, 4.0f * S));
		const float ButtonW = 90.0f * S;
		ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImGui::GetContentRegionAvail().x - ButtonW * 2.0f - ImGui::GetStyle().ItemSpacing.x);
		ImGui::Button("Fill World", ImVec2(ButtonW, 0.0f));
		NotImplementedTooltip();
		ImGui::SameLine();
		const bool bCanEdit = GEditor && GEditor->GetEditorWorld() && !GEditor->IsPlaying();
		ImGui::BeginDisabled(!bCanEdit);
		ImGui::PushStyleColor(ImGuiCol_Button, AccentColor());
		const bool bCreate = ImGui::Button(NewSource == 0 ? "Create" : "Import", ImVec2(ButtonW, 0.0f));
		ImGui::PopStyleColor();
		ImGui::EndDisabled();
		ImGui::SetItemTooltip(bCanEdit ? "Place a new landscape actor (one per level)" : "Stop Play first");
		if (bCreate)
			CreateLandscape();

		if (!ManageStatus.empty())
		{
			ImGui::PushTextWrapPos(0.0f);
			ImGui::TextColored(bManageStatusError ? ImVec4(0.95f, 0.45f, 0.4f, 1.0f) : ImVec4(0.55f, 0.85f, 0.55f, 1.0f), "%s", ManageStatus.c_str());
			ImGui::PopTextWrapPos();
		}
	}
}

void FLandscapeModePanel::CreateLandscape()
{
	FLandscapeEdMode::FNewLandscapeDesc Desc;
	Desc.bImport = NewSource == 1;
	Desc.HeightmapPath = ImportPath;
	Desc.SplatMapPath = ImportSplatPath;
	Desc.LocationCm = FVector(NewLocation[0], NewLocation[1], NewLocation[2]);
	Desc.CellSizeCm = NewScale[0];   // 우리 지형은 X/Y 간격이 하나라 X를 쓴다
	Desc.ZScale = NewScale[2];
	Desc.ChunkQuads = 16 << NewSectionSizeIndex;
	Desc.ChunksX = NewComponentCount[0];
	Desc.ChunksY = NewComponentCount[1];

	FString Error;
	ALandscape* Terrain = FLandscapeEdMode::CreateLandscape(GEditor->GetEditorWorld(), Desc, Error);
	if (Terrain)
	{
		GEditor->SelectNone(false);
		GEditor->SelectActor(Terrain, true, true);
		FLevelUndoHistory::MarkDirty();   // 프레임 끝에 "Level Edit" 한 단계로 (Ctrl+Z로 지울 수 있다)
	}
	bManageStatusError = !Terrain || !Error.empty();
	ManageStatus = !Error.empty() ? Error : std::format("Created {}. Switch to Sculpt or Paint to edit it.", Terrain->GetName());
	if (!bManageStatusError)
		Tab = static_cast<int>(ETab::Sculpt);
}

void FLandscapeModePanel::DrawSculptTab()
{
	ToolPalette("##SculptTools", SculptTools, SculptTool);

	// 지금 동작하는 도구와 조작법 (나머지는 다음 단계)
	ImGui::Indent(8.0f * EditorIcons::GetScale());
	if (SculptTool == Sculpt)
		ImGui::TextDisabled("LMB: raise   Shift+LMB: lower   RMB: camera");
	else if (SculptTool == Noise)
		ImGui::TextDisabled("LMB: add noise   Shift+LMB: inverted   RMB: camera");
	else if (SculptTool == Smooth || SculptTool == Flatten || SculptTool == Erosion || SculptTool == Hydro)
		ImGui::TextDisabled("LMB: apply   RMB: camera");
	else if (SculptTool == Mirror)
		ImGui::TextDisabled("Set the mirror point, then press Apply");
	else if (SculptTool == Ramp)
		ImGui::TextDisabled("LMB: place the start, then the end point. Then press Add Ramp");
	else
		ImGui::TextColored(ImVec4(0.95f, 0.75f, 0.35f, 1.0f), "%s is not implemented yet (UI only)", SculptTools[SculptTool].Label);
	ImGui::Unindent(8.0f * EditorIcons::GetScale());

	// Visibility·Mirror·Copy·Select는 UE에서도 일반 브러시 설정을 쓰지 않거나 적게 쓴다. Ramp는 폭·감쇠를 따로 쓴다
	const bool bUsesBrush = SculptTool != Mirror && SculptTool != Ramp;
	if (bUsesBrush)
		DrawBrushSections(SculptTool == Sculpt);
	DrawSculptToolSettings();
	DrawEditLayers();

	if (SectionHeader("Edit Layer Blueprint Brushes"))
		ImGui::Dummy(ImVec2(0.0f, ImGui::GetFrameHeight()));

	if (SectionHeader("Target Layers"))
	{
		if (ImGui::TreeNodeEx("Layers##SculptTargets", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth))
		{
			DrawTargetLayerItem("##Heightmap", EEditorIcon::ModeLandscape, IM_COL32(200, 200, 200, 255), "Heightmap", nullptr, true);
			if (SculptTool == Visibility)
				DrawTargetLayerItem("##Visibility", EEditorIcon::Eye, IM_COL32(200, 200, 200, 255), "Visibility", nullptr, false);
			ImGui::TreePop();
		}
	}
}

void FLandscapeModePanel::DrawPaintTab()
{
	ToolPalette("##PaintTools", PaintTools, PaintTool);

	// 조작법
	ImGui::Indent(8.0f * EditorIcons::GetScale());
	ImGui::TextDisabled(PaintTool == 0 ? "LMB: paint layer   Shift+LMB: erase   RMB: camera" : "LMB: apply   RMB: camera");
	ImGui::Unindent(8.0f * EditorIcons::GetScale());

	DrawBrushSections(false);

	if (PaintTool == 1 && SectionHeader("Tool Settings##PaintSmooth") && BeginRows("##PaintSmoothRows"))   // Smooth
	{
		IntRow("Filter Kernel Radius", SmoothKernelRadius, 1, 31, "Larger = smoother, slower");
		EndRows();
	}

	if (PaintTool == 3 && SectionHeader("Tool Settings##Noise"))   // Noise
	{
		if (BeginRows("##PaintNoiseRows"))
		{
			ComboRow("Noise Mode", NoiseMode, RaiseLowerModes);
			FloatRow("Noise Scale", NoiseScale, 1.0f, 512.0f, "%.1f", "Larger = bigger bumps (about Scale / 4 heightmap samples each)");
			EndRows();
		}
	}
	DrawEditLayers();

	if (SectionHeader("Target Layers"))
	{
		if (ImGui::TreeNodeEx("Layers##PaintTargets", ImGuiTreeNodeFlags_DefaultOpen | ImGuiTreeNodeFlags_SpanAvailWidth))
		{
			for (int I = 0; I < static_cast<int>(std::size(PaintLayers)); ++I)
			{
				const FPaintLayer& Layer = PaintLayers[I];
				const std::string Detail = std::format("SplatMap {} channel", Layer.Channel);
				ImGui::PushID(I);
				DrawTargetLayerItem("##PaintLayer", EEditorIcon::None, Layer.Color, Layer.Name, Detail.c_str(), PaintLayer == I);
				if (ImGui::IsItemClicked())
					PaintLayer = I;
				ImGui::PopID();
			}
			ImGui::TreePop();
		}
	}
}

void FLandscapeModePanel::DrawBrushSections(bool bShowClay)
{
	if (SectionHeader("Landscape Editor") && BeginRows("##BrushShape"))
	{
		RowLabel("Brush Type");
		IconChoice("##BrushType", BrushTypeIcons, BrushTypeTips, Brush.BrushType);
		RowLabel("Brush Falloff");
		IconChoice("##BrushFalloffType", FalloffIcons, FalloffTips, Brush.FalloffType);
		if (Brush.BrushType == 1 || Brush.BrushType == 2)
		{
			// UE Alpha·Pattern 브러시: 텍스처 밝기만큼 세기를 곱한다
			static const std::vector<std::string> ImageExtensions = { ".png", ".jpg", ".jpeg", ".tga", ".bmp" };
			RowLabel("Texture", "Grayscale image under Content/Terrain/Brushes (white = full strength)");
			FPropertyEditor::DrawFilePathCombo("##AlphaTexture", ImageExtensions, "Terrain/Brushes", true, Brush.AlphaTexture);
			constexpr const char* Channels[] = { "Red", "Green", "Blue", "Alpha" };
			ComboRow("Texture Channel", Brush.AlphaChannel, Channels);
			if (Brush.BrushType == 1)
			{
				CheckRow("Auto-Rotate", Brush.bAlphaAutoRotate, "Turn the stamp to follow the stroke direction");
				FloatRow("Brush Rotation", Brush.AlphaRotation, -180.0f, 180.0f, "%.0f deg");
			}
			else
			{
				FloatRow("Texture Size", Brush.PatternScale, 100.0f, 65536.0f, "%.0f cm", "World size of one pattern tile");
				FloatRow("Texture Rotation", Brush.AlphaRotation, -180.0f, 180.0f, "%.0f deg");
			}
		}
		else if (Brush.BrushType == 3)
		{
			RowLabel("Component");
			ImGui::TextDisabled("Not implemented yet: works like Circle");
		}
		EndRows();
	}

	if (SectionHeader("Tool Settings") && BeginRows("##ToolStrength"))
	{
		FloatRow("Tool Strength", Brush.ToolStrength, 0.0f, 1.0f, "%.2f", "How much each stroke changes the terrain");
		EndRows();
	}

	if (SectionHeader("Brush Settings") && BeginRows("##BrushSettings"))
	{
		RowLabel("Brush Size", "Diameter in cm");
		SliderValue("##BrushSize", Brush.BrushSize, 100.0f, 32768.0f, "%.1f", true);
		FloatRow("Brush Falloff", Brush.BrushFalloff, 0.0f, 1.0f, "%.2f", "0 = hard edge, 1 = fades from the center");
		if (bShowClay)
			CheckRow("Use Clay Brush", Brush.bUseClayBrush, "Build up toward the brush plane instead of pushing straight up");
		CheckRow("Apply Without Moving", Brush.bApplyWithoutMoving, "Keep applying while the mouse button is held still");
		EndRows();
	}
}

void FLandscapeModePanel::DrawSculptToolSettings()
{
	switch (SculptTool)
	{
	case Erase:
		if (SectionHeader("Tool Settings##Erase") && BeginRows("##EraseRows"))
		{
			FloatRow("Erase Strength", EraseStrength, 0.0f, 1.0f, "%.2f");
			EndRows();
		}
		break;
	case Smooth:
		if (SectionHeader("Tool Settings##Smooth") && BeginRows("##SmoothRows"))
		{
			IntRow("Filter Kernel Radius", SmoothKernelRadius, 1, 31, "Larger = smoother, slower");
			CheckRow("Detail Smooth", bSmoothDetail, "Keep small details while smoothing");
			EndRows();
		}
		break;
	case Flatten:
		if (SectionHeader("Tool Settings##Flatten") && BeginRows("##FlattenRows"))
		{
			ComboRow("Flatten Mode", FlattenMode, RaiseLowerModes);
			CheckRow("Use Slope Flatten", bUseSlopeFlatten, "Flatten to the slope under the stroke start");
			CheckRow("Flatten Target", bFlattenTarget, "Flatten to a fixed height instead");
			if (bFlattenTarget)
				FloatRow("Target Height", FlattenTargetHeight, -25600.0f, 25600.0f, "%.1f cm");
			EndRows();
		}
		break;
	case Ramp:
		if (SectionHeader("Tool Settings##Ramp") && BeginRows("##RampRows"))
		{
			FloatRow("Ramp Width", RampWidth, 100.0f, 20000.0f, "%.0f cm");
			FloatRow("Side Falloff", RampSideFalloff, 0.0f, 1.0f, "%.2f");
			EndRows();
			FLandscapeEdMode& EdMode = GEditor->GetLandscapeEdMode();
			const bool bCanEdit = GEditor->GetEditorWorld() && !GEditor->IsPlaying();
			ImGui::BeginDisabled(!bCanEdit || EdMode.GetRampPointCount() < 2);
			ImGui::PushStyleColor(ImGuiCol_Button, AccentColor());
			const bool bAdd = ImGui::Button("Add Ramp");
			ImGui::PopStyleColor();
			ImGui::EndDisabled();
			ImGui::SetItemTooltip("Build a straight slope between the two points (Ctrl+Z to undo)");
			ImGui::SameLine();
			if (ImGui::Button("Reset"))
			{
				EdMode.ResetRamp();
				SculptStatus.clear();
			}
			ImGui::SameLine();
			ImGui::TextDisabled("%d / 2 points", EdMode.GetRampPointCount());
			if (bAdd)
			{
				FString Message;
				bSculptStatusError = !EdMode.ApplyRamp(GEditor->GetEditorWorld(), RampWidth, RampSideFalloff, Message);
				SculptStatus = Message;
			}
			if (!SculptStatus.empty())
			{
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextColored(bSculptStatusError ? ImVec4(0.95f, 0.45f, 0.4f, 1.0f) : ImVec4(0.55f, 0.85f, 0.55f, 1.0f), "%s", SculptStatus.c_str());
				ImGui::PopTextWrapPos();
			}
		}
		break;
	case Erosion:
		if (SectionHeader("Tool Settings##Erosion") && BeginRows("##ErosionRows"))
		{
			IntRow("Threshold", ErosionThreshold, 0, 256, "Height difference that starts erosion");
			IntRow("Surface Thickness", ErosionSurfaceThickness, 128, 1024);
			IntRow("Iterations", ErosionIterations, 1, 300);
			ComboRow("Noise Mode", ErosionNoiseMode, RaiseLowerModes);
			FloatRow("Noise Scale", ErosionNoiseScale, 1.0f, 512.0f);
			EndRows();
		}
		break;
	case Hydro:
		if (SectionHeader("Tool Settings##Hydro") && BeginRows("##HydroRows"))
		{
			IntRow("Rain Amount", HydroRainAmount, 1, 512);
			FloatRow("Sediment Cap.", HydroSedimentCapacity, 0.1f, 1.0f, "%.2f", "Sediment carrying capacity");
			IntRow("Iterations", HydroIterations, 1, 300);
			constexpr const char* RainModes[] = { "Everywhere", "Brush" };
			ComboRow("Initial Rain", HydroInitialRain, RainModes);
			EndRows();
		}
		break;
	case Noise:
		if (SectionHeader("Tool Settings##Noise") && BeginRows("##NoiseRows"))
		{
			ComboRow("Noise Mode", NoiseMode, RaiseLowerModes);
			FloatRow("Noise Scale", NoiseScale, 1.0f, 512.0f, "%.1f", "Larger = bigger bumps (about Scale / 4 heightmap samples each)");
			EndRows();
		}
		break;
	case Mirror:
		if (!bMirrorCentered)
		{
			RecenterMirror();   // 처음에는 지형 가운데
			bMirrorCentered = true;
		}
		if (SectionHeader("Tool Settings##Mirror") && BeginRows("##MirrorRows"))
		{
			RowLabel("Mirror Point", "World position of the mirror line (cm). X is used for the X operations, Y for the Y operations");
			float Point[2] = { MirrorPointX, MirrorPointY };
			if (ImGui::DragFloat2("##MirrorPoint", Point, 10.0f, 0.0f, 0.0f, "%.0f"))
			{
				MirrorPointX = Point[0];
				MirrorPointY = Point[1];
			}
			constexpr const char* Ops[] = { "-X to +X", "+X to -X", "-Y to +Y", "+Y to -Y" };
			ComboRow("Operation", MirrorOp, Ops);
			EndRows();
			if (ImGui::Button("Recenter"))
				RecenterMirror();
			ImGui::SetItemTooltip("Move the mirror point to the landscape center");
			ImGui::SameLine();
			const bool bCanEdit = GEditor && GEditor->GetEditorWorld() && !GEditor->IsPlaying();
			ImGui::BeginDisabled(!bCanEdit);
			ImGui::PushStyleColor(ImGuiCol_Button, AccentColor());
			const bool bApply = ImGui::Button("Apply");
			ImGui::PopStyleColor();
			ImGui::EndDisabled();
			ImGui::SetItemTooltip(bCanEdit ? "Copy one side of the mirror line onto the other (Ctrl+Z to undo)" : "Stop Play first");
			if (bApply)
				ApplyMirror();
			if (!SculptStatus.empty())
			{
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextColored(bSculptStatusError ? ImVec4(0.95f, 0.45f, 0.4f, 1.0f) : ImVec4(0.55f, 0.85f, 0.55f, 1.0f), "%s", SculptStatus.c_str());
				ImGui::PopTextWrapPos();
			}
		}
		break;
	case Copy:
		if (SectionHeader("Tool Settings##Copy"))
		{
			ImGui::Button("Copy Data to Gizmo");
			NotImplementedTooltip();
			ImGui::SameLine();
			ImGui::Button("Fit Gizmo to Selection");
			NotImplementedTooltip();
		}
		break;
	case Select:
		if (SectionHeader("Tool Settings##Select"))
		{
			ImGui::Button("Clear Region Selection");
			NotImplementedTooltip();
		}
		break;
	default:
		break;
	}
}

void FLandscapeModePanel::ApplyMirror()
{
	FString Message;
	const bool bOk = FLandscapeEdMode::ApplyMirror(GEditor->GetEditorWorld(), MirrorPointX, MirrorPointY, MirrorOp, &GEditor->GetUndoHistory(), Message);
	SculptStatus = Message;
	bSculptStatusError = !bOk;
}

void FLandscapeModePanel::RecenterMirror()
{
	float X = 0.0f, Y = 0.0f;
	if (GEditor && FLandscapeEdMode::GetLandscapeCenterCm(GEditor->GetEditorWorld(), X, Y))
	{
		MirrorPointX = X;
		MirrorPointY = Y;
	}
}

void FLandscapeModePanel::DrawEditLayers()
{
	if (!SectionHeader("Edit Layers") || !BeginRows("##EditLayers"))
		return;

	ImGui::TableNextRow();
	ImGui::TableSetColumnIndex(0);
	ImGui::AlignTextToFramePadding();
	bEditLayersOpen = ImGui::TreeNodeEx("Layers##EditLayerTree", ImGuiTreeNodeFlags_SpanFullWidth);
	ImGui::TableSetColumnIndex(1);
	ImGui::AlignTextToFramePadding();
	ImGui::TextUnformatted("1 Edit Layer");
	ImGui::SameLine();
	ImGui::SetCursorPosX(ImGui::GetCursorPosX() + ImMax(0.0f, ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight()));
	EditorIcons::Button("##AddEditLayer", EEditorIcon::Plus, ImGui::GetColorU32(ImGuiCol_Text), nullptr, false, false, ImGui::GetFrameHeight());
	NotImplementedTooltip();

	if (bEditLayersOpen)
	{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::Indent();
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted("Layer");
		ImGui::Unindent();
		ImGui::TableSetColumnIndex(1);
		ImGui::AlignTextToFramePadding();
		ImGui::TextDisabled("Base (Heightmap + Weights)");
		ImGui::TreePop();
	}
	EndRows();
}

void FLandscapeModePanel::DrawTargetLayerItem(const char* Id, EEditorIcon Icon, ImU32 Tint, const char* Name, const char* Detail, bool bSelected)
{
	const float S = EditorIcons::GetScale();
	const float H = 54.0f * S;
	const float ThumbSize = H - 8.0f * S;
	const float Width = ImGui::GetContentRegionAvail().x - 8.0f * S;

	const ImVec2 Min = ImGui::GetCursorScreenPos();
	ImGui::InvisibleButton(Id, ImVec2(Width, H));
	const bool bHovered = ImGui::IsItemHovered();
	const ImVec2 Max(Min.x + Width, Min.y + H);

	ImDrawList* DL = ImGui::GetWindowDrawList();
	if (bSelected)
		DL->AddRectFilled(Min, Max, AccentColor(), 2.0f * S);
	else if (bHovered)
		DL->AddRectFilled(Min, Max, ImGui::GetColorU32(ImGuiCol_ButtonHovered), 2.0f * S);

	// 썸네일: 아이콘이 있으면 어두운 칸 위 아이콘, 없으면 레이어 색 칸
	const ImVec2 ThumbMin(Min.x + 4.0f * S, Min.y + 4.0f * S);
	const ImVec2 ThumbMax(ThumbMin.x + ThumbSize, ThumbMin.y + ThumbSize);
	if (Icon != EEditorIcon::None)
	{
		DL->AddRectFilled(ThumbMin, ThumbMax, IM_COL32(40, 40, 40, 255), 2.0f * S);
		EditorIcons::Draw(DL, Icon, ImVec2((ThumbMin.x + ThumbMax.x) * 0.5f, (ThumbMin.y + ThumbMax.y) * 0.5f), ThumbSize * 0.7f, Tint);
	}
	else
	{
		DL->AddRectFilled(ThumbMin, ThumbMax, Tint, 2.0f * S);
	}

	const float TextX = ThumbMax.x + 10.0f * S;
	const float LineH = ImGui::GetTextLineHeight();
	if (Detail)
	{
		DL->AddText(ImVec2(TextX, Min.y + H * 0.5f - LineH), ImGui::GetColorU32(ImGuiCol_Text), Name);
		DL->AddText(ImVec2(TextX, Min.y + H * 0.5f), ImGui::GetColorU32(ImGuiCol_Text, 0.6f), Detail);
	}
	else
	{
		DL->AddText(ImVec2(TextX, Min.y + (H - LineH) * 0.5f), ImGui::GetColorU32(ImGuiCol_Text), Name);
	}
}
