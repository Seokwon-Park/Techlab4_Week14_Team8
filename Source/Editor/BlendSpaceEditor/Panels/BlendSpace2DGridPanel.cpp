#include "EnginePCH.h"
#include "BlendSpace2DGridPanel.h"
#include "Editor/HitoriEd/EditorDragDrop.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>

#include "Animation/AnimSequence.h"
#include "Animation/BlendSpace2D.h"

namespace
{
	const ImU32 GridBg = IM_COL32(23, 26, 31, 255);
	const ImU32 GridLine = IM_COL32(47, 52, 61, 255);
	const ImU32 GridBorder = IM_COL32(90, 90, 90, 255);
	const ImU32 TriangleLine = IM_COL32(110, 110, 140, 150);
	const ImU32 SampleColor = IM_COL32(235, 235, 235, 255);
	const ImU32 SampleSelected = IM_COL32(255, 150, 30, 255);
	const ImU32 SampleHovered = IM_COL32(255, 220, 120, 255);
	const ImU32 PreviewColor = IM_COL32(101, 217, 164, 255);

	// "Models/A/UAL1_Walk_Loop.anim.bin" -> "UAL1_Walk_Loop"
	FString ShortName(const UAnimSequence* Animation)
	{
		if (!Animation)
			return "(missing)";
		FString Name = std::filesystem::path(Animation->GetAssetPath()).filename().string();
		for (const char* Suffix : { ".bin", ".anim" })
			if (Name.size() > std::strlen(Suffix) && Name.ends_with(Suffix))
				Name.resize(Name.size() - std::strlen(Suffix));
		return Name;
	}

	void DrawDiamond(ImDrawList* DL, const ImVec2& C, float R, ImU32 Fill, ImU32 Outline)
	{
		const ImVec2 P[4] = { ImVec2(C.x, C.y - R), ImVec2(C.x + R, C.y), ImVec2(C.x, C.y + R), ImVec2(C.x - R, C.y) };
		DL->AddConvexPolyFilled(P, 4, Fill);
		DL->AddPolyline(P, 4, Outline, ImDrawFlags_Closed, 1.5f);
	}
}

