#include "EnginePCH.h"
#include "Editor/MaterialEditor/Panels/MaterialDetailsPanel.h"
#include "Editor/MaterialEditor/MaterialEditor.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Editor/HitoriEd/EditorDragDrop.h"
#include "Asset/AssetManager.h"
#include "Render/Material.h"
#include "Render/MaterialInstanceConstant.h"
#include "Render/Texture2D.h"
#include "UObject/UObjectIterator.h"

#include <cstring>
#include <filesystem>
#include <functional>

namespace
{
	FString GetTextureDisplayName(const FString& Path)
	{
		if (Path.empty()) return "None";
		std::filesystem::path P(Path);
		return P.stem().string();
	}

	bool BeginMaterialPropTable(const char* TableId)
	{
		if (!ImGui::BeginTable(TableId, 2, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_SizingStretchProp))
			return false;
		ImGui::TableSetupColumn("Label", ImGuiTableColumnFlags_WidthStretch, 0.42f);
		ImGui::TableSetupColumn("Value", ImGuiTableColumnFlags_WidthStretch, 0.58f);
		return true;
	}

	void DrawPropRowLabel(const char* Label)
	{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		ImGui::AlignTextToFramePadding();
		ImGui::TextUnformatted(Label);
		ImGui::TableSetColumnIndex(1);
	}

	// 텍스처 값 칸 (썸네일 + 콤보). OnPick이 있으면 그쪽으로 넘기고, 없으면 Material의 슬롯을 바로 바꾼다
	bool DrawMaterialTextureValue(UMaterialInterface* Material, int32 SlotIndex,
		const std::function<void(UTexture2D*)>& OnPick = nullptr)
	{
		bool bChanged = false;
		UTexture2D* Current = Material->GetTexture(SlotIndex);
		auto Assign = [&](UTexture2D* Texture)
		{
			if (OnPick) OnPick(Texture);
			else Material->SetTexture(SlotIndex, Texture);
		};
		const float ThumbSize = EditorStyle::Scale(44.0f);
		const float ItemThumbSize = EditorStyle::Scale(22.0f);

		ImGui::PushID("TexValue");

		if (Current && Current->GetResource() && Current->GetResource()->GetSRV())
			ImGui::Image((ImTextureID)Current->GetResource()->GetSRV(), ImVec2(ThumbSize, ThumbSize));
		else
			ImGui::Button("None", ImVec2(ThumbSize, ThumbSize));

		if (ImGui::BeginDragDropTarget())
		{
			if (const ImGuiPayload* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::Texture))
			{
				UTexture2D* Dropped = *static_cast<UTexture2D**>(Payload->Data);
				if (Dropped != Current)
				{
					Assign(Dropped);
					Current = Dropped;
					bChanged = true;
				}
			}
			ImGui::EndDragDropTarget();
		}

		ImGui::SameLine();
		ImGui::BeginGroup();

