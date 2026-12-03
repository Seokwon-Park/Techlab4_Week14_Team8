#include "EnginePCH.h"
#include "Editor/EditorModes/FoliageModePanel.h"

#include "Asset/AssetManager.h"
#include "Editor/HitoriEd/Editor.h"
#include "Editor/HitoriEd/EditorEngine.h"
#include "Editor/HitoriEd/LevelUndoHistory.h"
#include "Foliage/FoliageInstancedComponent.h"
#include "Foliage/InstancedFoliageActor.h"
#include "Render/Mesh.h"
#include "UObject/UObjectIterator.h"

#include <algorithm>
#include <format>
#include "Editor/EditorUI/EditorStyle.h"

using namespace ModeToolkitUI;

namespace
{
	enum EFoliageTool : int { Select, All, Deselect, Invalid, Lasso, Paint, Reapply, Single, Fill, Erase, Remove, Move };

	constexpr FModeToolEntry FoliageTools[] = {
		{ EEditorIcon::Select,          "Select",   "Click instances to select them" },
		{ EEditorIcon::FoliageAll,      "All",      "Select all instances of the checked foliage types", true },
		{ EEditorIcon::FoliageDeselect, "Deselect", "Clear the instance selection", true },
		{ EEditorIcon::FoliageInvalid,  "Invalid",  "Select instances that float or are buried", true },
		{ EEditorIcon::FoliageLasso,    "Lasso",    "Paint over instances to select them" },
		{ EEditorIcon::ToolSculpt,      "Paint",    "Paint instances with the brush (Shift: erase)" },
		{ EEditorIcon::FoliageReapply,  "Reapply",  "Re-apply the foliage type settings to painted instances" },
		{ EEditorIcon::FoliageSingle,   "Single",   "Place one instance per click" },
		{ EEditorIcon::FoliageFill,     "Fill",     "Fill the clicked surface with instances" },
		{ EEditorIcon::ToolErase,       "Erase",    "Erase instances under the brush" },
		{ EEditorIcon::Trash,           "Remove",   "Delete the selected instances", true },
		{ EEditorIcon::FoliageMove,     "Move",     "Move the selected instances to the current level", true },
	};

	bool UsesBrush(int Tool)
	{
		return Tool == Paint || Tool == Reapply || Tool == Erase || Tool == Lasso;
	}

	bool UsesFilters(int Tool)
	{
		return Tool == Paint || Tool == Reapply || Tool == Single || Tool == Fill || Tool == Erase;
	}

	// "Content/Models/Tree/Tree.fbx" → "Tree"
	FString ShortName(const FString& Key)
	{
		size_t Begin = Key.find_last_of("/\\");
		Begin = Begin == FString::npos ? 0 : Begin + 1;
		const size_t Dot = Key.find_last_of('.');
		return Key.substr(Begin, Dot != FString::npos && Dot > Begin ? Dot - Begin : FString::npos);
	}

	void Row(const char* Label, const char* Tip = nullptr) { RowLabel(Label, Tip); }
}

void FFoliageModePanel::DrawContents()
{
	const float S = EditorIcons::GetScale();
	ImGui::Dummy(ImVec2(0.0f, 2.0f * S));

	int Action = -1;
	ToolPalette("##FoliageTools", FoliageTools, Tool, &Action);
	if (Action >= 0)
		RunAction(Action);

	DrawToolOptions();
	ImGui::Dummy(ImVec2(0.0f, 6.0f * S));
	DrawFoliageList();
	// "+ Foliage" 버튼과 빈 목록 칸이 같은 팝업을 연다. 한 프레임에 한 번만 그린다.
	DrawAddFoliagePopup();
}

AInstancedFoliageActor* FFoliageModePanel::GetFoliageActor(bool bCreate)
{
	UWorld* World = GEditor ? GEditor->GetEditorWorld() : nullptr;
	if (!World || GEditor->IsPlaying())
		return nullptr;   // PIE 중에는 에디터 월드를 고치지 않는다
	return bCreate ? AInstancedFoliageActor::GetOrCreate(World) : AInstancedFoliageActor::Find(World);
}

