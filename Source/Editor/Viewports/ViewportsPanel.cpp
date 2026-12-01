#include "EnginePCH.h"
#include "Editor/Viewports/ViewportsPanel.h"
#include "Editor/HitoriEd/EditorDragDrop.h"
#include "Editor/Viewports/LevelEditorViewport.h"
#include "Engine/GameViewportClient.h"

#include "Core/StatOverlay.h"
#include "Core/Stats/LightweightStats.h"
#include "Render/RenderCommand.h"
#include "Engine/World.h"
#include "Physics/NvClothSDK.h"
#include "Physics/PhysicsScene.h"
#include <algorithm>
#include <cassert>
#include <format>

#include "Core/Stats/EditorStats.h"
#include "UObject/UObjectIterator.h"
#include "Render/GPUStats.h"
#include "Render/SkinningStats.h"
#include "Particles/ParticleStats.h"
#include "Render/SkeletalMeshObject.h"
#include "Components/SkinnedMeshComponent.h"
#include "Editor/EditorUI/EditorIcons.h"
#include "Editor/Viewports/EditorViewportToolbar.h"
#include "Editor/EditorModeManager.h"
#include "Editor/HitoriEd/Editor.h"
#include "Editor/HitoriEd/EditorEngine.h"
#include "Editor/Settings/SettingsPanel.h"
#include "Input/InputSystem.h"
#include "GameFramework/Actor/VehiclePawn.h"
#include "Terrain/Terrain.h"
#include "Terrain/TerrainComponent.h"
#include "Terrain/TerrainSubsystem.h"
#include <cmath>
#include <cstdio>
#include <imgui_internal.h>