		const FString CurrentPath = Current ? Current->GetPath() : "";
		const FString DisplayName = Current ? GetTextureDisplayName(CurrentPath) : "None";
		ImGui::SetNextItemWidth(-EditorStyle::Scale(28.0f));
		if (ImGui::BeginCombo("##TexCombo", DisplayName.c_str()))
		{
			if (ImGui::Selectable("None", Current == nullptr) && Current != nullptr)
			{
				Assign(nullptr);
				Current = nullptr;
				bChanged = true;
			}

			for (TObjectIterator<UTexture2D> It; It; ++It)
			{
				UTexture2D* Tex = *It;
				if (!Tex->GetResource() || !Tex->GetResource()->GetSRV() || Tex->GetPath().empty())
					continue;
				const FString TexPath = Tex->GetPath();
				if (TexPath == "WhiteTexture" || TexPath == "FlatNormalTexture")
					continue;
				const bool bSelected = (Tex == Current);
				ImGui::PushID(Tex);
				ImGui::Image((ImTextureID)Tex->GetResource()->GetSRV(), ImVec2(ItemThumbSize, ItemThumbSize));
				ImGui::SameLine();
				if (ImGui::Selectable(GetTextureDisplayName(TexPath).c_str(), bSelected, ImGuiSelectableFlags_None, ImVec2(0.0f, ItemThumbSize)) && !bSelected)
				{
					Assign(Tex);
					Current = Tex;
					bChanged = true;
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", TexPath.c_str());
				ImGui::PopID();
			}

			for (const FString& UnloadedPath : UAssetManager::GetUnloadedAssetPaths(EAssetType::Texture))
			{
				ImGui::PushID(UnloadedPath.c_str());
				ImGui::Dummy(ImVec2(ItemThumbSize, ItemThumbSize));
				ImGui::SameLine();
				if (ImGui::Selectable(GetTextureDisplayName(UnloadedPath).c_str(), false, ImGuiSelectableFlags_None, ImVec2(0.0f, ItemThumbSize)))
				{
					if (UTexture2D* Loaded = UAssetManager::GetAssetByPath<UTexture2D>(UnloadedPath))
					{
						Assign(Loaded);
						Current = Loaded;
						bChanged = true;
					}
				}
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("%s", UnloadedPath.c_str());
				ImGui::PopID();
			}
			ImGui::EndCombo();
		}
		if (ImGui::IsItemHovered() && Current)
			ImGui::SetTooltip("%s", CurrentPath.c_str());

		ImGui::SameLine();
		ImGui::BeginDisabled(Current == nullptr);
		if (ImGui::Button("X", ImVec2(EditorStyle::Scale(22.0f), 0.0f)))
		{
			Assign(nullptr);
			bChanged = true;
		}
		ImGui::EndDisabled();

		if (Current)
			ImGui::TextDisabled("%s", CurrentPath.c_str());
		else
			ImGui::TextDisabled("Drop texture here or pick above");

		ImGui::EndGroup();
		ImGui::PopID();
		return bChanged;
	}

	bool DrawMaterialTextureRow(const char* Label, const char* Id, UMaterialInterface* Material, int32 SlotIndex)
	{
		DrawPropRowLabel(Label);
		ImGui::PushID(Id);
		const bool bChanged = DrawMaterialTextureValue(Material, SlotIndex);
		ImGui::PopID();
		return bChanged;
	}
}

FMaterialDetailsPanel::FMaterialDetailsPanel(FMaterialEditor& InEditor)
	: FMaterialEditorPanel(InEditor, "Details & Parameters", "MaterialEditorPanel")
{
}

void FMaterialDetailsPanel::DrawContent()
{
	UMaterialInterface* Asset = Editor.GetMaterial();
	if (!Asset)
	{
		ImGui::TextDisabled("No material loaded.");
		return;
	}

	ImGui::TextDisabled("Asset: %s", Editor.GetAssetPath().c_str());
	ImGui::TextDisabled("Class: %s", Asset->IsMaterialInstance() ? "Material Instance Constant" : "Material");
	ImGui::Separator();

	if (UMaterialInstanceConstant* Instance = Cast<UMaterialInstanceConstant>(Asset))
	{
		DrawInstanceContent(*Instance);
		return;
	}
	if (UMaterial* Material = Cast<UMaterial>(Asset))
		DrawMaterialContent(*Material);
}