void FFoliageModePanel::RunAction(int ActionIndex)
{
	AInstancedFoliageActor* Foliage = GetFoliageActor(false);
	if (!Foliage)
	{
		LastActionMessage = "No foliage in this level yet";
		return;
	}
	FFoliageEdMode& EdMode = GEditor->GetFoliageEdMode();
	switch (ActionIndex)
	{
	case All:
		LastActionMessage = std::format("Selected {} instances of the checked types", EdMode.SelectAllOfCheckedTypes(*Foliage));
		break;
	case Deselect:
		EdMode.ClearSelection();
		LastActionMessage = "Selection cleared";
		break;
	case Invalid:
		LastActionMessage = std::format("Selected {} floating or buried instances", EdMode.SelectInvalid(GEditor->GetEditorWorld(), *Foliage));
		break;
	case Remove:
	{
		const int32 Removed = EdMode.RemoveSelected(*Foliage);
		if (Removed > 0)
			FLevelUndoHistory::MarkDirty();   // 프레임 끝에 "Level Edit" 한 단계 (Ctrl+Z로 되돌린다)
		LastActionMessage = Removed > 0 ? std::format("Removed {} instances", Removed) : FString("Nothing selected");
		break;
	}
	case Move:
		LastActionMessage = "Move: this engine has one level per scene, so instances are already in the current level";
		break;
	default:
		break;
	}
}

void FFoliageModePanel::DrawToolOptions()
{
	const float S = EditorIcons::GetScale();
	ImGui::Dummy(ImVec2(0.0f, 4.0f * S));
	ImGui::Indent(8.0f * S);
	ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.15f);   // 배율 적용 전 크기를 넘긴다
	ImGui::TextUnformatted(FoliageTools[Tool].Label);
	ImGui::PopFont();

	// 동작하는 도구와 조작법 (FFoliageEdMode). 나머지는 다음 단계
	switch (Tool)
	{
	case Paint:  ImGui::TextDisabled("LMB: paint checked types   Shift+LMB: erase   RMB: camera"); break;
	case Erase:  ImGui::TextDisabled("LMB: erase checked types down to Erase Density"); break;
	case Single: ImGui::TextDisabled("LMB: place one instance per click"); break;
	case Fill:   ImGui::TextDisabled("LMB: fill the clicked landscape or mesh"); break;
	case Select: ImGui::TextDisabled("LMB: select an instance   Ctrl+LMB: add / remove"); break;
	case Lasso:  ImGui::TextDisabled("LMB: select checked types under the brush   Shift+LMB: deselect"); break;
	case Reapply: ImGui::TextDisabled("LMB: re-apply type settings to checked types under the brush"); break;
	default: break;
	}
	if (GEditor)
		ImGui::TextDisabled("%d instances selected", GEditor->GetFoliageEdMode().GetSelectedCount());

	if (!LastActionMessage.empty())
		ImGui::TextColored(ImVec4(0.55f, 0.85f, 0.55f, 1.0f), "%s", LastActionMessage.c_str());

	if (UsesBrush(Tool))
	{
		SubHeading("Brush Options");
		if (BeginRows("##FoliageBrush"))
		{
			Row("Brush Size", "Diameter in cm");
			SliderValue("##BrushSize", Brush.BrushSize, 1.0f, 8192.0f, "%.1f", true);
			if (Tool != Lasso)
			{
				Row("Paint Density", "Fraction of each foliage type's density to place per stroke");
				SliderValue("##PaintDensity", Brush.PaintDensity, 0.0f, 1.0f, "%.1f");
				Row("Erase Density", "Density left behind when erasing (0 = remove all)");
				SliderValue("##EraseDensity", Brush.EraseDensity, 0.0f, 1.0f, "%.1f");
			}
			EndRows();
		}
	}

	if (Tool == Paint || Tool == Single)
	{
		ImGui::Dummy(ImVec2(0.0f, 2.0f * S));
		EditorStyle::Checkbox("Single Instance Mode:", &Brush.bSingleInstanceMode);
		ImGui::SameLine();
		ImGui::BeginDisabled(!Brush.bSingleInstanceMode);
		constexpr const char* Modes[] = { "All Selected", "Cycle Through", "Random" };
		ImGui::SetNextItemWidth(130.0f * S);
		ImGui::Combo("##SingleMode", &Brush.SingleInstanceType, Modes, IM_ARRAYSIZE(Modes));
		ImGui::EndDisabled();
	}
	if (UsesFilters(Tool) || Tool == Select || Tool == Lasso)
		EditorStyle::Checkbox("Place in Current Level", &Brush.bPlaceInCurrentLevel);

	if (UsesFilters(Tool))
	{
		SubHeading("Filters");
		if (ImGui::BeginTable("##Filters", 2))
		{
			ImGui::TableNextColumn(); EditorStyle::Checkbox("Landscape", &Brush.bFilterLandscape);
			ImGui::TableNextColumn(); EditorStyle::Checkbox("Static Meshes", &Brush.bFilterStaticMesh);
			ImGui::TableNextColumn(); EditorStyle::Checkbox("BSP", &Brush.bFilterBSP);
			ImGui::TableNextColumn(); EditorStyle::Checkbox("Foliage", &Brush.bFilterFoliage);
			ImGui::TableNextColumn(); EditorStyle::Checkbox("Translucent", &Brush.bFilterTranslucent);
			ImGui::EndTable();
		}
	}

	ImGui::Unindent(8.0f * S);
}