namespace {
constexpr float SplitterThickness = 6.0f;
constexpr ImU32 SplitterColor = IM_COL32(55, 55, 55, 230);
constexpr ImU32 SplitterHoverColor = IM_COL32(255, 192, 0, 255);
// Stat Overlay
constexpr float StatOverlayMargin = 8.0f;
constexpr float StatOverlayPadding = 6.0f;
constexpr ImU32 StatOverlayBackgroundColor = IM_COL32(0, 0, 0, 140);
constexpr ImU32 TitleColor = IM_COL32(255, 210, 60, 255);
constexpr ImU32 ValueColor = IM_COL32(235, 235, 235, 255);

void DrawArcBand(ImDrawList* DrawList, const ImVec2& Center, float InnerR, float OuterR,
	float StartRad, float EndRad, int32 Segments, ImU32 FillCol, ImU32 BorderCol, float BorderThickness)
{
	if (Segments < 2) return;
	for (int32 i = 0; i < Segments; ++i)
	{
		const float t0 = static_cast<float>(i) / static_cast<float>(Segments);
		const float t1 = static_cast<float>(i + 1) / static_cast<float>(Segments);
		const float a0 = StartRad + (EndRad - StartRad) * t0;
		const float a1 = StartRad + (EndRad - StartRad) * t1;
		const float c0 = std::cos(a0), s0 = std::sin(a0);
		const float c1 = std::cos(a1), s1 = std::sin(a1);
		ImVec2 p0(Center.x + c0 * InnerR, Center.y + s0 * InnerR);
		ImVec2 p1(Center.x + c0 * OuterR, Center.y + s0 * OuterR);
		ImVec2 p2(Center.x + c1 * OuterR, Center.y + s1 * OuterR);
		ImVec2 p3(Center.x + c1 * InnerR, Center.y + s1 * InnerR);
		DrawList->AddQuadFilled(p0, p1, p2, p3, FillCol);
	}
	if (BorderThickness > 0.0f && (BorderCol >> 24) > 0)
	{
		DrawList->PathArcTo(Center, OuterR, StartRad, EndRad, Segments);
		DrawList->PathStroke(BorderCol, 0, BorderThickness);
		DrawList->PathArcTo(Center, InnerR, StartRad, EndRad, Segments);
		DrawList->PathStroke(BorderCol, 0, BorderThickness * 0.8f);
		const float cs = std::cos(StartRad), ss = std::sin(StartRad);
		const float ce = std::cos(EndRad), se = std::sin(EndRad);
		DrawList->AddLine({Center.x + cs * InnerR, Center.y + ss * InnerR},
			{Center.x + cs * OuterR, Center.y + ss * OuterR}, BorderCol, BorderThickness * 0.8f);
		DrawList->AddLine({Center.x + ce * InnerR, Center.y + se * InnerR},
			{Center.x + ce * OuterR, Center.y + se * OuterR}, BorderCol, BorderThickness * 0.8f);
	}
}

void DrawVehicleSpeedometerHUD(ImDrawList* DrawList, const ImVec2& ViewMin, const ImVec2& ViewMax,
	const FVehicleHudTelemetry& T)
{
	if (T.bIntroPlaying) return;
	const float ViewW = ViewMax.x - ViewMin.x;
	const float ViewH = ViewMax.y - ViewMin.y;
	if (ViewW < 260.0f || ViewH < 200.0f) return;

	const float S = std::clamp(std::min(ViewW, ViewH) / 720.0f, 0.70f, 1.35f);
	const float R = 96.0f * S;
	const ImVec2 Center(ViewMax.x - 146.0f * S, ViewMax.y - 126.0f * S);

	constexpr float Deg2Rad = 3.14159265359f / 180.0f;
	constexpr float StartRad = 128.0f * Deg2Rad;  // 0 RPM (bottom-left)
	constexpr float SweepRad = 240.0f * Deg2Rad;  // 0 -> 8 RPM clockwise (30 deg per 1000 RPM)
	constexpr float RedlineStartRad = StartRad + SweepRad * (7.0f / 8.0f);
	constexpr float EndRad = StartRad + SweepRad;

	// Soft dark translucent radial vignette behind the dial for legibility on bright scenes
	DrawList->AddCircleFilled(Center, R * 1.18f, IM_COL32(10, 10, 14, 72), 48);
	DrawList->AddCircleFilled(Center, R * 0.96f, IM_COL32(12, 12, 18, 88), 48);

	// Outer tachometer arc: 0..7 crisp light grey, 7..8 vibrant crimson-pink redline
	DrawList->PathArcTo(Center, R, StartRad, RedlineStartRad, 48);
	DrawList->PathStroke(IM_COL32(185, 190, 200, 190), 0, 2.2f * S);
	DrawList->PathArcTo(Center, R, RedlineStartRad, EndRad, 16);
	DrawList->PathStroke(IM_COL32(242, 42, 108, 120), 0, 7.0f * S);
	DrawList->PathArcTo(Center, R, RedlineStartRad, EndRad, 16);
	DrawList->PathStroke(IM_COL32(248, 52, 118, 245), 0, 3.2f * S);

	// Major & minor ticks + RPM digits (0..8)
	ImFont* Font = ImGui::GetFont();
	const float NumFontSize = 13.5f * S;
	for (int32 i = 0; i <= 16; ++i)
	{
		const float Frac = static_cast<float>(i) / 16.0f;
		const float Ang = StartRad + SweepRad * Frac;
		const bool bMajor = (i % 2 == 0);
		const bool bRed = (i >= 14);
		const float ca = std::cos(Ang), sa = std::sin(Ang);
		const float InnerTickR = R - (bMajor ? 9.5f : 5.0f) * S;
		const ImU32 TickCol = bRed ? IM_COL32(248, 52, 118, 245)
			: (bMajor ? IM_COL32(215, 220, 228, 215) : IM_COL32(160, 165, 175, 130));
		DrawList->AddLine(
			{Center.x + ca * InnerTickR, Center.y + sa * InnerTickR},
			{Center.x + ca * R, Center.y + sa * R},
			TickCol, (bMajor ? 2.0f : 1.2f) * S);

		if (bMajor)
		{
			char Label[4];
			std::snprintf(Label, sizeof(Label), "%d", i / 2);
			const ImVec2 Sz = Font->CalcTextSizeA(NumFontSize, FLT_MAX, 0.0f, Label);
			const float NumR = R - 20.5f * S;
			const ImVec2 Pos(Center.x + ca * NumR - Sz.x * 0.5f, Center.y + sa * NumR - Sz.y * 0.5f);
			DrawList->AddText(Font, NumFontSize, {Pos.x + 1.0f, Pos.y + 1.0f}, IM_COL32(0, 0, 0, 150), Label);
			DrawList->AddText(Font, NumFontSize, Pos,
				bRed ? IM_COL32(248, 62, 124, 255) : IM_COL32(215, 220, 230, 225), Label);
		}
	}

	// Curved status badges above center gear circle: BST (left) & ABS (right)
	const float BadgeInnerR = R * 0.36f;
	const float BadgeOuterR = R * 0.53f;
	const float BstA0 = 222.0f * Deg2Rad, BstA1 = 266.0f * Deg2Rad;
	const float AbsA0 = 274.0f * Deg2Rad, AbsA1 = 318.0f * Deg2Rad;
	const bool bAbsActive = T.bBraking || T.bHandbraking;

	DrawArcBand(DrawList, Center, BadgeInnerR, BadgeOuterR, BstA0, BstA1, 10,
		T.bBoosting ? IM_COL32(225, 48, 118, 165) : IM_COL32(24, 26, 32, 145),
		T.bBoosting ? IM_COL32(255, 120, 175, 245) : IM_COL32(110, 115, 125, 90), 1.4f * S);
	DrawArcBand(DrawList, Center, BadgeInnerR, BadgeOuterR, AbsA0, AbsA1, 10,
		bAbsActive ? IM_COL32(30, 185, 225, 175) : IM_COL32(24, 26, 32, 145),
		bAbsActive ? IM_COL32(120, 238, 255, 250) : IM_COL32(110, 115, 125, 90), 1.4f * S);

	const float BadgeFontSize = 10.5f * S;
	auto DrawBadgeLabel = [&](float MidAng, const char* Text, ImU32 Col) {
		const ImVec2 Sz = Font->CalcTextSizeA(BadgeFontSize, FLT_MAX, 0.0f, Text);
		const float MidR = (BadgeInnerR + BadgeOuterR) * 0.5f;
		const ImVec2 Pos(Center.x + std::cos(MidAng) * MidR - Sz.x * 0.5f,
			Center.y + std::sin(MidAng) * MidR - Sz.y * 0.5f);
		DrawList->AddText(Font, BadgeFontSize, Pos, Col, Text);
	};
	DrawBadgeLabel((BstA0 + BstA1) * 0.5f, "BST", T.bBoosting ? IM_COL32(255, 225, 240, 255) : IM_COL32(135, 140, 150, 150));
	DrawBadgeLabel((AbsA0 + AbsA1) * 0.5f, "ABS", bAbsActive ? IM_COL32(210, 252, 255, 255) : IM_COL32(135, 140, 150, 150));

	// Dynamic trailing sweep glow behind the animated RPM needle
	const float Rpm = std::clamp(T.RpmRatio, 0.0f, 1.0f);
	const float NeedleAng = StartRad + SweepRad * Rpm;
	const bool bInRedline = Rpm >= (7.0f / 8.0f);
	const float TrailSpan = std::min(Rpm * SweepRad, 32.0f * Deg2Rad);
	if (TrailSpan > 0.01f)
	{
		constexpr int32 TrailSteps = 10;
		for (int32 i = 0; i < TrailSteps; ++i)
		{
			const float t0 = static_cast<float>(i) / static_cast<float>(TrailSteps);
			const float t1 = static_cast<float>(i + 1) / static_cast<float>(TrailSteps);
			const float a0 = NeedleAng - TrailSpan * (1.0f - t0);
			const float a1 = NeedleAng - TrailSpan * (1.0f - t1);
			const int32 Alpha = static_cast<int32>(t1 * t1 * (bInRedline ? 145.0f : 95.0f));
			const ImU32 TrailCol = bInRedline ? IM_COL32(250, 58, 128, Alpha) : IM_COL32(225, 238, 255, Alpha);
			DrawArcBand(DrawList, Center, R * 0.62f, R * 0.99f, a0, a1, 1, TrailCol, 0, 0.0f);
		}
	}

	// Floating white-core animated tachometer needle (작대기)
	const float cn = std::cos(NeedleAng), sn = std::sin(NeedleAng);
	const ImVec2 NeedleInner(Center.x + cn * (R * 0.54f), Center.y + sn * (R * 0.54f));
	const ImVec2 NeedleOuter(Center.x + cn * (R * 1.04f), Center.y + sn * (R * 1.04f));
	DrawList->AddLine(NeedleInner, NeedleOuter,
		bInRedline ? IM_COL32(255, 65, 135, 155) : IM_COL32(200, 230, 255, 120), 7.5f * S);
	DrawList->AddLine(NeedleInner, NeedleOuter, IM_COL32(255, 255, 255, 255), 3.0f * S);

	// Center gear ring + gear number
	const float GearR = 25.0f * S;
	DrawList->AddCircleFilled(Center, GearR, IM_COL32(18, 20, 26, 175), 32);
	DrawList->AddCircle(Center, GearR,
		bInRedline ? IM_COL32(250, 62, 126, 240) : IM_COL32(185, 190, 200, 195), 32, 2.0f * S);
	char GearBuf[4];
	if (T.Gear < 0) std::snprintf(GearBuf, sizeof(GearBuf), "R");
	else if (T.Gear == 0) std::snprintf(GearBuf, sizeof(GearBuf), "N");
	else std::snprintf(GearBuf, sizeof(GearBuf), "%d", T.Gear);
	const float GearFontSize = 28.0f * S;
	const ImVec2 GearSz = Font->CalcTextSizeA(GearFontSize, FLT_MAX, 0.0f, GearBuf);
	const ImVec2 GearPos(Center.x - GearSz.x * 0.5f, Center.y - GearSz.y * 0.5f);
	DrawList->AddText(Font, GearFontSize, {GearPos.x + 1.5f, GearPos.y + 1.5f}, IM_COL32(0, 0, 0, 180), GearBuf);
	DrawList->AddText(Font, GearFontSize, GearPos,
		bInRedline ? IM_COL32(255, 95, 150, 255) : IM_COL32(252, 252, 255, 255), GearBuf);

	// Giant digital KM/H readout in the bottom-right gap
	const int32 DisplaySpeed = static_cast<int32>(std::round(std::max(0.0f, T.SpeedKmh)));
	char SpeedBuf[16];
	std::snprintf(SpeedBuf, sizeof(SpeedBuf), "%d", DisplaySpeed);
	const float SpeedFontSize = 54.0f * S;
	const float UnitFontSize = 14.5f * S;
	const ImVec2 SpeedSz = Font->CalcTextSizeA(SpeedFontSize, FLT_MAX, 0.0f, SpeedBuf);
	const ImVec2 UnitSz = Font->CalcTextSizeA(UnitFontSize, FLT_MAX, 0.0f, "KM/H");

	const float RightAnchorX = Center.x + R * 1.15f;
	const ImVec2 UnitPos(RightAnchorX - UnitSz.x - 2.0f * S, Center.y + R * 0.25f);
	const ImVec2 SpeedPos(RightAnchorX - SpeedSz.x, Center.y + R * 0.39f);

	DrawList->AddText(Font, UnitFontSize, {UnitPos.x + 1.0f, UnitPos.y + 1.0f}, IM_COL32(0, 0, 0, 175), "KM/H");
	DrawList->AddText(Font, UnitFontSize, UnitPos, IM_COL32(210, 215, 225, 220), "KM/H");
	DrawList->AddText(Font, SpeedFontSize, {SpeedPos.x + 2.5f * S, SpeedPos.y + 2.5f * S}, IM_COL32(0, 0, 0, 195), SpeedBuf);
	DrawList->AddText(Font, SpeedFontSize, SpeedPos, IM_COL32(255, 255, 255, 255), SpeedBuf);

	// Subtle bottom-right camera/light/reset indicator
	static constexpr const char* CamLabels[4] = { "CHASE", "FAR", "HOOD", "WHEEL" };
	const char* CamName = CamLabels[std::clamp(T.CameraMode, 0, 3)];
	char HintBuf[64];
	std::snprintf(HintBuf, sizeof(HintBuf), "[C] %s  [L] %s  [R] RESET", CamName, T.bLightsOn ? "LIGHT ON" : "LIGHT OFF");
	const float HintFontSize = 11.5f * S;
	const ImVec2 HintSz = Font->CalcTextSizeA(HintFontSize, FLT_MAX, 0.0f, HintBuf);
	const ImVec2 HintPos(RightAnchorX - HintSz.x, SpeedPos.y + SpeedSz.y + 4.0f * S);
	DrawList->AddText(Font, HintFontSize, {HintPos.x + 1.0f, HintPos.y + 1.0f}, IM_COL32(0, 0, 0, 175), HintBuf);
	DrawList->AddText(Font, HintFontSize, HintPos, IM_COL32(195, 200, 212, 190), HintBuf);

	// Race Start Countdown Overlay (3 -> 2 -> 1 -> GO!)
	if (T.CountdownStage >= 0 && T.CountdownAlpha > 0.01f)
	{
		const float A = std::clamp(T.CountdownAlpha, 0.0f, 1.0f);
		const float PopScale = std::clamp(T.CountdownScale, 0.8f, 2.0f);
		const bool bGo = (T.CountdownStage == 0);
		const char* MainText = bGo ? "GO!" : (T.CountdownStage == 3 ? "3" : (T.CountdownStage == 2 ? "2" : "1"));
		const char* SubText = bGo ? "DOWNHILL BATTLE START" : "GET READY";

		const ImVec2 BannerCenter(ViewMin.x + ViewW * 0.5f, ViewMin.y + ViewH * 0.36f);
		const float RingR = (bGo ? 96.0f : 82.0f) * S * (0.90f + 0.10f * PopScale);

		// Dark radial backdrop + glowing Initial D accent ring
		DrawList->AddCircleFilled(BannerCenter, RingR * 1.18f, IM_COL32(8, 10, 16, static_cast<int32>(110.0f * A)), 48);
		DrawList->AddCircleFilled(BannerCenter, RingR * 0.94f, IM_COL32(14, 16, 24, static_cast<int32>(165.0f * A)), 48);
		const ImU32 RingGlowCol = bGo
			? IM_COL32(255, 64, 96, static_cast<int32>(135.0f * A))
			: IM_COL32(255, 192, 56, static_cast<int32>(115.0f * A));
		const ImU32 RingCoreCol = bGo
			? IM_COL32(255, 92, 124, static_cast<int32>(250.0f * A))
			: IM_COL32(255, 218, 110, static_cast<int32>(240.0f * A));
		DrawList->AddCircle(BannerCenter, RingR, RingGlowCol, 48, 8.0f * S);
		DrawList->AddCircle(BannerCenter, RingR, RingCoreCol, 48, 2.8f * S);

		// Giant scaled center countdown text
		const float MainFontSize = (bGo ? 88.0f : 110.0f) * S * PopScale;
		const ImVec2 MainSz = Font->CalcTextSizeA(MainFontSize, FLT_MAX, 0.0f, MainText);
		const ImVec2 MainPos(BannerCenter.x - MainSz.x * 0.5f, BannerCenter.y - MainSz.y * 0.52f);
		const ImU32 ShadowCol = IM_COL32(0, 0, 0, static_cast<int32>(220.0f * A));
		const ImU32 TextGlowCol = bGo
			? IM_COL32(255, 58, 96, static_cast<int32>(180.0f * A))
			: IM_COL32(255, 175, 40, static_cast<int32>(155.0f * A));
		const ImU32 CoreCol = bGo
			? IM_COL32(255, 245, 248, static_cast<int32>(255.0f * A))
			: IM_COL32(255, 248, 224, static_cast<int32>(255.0f * A));

		DrawList->AddText(Font, MainFontSize, {MainPos.x + 4.0f * S, MainPos.y + 4.0f * S}, ShadowCol, MainText);
		DrawList->AddText(Font, MainFontSize, {MainPos.x - 1.5f * S, MainPos.y}, TextGlowCol, MainText);
		DrawList->AddText(Font, MainFontSize, {MainPos.x + 1.5f * S, MainPos.y}, TextGlowCol, MainText);
		DrawList->AddText(Font, MainFontSize, MainPos, CoreCol, MainText);

		// Crisp subtitle below the ring
		const float SubFontSize = 15.5f * S;
		const ImVec2 SubSz = Font->CalcTextSizeA(SubFontSize, FLT_MAX, 0.0f, SubText);
		const ImVec2 SubPos(BannerCenter.x - SubSz.x * 0.5f, BannerCenter.y + RingR + 12.0f * S);
		DrawList->AddText(Font, SubFontSize, {SubPos.x + 1.5f, SubPos.y + 1.5f}, IM_COL32(0, 0, 0, static_cast<int32>(210.0f * A)), SubText);
		DrawList->AddText(Font, SubFontSize, SubPos,
			bGo ? IM_COL32(255, 130, 155, static_cast<int32>(245.0f * A)) : IM_COL32(235, 238, 246, static_cast<int32>(225.0f * A)), SubText);
	}
}
} // namespace