void FMaterialDetailsPanel::DrawMaterialContent(UMaterial& MaterialRef)
{
	UMaterial* Material = &MaterialRef;

	bool bModified = false;

	if (ImGui::CollapsingHeader("Material", ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (BeginMaterialPropTable("##MatDetailsTable"))
		{
			DrawPropRowLabel("Material Domain");
			ImGui::SetNextItemWidth(-1.0f);
			const char* DomainNames[] = { "Surface", "Particle", "Decal", "UI" };
			int32 DomainIdx = static_cast<int32>(Material->MaterialDomain);
			if (ImGui::Combo("##MaterialDomain", &DomainIdx, DomainNames, IM_ARRAYSIZE(DomainNames)))
			{
				Material->MaterialDomain = static_cast<EMaterialDomain>(DomainIdx);
				bModified = true;
			}

			DrawPropRowLabel("Blend Mode");
			ImGui::SetNextItemWidth(-1.0f);
			const char* BlendNames[] = { "Opaque", "Masked", "Translucent", "Additive" };
			int32 BlendIdx = static_cast<int32>(Material->BlendMode);
			if (ImGui::Combo("##BlendMode", &BlendIdx, BlendNames, IM_ARRAYSIZE(BlendNames)))
			{
				Material->BlendMode = static_cast<EMaterialBlendMode>(BlendIdx);
				bModified = true;
			}

			DrawPropRowLabel("Shading Model");
			ImGui::SetNextItemWidth(-1.0f);
			const char* ShadingNames[] = { "Default Lit", "Unlit" };
			int32 ShadingIdx = static_cast<int32>(Material->ShadingModel);
			if (ImGui::Combo("##ShadingModel", &ShadingIdx, ShadingNames, IM_ARRAYSIZE(ShadingNames)))
			{
				Material->ShadingModel = static_cast<EMaterialShadingModel>(ShadingIdx);
				bModified = true;
			}

			DrawPropRowLabel("Two Sided");
			if (EditorStyle::Checkbox("##TwoSided", &Material->bTwoSided))
				bModified = true;

			if (Material->IsTranslucent() || Material->BlendMode == EMaterialBlendMode::Additive)
			{
				DrawPropRowLabel("Before DOF");
				if (EditorStyle::Checkbox("##BeforeDOF", &Material->bRenderBeforeDOF))
					bModified = true;
			}

			DrawPropRowLabel("Opacity Mask Clip Value");
			ImGui::BeginDisabled(!Material->IsMasked());
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::DragFloat("##MaskClipValue", &Material->OpacityMaskClipValue, 0.01f, 0.0f, 1.0f, "%.3f"))
				bModified = true;
			ImGui::EndDisabled();

			DrawPropRowLabel("Sampler State");
			ImGui::SetNextItemWidth(-1.0f);
			const char* SamplerNames[] = { "Linear Clamp", "Linear Wrap", "Point Clamp", "Linear Wrap U / Clamp V" };
			const ESamplerState SamplerValues[] = {
				ESamplerState::LinearClamp,
				ESamplerState::LinearWrap,
				ESamplerState::PointClamp,
				ESamplerState::LinearWrapUClampV
			};
			int32 SamplerIdx = 0;
			for (int32 i = 0; i < IM_ARRAYSIZE(SamplerValues); ++i)
			{
				if (Material->SamplerState == SamplerValues[i]) { SamplerIdx = i; break; }
			}
			if (ImGui::Combo("##SamplerState", &SamplerIdx, SamplerNames, IM_ARRAYSIZE(SamplerNames)))
			{
				Material->SamplerState = SamplerValues[SamplerIdx];
				bModified = true;
			}

			ImGui::EndTable();
		}
	}

	if (ImGui::CollapsingHeader("Parameters", ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (BeginMaterialPropTable("##MatParamsTable"))
		{
			DrawPropRowLabel("Base Color");
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::ColorEdit4("##BaseColor", &Material->BaseColor.X))
				bModified = true;

			bModified |= DrawMaterialTextureRow("Base Color Texture", "BaseColorTex", Material, 0);
			bModified |= DrawMaterialTextureRow("Normal Map", "NormalTex", Material, 1);

			DrawPropRowLabel("Flip Normal Y");
			if (EditorStyle::Checkbox("##FlipNormalY", &Material->bFlipNormalY))
				bModified = true;

			ImGui::BeginDisabled(Material->IsUnlit());
			DrawPropRowLabel("Specular Color");
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::ColorEdit3("##SpecularColor", &Material->SpecularColor.X))
				bModified = true;

			DrawPropRowLabel("Shininess");
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::DragFloat("##Shininess", &Material->Shininess, 0.5f, 1.0f, 256.0f))
				bModified = true;

			DrawPropRowLabel("Metallic");
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::SliderFloat("##Metallic", &Material->Metallic, 0.0f, 1.0f, "%.2f"))
				bModified = true;

			DrawPropRowLabel("Roughness");
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::SliderFloat("##Roughness", &Material->Roughness, 0.03f, 1.0f, "%.2f"))
				bModified = true;
			ImGui::EndDisabled();

			DrawPropRowLabel("Emissive Intensity");
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::DragFloat("##EmissiveIntensity", &Material->EmissiveIntensity, 0.05f, 0.0f, 10.0f, "%.2f"))
				bModified = true;

			DrawPropRowLabel("UV Scroll Speed");
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::DragFloat2("##UVScrollSpeed", &Material->UVScrollSpeed.X, 0.01f))
				bModified = true;

			ImGui::EndTable();
		}
	}

	if (bModified)
		Editor.MarkDirty();
}