void FBlendSpace2DGridPanel::DrawContent()
{
	UBlendSpace2D* BlendSpace = Editor.GetBlendSpace();
	if (!BlendSpace)
		return;
	const FBlendParameter& AxisX = BlendSpace->GetAxis(0);
	const FBlendParameter& AxisY = BlendSpace->GetAxis(1);

	// 격자 영역: 왼쪽에 Y 값, 아래에 X 값과 축 이름을 쓸 자리를 남긴다.
	ImGui::TextDisabled("Drag samples to move them, or drag empty space to preview");
	const float LineH = ImGui::GetTextLineHeight();
	const ImVec2 Origin = ImGui::GetCursorScreenPos();
	const ImVec2 Avail = ImGui::GetContentRegionAvail();
	if (Avail.x < 80.0f || Avail.y < 80.0f)
		return;
	const float LeftMargin = ImGui::CalcTextSize("-0000.0").x + 10.0f;
	const float BottomMargin = LineH * 2.0f + 8.0f;
	const ImVec2 Min(Origin.x + LeftMargin, Origin.y + 6.0f);
	const ImVec2 Max(Origin.x + Avail.x - 10.0f, Origin.y + Avail.y - BottomMargin);
	const ImVec2 Size(Max.x - Min.x, Max.y - Min.y);
	if (Size.x < 20.0f || Size.y < 20.0f)
		return;

	auto ToScreen = [&](const FVector2& V)
	{
		return ImVec2(Min.x + (V.X - AxisX.Min) / (AxisX.Max - AxisX.Min) * Size.x,
			Max.y - (V.Y - AxisY.Min) / (AxisY.Max - AxisY.Min) * Size.y);
	};
	auto ToValue = [&](const ImVec2& P)
	{
		return FVector2(AxisX.Min + (P.x - Min.x) / Size.x * (AxisX.Max - AxisX.Min),
			AxisY.Min + (Max.y - P.y) / Size.y * (AxisY.Max - AxisY.Min));
	};

	ImDrawList* DL = ImGui::GetWindowDrawList();
	DL->AddRectFilled(Min, Max, GridBg);

	// 격자와 눈금 값
	char Label[64];
	for (int32 I = 0; I <= AxisX.GridNum; ++I)
	{
		const float T = static_cast<float>(I) / static_cast<float>(AxisX.GridNum);
		const float X = Min.x + T * Size.x;
		DL->AddLine(ImVec2(X, Min.y), ImVec2(X, Max.y), GridLine);
		std::snprintf(Label, sizeof(Label), "%.1f", AxisX.Min + T * (AxisX.Max - AxisX.Min));
		const float W = ImGui::CalcTextSize(Label).x;
		DL->AddText(ImVec2(X - W * 0.5f, Max.y + 3.0f), ImGui::GetColorU32(ImGuiCol_TextDisabled), Label);
	}
	for (int32 I = 0; I <= AxisY.GridNum; ++I)
	{
		const float T = static_cast<float>(I) / static_cast<float>(AxisY.GridNum);
		const float Y = Max.y - T * Size.y;
		DL->AddLine(ImVec2(Min.x, Y), ImVec2(Max.x, Y), GridLine);
		std::snprintf(Label, sizeof(Label), "%.1f", AxisY.Min + T * (AxisY.Max - AxisY.Min));
		const float W = ImGui::CalcTextSize(Label).x;
		DL->AddText(ImVec2(Min.x - W - 5.0f, Y - LineH * 0.5f), ImGui::GetColorU32(ImGuiCol_TextDisabled), Label);
	}
	DL->AddRect(Min, Max, GridBorder);
	// 축 이름: 가로축은 아래 가운데, 세로축은 왼쪽 위
	{
		const FString XName = AxisX.DisplayName + "  (X)";
		DL->AddText(ImVec2(Min.x + (Size.x - ImGui::CalcTextSize(XName.c_str()).x) * 0.5f, Max.y + LineH + 5.0f),
			ImGui::GetColorU32(ImGuiCol_Text), XName.c_str());
		const FString YName = AxisY.DisplayName + "  (Y)";
		DL->AddText(ImVec2(Min.x + 6.0f, Min.y + 4.0f), ImGui::GetColorU32(ImGuiCol_Text), YName.c_str());
	}

	const TArray<FBlendSample>& Samples = BlendSpace->GetSampleData();
	auto SampleValue = [&](int32 Index)
	{
		if (Index == DraggingSample)
			return DragValue;
		return FVector2(Samples[Index].SampleValue.X, Samples[Index].SampleValue.Y);
	};

	// 삼각형 (끄는 중이면 옮기기 전 자리로 그린다)
	for (const FBlendTriangle& T : BlendSpace->GetTriangles())
	{
		const ImVec2 A = ToScreen(FVector2(Samples[T.Indices[0]].SampleValue.X, Samples[T.Indices[0]].SampleValue.Y));
		const ImVec2 B = ToScreen(FVector2(Samples[T.Indices[1]].SampleValue.X, Samples[T.Indices[1]].SampleValue.Y));
		const ImVec2 C = ToScreen(FVector2(Samples[T.Indices[2]].SampleValue.X, Samples[T.Indices[2]].SampleValue.Y));
		DL->AddTriangle(A, B, C, TriangleLine, 1.0f);
	}

	// 입력: 격자 전체를 덮는 버튼
	ImGui::SetCursorScreenPos(Min);
	ImGui::InvisibleButton("##BlendGrid", Size, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
	const bool bHovered = ImGui::IsItemHovered();
	const ImVec2 Mouse = ImGui::GetMousePos();
	const float SampleRadius = 7.0f;
	if (ImGui::BeginDragDropTarget())
	{
		if (const ImGuiPayload* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::AnimationSequence, ImGuiDragDropFlags_AcceptBeforeDelivery))
		{
			const FVector2 Value = BlendSpace->SnapValue(ToValue(Mouse));
			if (Payload->IsPreview())
				DrawDiamond(DL, ToScreen(Value), SampleRadius, SampleSelected, IM_COL32(0, 0, 0, 255));

			if (Payload->IsDelivery())
			{
				const FString Path(static_cast<const char*>(Payload->Data), Payload->DataSize - 1);
				ContextMessage.clear();
				if (UAnimSequence* Sequence = Editor.LoadCompatibleAnimation(Path, ContextMessage))
				{
					const int32 Added = BlendSpace->AddSample(Sequence, Value);
					if (Added >= 0)
					{
						Editor.SelectSample(Added);
						Editor.NotifyBlendSpaceChanged();
					}
					else
					{
						ContextMessage = "A sample already exists at that position.";
					}
				}
			}
		}
		ImGui::EndDragDropTarget();
	}

	int32 HoveredSample = -1;
	if (bHovered || DraggingSample >= 0)
	{
		float Best = (SampleRadius + 3.0f) * (SampleRadius + 3.0f);
		for (int32 Index = 0; Index < Samples.Num(); ++Index)
		{
			const ImVec2 P = ToScreen(SampleValue(Index));
			const float D = (P.x - Mouse.x) * (P.x - Mouse.x) + (P.y - Mouse.y) * (P.y - Mouse.y);
			if (D < Best)
			{
				Best = D;
				HoveredSample = Index;
			}
		}
	}

	if (bHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left))
	{
		if (HoveredSample >= 0)
		{
			Editor.SelectSample(HoveredSample);
			DraggingSample = HoveredSample;
			DragValue = SampleValue(HoveredSample);
		}
		else
		{
			bDraggingPreview = true;
		}
		ImGui::SetWindowFocus();
	}
	// 샘플 끌기: 놓을 때 자리를 확정한다. 다른 샘플과 겹치면 원래 자리로.
	if (DraggingSample >= 0)
	{
		if (DraggingSample >= Samples.Num())
		{
			DraggingSample = -1;
		}
		else if (ImGui::IsMouseDown(ImGuiMouseButton_Left))
		{
			if (ImGui::IsMouseDragging(ImGuiMouseButton_Left))
				DragValue = BlendSpace->SnapValue(ToValue(Mouse));
		}
		else
		{
			const FVector2 Old(Samples[DraggingSample].SampleValue.X, Samples[DraggingSample].SampleValue.Y);
			if (DragValue != Old)
			{
				if (BlendSpace->SetSampleValue(DraggingSample, DragValue))
					Editor.NotifyBlendSpaceChanged();
				else
					ContextMessage = "Another sample is already at that position.";
			}
			DraggingSample = -1;
		}
	}
	// 미리보기 점: 빈 곳을 끌거나 Shift를 누른 채 움직인다.
	if (bDraggingPreview && !ImGui::IsMouseDown(ImGuiMouseButton_Left))
		bDraggingPreview = false;
	if (bDraggingPreview || (bHovered && ImGui::GetIO().KeyShift && DraggingSample < 0))
		Editor.SetPreviewInput(ToValue(Mouse));

	// 우클릭 메뉴
	if (bHovered && ImGui::IsMouseClicked(ImGuiMouseButton_Right))
	{
		ContextSample = HoveredSample;
		ContextValue = BlendSpace->SnapValue(ToValue(Mouse));
		ContextMessage.clear();
		if (HoveredSample >= 0)
			Editor.SelectSample(HoveredSample);
		ImGui::OpenPopup(HoveredSample >= 0 ? "BlendSampleMenu" : "BlendAddSampleMenu");
	}
	// Delete: 고른 샘플 지우기
	if (ImGui::IsWindowFocused() && !ImGui::GetIO().WantTextInput && ImGui::IsKeyPressed(ImGuiKey_Delete, false)
		&& Editor.GetSelectedSample() >= 0 && BlendSpace->RemoveSample(Editor.GetSelectedSample()))
	{
		Editor.SelectSample(-1);
		Editor.NotifyBlendSpaceChanged();
	}

	// 미리보기 점의 가중치: 섞이는 샘플 옆에 % 를 쓰고 점에서 선을 긋는다.
	TArray<FBlendSampleWeight> Weights;
	BlendSpace->GetSampleWeights(Editor.GetPreviewInput(), Weights);
	const ImVec2 PreviewPos = ToScreen(Editor.GetPreviewInput());
	for (const FBlendSampleWeight& W : Weights)
		if (W.SampleIndex >= 0 && W.SampleIndex < Samples.Num())
			DL->AddLine(PreviewPos, ToScreen(SampleValue(W.SampleIndex)), IM_COL32(101, 217, 164, static_cast<int>(60 + 150 * W.Weight)), 1.5f);

	// 샘플
	for (int32 Index = 0; Index < Samples.Num(); ++Index)
	{
		const ImVec2 P = ToScreen(SampleValue(Index));
		const bool bSelected = Editor.GetSelectedSample() == Index;
		const ImU32 Fill = bSelected ? SampleSelected : (Index == HoveredSample ? SampleHovered : SampleColor);
		DrawDiamond(DL, P, SampleRadius, Fill, IM_COL32(0, 0, 0, 255));
		for (const FBlendSampleWeight& W : Weights)
			if (W.SampleIndex == Index)
			{
				std::snprintf(Label, sizeof(Label), "%.0f%%", W.Weight * 100.0f);
				DL->AddText(ImVec2(P.x + SampleRadius + 3.0f, P.y - LineH - 2.0f), PreviewColor, Label);
			}
	}

	// 미리보기 점 (UE의 초록 십자)
	DL->AddCircleFilled(PreviewPos, 5.0f, PreviewColor);
	DL->AddCircle(PreviewPos, 8.0f, PreviewColor, 0, 1.5f);

	// 끄는 중이면 자리 값을, 가리키면 샘플 정보를 보인다.
	if (DraggingSample >= 0)
	{
		ImGui::SetTooltip("%s\nX %.2f  Y %.2f", ShortName(Samples[DraggingSample].Animation).c_str(), DragValue.X, DragValue.Y);
	}
	else if (HoveredSample >= 0 && bHovered)
	{
		const FVector& V = Samples[HoveredSample].SampleValue;
		ImGui::SetTooltip("%s\nX %.2f  Y %.2f\nDrag to move, right-click for options", ShortName(Samples[HoveredSample].Animation).c_str(), V.X, V.Y);
	}
	else if (bHovered)
	{
		const FVector2 V = ToValue(Mouse);
		ImGui::SetTooltip("%s %.2f, %s %.2f\nDrag (or hold Shift) to move the preview\nRight-click to add a sample",
			AxisX.DisplayName.c_str(), V.X, AxisY.DisplayName.c_str(), V.Y);
	}

	// 커서만 옮기고 아이템을 내지 않으면 ImGui가 assert를 낸다 (창 크기를 커서로 늘리는 것 금지).
	// 격자 버튼 아래(축 이름 줄까지)를 Dummy로 채워 창 안의 내용 크기를 정한다.
	ImGui::Dummy(ImVec2(Size.x, BottomMargin));
	DrawContextMenus();
	if (!ContextMessage.empty())
	{
		DL->AddText(ImVec2(Max.x - ImGui::CalcTextSize(ContextMessage.c_str()).x, Origin.y + Avail.y - LineH - 2.0f),
			IM_COL32(255, 190, 80, 255), ContextMessage.c_str());
	}
	if (Samples.IsEmpty())
	{
		const char* Hint = "Drop an animation from Animation Assets";
		const ImVec2 HintSize = ImGui::CalcTextSize(Hint);
		DL->AddText(ImVec2(Min.x + (Size.x - HintSize.x) * 0.5f, Min.y + (Size.y - HintSize.y) * 0.5f),
			ImGui::GetColorU32(ImGuiCol_TextDisabled), Hint);
	}
}