// 네 View의 렌더 타깃을 최소 크기로 초기화한다.
bool FViewportsPanel::Init() {
	for (int32 i = 0; i < 4; ++i) {
		ViewportClients[i] = MakeUnique<FLevelEditorViewportClient>();
		ViewportClients[i]->SetViewIndex(i);

		// 뷰포트를 만들어 클라이언트와 서로 연결하고, 타깃을 최소 크기로 만들어 둔다.
		Viewports[i] = MakeUnique<FViewport>(ViewportClients[i].get());
		ViewportClients[i]->Viewport = Viewports[i].get();
		Viewports[i]->UpdateViewportRHI(false, 1, 1);
	}

	// 초기 시점 설정
	ViewportClients[0]->SetViewportType(ELevelViewportType::Perspective);
	ViewportClients[1]->SetViewportType(ELevelViewportType::Top);
	ViewportClients[2]->SetViewportType(ELevelViewportType::Front);
	ViewportClients[3]->SetViewportType(ELevelViewportType::Right);

	return true;
}

// 패널의 프레임 갱신 인터페이스이며 별도 계산은 하지 않는다.
// UE5처럼 뷰포트 위에서 Q/W/E/R로 Select/Translate/Rotate/Scale 도구를 고른다.
// 오른쪽 버튼으로 카메라를 움직이는 중(W/E/Q가 이동 키)이거나 글자 입력 중, 뷰포트에서 게임 중이면 받지 않는다.
void FViewportsPanel::Tick(float DeltaTime) {
	(void)DeltaTime;
	// F11: Immersive View (UE5와 같은 키). 뷰포트에 마우스가 없어도 받는다.
	if (!ImGui::GetIO().WantTextInput && FInputSystem::IsKeyPressed(EKeyCode::F11))
		bImmersive = !bImmersive;

	if (!IsHovered() || ImGui::GetIO().WantTextInput || GameViewportClient ||
		FInputSystem::IsMouseDown(EMouseButton::Right))
		return;

	FEditorModeTools& ModeTools = GLevelEditorModeTools();
	if (FInputSystem::IsKeyPressed(EKeyCode::Q)) ModeTools.SetWidgetMode(UE::Widget::WM_None);
	else if (FInputSystem::IsKeyPressed(EKeyCode::W)) ModeTools.SetWidgetMode(UE::Widget::WM_Translate);
	else if (FInputSystem::IsKeyPressed(EKeyCode::E)) ModeTools.SetWidgetMode(UE::Widget::WM_Rotate);
	else if (FInputSystem::IsKeyPressed(EKeyCode::R)) ModeTools.SetWidgetMode(UE::Widget::WM_Scale);
}

// Core Rect에 맞춰 View 활성 상태와 타깃 크기를 갱신한다.
void FViewportsPanel::SetView(const int32 ViewIndex, const FRect &Rect,
			const bool bActive) {
	assert(ViewIndex >= 0 && ViewIndex < 4);
	FEditorViewportClient *Client = ViewportClients[ViewIndex].get();
	if (!Client)
		return;

	Client->SetRect(Rect);
	const bool bSlotActive = bActive && Rect.Width > 0.0f && Rect.Height > 0.0f;
	Client->SetActive(bSlotActive);
	if (!bSlotActive)
		return;

	// 크기가 같으면 뷰포트가 아무것도 하지 않는다. 바뀌면 타깃을 다시 만들고 클라이언트에 알린다.
	const uint32 Width = static_cast<uint32>(std::max(1.0f, Rect.Width));
	const uint32 Height = static_cast<uint32>(std::max(1.0f, Rect.Height));
	Viewports[ViewIndex]->UpdateViewportRHI(false, Width, Height);
}

// 마우스 위치에서 패널 원점을 빼 로컬 좌표로 바꾼다.
FVector2 FViewportsPanel::GetLocalMousePosition() const {
	POINT Cursor{};
	const ImVec2 Mouse = ::GetCursorPos(&Cursor)
		? ImVec2(static_cast<float>(Cursor.x), static_cast<float>(Cursor.y))
		: ImGui::GetMousePos();
	return {Mouse.x - ContentOrigin.x, Mouse.y - ContentOrigin.y};
}

// 엔진 입력 처리는 ImGui NewFrame보다 먼저 실행되므로 현재 OS 커서로 버튼
// 영역을 검사한다.
bool FViewportsPanel::IsHovered() const {
	// 뷰포트 툴바 위에 있거나 툴바 메뉴가 열려 있으면 뷰포트를 누른 것으로 보지 않는다.
	if (bToolbarHovered)
		return false;
	if (bStatResetButtonVisible && FStatOverlay::IsAnyEnabled()) {
		POINT Cursor{};
		if (::GetCursorPos(&Cursor) && Cursor.x >= StatResetButtonMin.x &&
				Cursor.x < StatResetButtonMax.x && Cursor.y >= StatResetButtonMin.y &&
				Cursor.y < StatResetButtonMax.y)
			return false;
	}
	const FVector2 Mouse = GetLocalMousePosition();
	return bHovered && Mouse.X >= 0.0f && Mouse.Y >= 0.0f &&
		Mouse.X < ContentSize.x && Mouse.Y < ContentSize.y;
}

// 분할선 드래그로 쌓인 변화량을 비율에 더하고 초기화한다. 칸이 너무 작아지지 않게 자른다.
bool FViewportsPanel::ConsumeSplitRatio(FSplitRatio& InOutRatio) {
	bool bChanged = false;
	for (int32 I = 0; I < static_cast<int32>(ESplitRatioField::Count); ++I) {
		if (PendingRatioDelta[I] == 0.0f)
			continue;
		GetSplitRatioField(InOutRatio, static_cast<ESplitRatioField>(I)) += PendingRatioDelta[I];
		PendingRatioDelta[I] = 0.0f;
		bChanged = true;
	}
	if (bChanged)
		InOutRatio = ClampSplitRatio(InOutRatio, 0.1f);
	return bChanged;
}

// 대기 Layout 요청을 한 번 반환하고 플래그를 지운다.
bool FViewportsPanel::ConsumeLayoutRequest(FViewportLayoutState &OutLayout) {
	if (!bHasLayoutRequest)
		return false;
	OutLayout = RequestedLayout;
	CurrentLayout = RequestedLayout;
	bHasLayoutRequest = false;
	return true;
}

void FViewportsPanel::SetLayoutState(const FViewportLayoutState& InLayout, const FSplitRatio& InRatio) {
	CurrentLayout = InLayout;
	CurrentSplitRatio = InRatio;
	// 배치가 줄어 활성 뷰가 사라졌으면 큰 칸(View 0)으로 옮긴다.
	const int32 VisibleIndex = InLayout.bMaximized ? InLayout.MaximizedViewIndex : -1;
	if (VisibleIndex >= 0 ? ActiveViewIndex != VisibleIndex : ActiveViewIndex >= GetViewportLayoutPaneCount(InLayout.Layout))
		ActiveViewIndex = VisibleIndex >= 0 ? VisibleIndex : 0;
}

void FViewportsPanel::RequestLayout(const FViewportLayoutState& InLayout) {
	RequestedLayout = InLayout;
	bHasLayoutRequest = true;
}