namespace
{
	// 인스턴스 에디터의 한 줄: [덮어쓰기 체크박스] 이름 | 값. 체크를 바꾸면 bToggled
	void DrawOverrideRowLabel(const char* Label, bool bOverridden, bool& bToggled)
	{
		ImGui::TableNextRow();
		ImGui::TableSetColumnIndex(0);
		bool bChecked = bOverridden;
		ImGui::PushID(Label);
		if (EditorStyle::Checkbox("##Override", &bChecked))
			bToggled = true;
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip(bOverridden ? "Overridden in this instance (uncheck to use parent value)" : "Check to override the parent value");
		ImGui::PopID();
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		if (bOverridden)
			ImGui::TextUnformatted(Label);
		else
			ImGui::TextDisabled("%s", Label);
		ImGui::TableSetColumnIndex(1);
	}

	bool IsDescendantOrSelf(const UMaterialInterface* Candidate, const UMaterialInterface* Root)
	{
		for (const UMaterialInterface* Current = Candidate; Current; Current = Current->GetParentInterface())
		{
			if (Current == Root) return true;
		}
		return false;
	}

	FString GetMaterialName(const UMaterialInterface* Material)
	{
		if (!Material) return "None";
		return Material->GetPath().empty() ? FString("(Transient)") : GetTextureDisplayName(Material->GetPath());
	}
}