void FBlendSpace2DGridPanel::DrawContextMenus()
{
	UBlendSpace2D* BlendSpace = Editor.GetBlendSpace();
	const TArray<FString>& Paths = Editor.GetAnimationPaths();

	// 빈 곳: 그 자리에 샘플 더하기
	if (ImGui::BeginPopup("BlendAddSampleMenu"))
	{
		ImGui::TextDisabled("Add sample at X %.2f, Y %.2f", ContextValue.X, ContextValue.Y);
		ImGui::Separator();
		if (Paths.IsEmpty())
			ImGui::TextDisabled("No .anim.bin files in this folder");
		for (const FString& Path : Paths)
		{
			if (!ImGui::MenuItem(std::filesystem::path(Path).filename().string().c_str()))
				continue;
			FString Error;
			if (UAnimSequence* Sequence = Editor.LoadCompatibleAnimation(Path, Error))
			{
				const int32 Added = BlendSpace->AddSample(Sequence, ContextValue);
				if (Added >= 0)
				{
					Editor.SelectSample(Added);
					Editor.NotifyBlendSpaceChanged();
				}
				else
				{
					ContextMessage = "A sample already exists at this position.";
				}
			}
			else
			{
				ContextMessage = Error;
			}
		}
		ImGui::EndPopup();
	}

	// 샘플: 애니메이션 바꾸기 / 지우기
	if (ImGui::BeginPopup("BlendSampleMenu"))
	{
		if (ContextSample < 0 || ContextSample >= BlendSpace->GetSampleData().Num())
		{
			ImGui::CloseCurrentPopup();
		}
		else
		{
			if (ImGui::BeginMenu("Replace Animation"))
			{
				for (const FString& Path : Paths)
				{
					if (!ImGui::MenuItem(std::filesystem::path(Path).filename().string().c_str()))
						continue;
					FString Error;
					if (UAnimSequence* Sequence = Editor.LoadCompatibleAnimation(Path, Error))
					{
						BlendSpace->SetSampleAnimation(ContextSample, Sequence);
						Editor.NotifyBlendSpaceChanged();
					}
					else
					{
						ContextMessage = Error;
					}
				}
				ImGui::EndMenu();
			}
			if (ImGui::MenuItem("Move Preview Here"))
			{
				const FVector& V = BlendSpace->GetSampleData()[ContextSample].SampleValue;
				Editor.SetPreviewInput(FVector2(V.X, V.Y));
			}
			ImGui::Separator();
			if (ImGui::MenuItem("Delete Sample", "Del"))
			{
				BlendSpace->RemoveSample(ContextSample);
				Editor.SelectSample(-1);
				Editor.NotifyBlendSpaceChanged();
			}
		}
		ImGui::EndPopup();
	}
}