// View Texture와 Splitter·Layout·Preset UI를 그리고 요청을 기록한다.
void FViewportsPanel::OnRender() {
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2{0.0f, 0.0f});
	const ImGuiWindowFlags PanelFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoTitleBar;
	if (bImmersive)
	{
		// 도킹된 창은 그대로 두고, 같은 내용을 메인 창 전체를 덮는 별도 창에 그린다.
		// 이번 프레임엔 도킹된 "Viewports" 창을 내지 않으므로 그 자리는 이 창에 가려진다.
		const ImGuiViewport* MainViewport = ImGui::GetMainViewport();
		ImGui::SetNextWindowPos(MainViewport->Pos);
		ImGui::SetNextWindowSize(MainViewport->Size);
		ImGui::SetNextWindowViewport(MainViewport->ID);
		ImGui::Begin("Viewports##Immersive", nullptr, PanelFlags | ImGuiWindowFlags_NoDecoration |
			ImGuiWindowFlags_NoDocking | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoMove);
		ImGui::BringWindowToDisplayFront(ImGui::GetCurrentWindow());
	}
	else
	{
		EditorPanelUI::BeginPanel("Viewports", nullptr, PanelFlags);
	}

	ContentOrigin = ImGui::GetCursorScreenPos();
	ContentSize = ImGui::GetContentRegionAvail();
	ContentSize.x = std::max(1.0f, ContentSize.x);
	ContentSize.y = std::max(1.0f, ContentSize.y);
	bHovered = ImGui::IsWindowHovered();
	bFocused = ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows);
	bStatResetButtonVisible = false;

	// UE5 뷰 종류 단축키: Alt+G 원근, Alt+J/K/H 위/왼쪽/앞, Shift를 더하면 반대쪽. 활성 뷰에 적용한다.
	if ((bHovered || bFocused) && !(GameViewportClient && ActiveViewIndex == GameViewportIndex))
		EditorViewportUI::HandleViewTypeShortcuts(ViewportClients[ActiveViewIndex].get());

	// 전체 캔버스를 한 번 확보한 뒤 각 렌더 타깃을 창 DrawList에 직접 그린다.
	// Image 항목 네 개를 따로 배치하면 ImGui 레이아웃과 클리핑 상태가 삽입 순서에
	// 영향을 받아, Core가 올바른 사각형을 줘도 아래쪽 행이 잘릴 수 있다.
	ImGui::Dummy(ContentSize);

	// Content Drawer에서 끌어온 Blueprint를 마우스 아래 뷰에 놓는다.
	if (ImGui::BeginDragDropTarget())
	{
		if (const ImGuiPayload* Payload = ImGui::AcceptDragDropPayload(EditorDragDrop::Blueprint))
		{
			const ImVec2 Mouse = ImGui::GetMousePos();
			for (int32 ViewIndex = 0; ViewIndex < 4; ++ViewIndex)
			{
				FEditorViewportClient* Client = ViewportClients[ViewIndex].get();
				if (!Client || !Client->IsActive())
					continue;
				const FRect& Rect = Client->GetRect();
				const FVector2 Local(Mouse.x - ContentOrigin.x - Rect.X, Mouse.y - ContentOrigin.y - Rect.Y);
				if (Local.X < 0.0f || Local.Y < 0.0f || Local.X >= Rect.Width || Local.Y >= Rect.Height)
					continue;
				if (OnDropBlueprint)
					OnDropBlueprint(ViewIndex, Local, FString(static_cast<const char*>(Payload->Data)));
				break;
			}
		}
		ImGui::EndDragDropTarget();
	}

	ImDrawList* DrawList = ImGui::GetWindowDrawList();
	DrawList->PushClipRect(ContentOrigin,
		{ContentOrigin.x + ContentSize.x, ContentOrigin.y + ContentSize.y}, true);
	for (int32 ViewIndex = 0; ViewIndex < 4; ++ViewIndex)
	{
		FEditorViewportClient* Client = ViewportClients[ViewIndex].get();
		if (!Client || !Client->IsActive())
			continue;

		const FRect &Rect = Client->GetRect();
		const ImVec2 ViewMin{ContentOrigin.x + Rect.X,
			ContentOrigin.y + Rect.Y};
		const ImVec2 ViewMax{ViewMin.x + Rect.Width,
			ViewMin.y + Rect.Height};

		const bool bGameViewport = GameViewportClient && ViewIndex == GameViewportIndex;
		if (bGameViewport)
		{
			GameViewportClient->SetRect(FRect{
				ViewMin.x,
				ViewMin.y,
				Rect.Width,
				Rect.Height
				});
		}


		if (ViewIndex == 0 && bShowNoCamera && !bGameViewport)
		{
			// 메인 원근 뷰포트 영역을 어두운 회색으로 채움
			DrawList->AddRectFilled(ViewMin, ViewMax, IM_COL32(45, 45, 48, 255));
			const char* WarningText = "No Camera";
			ImVec2 TextSize = ImGui::CalcTextSize(WarningText);
			ImVec2 CenterPos{
				ViewMin.x + (Rect.Width - TextSize.x) * 0.5f,
				ViewMin.y + (Rect.Height - TextSize.y) * 0.5f
			};
			DrawList->AddText(CenterPos, IM_COL32(220, 220, 220, 255), WarningText);
			continue;
		}

		FTexture2D* DisplayTarget = bGameViewport
			? (GameViewportClient->Viewport ? GameViewportClient->Viewport->GetRenderTargetTexture() : nullptr)
			: Viewports[ViewIndex]->GetRenderTargetTexture();
		if (!DisplayTarget || !DisplayTarget->GetSRV())
			continue;

		DrawList->AddImage(DisplayTarget->GetSRV(), ViewMin, ViewMax);

		if (bGameViewport)
		{
			if (UWorld* GameWorld = GameViewportClient->GetWorld())
			{
				if (const AVehiclePawn* Vehicle = Cast<AVehiclePawn>(GameWorld->GetPlayerPawn()))
					DrawVehicleSpeedometerHUD(DrawList, ViewMin, ViewMax, Vehicle->GetHudTelemetry());
			}
		}

		// 마우스 클릭 시 활성 뷰포트 설정
		const bool bViewHovered = bHovered && ImGui::IsMouseHoveringRect(ViewMin, ViewMax);
		if (bViewHovered && (ImGui::IsMouseClicked(ImGuiMouseButton_Left) ||
				ImGui::IsMouseClicked(ImGuiMouseButton_Right) ||
				ImGui::IsMouseClicked(ImGuiMouseButton_Middle))) {
			ActiveViewIndex = ViewIndex;
			ImGui::SetWindowFocus();
			bFocused = true;
		}
	}
	DrawList->PopClipRect();

	DrawSplitters(DrawList);

	// 뷰마다 위쪽에 UE5식 뷰포트 툴바를 그린다.
	bToolbarHovered = false;
	for (int32 ViewIndex = 0; ViewIndex < 4; ++ViewIndex) {
		FEditorViewportClient *Client = ViewportClients[ViewIndex].get();
		if (!Client || !Client->IsActive())
			continue;
		const FRect &Rect = Client->GetRect();
		const ImVec2 ViewMin{ContentOrigin.x + Rect.X, ContentOrigin.y + Rect.Y};
		const ImVec2 ViewMax{ViewMin.x + Rect.Width, ViewMin.y + Rect.Height};
		EditorViewportUI::DrawAxisIndicator(ImGui::GetWindowDrawList(), Client, ViewMin, ViewMax);
		DrawViewportToolbar(ViewIndex, Client, ViewMin, ViewMax);
	}
	// 툴바 메뉴가 열려 있으면 뷰포트 클릭(피킹)을 막는다.
	if (ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel))
		bToolbarHovered = true;

	// 마지막으로 선택된 뷰포트만 오버레이
	for (int32 ViewIndex = 0; ViewIndex < 4; ++ViewIndex) {
		if (ViewIndex != ActiveViewIndex)
			continue;
		FEditorViewportClient *Client = ViewportClients[ViewIndex].get();
		if (!Client || !Client->IsActive() || Client->IsLightCulling())
			continue;
		DrawStatOverlay(DrawList, { ContentOrigin.x + Client->GetRect().X, ContentOrigin.y + Client->GetRect().Y + GetToolbarHeight() }, Client);
	}

	ImGui::End();
	ImGui::PopStyleVar();
}