void FFoliageModePanel::DrawFoliageList()
{
	const float S = EditorIcons::GetScale();
	ImGui::Indent(6.0f * S);

	// [+ Foliage] [검색....] [편집 토글] [⚙]
	const float H = ImGui::GetFrameHeight() + 2.0f * S;
	if (EditorIcons::Button("##AddFoliage", EEditorIcon::Plus, EditorIcons::PlayGreen, "Foliage", false, false, H))
	{
		AddSearch[0] = '\0';
		ImGui::OpenPopup("##AddFoliagePopup");
	}
	ImGui::SetItemTooltip("Add a foliage type from a static mesh");

	ImGui::SameLine();
	const float RightButtons = (H + ImGui::GetStyle().ItemSpacing.x) * 2.0f + 6.0f * S;
	EditorIcons::SearchBox("##FoliageSearch", Search, sizeof(Search), "Search Foliage",
		ImMax(60.0f * S, ImGui::GetContentRegionAvail().x - RightButtons));
	ImGui::SameLine();
	if (EditorIcons::Button("##ToggleDetails", EEditorIcon::Details, ImGui::GetColorU32(ImGuiCol_Text), nullptr, false, bShowTypeDetails, H))
		bShowTypeDetails = !bShowTypeDetails;
	ImGui::SetItemTooltip("Show the selected foliage type's settings");
	ImGui::SameLine();
	if (EditorIcons::Button("##FoliageSettings", EEditorIcon::Settings, ImGui::GetColorU32(ImGuiCol_Text), nullptr, false, false, H))
		ImGui::OpenPopup("##FoliageListSettings");
	if (ImGui::BeginPopup("##FoliageListSettings"))
	{
		AInstancedFoliageActor* Foliage = GetFoliageActor(false);
		const int TypeCount = Foliage ? static_cast<int>(Foliage->GetFoliageTypes().Num()) : 0;
		if (ImGui::MenuItem("Check All", nullptr, false, TypeCount > 0))
			for (int I = 0; I < TypeCount; ++I) Foliage->GetFoliageType(I)->bPaint = true;
		if (ImGui::MenuItem("Uncheck All", nullptr, false, TypeCount > 0))
			for (int I = 0; I < TypeCount; ++I) Foliage->GetFoliageType(I)->bPaint = false;
		ImGui::Separator();
		if (ImGui::MenuItem("Remove Selected Type", nullptr, false, Foliage && SelectedType >= 0 && SelectedType < TypeCount))
		{
			Foliage->RemoveType(SelectedType);   // 그 타입의 인스턴스도 지운다
			SelectedType = -1;
			FLevelUndoHistory::MarkDirty();
		}
		ImGui::EndPopup();
	}
	ImGui::Unindent(6.0f * S);
	ImGui::Dummy(ImVec2(0.0f, 4.0f * S));

	AInstancedFoliageActor* Foliage = GetFoliageActor(false);
	const int TypeCount = Foliage ? static_cast<int>(Foliage->GetFoliageTypes().Num()) : 0;
	if (TypeCount == 0)
	{
		// UE의 빈 목록 안내 "+ Drop Foliage Here"
		const ImVec2 Avail = ImGui::GetContentRegionAvail();
		const float BoxH = ImMax(80.0f * S, ImMin(Avail.y, 180.0f * S));
		const ImVec2 Min = ImGui::GetCursorScreenPos();
		ImGui::InvisibleButton("##DropFoliage", ImVec2(Avail.x, BoxH));
		if (ImGui::IsItemClicked())
		{
			AddSearch[0] = '\0';
			ImGui::OpenPopup("##AddFoliagePopup");
		}
		ImDrawList* DL = ImGui::GetWindowDrawList();
		ImGui::PushFont(nullptr, ImGui::GetStyle().FontSizeBase * 1.6f);
		const char* Text = "+ Drop Foliage Here";
		const ImVec2 TextSize = ImGui::CalcTextSize(Text);
		DL->AddText(ImVec2(Min.x + (Avail.x - TextSize.x) * 0.5f, Min.y + 16.0f * S), ImGui::GetColorU32(ImGuiCol_Text, 0.55f), Text);
		ImGui::PopFont();
		return;
	}

	// 타입별 인스턴스 수 (한 번 훑어 센다)
	TArray<int32> Counts;
	Counts.SetNum(TypeCount);
	for (const FFoliageInstance& Instance : Foliage->GetInstances())
		if (Instance.Type >= 0 && Instance.Type < TypeCount)
			++Counts[Instance.Type];

	// Foliage 타입 목록: [체크] 이름 (인스턴스 수)
	for (int I = 0; I < TypeCount; ++I)
	{
		FFoliageType& Type = *Foliage->GetFoliageType(I);
		const FString Name = ShortName(Type.Mesh);
		if (!EditorIcons::MatchesFilter(Name.c_str(), Search))
			continue;
		ImGui::PushID(I);
		if (EditorStyle::Checkbox("##Paint", &Type.bPaint))
			FLevelUndoHistory::MarkDirty();
		ImGui::SetItemTooltip("Include this type when painting");
		ImGui::SameLine();
		const FString Label = std::format("{}  ({} instances)", Name, Counts[I]);
		if (ImGui::Selectable(Label.c_str(), SelectedType == I, ImGuiSelectableFlags_SpanAvailWidth))
			SelectedType = I;
		ImGui::PopID();
	}

	if (UFoliageInstancedComponent* Component = Foliage->GetFoliageComponent())
	{
		ImGui::Indent(6.0f * S);
		ImGui::TextDisabled("%d instances total, %d drawn in the last view", static_cast<int>(Foliage->GetInstances().Num()), Component->GetLastDrawnInstances());
		ImGui::Unindent(6.0f * S);
	}

	if (bShowTypeDetails && SelectedType >= 0 && SelectedType < TypeCount)
	{
		ImGui::Dummy(ImVec2(0.0f, 4.0f * S));
		DrawFoliageTypeDetails(*Foliage->GetFoliageType(SelectedType));
		// 설정을 끌어 바꾼 뒤 손을 떼면 레벨 실행 취소 한 단계로 (바뀐 것이 없으면 단계가 생기지 않는다)
		if (ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows) && ImGui::IsMouseReleased(ImGuiMouseButton_Left))
			FLevelUndoHistory::MarkDirty();
	}
}