void FMaterialDetailsPanel::DrawInstanceContent(UMaterialInstanceConstant& Instance)
{
	bool bModified = false;

	// ── 부모 / 계층 ──
	if (ImGui::CollapsingHeader("General", ImGuiTreeNodeFlags_DefaultOpen))
	{
		if (BeginMaterialPropTable("##MicGeneralTable"))
		{
			DrawPropRowLabel("Parent");
			UMaterialInterface* Parent = Instance.GetParent();
			ImGui::SetNextItemWidth(-1.0f);
			if (ImGui::BeginCombo("##Parent", GetMaterialName(Parent).c_str()))
			{
				for (TObjectIterator<UMaterialInterface> It; It; ++It)
				{
					UMaterialInterface* Candidate = *It;
					if (!Candidate || Candidate->GetPath().empty()) continue;
					// 자기 자신이나 자기 자손은 부모가 될 수 없다
					if (IsDescendantOrSelf(Candidate, &Instance)) continue;
					const FString& Path = Candidate->GetPath();
					ImGui::PushID(Candidate);
					const FString Label = GetTextureDisplayName(Path) + (Candidate->IsMaterialInstance() ? "  [Instance]" : "");
					if (ImGui::Selectable(Label.c_str(), Candidate == Parent) && Candidate != Parent)
					{
						if (Instance.SetParentEditorOnly(Candidate))
							bModified = true;
					}
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s", Path.c_str());
					ImGui::PopID();
				}
				for (const FString& Path : UAssetManager::GetUnloadedAssetPaths(EAssetType::Material))
				{
					ImGui::PushID(Path.c_str());
					if (ImGui::Selectable(GetTextureDisplayName(Path).c_str(), false))
					{
						UMaterialInterface* Loaded = UAssetManager::GetAssetByPath<UMaterialInterface>(Path);
						if (Loaded && !IsDescendantOrSelf(Loaded, &Instance) && Instance.SetParentEditorOnly(Loaded))
							bModified = true;
					}
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip("%s", Path.c_str());
					ImGui::PopID();
				}
				ImGui::EndCombo();
			}

			// UE 인스턴스 에디터의 "Hierarchy": 부모 → ... → UMaterial
			DrawPropRowLabel("Hierarchy");
			FString Chain;
			int32 Depth = 0;
			for (const UMaterialInterface* Current = Instance.GetParent(); Current && Depth < 16; Current = Current->GetParentInterface(), ++Depth)
			{
				if (!Chain.empty()) Chain += "  >  ";
				Chain += GetMaterialName(Current);
			}
			ImGui::TextWrapped("%s", Chain.empty() ? "None" : Chain.c_str());

			ImGui::EndTable();
		}
	}

	// ── 파라미터 덮어쓰기 ──
	if (ImGui::CollapsingHeader("Parameter Values", ImGuiTreeNodeFlags_DefaultOpen))
	{
		const char* CurrentGroup = nullptr;
		bool bTableOpen = false;
		for (const FMaterialParameterInfo& Info : UMaterialInterface::GetParameterInfos())
		{
			if (!CurrentGroup || strcmp(CurrentGroup, Info.Group) != 0)
			{
				if (bTableOpen) ImGui::EndTable();
				CurrentGroup = Info.Group;
				ImGui::SeparatorText(Info.Group);
				bTableOpen = BeginMaterialPropTable(Info.Group);
			}
			if (!bTableOpen) continue;

			ImGui::PushID(Info.Name);
			const FString Name = Info.Name;
			bool bToggled = false;
			switch (Info.Type)
			{
			case EMaterialParameterType::Scalar:
			{
				const bool bOverridden = Instance.IsScalarParameterOverridden(Name);
				DrawOverrideRowLabel(Info.Name, bOverridden, bToggled);
				float Value = 0.0f;
				Instance.GetScalarParameterValue(Name, Value);
				if (bToggled)
				{
					if (bOverridden) Instance.ClearScalarParameterOverride(Name);
					else Instance.SetScalarParameterValueEditorOnly(Name, Value);
					Instance.NotifyDependentsChanged();
					bModified = true;
				}
				ImGui::BeginDisabled(!Instance.IsScalarParameterOverridden(Name));
				bool bChanged = false;
				if (Info.bIsBool)
				{
					bool bValue = Value >= 0.5f;
					if (EditorStyle::Checkbox("##Value", &bValue)) { Value = bValue ? 1.0f : 0.0f; bChanged = true; }
				}
				else
				{
					ImGui::SetNextItemWidth(-1.0f);
					bChanged = ImGui::SliderFloat("##Value", &Value, Info.Min, Info.Max, "%.3f");
				}
				ImGui::EndDisabled();
				if (bChanged)
				{
					Instance.SetScalarParameterValueEditorOnly(Name, Value);
					bModified = true;
				}
				break;
			}
			case EMaterialParameterType::Vector:
			{
				const bool bOverridden = Instance.IsVectorParameterOverridden(Name);
				DrawOverrideRowLabel(Info.Name, bOverridden, bToggled);
				FVector4 Value;
				Instance.GetVectorParameterValue(Name, Value);
				if (bToggled)
				{
					if (bOverridden) Instance.ClearVectorParameterOverride(Name);
					else Instance.SetVectorParameterValueEditorOnly(Name, Value);
					Instance.NotifyDependentsChanged();
					bModified = true;
				}
				ImGui::BeginDisabled(!Instance.IsVectorParameterOverridden(Name));
				ImGui::SetNextItemWidth(-1.0f);
				bool bChanged = false;
				if (Info.bIsColor && Info.Extra >= 4) bChanged = ImGui::ColorEdit4("##Value", &Value.X);
				else if (Info.bIsColor)               bChanged = ImGui::ColorEdit3("##Value", &Value.X);
				else if (Info.Extra == 2)             bChanged = ImGui::DragFloat2("##Value", &Value.X, 0.01f);
				else if (Info.Extra == 3)             bChanged = ImGui::DragFloat3("##Value", &Value.X, 0.01f);
				else                                  bChanged = ImGui::DragFloat4("##Value", &Value.X, 0.01f);
				ImGui::EndDisabled();
				if (bChanged)
				{
					Instance.SetVectorParameterValueEditorOnly(Name, Value);
					bModified = true;
				}
				break;
			}
			case EMaterialParameterType::Texture:
			{
				const bool bOverridden = Instance.IsTextureParameterOverridden(Name);
				DrawOverrideRowLabel(Info.Name, bOverridden, bToggled);
				if (bToggled)
				{
					UTexture2D* Current = nullptr;
					Instance.GetTextureParameterValue(Name, Current);
					if (bOverridden) Instance.ClearTextureParameterOverride(Name);
					else Instance.SetTextureParameterValueEditorOnly(Name, Current);
					Instance.NotifyDependentsChanged();
					bModified = true;
				}
				ImGui::BeginDisabled(!Instance.IsTextureParameterOverridden(Name));
				bModified |= DrawMaterialTextureValue(&Instance, Info.Extra,
					[&Instance, &Name](UTexture2D* Picked) { Instance.SetTextureParameterValueEditorOnly(Name, Picked); });
				ImGui::EndDisabled();
				break;
			}
			}
			ImGui::PopID();
		}
		if (bTableOpen) ImGui::EndTable();
	}

	// ── 머티리얼 속성 덮어쓰기 (UE의 Material Property Overrides) ──
	if (ImGui::CollapsingHeader("Material Property Overrides", ImGuiTreeNodeFlags_DefaultOpen))
	{
		FMaterialInstanceBasePropertyOverrides Overrides = Instance.GetBasePropertyOverrides();
		bool bBaseChanged = false;
		if (BeginMaterialPropTable("##MicBaseProps"))
		{
			bool bToggled = false;
			DrawOverrideRowLabel("Blend Mode", Overrides.bOverride_BlendMode, bToggled);
			if (bToggled) { Overrides.bOverride_BlendMode = !Overrides.bOverride_BlendMode; Overrides.BlendMode = Instance.BlendMode; bBaseChanged = true; }
			{
				ImGui::BeginDisabled(!Overrides.bOverride_BlendMode);
				const char* BlendNames[] = { "Opaque", "Masked", "Translucent", "Additive" };
				int32 Index = static_cast<int32>(Overrides.bOverride_BlendMode ? Overrides.BlendMode : Instance.BlendMode);
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::Combo("##BlendMode", &Index, BlendNames, IM_ARRAYSIZE(BlendNames)))
				{
					Overrides.BlendMode = static_cast<EMaterialBlendMode>(Index);
					bBaseChanged = true;
				}
				ImGui::EndDisabled();
			}

			bToggled = false;
			DrawOverrideRowLabel("Shading Model", Overrides.bOverride_ShadingModel, bToggled);
			if (bToggled) { Overrides.bOverride_ShadingModel = !Overrides.bOverride_ShadingModel; Overrides.ShadingModel = Instance.ShadingModel; bBaseChanged = true; }
			{
				ImGui::BeginDisabled(!Overrides.bOverride_ShadingModel);
				const char* ShadingNames[] = { "Default Lit", "Unlit" };
				int32 Index = static_cast<int32>(Overrides.bOverride_ShadingModel ? Overrides.ShadingModel : Instance.ShadingModel);
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::Combo("##ShadingModel", &Index, ShadingNames, IM_ARRAYSIZE(ShadingNames)))
				{
					Overrides.ShadingModel = static_cast<EMaterialShadingModel>(Index);
					bBaseChanged = true;
				}
				ImGui::EndDisabled();
			}

			bToggled = false;
			DrawOverrideRowLabel("Two Sided", Overrides.bOverride_TwoSided, bToggled);
			if (bToggled) { Overrides.bOverride_TwoSided = !Overrides.bOverride_TwoSided; Overrides.TwoSided = Instance.bTwoSided; bBaseChanged = true; }
			{
				ImGui::BeginDisabled(!Overrides.bOverride_TwoSided);
				bool bValue = Overrides.bOverride_TwoSided ? Overrides.TwoSided : Instance.bTwoSided;
				if (EditorStyle::Checkbox("##TwoSided", &bValue)) { Overrides.TwoSided = bValue; bBaseChanged = true; }
				ImGui::EndDisabled();
			}

			bToggled = false;
			DrawOverrideRowLabel("Opacity Mask Clip Value", Overrides.bOverride_OpacityMaskClipValue, bToggled);
			if (bToggled) { Overrides.bOverride_OpacityMaskClipValue = !Overrides.bOverride_OpacityMaskClipValue; Overrides.OpacityMaskClipValue = Instance.OpacityMaskClipValue; bBaseChanged = true; }
			{
				ImGui::BeginDisabled(!Overrides.bOverride_OpacityMaskClipValue);
				float Value = Overrides.bOverride_OpacityMaskClipValue ? Overrides.OpacityMaskClipValue : Instance.OpacityMaskClipValue;
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::DragFloat("##MaskClip", &Value, 0.01f, 0.0f, 1.0f, "%.3f")) { Overrides.OpacityMaskClipValue = Value; bBaseChanged = true; }
				ImGui::EndDisabled();
			}

			bToggled = false;
			DrawOverrideRowLabel("Sampler State", Overrides.bOverride_SamplerState, bToggled);
			if (bToggled) { Overrides.bOverride_SamplerState = !Overrides.bOverride_SamplerState; Overrides.SamplerState = Instance.SamplerState; bBaseChanged = true; }
			{
				ImGui::BeginDisabled(!Overrides.bOverride_SamplerState);
				const char* SamplerNames[] = { "Linear Clamp", "Linear Wrap", "Point Clamp", "Linear Wrap U / Clamp V" };
				const ESamplerState SamplerValues[] = {
					ESamplerState::LinearClamp, ESamplerState::LinearWrap, ESamplerState::PointClamp, ESamplerState::LinearWrapUClampV };
				const ESamplerState Current = Overrides.bOverride_SamplerState ? Overrides.SamplerState : Instance.SamplerState;
				int32 Index = 0;
				for (int32 i = 0; i < IM_ARRAYSIZE(SamplerValues); ++i)
				{
					if (SamplerValues[i] == Current) { Index = i; break; }
				}
				ImGui::SetNextItemWidth(-1.0f);
				if (ImGui::Combo("##Sampler", &Index, SamplerNames, IM_ARRAYSIZE(SamplerNames))) { Overrides.SamplerState = SamplerValues[Index]; bBaseChanged = true; }
				ImGui::EndDisabled();
			}

			bToggled = false;
			DrawOverrideRowLabel("Render Before DOF", Overrides.bOverride_RenderBeforeDOF, bToggled);
			if (bToggled) { Overrides.bOverride_RenderBeforeDOF = !Overrides.bOverride_RenderBeforeDOF; Overrides.bRenderBeforeDOF = Instance.bRenderBeforeDOF; bBaseChanged = true; }
			{
				ImGui::BeginDisabled(!Overrides.bOverride_RenderBeforeDOF);
				bool bValue = Overrides.bOverride_RenderBeforeDOF ? Overrides.bRenderBeforeDOF : Instance.bRenderBeforeDOF;
				if (EditorStyle::Checkbox("##BeforeDOF", &bValue)) { Overrides.bRenderBeforeDOF = bValue; bBaseChanged = true; }
				ImGui::EndDisabled();
			}

			ImGui::EndTable();
		}
		if (bBaseChanged)
		{
			Instance.SetBasePropertyOverrides(Overrides);
			Instance.NotifyDependentsChanged();
			bModified = true;
		}
	}

	if (bModified)
		Editor.MarkDirty();
}