// 항목별 줄을 모아 한 번에 배경과 텍스트를 그린다.
void FViewportsPanel::DrawStatOverlay(ImDrawList* DrawList, const ImVec2& ViewMin, FEditorViewportClient* Client) const
{
	if (!DrawList || !FStatOverlay::IsAnyEnabled())
		return;

	constexpr float BytesPerMegabyte = 1024.0f * 1024.0f;

	// 제목은 UE처럼 노란색, 값은 흰색으로 구분한다.
	struct FStatLine {
		FString Text;
		ImU32 Color;
	};
	TArray<FStatLine> Lines;

	if (FStatOverlay::IsEnabled(EStatFlags::FPS)) {
		Lines.Add({"FPS", TitleColor});
		Lines.Add(
				{std::format("  {:.1f} fps", FStatOverlay::GetFPS()), ValueColor});
		Lines.Add({std::format("  {:.2f} ms", FStatOverlay::GetFrameTimeMs()),
			ValueColor});
	}

	if (FStatOverlay::IsEnabled(EStatFlags::Physics))
	{
		Lines.Add({ "Physics", TitleColor });

		const UWorld* World = Client->GetWorld();
		const FPhysicsScene* PhysicsScene = World ? World->GetPhysicsScene() : nullptr;
		if (PhysicsScene)
		{
			const char* Label = World->IsPaused() ? "  Paused | Last tick" : "  Last tick";
			Lines.Add({ std::format("{}  {} steps  {:.2f} ms", Label,
				PhysicsScene->GetLastTickStepCount(), PhysicsScene->GetLastTickStepTimeMs()), ValueColor });
			Lines.Add({ std::format("  Hit / Overlap  {:.2f} ms", PhysicsScene->GetLastTickEventTimeMs()), ValueColor });
		}
		else
		{
			Lines.Add({ "  No physics scene", ValueColor });
		}
		Lines.Add({ std::format("  NvCloth backend  {}", NvClothSDK::GetBackendName()), ValueColor });
	}

	if (FStatOverlay::IsEnabled(EStatFlags::Terrain))
	{
		Lines.Add({ "Terrain", TitleColor });

		// 지형 접근은 서브시스템 GetTerrain() 하나로만 한다
		const UWorld* World = Client->GetWorld();
		const FTerrainSubsystem* TerrainSubsystem = World ? World->GetSubsystem<FTerrainSubsystem>() : nullptr;
		const ATerrain* Terrain = TerrainSubsystem ? TerrainSubsystem->GetTerrain() : nullptr;
		const UTerrainComponent* Component = Terrain ? Terrain->GetTerrainComponent() : nullptr;

		// 레벨 왕복 누수 검사용: 지형 맵 ↔ 던전을 오가도 처음 값과 같아야 한다 (던전에서는 0)
		FWorldSubsystemStats TerrainStats;
		if (TerrainSubsystem)
			TerrainSubsystem->GetStats(TerrainStats);

		if (Component)
		{
			const int32 Total = Terrain->GetChunks().Num();
			const int32 Drawn = Component->GetVisibleChunkCount();
			// 컬링 결과는 마지막으로 그린 뷰 기준이다 (뷰포트가 여러 개면 섞인다)
			Lines.Add({ std::format("  Chunks Drawn   {} / {}", Drawn, Total), ValueColor });
			Lines.Add({ std::format("  Chunks Culled  {}", Total - Drawn), ValueColor });
			Lines.Add({ std::format("  Draw Calls     {}", Drawn), ValueColor });   // 청크당 패킷 1개
		}
		else
		{
			// 던전처럼 지형이 없는 레벨
			Lines.Add({ "  Chunks Drawn   0 / 0", ValueColor });
		}
		Lines.Add({ std::format("  GPU Memory     {:.2f} MB", TerrainStats.GPUBytes / (1024.0 * 1024.0)), ValueColor });
	}

	if (FStatOverlay::IsEnabled(EStatFlags::Memory)) {
		Lines.Add({"Memory", TitleColor});
		Lines.Add({std::format("  Object  {:.2f} MB ({} allocs)",
			static_cast<double>(
			FStatOverlay::GetObjectAllocationBytes()) /
			BytesPerMegabyte,
			FStatOverlay::GetObjectAllocationCount()),
			ValueColor});
		Lines.Add({std::format("  Process {:.2f} MB",
			static_cast<double>(
			FStatOverlay::GetProcessWorkingSetBytes()) /
			BytesPerMegabyte),
			ValueColor});
	}

	struct FProfileStatLine {
		FString Text;
		ImU32 Color;
		FString Values[3];
	};
	TArray<FProfileStatLine> ProfileLines;
	if (FStatOverlay::IsEnabled(EStatFlags::Profile)) {
		ProfileLines.Add({"CPU Profile (ms)", TitleColor, {"Last", "Avg", "Max"}});

		for (const auto &[Name, Data] : FStatRegistry::GetAll()) {
			if (TStatId{Name} == EditorStats::STAT_PickingTime)
				continue;

			FProfileStatLine Line{"  " + FString(Name), ValueColor};
			Line.Values[0] = std::format("{:.2f}", Data.GetLastMs());
			Line.Values[1] = std::format("{:.2f}", Data.GetRecentAverageMs());
			Line.Values[2] = std::format("{:.2f}", Data.GetMaxMs());
			ProfileLines.Add(Line);
		}
	}

	if (const FCycleStatData *PickingData =
					FStatRegistry::Find(EditorStats::STAT_PickingTime)) {
		ProfileLines.Add({"Picking", TitleColor});
		FProfileStatLine Line{"  Time (ms)", ValueColor};
		Line.Values[0] = std::format("Last: {:.2f}", PickingData->GetLastMs());
		Line.Values[1] = std::format("Attempts: {}", PickingData->CallCount);
		Line.Values[2] = std::format("Acc.: {:.2f}", PickingData->GetTotalMs());
		ProfileLines.Add(Line);
	}

FSceneRenderData& RenderData = Client->GetRenderData();
const FRenderStats& Stats = RenderData.RenderStats;
	if (FStatOverlay::IsEnabled(EStatFlags::Light)) {
		Lines.Add({ "Light", TitleColor });
		Lines.Add({ std::format("  Total Lights {} ", Stats.DirectionalCount + Stats.PointCount + Stats.SpotCount), ValueColor });
		Lines.Add({ std::format("  Directional {} ", Stats.DirectionalCount), ValueColor });
		Lines.Add({ std::format("  Point {} ", Stats.PointCount), ValueColor });
		Lines.Add({ std::format("  Spot {} ", Stats.SpotCount), ValueColor });

		Lines.Add({ "Shadow Atlas", TitleColor });
		Lines.Add({ std::format("  Atlas Capacity  {:.2f} MB",
			static_cast<double>(Stats.AtlasCapacity) /
			BytesPerMegabyte),
			ValueColor });
		Lines.Add({ std::format("  Shadow Tiles  {:.2f} MB",
			static_cast<double>(Stats.ShadowTiles) /
			BytesPerMegabyte),
			ValueColor });
		Lines.Add({ std::format("  Tile Usage  {:.1f} %",
			static_cast<double>(Stats.ShadowTiles) /
			static_cast<double>(Stats.AtlasCapacity) * 100),
			ValueColor });
		Lines.Add({ std::format("  Shadow Views  Redrawn {} / Cached {}",
			Stats.ShadowViewsRedrawn, Stats.ShadowViewsCached),
			ValueColor });
		Lines.Add({ std::format("  ShadowLightsSkippedOutsideView {}",
			Stats.ShadowLightsSkippedOutsideView),
			ValueColor });
		Lines.Add({ std::format("  ShadowLightsSkippedNoReceiver {}",
			Stats.ShadowLightsSkippedNoReceiver),
			ValueColor });
		Lines.Add({ std::format("  ShadowLightsSkippedNoCaster {}",
			Stats.ShadowLightsSkippedNoCaster),
			ValueColor });
		Lines.Add({ std::format("  ShadowCastersSkippedSmall {}",
			Stats.ShadowCastersSkippedSmall),
			ValueColor });

		if (RenderData.CascadeShadowCount > 0)
		{
			Lines.Add({ "Cascaded Shadow Map", TitleColor });
			Lines.Add({ std::format("  Cascades {}", RenderData.CascadeShadowCount), ValueColor });

			// 첫 번째 Directional의 그림자 뷰들 = 캐스케이드들
			const uint32 DirOffset = RenderData.GetDirectionalLightOffset();
			const bool bHasDirShadow = RenderData.GetDirectionalLightCount() > 0 &&
				DirOffset < static_cast<uint32>(RenderData.VisibleLightShadowViews.Num()) &&
				RenderData.VisibleLightShadowViews[DirOffset] != FSceneRenderData::InvalidShadowView;

			float PrevDistance = 0.0f;
			for (uint32 c = 0; c < RenderData.CascadeShadowCount; ++c)
			{
				const float Far = RenderData.CascadeShadowDistances[c];
				FString Texel = "-";
				if (bHasDirShadow)
				{
					const uint32 ShadowIdx = RenderData.VisibleLightShadowViews[DirOffset] + c;
					if (ShadowIdx < uint32(RenderData.LightShadows.Num()))
						Texel = std::format("{:.3f}", RenderData.LightShadows[ShadowIdx].WorldUnitsPerTexel);
				}
				Lines.Add({ std::format("  C{}  {:.1f} ~ {:.1f}   texel {}", c, PrevDistance, Far, Texel), ValueColor });
				PrevDistance = Far;
			}
			Lines.Add({ std::format("  Cascade Views  Redrawn {} / Cached {}",
				Stats.CascadeViewsRedrawn, Stats.CascadeViewsCached), ValueColor });
		}
	}
	if (FStatOverlay::IsEnabled(EStatFlags::Decal)) {
		Lines.Add({ "Decal", TitleColor });
		Lines.Add({ std::format("  Decals {}", Stats.DecalCount), ValueColor });
		Lines.Add({ std::format("  Decals Rendered {}", Stats.DecalsRendered), ValueColor });
		Lines.Add({ std::format("  Decal Draw Calls {}", Stats.DecalDrawCalls), ValueColor });
		Lines.Add({ std::format("  Decal Items Tested {}", Stats.DecalItemsTested), ValueColor });
		Lines.Add({ std::format("  Decal Items Culled {}", Stats.DecalItemsTested - Stats.DecalDrawCalls), ValueColor });
		Lines.Add({ std::format("  Decal Broad Tested {}", Stats.DecalBroadTests), ValueColor });
		Lines.Add({ std::format("  Decal Narrow Tested {}", Stats.DecalNarrowTested), ValueColor });
		Lines.Add({ std::format("  Decal OBBTree Tested {}", Stats.DecalOBBTreeTested), ValueColor });

		const FCycleStatData* DecalGPU = FStatRegistry::FindGPU(GPUStats::STAT_GPU_Decal);
		Lines.Add({ DecalGPU
			? std::format("  Decal GPU {:.3f} ms (avg, max {:.3f})", DecalGPU->GetRecentAverageMs(), DecalGPU->GetMaxMs())
			: FString("  Decal GPU -"), ValueColor });
	}

	if (FStatOverlay::IsEnabled(EStatFlags::Particles)) {
		Lines.Add({ "Particles", TitleColor });
		Lines.Add({ std::format("  Systems {}   Emitters {}", Stats.ParticleSystems, Stats.ParticleEmitters), ValueColor });
		Lines.Add({ std::format("  Particles {}", Stats.ParticleCount), ValueColor });
		Lines.Add({ std::format("  Draw Calls {}", Stats.ParticleDrawCalls), ValueColor });

		// 시간은 모든 뷰를 합친 값이다 (Simulate는 프레임당 1번, Render Data는 뷰마다 1번)
		ProfileLines.Add({ "Particles CPU (ms)", TitleColor, { "Last", "Avg", "Max" } });
		for (TStatId Id : { ParticleStats::STAT_ParticleSimulate, ParticleStats::STAT_ParticleRenderData }) {
			FProfileStatLine Line{ "  " + FString(Id.GetName()), ValueColor };
			if (const FCycleStatData* D = FStatRegistry::Find(Id)) {
				Line.Values[0] = std::format("{:.2f}", D->GetLastMs());
				Line.Values[1] = std::format("{:.2f}", D->GetRecentAverageMs());
				Line.Values[2] = std::format("{:.2f}", D->GetMaxMs());
			}
			else {
				Line.Values[0] = Line.Values[1] = Line.Values[2] = "-";
			}
			ProfileLines.Add(Line);
		}
	}

	if (FStatOverlay::IsEnabled(EStatFlags::Skinning)) {
		uint32 NumCPU = 0, NumGPU = 0;
		uint64 CPUVerts = 0, GPUVerts = 0, GPUBones = 0;
		for (TObjectIterator<USkinnedMeshComponent> It; It; ++It) {
			if (!It->IsRegistered()) continue;
			const FSkeletalMeshObject* Obj = It->GetMeshObject();
			const USkeletalMesh* Mesh = It->GetSkeletalMesh();
			if (!Obj || !Mesh) continue;
			const uint64 Verts = Mesh->GetRenderData().LODRenderData[0].BindVertices.Num();
			if (Obj->GetBoneMatrixBuffer()) { ++NumGPU; GPUVerts += Verts; GPUBones += Mesh->GetNumBones(); }
			else { ++NumCPU; CPUVerts += Verts; }
		}
		const double UploadKB = (CPUVerts * sizeof(FVertex) + GPUBones * sizeof(FMatrix)) / 1024.0;

		Lines.Add({ std::format("Skinning [{}]{}", USkinnedMeshComponent::bUseGPUSkinning ? "GPU" : "CPU",
								USkinnedMeshComponent::bForceSkinUpdate ? "  (force update)" : ""), TitleColor });
		Lines.Add({ std::format("  Components  CPU {} / GPU {}", NumCPU, NumGPU), ValueColor });
		Lines.Add({ std::format("  Vertices {}   Bones(GPU) {}", CPUVerts + GPUVerts, GPUBones), ValueColor });
		Lines.Add({ std::format("  Upload {:.1f} KB/frame", UploadKB), ValueColor });

		// CPU와 GPU를 같은 형식(Last/Avg/Max)으로 그린다. 찾는 함수만 다르다.
		auto AddRows = [&](const char* Title, std::initializer_list<TStatId> Ids, auto Find) {
			ProfileLines.Add({ Title, TitleColor, { "Last", "Avg", "Max" } });
			for (TStatId Id : Ids) {
				FProfileStatLine Line{ "  " + FString(Id.GetName()), ValueColor };
				if (const FCycleStatData* D = Find(Id)) {
					Line.Values[0] = std::format("{:.2f}", D->GetLastMs());
					Line.Values[1] = std::format("{:.2f}", D->GetRecentAverageMs());
					Line.Values[2] = std::format("{:.2f}", D->GetMaxMs());
				}
				else {
					Line.Values[0] = Line.Values[1] = Line.Values[2] = "-";
				}
				ProfileLines.Add(Line);
			}
			};
		AddRows("Skinning CPU (ms)",
			{ SkinningStats::STAT_BoneTransforms, SkinningStats::STAT_CpuSkinning,
			  SkinningStats::STAT_SkinUpload,     SkinningStats::STAT_BoneUpload,
			  SkinningStats::STAT_CpuSkinningPicking },
			[](TStatId Id) { return FStatRegistry::Find(Id); });
		AddRows("Skinning GPU (ms, ~4 frames behind)",
			{ GPUStats::STAT_GPU_ShadowDepths, GPUStats::STAT_GPU_DepthPrepass, GPUStats::STAT_GPU_ForwardOpaque },
			[](TStatId Id) { return FStatRegistry::FindGPU(Id); });
		Lines.Add({ std::format("  GPU dropped frames {}", FRealtimeGPUProfiler::GetDroppedFrames()), ValueColor });
	}

	if (Lines.Num() == 0 && ProfileLines.Num() == 0)
		return;

	// 제어 위젯 한 줄 아래에서 시작해 Combo와 겹치지 않게 한다.
	const float LineHeight = ImGui::GetTextLineHeight();
	const ImVec2 Origin{ViewMin.x + StatOverlayMargin,
			ViewMin.y + StatOverlayMargin + ImGui::GetFrameHeight() +
			StatOverlayMargin};

	// 최대 너비 계산
	float MaxWidth = 0.0f;
	for (int32 Index = 0; Index < Lines.Num(); ++Index)
		MaxWidth =
				std::max(MaxWidth, ImGui::CalcTextSize(Lines[Index].Text.c_str()).x);

	const float MinValueWidth = ImGui::CalcTextSize("00000.00").x;
	float NameWidth = 0.0f;
	float ValueWidths[3] = {MinValueWidth, MinValueWidth, MinValueWidth};
	bool bHasColumns = false;

	for (const FProfileStatLine &Line : ProfileLines) {
		const float TextWidth = ImGui::CalcTextSize(Line.Text.c_str()).x;
		bHasColumns = true;
		NameWidth = std::max(NameWidth, TextWidth);
		for (int32 Column = 0; Column < 3; ++Column)
			ValueWidths[Column] = std::max(
					MinValueWidth, ImGui::CalcTextSize(Line.Values[Column].c_str()).x);
	}

	float ColumnRight[3]{};
	if (bHasColumns) {
		float Width = NameWidth;
		for (int32 Column = 0; Column < 3; ++Column) {
			Width += ImGui::GetFontSize() + ValueWidths[Column];
			ColumnRight[Column] = Origin.x + Width;
		}
		MaxWidth = std::max(MaxWidth, Width);
	}

	const ImVec2 BackgroundMin{Origin.x - StatOverlayPadding,
			Origin.y - StatOverlayPadding};
	const ImVec2 BackgroundMax{
			Origin.x + MaxWidth + StatOverlayPadding,
			Origin.y +
					LineHeight * static_cast<float>(Lines.Num() + ProfileLines.Num()) +
					StatOverlayPadding};
	DrawList->AddRectFilled(BackgroundMin, BackgroundMax,
			StatOverlayBackgroundColor, 4.0f);

	// Lines 그리기
	for (int32 Index = 0; Index < Lines.Num(); ++Index) {
		DrawList->AddText(
				{Origin.x, Origin.y + LineHeight * static_cast<float>(Index)},
				Lines[Index].Color, Lines[Index].Text.c_str());
	}

	// ProfileLines 그리기
	for (int32 Index = 0; Index < ProfileLines.Num(); ++Index) {
		const FProfileStatLine &Line = ProfileLines[Index];
		const float Y =
				Origin.y + LineHeight * static_cast<float>(Lines.Num() + Index);
		DrawList->AddText({Origin.x, Y}, Line.Color, Line.Text.c_str());

		for (int32 Column = 0; Column < 3; ++Column) {
			const FString &Text = Line.Values[Column];
			const float TextWidth = ImGui::CalcTextSize(Text.c_str()).x;
			DrawList->AddText({ColumnRight[Column] - TextWidth, Y}, Line.Color,
			Text.c_str());
		}
	}
}