void FFoliageModePanel::DrawFoliageTypeDetails(FFoliageType& Entry)
{
	if (SectionHeader("Painting") && BeginRows("##FoliagePainting"))
	{
		Row("Static Mesh");
		ImGui::TextUnformatted(Entry.Mesh.c_str());
		Row("Density / 1Kuu", "Instances per 1000 x 1000 cm");
		SliderValue("##Density", Entry.Density, 0.0f, 1000.0f, "%.1f");
		Row("Radius", "Minimum distance between instances (cm)");
		SliderValue("##Radius", Entry.Radius, 0.0f, 2000.0f, "%.1f");
		Row("Scale Min / Max");
		float Scale[2] = { Entry.ScaleMin, Entry.ScaleMax };
		if (ImGui::DragFloat2("##Scale", Scale, 0.01f, 0.01f, 10.0f, "%.2f"))
		{
			Entry.ScaleMin = ImMin(Scale[0], Scale[1]);
			Entry.ScaleMax = ImMax(Scale[0], Scale[1]);
		}
		EndRows();
	}
	if (SectionHeader("Placement") && BeginRows("##FoliagePlacement"))
	{
		Row("Align to Normal");
		EditorStyle::Checkbox("##AlignNormal", &Entry.bAlignToNormal);
		Row("Random Yaw");
		EditorStyle::Checkbox("##RandomYaw", &Entry.bRandomYaw);
		Row("Height Min / Max", "Only place between these heights (cm)");
		float Height[2] = { Entry.HeightMin, Entry.HeightMax };
		if (ImGui::DragFloat2("##Height", Height, 10.0f, -262144.0f, 262144.0f, "%.0f"))
		{
			Entry.HeightMin = ImMin(Height[0], Height[1]);
			Entry.HeightMax = ImMax(Height[0], Height[1]);
		}
		Row("Ground Slope Angle", "Only place on slopes between these angles (degrees)");
		float Slope[2] = { Entry.SlopeMin, Entry.SlopeMax };
		if (ImGui::DragFloat2("##Slope", Slope, 0.5f, 0.0f, 90.0f, "%.1f"))
		{
			Entry.SlopeMin = ImMin(Slope[0], Slope[1]);
			Entry.SlopeMax = ImMax(Slope[0], Slope[1]);
		}
		EndRows();
	}
	if (SectionHeader("Instance Settings") && BeginRows("##FoliageInstance"))
	{
		Row("Cull Distance", "Do not draw instances farther than this (cm)");
		SliderValue("##Cull", Entry.CullDistance, 0.0f, 100000.0f, "%.0f", true);
		Row("Collision");
		ImGui::TextDisabled("None (foliage does not block or affect NavMesh)");
		EndRows();
	}
}

