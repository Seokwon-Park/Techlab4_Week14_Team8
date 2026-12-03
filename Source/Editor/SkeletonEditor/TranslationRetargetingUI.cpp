#include "EnginePCH.h"
#include "TranslationRetargetingUI.h"

#include <imgui.h>

const char* TranslationRetargetingUI::GetModeName(EBoneTranslationRetargetingMode Mode)
{
	static const char* const Names[ModeCount] = { "Animation", "Skeleton", "Animation Scaled" };
	return Names[static_cast<int32>(Mode)];
}

bool TranslationRetargetingUI::Combo(const char* Id, EBoneTranslationRetargetingMode& InOutMode)
{
	bool bChanged = false;
	ImGui::SetNextItemWidth(-FLT_MIN);
	if (ImGui::BeginCombo(Id, GetModeName(InOutMode)))
	{
		for (int32 Index = 0; Index < ModeCount; ++Index)
		{
			const EBoneTranslationRetargetingMode Mode = static_cast<EBoneTranslationRetargetingMode>(Index);
			const bool bCurrent = Mode == InOutMode;
			if (ImGui::Selectable(GetModeName(Mode), bCurrent) && !bCurrent)
			{
				InOutMode = Mode;
				bChanged = true;
			}
		}
		ImGui::EndCombo();
	}
	ImGui::SetItemTooltip("Where the bone translation comes from\n"
		"Animation: the animation\n"
		"Skeleton: the mesh reference pose (keeps the mesh proportions)\n"
		"Animation Scaled: the animation, scaled by the bone length ratio");
	return bChanged;
}