// UE5 뷰포트 위쪽 툴바. 왼쪽은 기즈모 도구, 오른쪽은 이 뷰의 카메라·보기 설정이다.
// [이동 회전 크기][좌표계]  ...........  [카메라 Perspective ▾][속도 ▾][Lit ▾][눈 ▾][레이아웃]
void FViewportsPanel::DrawViewportToolbar(int32 ViewIndex, FEditorViewportClient* Client, const ImVec2& ViewMin, const ImVec2& ViewMax)
{
	const float S = EditorIcons::GetScale();
	const float BarHeight = GetToolbarHeight();
	const float ButtonHeight = BarHeight - 6.0f * S;
	const float Pad = 6.0f * S;
	const ImVec2 BarMax(ViewMax.x, ViewMin.y + BarHeight);

	ImDrawList* DrawList = ImGui::GetWindowDrawList();
	DrawList->AddRectFilled(ViewMin, BarMax, ImGui::GetColorU32(ImGuiCol_TitleBg, 0.94f));
	// 여러 칸이 보일 때 활성 뷰는 툴바 아래쪽에 강조선을 긋는다.
	if (ViewIndex == ActiveViewIndex && CurrentLayout.IsShowingMultiplePanes())
		DrawList->AddLine(ImVec2(ViewMin.x, BarMax.y - 1.0f), ImVec2(BarMax.x, BarMax.y - 1.0f), ImGui::GetColorU32(ImGuiCol_SliderGrab), 2.0f * S);
	if (ImGui::IsMouseHoveringRect(ViewMin, BarMax))
		bToolbarHovered = true;

	const ImU32 IconColor = ImGui::GetColorU32(ImGuiCol_Text, 0.8f);
	const ImU32 ActiveColor = ImGui::GetColorU32(ImGuiCol_SliderGrab);
	FEditorModeTools& ModeTools = GLevelEditorModeTools();

	// 알약 모양 묶음 배경 (UE5 툴바 그룹)
	auto BeginPill = [DrawList]() { DrawList->ChannelsSplit(2); DrawList->ChannelsSetCurrent(1); ImGui::BeginGroup(); };
	auto EndPill = [DrawList, S]()
	{
		ImGui::EndGroup();
		DrawList->ChannelsSetCurrent(0);
		DrawList->AddRectFilled(ImGui::GetItemRectMin(), ImGui::GetItemRectMax(), ImGui::GetColorU32(ImGuiCol_FrameBg), 4.0f * S);
		DrawList->ChannelsMerge();
	};
	// 메뉴 팝업은 방금 그린 버튼 바로 아래에 연다. 오른쪽 메뉴는 버튼 오른쪽 끝에 맞춘다.
	auto OpenBelow = [S](const char* PopupId, bool bAlignRight)
	{
		const ImVec2 Min = ImGui::GetItemRectMin();
		const ImVec2 Max = ImGui::GetItemRectMax();
		ImGui::SetNextWindowPos(ImVec2(bAlignRight ? Max.x : Min.x, Max.y + 2.0f * S), ImGuiCond_Appearing,
			ImVec2(bAlignRight ? 1.0f : 0.0f, 0.0f));
		ImGui::OpenPopup(PopupId);
	};

	ImGui::PushID(1000 + ViewIndex);
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f * S, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6.0f * S, 6.0f * S));

	// ---------------- 왼쪽: 기즈모 도구 ----------------
	const float ButtonY = ViewMin.y + (BarHeight - ButtonHeight) * 0.5f;
	ImGui::SetCursorScreenPos(ImVec2(ViewMin.x + Pad, ButtonY));

	// Transform Tools 메뉴 (UE5 뷰포트 툴바 맨 왼쪽 ▾): 도구와 좌표계를 고르고 단축키를 보여 준다.
	const UE::Widget::EWidgetMode WidgetMode = ModeTools.GetWidgetMode();
	const bool bWorld = ModeTools.GetCoordSystem() == COORD_World;
	struct FToolEntry { const char* Id; const char* Label; EEditorIcon Icon; UE::Widget::EWidgetMode Mode; const char* Key; };
	const FToolEntry Tools[] = {
		{ "##Select",    "Select Mode",    EEditorIcon::Select,    UE::Widget::WM_None,      "Q" },
		{ "##Translate", "Translate Mode", EEditorIcon::Translate, UE::Widget::WM_Translate, "W" },
		{ "##Rotate",    "Rotate Mode",    EEditorIcon::Rotate,    UE::Widget::WM_Rotate,    "E" },
		{ "##Scale",     "Scale Mode",     EEditorIcon::Scale,     UE::Widget::WM_Scale,     "R" },
	};

	BeginPill();
	if (EditorIcons::Button("##TransformTools", EEditorIcon::SelectMode, IconColor, nullptr, true,
		ImGui::IsPopupOpen("##TransformToolsMenu"), ButtonHeight))
		OpenBelow("##TransformToolsMenu", false);
	EndPill();
	ImGui::SetItemTooltip("Transform Tools");
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f * S, 1.0f * S));
	if (ImGui::BeginPopup("##TransformToolsMenu"))
	{
		EditorIcons::MenuSection("Transform Tools");
		for (const FToolEntry& Tool : Tools)
		{
			if (EditorIcons::MenuRow(Tool.Label, Tool.Icon, WidgetMode == Tool.Mode, true, false, Tool.Key, true))
				ModeTools.SetWidgetMode(Tool.Mode);
		}
		ImGui::Spacing();
		EditorIcons::MenuSection("Coordinate Space");
		if (EditorIcons::MenuRow("World", EEditorIcon::World, bWorld, true, false, nullptr, true))
			ModeTools.SetCoordSystem(COORD_World);
		if (EditorIcons::MenuRow("Local", EEditorIcon::Local, !bWorld, true, false, nullptr, true))
			ModeTools.SetCoordSystem(COORD_Local);
		ImGui::EndPopup();
	}
	ImGui::PopStyleVar();

	// 도구 버튼 4개 (지금 도구는 강조색)
	ImGui::SameLine(0.0f, 4.0f * S);
	for (int32 I = 0; I < IM_ARRAYSIZE(Tools); ++I)
	{
		if (I > 0) ImGui::SameLine();
		const bool bActive = WidgetMode == Tools[I].Mode;
		if (EditorIcons::Button(Tools[I].Id, Tools[I].Icon, bActive ? ActiveColor : IconColor, nullptr, false, false, ButtonHeight))
			ModeTools.SetWidgetMode(Tools[I].Mode);
		ImGui::SetItemTooltip("%s (%s)", Tools[I].Label, Tools[I].Key);
	}

	// 좌표계: 누르면 World/Local을 바꾼다.
	ImGui::SameLine(0.0f, 6.0f * S);
	BeginPill();
	if (EditorIcons::Button("##CoordSpace", bWorld ? EEditorIcon::World : EEditorIcon::Local, IconColor, nullptr, false, false, ButtonHeight))
		ModeTools.SetCoordSystem(bWorld ? COORD_Local : COORD_World);
	ImGui::SetItemTooltip(bWorld ? "World space (click for Local)" : "Local space (click for World)");
	EndPill();

	// 트랜스폼 스냅 (위치 / 회전 / 크기)
	if (FEditorSettings* SnapSettings = GEditor ? GEditor->GetMutableEditorSettings() : nullptr)
	{
		ImGui::SameLine(0.0f, 6.0f * S);
		BeginPill();
		char LocSnapLabel[24];
		std::snprintf(LocSnapLabel, sizeof(LocSnapLabel), "%.2g", SnapSettings->LocationSnapSize);
		if (EditorIcons::Button("##LocSnap", EEditorIcon::Translate, SnapSettings->bLocationSnap ? ActiveColor : IconColor,
			LocSnapLabel, true, ImGui::IsPopupOpen("##LocSnapMenu"), ButtonHeight))
		{
			OpenBelow("##LocSnapMenu", false);
		}
		ImGui::SetItemTooltip("Location Snap (%s: %.2g)", SnapSettings->bLocationSnap ? "On" : "Off", SnapSettings->LocationSnapSize);
		if (ImGui::BeginPopup("##LocSnapMenu"))
		{
			ImGui::Checkbox("Enable Location Snap", &SnapSettings->bLocationSnap);
			ImGui::Separator();
			const float Presets[] = { 0.1f, 0.25f, 0.5f, 1.0f, 5.0f, 10.0f };
			for (float V : Presets)
			{
				char Buf[24];
				std::snprintf(Buf, sizeof(Buf), "%.2g", V);
				if (ImGui::MenuItem(Buf, nullptr, std::fabs(SnapSettings->LocationSnapSize - V) < 1e-4f))
				{
					SnapSettings->LocationSnapSize = V;
					SnapSettings->bLocationSnap = true;
				}
			}
			ImGui::EndPopup();
		}

		ImGui::SameLine(0.0f, 2.0f * S);
		char RotSnapLabel[24];
		std::snprintf(RotSnapLabel, sizeof(RotSnapLabel), "%.0f\xC2\xB0", SnapSettings->RotationSnapDegrees);
		if (EditorIcons::Button("##RotSnap", EEditorIcon::Rotate, SnapSettings->bRotationSnap ? ActiveColor : IconColor,
			RotSnapLabel, true, ImGui::IsPopupOpen("##RotSnapMenu"), ButtonHeight))
		{
			OpenBelow("##RotSnapMenu", false);
		}
		ImGui::SetItemTooltip("Rotation Snap (%s: %.0f deg)", SnapSettings->bRotationSnap ? "On" : "Off", SnapSettings->RotationSnapDegrees);
		if (ImGui::BeginPopup("##RotSnapMenu"))
		{
			ImGui::Checkbox("Enable Rotation Snap", &SnapSettings->bRotationSnap);
			ImGui::Separator();
			const float Presets[] = { 1.0f, 5.0f, 10.0f, 15.0f, 30.0f, 45.0f, 90.0f };
			for (float V : Presets)
			{
				char Buf[24];
				std::snprintf(Buf, sizeof(Buf), "%.0f deg", V);
				if (ImGui::MenuItem(Buf, nullptr, std::fabs(SnapSettings->RotationSnapDegrees - V) < 1e-3f))
				{
					SnapSettings->RotationSnapDegrees = V;
					SnapSettings->bRotationSnap = true;
				}
			}
			ImGui::EndPopup();
		}

		ImGui::SameLine(0.0f, 2.0f * S);
		char ScaleSnapLabel[24];
		std::snprintf(ScaleSnapLabel, sizeof(ScaleSnapLabel), "%.2g", SnapSettings->ScaleSnapSize);
		if (EditorIcons::Button("##ScaleSnap", EEditorIcon::Scale, SnapSettings->bScaleSnap ? ActiveColor : IconColor,
			ScaleSnapLabel, true, ImGui::IsPopupOpen("##ScaleSnapMenu"), ButtonHeight))
		{
			OpenBelow("##ScaleSnapMenu", false);
		}
		ImGui::SetItemTooltip("Scale Snap (%s: %.2g)", SnapSettings->bScaleSnap ? "On" : "Off", SnapSettings->ScaleSnapSize);
		if (ImGui::BeginPopup("##ScaleSnapMenu"))
		{
			ImGui::Checkbox("Enable Scale Snap", &SnapSettings->bScaleSnap);
			ImGui::Separator();
			const float Presets[] = { 0.05f, 0.1f, 0.25f, 0.5f, 1.0f };
			for (float V : Presets)
			{
				char Buf[24];
				std::snprintf(Buf, sizeof(Buf), "%.2g", V);
				if (ImGui::MenuItem(Buf, nullptr, std::fabs(SnapSettings->ScaleSnapSize - V) < 1e-4f))
				{
					SnapSettings->ScaleSnapSize = V;
					SnapSettings->bScaleSnap = true;
				}
			}
			ImGui::EndPopup();
		}
		EndPill();
	}

	// 통계 리셋 (통계 오버레이가 켜진 활성 뷰에서만)
	if (ViewIndex == ActiveViewIndex && !Client->IsLightCulling() &&
		FStatOverlay::IsAnyEnabled() &&
		(FStatOverlay::IsEnabled(EStatFlags::Profile) || FStatRegistry::Find(EditorStats::STAT_PickingTime)))
	{
		ImGui::SameLine(0.0f, 6.0f * S);
		if (EditorIcons::Button("##ResetStats", EEditorIcon::Reset, IconColor, "Stats", false, false, ButtonHeight))
			FStatRegistry::Reset();
		ImGui::SetItemTooltip("Reset Stats");
		StatResetButtonMin = ImGui::GetItemRectMin();
		StatResetButtonMax = ImGui::GetItemRectMax();
		bStatResetButtonVisible = true;
	}
	const float LeftEndX = ImGui::GetItemRectMax().x;

	// ---------------- 오른쪽: 이 뷰의 보기 설정 (에셋 에디터 뷰포트와 같은 버튼) + 레이아웃 ----------------
	// 뷰가 좁아 글자까지 넣으면 왼쪽과 겹칠 때는 아이콘만 그린다.
	const float LayoutWidth = EditorIcons::CalcButtonWidth(true, nullptr, false, ButtonHeight) * 2.0f + 4.0f * S;   // ⋮ + 최대화
	const bool bLabels = ViewMax.x - Pad - EditorViewportUI::CalcViewSettingsWidth(Client, CameraSpeed, true) - LayoutWidth > LeftEndX + 12.0f * S;
	const float RightStartX = ImMax(LeftEndX + 12.0f * S,
		ViewMax.x - Pad - EditorViewportUI::CalcViewSettingsWidth(Client, CameraSpeed, bLabels) - LayoutWidth);

	ImGui::SetCursorScreenPos(ImVec2(RightStartX, ButtonY));
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f * S, 0.0f));
	EditorViewportUI::DrawViewSettings(Client, CameraSpeed, bLabels);

	// 맨 오른쪽: ⋮는 레이아웃 메뉴, 사각형은 이 뷰를 한 칸으로 키우기 <-> 원래 배치로 되돌리기 (UE5와 같은 짝).
	ImGui::SameLine();
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(0.0f, 0.0f));
	if (EditorIcons::Button("##ViewportOptions", EEditorIcon::MoreVertical, IconColor, nullptr, false,
		ImGui::IsPopupOpen("##LayoutMenu"), ButtonHeight))
		OpenBelow("##LayoutMenu", true);
	ImGui::SetItemTooltip("Viewport Layout");
	ImGui::PopStyleVar();
	DrawLayoutMenu(ViewIndex);
	ImGui::SameLine(0.0f, 0.0f);
	const bool bCanMaximize = GetViewportLayoutPaneCount(CurrentLayout.Layout) > 1;
	const bool bMaximized = CurrentLayout.bMaximized;
	ImGui::BeginDisabled(!bCanMaximize);
	if (EditorIcons::Button("##Maximize", bMaximized ? EEditorIcon::LayoutQuad : EEditorIcon::LayoutSingle, IconColor, nullptr, false, false, ButtonHeight))
	{
		FViewportLayoutState Next = CurrentLayout;
		Next.bMaximized = !bMaximized;
		Next.MaximizedViewIndex = ViewIndex;
		RequestLayout(Next);
	}
	ImGui::SetItemTooltip(bMaximized ? "Restore Viewport Layout" : "Maximize Viewport");
	ImGui::EndDisabled();

	ImGui::PopStyleVar(3);
	ImGui::PopID();
}