void FFoliageModePanel::DrawAddFoliagePopup()
{
	const float S = EditorIcons::GetScale();
	ImGui::SetNextWindowSizeConstraints(ImVec2(240.0f * S, 0.0f), ImVec2(420.0f * S, 360.0f * S));
	if (!ImGui::BeginPopup("##AddFoliagePopup"))
		return;

	EditorIcons::MenuSection("Static Meshes");
	EditorIcons::SearchBox("##AddFoliageSearch", AddSearch, sizeof(AddSearch), "Search meshes");

	// 이미 읽힌 메시 + 아직 안 읽은 메시 경로 (Details의 Static Mesh 콤보와 같은 목록). 여기서는 읽지 않고 경로만 기록한다.
	TArray<FString> Paths;
	for (TObjectIterator<UStaticMesh> It; It; ++It)
		if (!It->GetPath().empty())
			Paths.AddUnique(It->GetPath());
	for (const FString& Path : UAssetManager::GetUnloadedAssetPaths(EAssetType::StaticMesh))
		Paths.AddUnique(Path);
	std::sort(Paths.begin(), Paths.end());

	int Shown = 0;
	for (const FString& Path : Paths)
	{
		if (!EditorIcons::MatchesFilter(Path.c_str(), AddSearch))
			continue;
		++Shown;
		const AInstancedFoliageActor* Existing = GetFoliageActor(false);
		const bool bAlreadyAdded = Existing && Existing->FindType(Path) >= 0;
		ImGui::PushID(Path.c_str());
		if (EditorIcons::MenuRow(ShortName(Path).c_str(), EEditorIcon::Local, bAlreadyAdded, !bAlreadyAdded))
		{
			// 레벨에 Foliage 액터가 없으면 이때 원점에 만든다 (UE도 첫 Foliage를 추가할 때 만든다)
			if (AInstancedFoliageActor* Foliage = GetFoliageActor(true))
			{
				SelectedType = Foliage->AddType(Path);
				FLevelUndoHistory::MarkDirty();
			}
		}
		ImGui::SetItemTooltip("%s", Path.c_str());
		ImGui::PopID();
	}
	if (Shown == 0)
		EditorIcons::MenuNote("No static meshes match the search.");
	ImGui::EndPopup();
}