// 지금 배치의 칸 경계선을 그리고, 끌면 그 선이 맡은 비율을 바꾼다 (세 칸 줄의 경계도 끌 수 있다).
void FViewportsPanel::DrawSplitters(ImDrawList* DrawList)
{
	FViewportSplitter Splitters[4];
	const int32 Count = ComputeViewportSplitters(CurrentLayout, CurrentSplitRatio, {ContentSize.x, ContentSize.y}, Splitters);
	if (Count == 0)
	{
		DraggingSplitterMask = 0;
		return;
	}

	struct FSplitterRect { ImVec2 Min; ImVec2 Max; bool bHovered; };
	FSplitterRect Rects[4];
	uint8 HoveredMask = 0;
	for (int32 I = 0; I < Count; ++I)
	{
		const FViewportSplitter& Splitter = Splitters[I];
		FSplitterRect& R = Rects[I];
		if (Splitter.Axis == EDragAxis::Horizontal)
		{
			R.Min = {ContentOrigin.x + Splitter.Position - SplitterThickness * 0.5f, ContentOrigin.y + Splitter.Start};
			R.Max = {R.Min.x + SplitterThickness, ContentOrigin.y + Splitter.End};
		}
		else
		{
			R.Min = {ContentOrigin.x + Splitter.Start, ContentOrigin.y + Splitter.Position - SplitterThickness * 0.5f};
			R.Max = {ContentOrigin.x + Splitter.End, R.Min.y + SplitterThickness};
		}

		// 뷰포트 클릭(피킹)으로 넘어가지 않게 버튼으로 자리를 잡는다.
		ImGui::SetCursorScreenPos(R.Min);
		ImGui::PushID(I);
		ImGui::InvisibleButton("##ViewportSplitter", {ImMax(1.0f, R.Max.x - R.Min.x), ImMax(1.0f, R.Max.y - R.Min.y)});
		ImGui::PopID();
		R.bHovered = bHovered && ImGui::IsMouseHoveringRect(R.Min, R.Max);
		if (R.bHovered)
			HoveredMask |= static_cast<uint8>(1u << static_cast<uint32>(Splitter.Field));
	}

	if (ImGui::IsMouseClicked(ImGuiMouseButton_Left))
		DraggingSplitterMask = HoveredMask;
	if (!ImGui::IsMouseDown(ImGuiMouseButton_Left))
		DraggingSplitterMask = 0;

	bool bXHighlighted = false, bYHighlighted = false;
	const ImVec2 MouseDelta = ImGui::GetIO().MouseDelta;
	uint8 AppliedMask = 0;
	for (int32 I = 0; I < Count; ++I)
	{
		const FViewportSplitter& Splitter = Splitters[I];
		const uint8 Bit = static_cast<uint8>(1u << static_cast<uint32>(Splitter.Field));
		const bool bDragging = (DraggingSplitterMask & Bit) != 0;
		const bool bHighlight = Rects[I].bHovered || bDragging;
		const bool bX = Splitter.Axis == EDragAxis::Horizontal;
		(bX ? bXHighlighted : bYHighlighted) |= bHighlight;
		DrawList->AddRectFilled(Rects[I].Min, Rects[I].Max, bHighlight ? SplitterHoverColor : SplitterColor);

		// 비율은 패널 전체 너비/높이 대비라서 마우스 이동량을 그 크기로 나눈다.
		if (bDragging && !(AppliedMask & Bit))
		{
			PendingRatioDelta[static_cast<int32>(Splitter.Field)] += bX ? MouseDelta.x / ContentSize.x : MouseDelta.y / ContentSize.y;
			AppliedMask |= Bit;
		}
	}

	if (bXHighlighted && bYHighlighted)
		ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeAll);
	else if (bXHighlighted)
		ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
	else if (bYHighlighted)
		ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
}

// 배치를 칸 테두리로 그린 작은 그림. 큰 칸(View 0)은 살짝 채워서 구분한다.
void FViewportsPanel::DrawLayoutGlyph(ImDrawList* DrawList, EViewportLayout Layout, const ImVec2& Min, const ImVec2& Size, ImU32 Color)
{
	const float S = EditorIcons::GetScale();
	FRect Panes[4];
	ComputeLayoutRects(Layout, FSplitRatio{}, {Size.x, Size.y}, Panes);
	const bool bHasBigPane = GetViewportLayoutPaneCount(Layout) == 3 || (GetViewportLayoutPaneCount(Layout) == 4 && Layout != EViewportLayout::FourPanes2x2);
	ImVec4 Fill = ImGui::ColorConvertU32ToFloat4(Color);
	Fill.w *= 0.22f;
	for (int32 I = 0; I < 4; ++I)
	{
		if (Panes[I].Width <= 0.0f || Panes[I].Height <= 0.0f)
			continue;
		const ImVec2 PaneMin(std::floor(Min.x + Panes[I].X) + 0.5f, std::floor(Min.y + Panes[I].Y) + 0.5f);
		const ImVec2 PaneMax(std::floor(Min.x + Panes[I].X + Panes[I].Width) + 0.5f, std::floor(Min.y + Panes[I].Y + Panes[I].Height) + 0.5f);
		if (I == 0 && bHasBigPane)
			DrawList->AddRectFilled(PaneMin, PaneMax, ImGui::ColorConvertFloat4ToU32(Fill));
		DrawList->AddRect(PaneMin, PaneMax, Color, 1.5f * S, 0, ImMax(1.0f, 1.5f * S));
	}
}

// UE5 뷰포트 Layout 메뉴. 그림 버튼으로 배치를 고르고, 아래에서 Immersive View와 최대화를 켠다.
void FViewportsPanel::DrawLayoutMenu(int32 ViewIndex)
{
	if (!ImGui::BeginPopup("##LayoutMenu"))
		return;

	const float S = EditorIcons::GetScale();
	const ImVec2 ButtonSize(46.0f * S, 40.0f * S);
	const ImVec2 GlyphSize(26.0f * S, 22.0f * S);
	const float Gap = 8.0f * S;
	const float RowWidth = ButtonSize.x * 5.0f + Gap * 4.0f;   // 가장 긴 줄(Four Panes) 너비

	struct FSection { const char* Title; EViewportLayout Layouts[5]; int32 Count; };
	const FSection Sections[] = {
		{ "One Pane", { EViewportLayout::OnePane }, 1 },
		{ "Two Panes", { EViewportLayout::TwoPanesHoriz, EViewportLayout::TwoPanesVert }, 2 },
		{ "Three Panes", { EViewportLayout::ThreePanesLeft, EViewportLayout::ThreePanesRight,
			EViewportLayout::ThreePanesTop, EViewportLayout::ThreePanesBottom }, 4 },
		{ "Four Panes", { EViewportLayout::FourPanes2x2, EViewportLayout::FourPanesLeft, EViewportLayout::FourPanesRight,
			EViewportLayout::FourPanesTop, EViewportLayout::FourPanesBottom }, 5 },
	};
	static constexpr const char* Tooltips[] = {
		"One Pane",
		"Two Panes (side by side)", "Two Panes (stacked)",
		"Three Panes (large left)", "Three Panes (large right)", "Three Panes (large top)", "Three Panes (large bottom)",
		"Four Panes (2x2)", "Four Panes (large left)", "Four Panes (large right)", "Four Panes (large top)", "Four Panes (large bottom)",
	};
	static_assert(IM_ARRAYSIZE(Tooltips) == static_cast<int32>(EViewportLayout::Count));

	ImDrawList* DrawList = ImGui::GetWindowDrawList();
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(Gap, 4.0f * S));
	for (const FSection& Section : Sections)
	{
		// 섹션 제목 + 오른쪽으로 이어지는 선
		const float RowX = ImGui::GetCursorScreenPos().x;
		EditorIcons::MenuSection(Section.Title);
		const ImVec2 TitleMax = ImGui::GetItemRectMax();
		const float LineY = std::floor((ImGui::GetItemRectMin().y + TitleMax.y) * 0.5f) + 0.5f;
		DrawList->AddLine(ImVec2(TitleMax.x + 10.0f * S, LineY), ImVec2(RowX + RowWidth, LineY), ImGui::GetColorU32(ImGuiCol_Separator), 1.0f);
		ImGui::Dummy(ImVec2(0.0f, 2.0f * S));

		for (int32 I = 0; I < Section.Count; ++I)
		{
			const EViewportLayout Layout = Section.Layouts[I];
			if (I > 0)
				ImGui::SameLine();
			ImGui::PushID(static_cast<int32>(Layout));
			const ImVec2 Min = ImGui::GetCursorScreenPos();
			const bool bPressed = ImGui::InvisibleButton("##Layout", ButtonSize);
			const bool bSelected = CurrentLayout.Layout == Layout;
			const bool bItemHovered = ImGui::IsItemHovered();
			const ImVec2 Max(Min.x + ButtonSize.x, Min.y + ButtonSize.y);
			if (bSelected || bItemHovered)
				DrawList->AddRectFilled(Min, Max, ImGui::GetColorU32(bSelected ? ImGuiCol_ButtonActive : ImGuiCol_ButtonHovered), 4.0f * S);
			const ImVec2 GlyphMin(std::floor(Min.x + (ButtonSize.x - GlyphSize.x) * 0.5f), std::floor(Min.y + (ButtonSize.y - GlyphSize.y) * 0.5f));
			DrawLayoutGlyph(DrawList, Layout, GlyphMin, GlyphSize, ImGui::GetColorU32(ImGuiCol_Text, bSelected ? 1.0f : 0.75f));
			ImGui::SetItemTooltip("%s", Tooltips[static_cast<int32>(Layout)]);
			if (bPressed)
			{
				// 배치를 바꾸면 최대화는 푼다.
				RequestLayout(FViewportLayoutState{ Layout, false, 0 });
				ImGui::CloseCurrentPopup();
			}
			ImGui::PopID();
		}
		ImGui::Dummy(ImVec2(0.0f, 4.0f * S));
	}
	ImGui::PopStyleVar();

	ImGui::Separator();
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(4.0f * S, 1.0f * S));
	if (EditorIcons::MenuRow("Immersive View", EEditorIcon::None, bImmersive, true, false, "F11"))
		bImmersive = !bImmersive;
	const bool bCanMaximize = GetViewportLayoutPaneCount(CurrentLayout.Layout) > 1;
	if (EditorIcons::MenuRow("Maximize Viewport", EEditorIcon::LayoutSingle, CurrentLayout.bMaximized, bCanMaximize))
	{
		FViewportLayoutState Next = CurrentLayout;
		Next.bMaximized = !CurrentLayout.bMaximized;
		Next.MaximizedViewIndex = ViewIndex;
		RequestLayout(Next);
	}
	ImGui::PopStyleVar();
	ImGui::EndPopup();
}
