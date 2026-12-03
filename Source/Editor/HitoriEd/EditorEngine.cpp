#include "EnginePCH.h"

#include "Editor/HitoriEd/EditorEngine.h"
#include "Editor/EditorUI/EditorDialogs.h"
#include "Core/CoreGlobals.h"
#include "Editor/HitoriEd/Editor.h"
#include "Editor/ProjectBrowser/ProjectThumbnail.h"
#include "Engine/Viewport.h"
#include "Render/RenderDevice.h"
#include "Render/Texture2D.h"

#include "Core/EngineStatics.h"
#include "Core/EngineTimer.h"
#include "Launch/LaunchEngineLoop.h"
#include "Core/StatOverlay.h"
#include "Input/InputSystem.h"

#include "Render/GeometryGenerator.h"

#include "Engine/World.h"
#include "Engine/Level.h"
#include "Engine/GameInstance.h"
#include "Engine/GameViewportClient.h"
#include "Editor/EditorModeManager.h"
#include "Editor/EditorModes/LandscapeModePanel.h"
#include "Editor/EditorModes/FoliageModePanel.h"

#include "Render/Renderer.h"
#include "Render/SceneRenderer.h"

#include "Camera/CameraActor.h"
#include "Camera/CameraComponent.h"
#include "GameFramework/Actor/LightActorBase.h"
#include "GameFramework/Actor/PointLightActor.h"
#include "GameFramework/Actor/SpotLightActor.h"
#include "GameFramework/Actor/RectLightActor.h"
#include "GameFramework/SpringArmComponent.h"
#include "Components/PointLightComponent.h"
#include "Components/SpotLightComponent.h"
#include "Components/RectLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/TextRenderComponent.h"

#include "Asset/AssetManager.h"
#include "Render/RenderResourceManager.h"

#include "Render/RenderCommand.h"
#include "Editor/Outliner/OutlinerPanel.h"
#include "Editor/EditorUI/EditorIcons.h"
#include "Editor/HitoriEd/EditorFileUtils.h"
#include "Asset/FbxImporter/FbxMeshBake.h"
#include "Serialization/JsonArchive.h"
#include "Editor/HitoriEd/ActorClipboard.h"
#include "Engine/Blueprint.h"
#include "Editor/Details/PropertyEditor.h"
#include "GameFramework/GameModeBase.h"
#include "Landscape/Landscape.h"
#include "GameFramework/GameplayInfoActors.h"
#include "GameFramework/PlayerController.h"
#include "UObject/UObjectHash.h"
#include "Core/Misc/Paths.h"
#include "Math/BoxSphereBounds.h"
#include "Editor/Viewports/EditorViewportClient.h"
#include "UObject/UObjectIterator.h"

#include "Core/EngineLog.h"
#include "Core/Stats/LightweightStats.h"

#include "Script/LuaScriptManager.h"
#include <sol/sol.hpp>

#include "Components/ShapeComponent.h"
#include "Components/SkeletalMeshComponent.h"

#include "Physics/Collision.h"

#include "Audio/AudioDevice.h"

namespace
{
	DECLARE_CYCLE_STAT("Viewport Update", STAT_ViewportUpdate);
	DECLARE_CYCLE_STAT("World Tick", STAT_WorldTick);
	DECLARE_CYCLE_STAT("Editor Tick", STAT_EditorTick);
	DECLARE_CYCLE_STAT("Capture World", STAT_CaptureWorld);
	DECLARE_CYCLE_STAT("Build Render Queue", STAT_BuildRenderQueue);
	DECLARE_CYCLE_STAT("ImGui", STAT_ImGui);
}

#include "Core/SplashScreen.h"
#include "Core/Misc/Paths.h"
#include "Editor/EditorUI/EditorTitleBar.h"

// 툴바 Add / Cinematics 메뉴로 만드는 액터들
#include "GameFramework/Actor/ParticleActor.h"
#include "GameFramework/Actor/StaticMeshActor.h"
#include "GameFramework/Actor/VehiclePawn.h"
#include "GameFramework/Actor/DirectionalLightActor.h"
#include "GameFramework/Actor/SkyLightActor.h"
#include "GameFramework/Actor/DecalActor.h"
#include "GameFramework/Actor/TextRenderActor.h"
#include "GameFramework/Actor/ExponentialHeightFogActor.h"
#include "GameFramework/Actor/WindDirectionalSource.h"
#include "GameFramework/Character.h"
#include "LevelSequence/LevelSequenceActor.h"
#include "Debug/DrawDebugHelpers.h"
#include "Editor/Viewports/LevelEditorViewport.h"
#include "Render/ShowFlags.h"
#include "UI/Image.h"
#include "UI/Border.h"
#include "UI/TextBlock.h"
#include "UI/UserWidget.h"

// 에디터 엔진을 가리키는 전역 포인터. UE의 GEditor와 같다. Init에서 채우고 PreExit에서 비운다.
UEditorEngine* GEditor = nullptr;

FEngineConfig UEditorEngine::GetConfig() const
{
	FEngineConfig Desc;
	// 창 제목에 연 프로젝트 이름을 붙인다. Title은 포인터만 넘기므로 문자열을 static으로 둔다.
	static std::wstring Title;
	Title = L"Hitori Engine";
	if (FPaths::HasProject())
		Title += L" - " + FPaths::ProjectFilePath().stem().wstring();
	Desc.Title = Title.c_str();
	Desc.Width = 1920;
	Desc.Height = 1080;
	Desc.bBorderless = false;
	Desc.SyncInterval = 0;
	// View는 각자 깊이 버퍼를 쓰고 백버퍼에는 ImGui만 그린다.
	Desc.bCreateDepthBuffer = false;
	Desc.bExitOnEscape = false;
	// 파일이 없으면 검은 배경에 상태 텍스트만 표시된다.
	Desc.SplashImage = "Engine/Splash/Splash.png";
	return Desc;
}

// 렌더 자원·월드·에디터와 MultipleViewports 연결을 초기화한다.
// Device·Window·Swapchain·AssetManager는 FEngineLoop가 먼저 만들어 둔다.
bool UEditorEngine::Init()
{
	if (!Super::Init())
		return false;

	// FEngineLoop가 소유한 창·스왑체인·렌더러를 받아 둔다.
	MainWindow = GetEngineLoop().GetMainWindow();
	MainWindowSC = GetEngineLoop().GetSwapchain();
	Renderer = GetEngineLoop().GetRenderer();

	// 순서에 의미가 있다. 패널은 ImGui와 렌더러를, 명령은 패널을 쓴다.
	// InitEditor만 UE에 있는 이름이다. 나머지 다섯은 UE에서 레벨 에디터 모듈과 Slate가 맡는 일이라
	// 대응하는 UE 함수가 없는, 이 엔진 고유의 단계다.
	if (!InitEditor())
	{
		return false;
	}
	GEditor = this;
	InitLevelEditorTab();
	InitImGui();
	InitEditorRenderers();
	InitPanels();
	InitCommands();

	return true;
}

// 에디터 월드와 그 월드 컨텍스트를 만든다. UE의 UEditorEngine::InitEditor가 하는 일 중 이 부분에 해당한다.
bool UEditorEngine::InitEditor()
{
	// 유효한 에디터 월드 생성 후 컨텍스트 등록
	UWorld* NewEditorWorld = UWorld::CreateWorld(EWorldType::Editor, true);
	if (!NewEditorWorld)
	{
		return false;
	}

	FWorldContext& InitialWorldContext = CreateNewWorldContext(EWorldType::Editor);
	InitialWorldContext.SetCurrentWorld(NewEditorWorld);
	EditorWorld = NewEditorWorld;

	//  에디터가 빈 월드로 시작해도 "빈 레벨이 로드된 상태"로 맞춘다.
	NewEditorWorld->NotifyLevelLoaded(FString());

	return true;
}

// 에디터 탭 관리자와 레벨 에디터 탭을 만들고 메뉴 동작과 출력 로그를 연결한다.
void UEditorEngine::InitLevelEditorTab()
{
	// 창 닫기(X 버튼, Alt+F4, 작업 표시줄)는 바로 끝내지 않고 요청으로 받아 저장 여부를 묻는다 (Tick).
	MainWindow->SetQuitOnClose(false);

	EditorManager = MakeUnique<FEditorManager>(*this);
	LevelEditorTab = &EditorManager->GetLevelEditorTab();

	LevelEditorTab->OnNewScene.AddDynamic(this, &UEditorEngine::CreateNewScene);
	LevelEditorTab->OnOpenScene.AddDynamic(this, &UEditorEngine::OpenScene);
	LevelEditorTab->OnSaveScene.AddDynamic(this, &UEditorEngine::SaveCurrentScene);
	LevelEditorTab->OnSaveSceneAs.AddDynamic(this, &UEditorEngine::SaveSceneAs);
	LevelEditorTab->OnCaptureThumbnail.Add([this]() { CaptureProjectThumbnail(true); });
	LevelEditorTab->OnImportFbx.Add([this](EFbxImportMode Mode) { FEditorFileUtils::ImportFbx(Mode); });
	LevelEditorTab->OnPackageGame.Add([this]() { Packager.Start("Release"); });
	LevelEditorTab->SetIsPackagingQuery([this]() { return Packager.IsRunning(); });

	OutputLogPanel = LevelEditorTab->AddPanel<FOutputLogPanel>();
	FLog::AddSink(OutputLogPanel);
	HTR_LOG(Info, "Editor Initialize...");

	// 테스트 코드 
#ifdef ENGINE_DEBUG
	FCollision::RunSelfTest();
#endif
}

// ImGui를 초기화하고 메인 메뉴 바를 창의 제목 표시줄로 쓴다.
void UEditorEngine::InitImGui()
{
	FRenderDevice* RenderDevice = GetEngineLoop().GetRenderDevice();

	HTR_LOG(Info, "Initialize ImGui...");
	ImGuiRenderer = MakeUnique<FImGuiRenderer>();
	if (!ImGuiRenderer->Init(MainWindow->GetHandle(), RenderDevice->GetDevice(), RenderDevice->GetContext()))
	{
		HTR_LOG(Error, "Failed To Initialize ImGui!");
	}
	HTR_LOG(Info, "Initialize ImGui Success!");

	// 기본 제목 표시줄을 없애고 ImGui 메인 메뉴 바를 제목 표시줄로 쓴다.
	EditorTitleBar::Install(*MainWindow);
	// 엔진 리소스에 로고 이미지가 있으면 제목 표시줄 왼쪽 위 칸에 그린다. 없으면 빈 칸으로 둔다.
	{
		const FString LogoPath = "Engine/Icons/Logo.png";
		std::error_code Ec;
		if (std::filesystem::exists(FPaths::FromUtf8(FPaths::ResolveEngineResourcePath(LogoPath)), Ec))
		{
			if (UTexture2D* Logo = UAssetManager::GetAssetByPath<UTexture2D>(LogoPath))
				EditorTitleBar::SetLogo((ImTextureID)Logo->GetResource()->GetSRV());
		}
	}
}

// 선택 상태(기즈모, 외곽선 대상)와 UI 렌더러를 만든다. 뷰포트에 그리는 도구는 뷰포트 클라이언트가 갖는다.
void UEditorEngine::InitEditorRenderers()
{
	// 레벨 에디터의 기즈모는 레벨 에디터의 모드 툴에서 편집 모드와 좌표계를 읽는다.
	Gizmo = MakeUnique<FGizmo>(&GLevelEditorModeTools());

	Outline = MakeUnique<FOutline>();

	// 선택 집합. 패널보다 먼저 만들어야 패널이 처음 그릴 때부터 읽을 수 있다.
	SelectedActors = NewObject<USelection>();
	SelectedComponents = NewObject<USelection>();

	UIRenderer = MakeUnique<FUIRenderer>();
	UIRenderer->Init();

}

// 레벨 에디터 탭의 패널을 만들고 패널끼리, 패널과 월드·기즈모를 연결한다.
void UEditorEngine::InitPanels()
{
	DetailsPanel = LevelEditorTab->AddPanel<FDetailsPanel>();
	DetailsPanel->SetImGuiRenderer(ImGuiRenderer.get());
	DetailsPanel->SetShadowPreviewQuery([this](const ULightComponent* Light, FTexture2DArray*& Atlas,
		TArray<FLightShadowRenderData>& Shadows)
		{
			Atlas = nullptr;
			Shadows.Reset();
			if (!Light || !ViewportsPanel) return false;
			const int32 Index = ViewportsPanel->GetActiveViewIndex();
			FEditorViewportClient* Client = ViewportsPanel->GetViewportClient(Index);
			if (!Client || !Client->IsActive() || Client->GetRect().Width <= 0 || Client->GetRect().Height <= 0)
				return false;
			if (PlayWorld && !IsPIEInWindow() && PlayMode == EPlayModeType::InViewport && Index == PIEStartEditorViewIndex)
			{
				FWorldContext* Context = GetPIEWorldContext();
				if (!Context || !Context->GameViewport || Light->GetWorld() != Context->World()) return false;
				return Context->GameViewport->GetRenderData().GetShadowPreview(Light, Atlas, Shadows);
			}
			if (Light->GetWorld() != (PlayWorld ? PlayWorld : EditorWorld)) return false;
			return Client->GetRenderData().GetShadowPreview(Light, Atlas, Shadows);
		});


	// UE5처럼 Details 옆 탭에 World Settings를 둔다.
	WorldSettingsPanel = LevelEditorTab->AddPanel<FWorldSettingsPanel>();
	WorldSettingsPanel->SetWorld(GetActiveWorld());
	WorldSettingsPanel->SetOpenAssetCallback([this](const FString& Path) { EditorManager->OpenEditor(Path); });

	// 편집 모드 툴킷 (UE5 Landscape / Foliage 모드). 모드를 켤 때만 Details 옆 탭으로 열린다.
	LandscapeModePanel = LevelEditorTab->AddPanel<FLandscapeModePanel>();
	LandscapeEdMode.SetUndoHistory(&UndoHistory);
	FoliageModePanel = LevelEditorTab->AddPanel<FFoliageModePanel>();

	// GameMode의 클래스 이름 칸은 Details와 Blueprint 에디터에서 클래스 고르기 콤보로 그린다 (UE의 TSubclassOf).
	{
		UClass* GameMode = AGameModeBase::StaticClass();
		FPropertyEditor::RegisterClassPicker(GameMode, "DefaultPawnClass", APawn::StaticClass());
		FPropertyEditor::RegisterClassPicker(GameMode, "HUDClass", AHUD::StaticClass());
		FPropertyEditor::RegisterClassPicker(GameMode, "PlayerControllerClass", APlayerController::StaticClass());
		FPropertyEditor::RegisterClassPicker(GameMode, "GameStateClass", AGameStateBase::StaticClass());
		FPropertyEditor::RegisterClassPicker(GameMode, "PlayerStateClass", APlayerState::StaticClass());
		FPropertyEditor::RegisterClassPicker(GameMode, "SpectatorClass", ASpectatorPawn::StaticClass());
	}

	// 지형 하이트맵 경로는 Content 아래 16bit 하이트맵 파일 중에서 고른다
	FPropertyEditor::RegisterFilePicker(ALandscape::StaticClass(), "HeightmapPath", { ".r16", ".raw", ".png" }, "Terrain");

	// [B] 지형 머티리얼(SplatMap, 레이어 Albedo·Normal)은 Content/Terrain 아래 이미지를 썸네일로 보고 고른다
	{
		const std::vector<std::string> TerrainImageExtensions = { ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds" };
		for (const char* Member : { "SplatMap", "Albedo0", "Albedo1", "Albedo2", "Albedo3", "Normal0", "Normal1", "Normal2", "Normal3" })
			FPropertyEditor::RegisterFilePicker(FLandscapeMaterialDesc::StaticStruct(), Member, TerrainImageExtensions, "Terrain", {}, true);
	}

	// UI 위젯의 텍스처·폰트·위젯 에셋 경로는 파일 콤보로 고른다 (UI 에디터 Details)
	{
		const std::vector<std::string> ImageExtensions = { ".png", ".jpg", ".jpeg", ".tga", ".bmp", ".dds" };
		FPropertyEditor::RegisterFilePicker(UImage::StaticClass(), "TexturePath", ImageExtensions);
		FPropertyEditor::RegisterFilePicker(UBorder::StaticClass(), "TexturePath", ImageExtensions);
		FPropertyEditor::RegisterFilePicker(UTextBlock::StaticClass(), "FontPath", { ".json" }, "Fonts", "Fonts");
		FPropertyEditor::RegisterFilePicker(UUserWidget::StaticClass(), "AssetPath", { ".widget" }, "UI");
	}

	EditorControlsPanel = LevelEditorTab->AddPanel<FEditorControlsPanel>();
	ViewportsPanel = LevelEditorTab->AddPanel<FViewportsPanel>();
	ContentDrawerPanel = LevelEditorTab->AddPanel<FContentDrawerPanel>();
	LevelEditorTab->SetStatusBarPanels(ContentDrawerPanel, OutputLogPanel);

	SettingsPanel = LevelEditorTab->AddPanel<FSettingsPanel>();
	SequencerPanel = LevelEditorTab->AddPanel<FSequencerPanel>();
	OutputLogPanel->SetEditorSettings(&SettingsPanel->GetMutableSettings());
	OutputLogPanel->LoadLogFont();
	EditorStyle::SetTheme(SettingsPanel->GetSettings().Theme);
	ViewportsPanel->SetCameraSpeedTarget(&SettingsPanel->GetMutableSettings().CameraSpeed);

	// 위젯 에셋은 다른 에셋처럼 EditorManager가 여는 탭에서 편집한다.
	// 새로 만들 때는 디스크에 바로 만들어 콘텐츠 드로어에 곧장 보이도록 한 뒤 연다.
	ContentDrawerPanel->SetCreateWidgetCallback([this](const FString& Path)
	{
		if (FUIEditor::CreateDefaultAsset(Path))
		{
			EditorManager->OpenEditor(Path);
		}
	});
	ContentDrawerPanel->SetOpenWidgetCallback([this](const FString& Path) { EditorManager->OpenEditor(Path); });

	// StaticMesh / SkeletalMesh Viewer 열기
	ContentDrawerPanel->SetOpenMeshCallback([this](const FString& Path) { EditorManager->OpenEditor(Path); });
	ContentDrawerPanel->SetOpenLevelCallback([this](const FString& Path) { OpenSceneFromPath(Path); });

	// Content Browser 툴바의 Import / Save All
	ContentDrawerPanel->SetImportCallback([](EFbxImportMode Mode) { FEditorFileUtils::ImportFbx(Mode); });
	ContentDrawerPanel->SetSaveAllCallback([this]() { SaveCurrentScene(); });

	ContentDrawerPanel->SetBlendSpaceCreatedCallback([this](const FString& Path) { EditorManager->OpenEditor(Path); });
    ContentDrawerPanel->SetAnimBlueprintCreatedCallback([this](const FString& Path) { EditorManager->OpenEditor(Path); });

	// 화면 나눔 비율 설정 가져오기
	ViewportSplitRatio = ClampSplitRatio({
		SettingsPanel->GetSettings().MultipleViewportsHorizontal,
		SettingsPanel->GetSettings().MultipleViewportsVertical,
		SettingsPanel->GetSettings().MultipleViewportsThird0,
		SettingsPanel->GetSettings().MultipleViewportsThird1
	}, 0.1f);
	// 뷰포트 배치와 최대화 상태
	ViewportLayout.Layout = SettingsPanel->GetSettings().ViewportLayout;
	ViewportLayout.bMaximized = SettingsPanel->GetSettings().bMultipleViewportsSingle;
	ViewportLayout.MaximizedViewIndex = SettingsPanel->GetSettings().MultipleViewportsSingleViewIndex;
	EditorWorld->GetMainCamera()->GetCameraComponent()->SetExternalInputManaged(true);

	OutlinerPanel = LevelEditorTab->AddPanel<FOutlinerPanel>();
	OutlinerPanel->SetWorld(GetActiveWorld());
	// 디테일 패널의 컴포넌트 목록에서 고른 컴포넌트를 선택에 반영한다. 고른 것이 없으면 컴포넌트 선택만 비운다.
	DetailsPanel->SetSelectionCallback(
		[this](UActorComponent* Component)
		{
			if (Component)
			{
				SelectComponent(Component, true, true);
			}
			else
			{
				SelectedComponents->DeselectAll();
				NoteSelectionChange();
			}
		}
	);

	ViewportsPanel->SetDropBlueprintCallback([this](int32 ViewIndex, const FVector2& Pos, const FString& Path)
	{
		PlaceBlueprint(ViewIndex, Pos, Path);
	});
	OutlinerPanel->SetOpenWorldSettingsCallback([this]() { if (WorldSettingsPanel) WorldSettingsPanel->Focus(); });
	OutlinerPanel->SetDeleteActorCallback(
		[this](AActor* Actor)
		{
			DeleteActor(Actor);
		}
	);
	DetailsPanel->SetDeleteComponentCallback(
		[this](UActorComponent* Component)
		{
			DeleteComponent(Component);
		}
	);

	DetailsPanel->SetWorld(GetActiveWorld());

	EditorControlsPanel->SetWorld(EditorWorld);
	EditorControlsPanel->SetGizmo(Gizmo.get());
	EditorControlsPanel->SetViewportsPanel(ViewportsPanel);

	SettingsPanel->SetWorld(EditorWorld);
	SettingsPanel->SetViewportsPanel(ViewportsPanel);
	SequencerPanel->SetWorld(EditorWorld, true);
	// 에디터 월드 미리보기: Camera Cut 카메라에 0번 뷰포트를 태운다 (PIE는 ULevelSequencePlayer가 게임 뷰포트를 바꾼다)
	SequencerPanel->SetPilotCameraHandler([this](UCameraComponent* Camera)
	{
		if (!Camera || !ViewportsPanel) return;
		if (FEditorViewportClient* Client = ViewportsPanel->GetViewportClient(0))
		{
			Client->SetViewLocation(Camera->GetWorldLocation());
			Client->SetViewRotation(Camera->GetWorldRotation());
			Client->SetViewFOV(Camera->GetFieldOfView());
		}
	});
	ViewportsPanel->SetLayoutState(ViewportLayout, ViewportSplitRatio);

	for (int32 i = 0; i < 4; ++i)
	{
		if (FEditorViewportClient* Client = ViewportsPanel->GetViewportClient(i))
		{
			Client->SetWorld(EditorWorld);
			AllViewportClients.Add(Client);
		}
	}
	SettingsPanel->ApplyViewportSettings();
}

// 저장·열기·Play 같은 에디터 명령과 단축키를 정의하고 툴바에 넘긴다.
void UEditorEngine::InitCommands()
{
	const ImVec4 White = { 1, 1, 1, 1 };
	const ImVec4 Green = { 0.40f, 0.80f, 0.30f, 1.0f };

	Save = { "Save",   "Save Current Scene",UAssetManager::GetAssetByPath<UTexture2D>("Engine/Icons/Toolbar/Save.png"),  White, { EKeyCode::S, true } };

	Save.CanExecute = [this]()->bool {return !PlayWorld; };
	Save.Execute = [this]() { SaveCurrentScene(); };

	// UE: Save As = Ctrl+Alt+S
	SaveAs = { "Save As", "Save Current Scene As", UAssetManager::GetAssetByPath<UTexture2D>("Engine/Icons/Toolbar/Save.png"),  White, { EKeyCode::S, true, true } };

	SaveAs.CanExecute = [this]()->bool {return !PlayWorld; };
	SaveAs.Execute = [this]() { SaveSceneAs(); };

	// UE: New Level = Ctrl+N, Open Level = Ctrl+O
	NewScene = { "New Scene", "Create a new scene", nullptr, White, { EKeyCode::N, true } };

	NewScene.CanExecute = [this]()->bool {return !PlayWorld; };
	NewScene.Execute = [this]() { CreateNewScene(); };

	// [B] UE처럼 P 키로 지금 쓰는 레벨 뷰포트의 NavMesh 오버레이(Navigation Show Flag)를 켜고 끈다.
	// 수식키 없는 P라 Alt+P(Play)와 겹치지 않는다. PIE 중에는 P가 게임 입력일 수 있으므로 끈다.
	ToggleNavigationCommand = { "Toggle Navigation", "Show or hide the NavMesh overlay in the active viewport", nullptr, White, { EKeyCode::P } };
	ToggleNavigationCommand.CanExecute = [this]() { return !PlayWorld && GCurrentLevelEditingViewportClient != nullptr; };
	ToggleNavigationCommand.Execute = []()
		{
			FEngineShowFlags& Flags = GCurrentLevelEditingViewportClient->GetEngineShowFlags();
			Flags.Navigation = !Flags.Navigation;
		};

	OpenSceneCommand = { "Open Scene", "Load an existing scene", nullptr, White, { EKeyCode::O, true } };

	OpenSceneCommand.CanExecute = [this]()->bool {return !PlayWorld; };
	OpenSceneCommand.Execute = [this]() { OpenScene(); };

	// UE: Undo = Ctrl+Z, Redo = Ctrl+Y
	UndoCommand = { "Undo", "Undo the last level edit", nullptr, White, { EKeyCode::Z, true } };
	UndoCommand.CanExecute = [this]() { return CanEditLevelHistory() && UndoHistory.CanUndo(); };
	UndoCommand.Execute = [this]() { PendingLevelHistoryStep = -1; };

	RedoCommand = { "Redo", "Redo the last undone level edit", nullptr, White, { EKeyCode::Y, true } };
	RedoCommand.CanExecute = [this]() { return CanEditLevelHistory() && UndoHistory.CanRedo(); };
	RedoCommand.Execute = [this]() { PendingLevelHistoryStep = 1; };

	// UE: Copy = Ctrl+C, Paste = Ctrl+V, Duplicate = Ctrl+D
	CopyCommand = { "Copy", "Copy the selected actor", nullptr, White, { EKeyCode::C, true } };
	CopyCommand.CanExecute = [this]() { return SelectedActors && SelectedActors->GetTop<AActor>() != nullptr; };
	CopyCommand.Execute = [this]() { CopySelectedActor(); };

	PasteCommand = { "Paste", "Paste the copied actor", nullptr, White, { EKeyCode::V, true } };
	PasteCommand.CanExecute = [this]() { return CanPasteActor(); };
	PasteCommand.Execute = [this]() { PasteActor(); };

	DuplicateCommand = { "Duplicate", "Duplicate the selected actors", nullptr, White, { EKeyCode::D, true } };
	DuplicateCommand.CanExecute = [this]()
	{
		AActor* Actor = GetPrimarySelectedActor();
		return CanEditLevelHistory() && Actor && Actor->GetWorld() == EditorWorld;
	};
	DuplicateCommand.Execute = [this]() { DuplicateSelectedActor(); };

	LevelEditorTab->SetEditCommands({ &UndoCommand, &RedoCommand, nullptr, &CopyCommand, &PasteCommand, &DuplicateCommand });

	Play = { "Play",   "Play World",        UAssetManager::GetAssetByPath<UTexture2D>("Engine/Icons/Toolbar/Play.png"),  Green, { EKeyCode::P, false, true } };

	Play.CanExecute = [this]()->bool {return !PlayWorld; };
	Play.Execute = [this]() { RequestPlaySession(); };

	Pause = { "Pause",  "Pause",			UAssetManager::GetAssetByPath<UTexture2D>("Engine/Icons/Toolbar/Pause.png"), White, { EKeyCode::Pause } };

	Pause.CanExecute = [this]()->bool {return !bIsPaused && PlayWorld; };
	Pause.Execute = [this]() { bIsPaused = true; if (PlayWorld) PlayWorld->SetPaused(true); };


	Resume = { "Resume", "Resume",          UAssetManager::GetAssetByPath<UTexture2D>("Engine/Icons/Toolbar/Play.png"),  White, { EKeyCode::Pause } };

	Resume.CanExecute = [this]()->bool {return bIsPaused && PlayWorld; };
	Resume.Execute = [this]() { bIsPaused = false; if (PlayWorld) PlayWorld->SetPaused(false); };

	StepFrame = { "Step", "Step One Frame", UAssetManager::GetAssetByPath<UTexture2D>("Engine/Icons/Toolbar/Step.png"),  White, {} };

	StepFrame.CanExecute = [this]()->bool {return bIsPaused && PlayWorld; };
	StepFrame.Execute = [this]() { bStepRequested = true; };


	Stop = { "Stop",   "Stop",				UAssetManager::GetAssetByPath<UTexture2D>("Engine/Icons/Toolbar/Stop.png"),  White, { EKeyCode::Escape } };

	Stop.CanExecute = [this]()->bool {return PlayWorld; };
	Stop.Execute = [this]() { RequestEndPlayMap(); };

	// UE: Simulate = Alt+S. 플레이어를 조종하지 않고 에디터 카메라로 월드가 도는 것을 본다.
	Simulate = { "Simulate", "Start simulating the game", nullptr, White, { EKeyCode::S, false, true } };
	Simulate.CanExecute = [this]()->bool { return !PlayWorld; };
	Simulate.Execute = [this]() { RequestSimulateSession(); };

	// UE5처럼 Eject(PIE -> SIE)와 Possess(SIE -> PIE)가 한 자리를 번갈아 쓴다. 단축키 F8은 PIE 입력 처리가 받는다.
	Eject = { "Eject", "Detach from the player controller, allowing regular editor controls", nullptr, White, { EKeyCode::F8 } };
	Eject.CanExecute = [this]()->bool { return PlayWorld && !bIsSimulatingInEditor && !IsPIEInWindow(); };
	Eject.Execute = [this]() { bToggleSIERequested = true; };

	Possess = { "Possess", "Possess the player controller", nullptr, White, { EKeyCode::F8 } };
	Possess.CanExecute = [this]()->bool { return PlayWorld && bIsSimulatingInEditor; };
	Possess.Execute = [this]() { bToggleSIERequested = true; };

	// 툴바 아이콘은 도형으로 그린다 (EditorIcons).
	const ImVec4 StopRed = { 0.95f, 0.42f, 0.48f, 1.0f };
	Save.IconId = EEditorIcon::Save;
	Play.IconId = EEditorIcon::Play;
	Pause.IconId = EEditorIcon::Pause;
	Resume.IconId = EEditorIcon::Play;
	Resume.IconTint = Green;
	StepFrame.IconId = EEditorIcon::Step;
	Stop.IconId = EEditorIcon::Stop;
	Stop.IconTint = StopRed;
	Simulate.IconId = EEditorIcon::Simulate;
	Eject.IconId = EEditorIcon::Eject;
	Possess.IconId = EEditorIcon::Possess;

	// UE5처럼 Play 자리에는 Play / Pause / Resume 중 지금 쓸 수 있는 하나만 보인다.
	Play.IsVisible = [this]() { return !PlayWorld; };
	Pause.IsVisible = [this]() { return PlayWorld && !bIsPaused; };
	Resume.IsVisible = [this]() { return PlayWorld && bIsPaused; };
	// UE5처럼 Stop 오른쪽 한 자리를 Simulate(멈춤) / Eject(플레이) / Possess(시뮬레이트)가 번갈아 쓴다.
	Simulate.IsVisible = [this]() { return !PlayWorld; };
	Eject.IsVisible = [this]() { return PlayWorld && !bIsSimulatingInEditor; };
	Possess.IsVisible = [this]() { return PlayWorld && bIsSimulatingInEditor; };

	// UE5 "Quickly add to the project" 메뉴. PIE 중에는 에디터 월드를 건드리지 않는다.
	auto SpawnEntry = [this](const char* Category, const char* Label, UClass* Class) -> FToolbarMenuEntry
	{
		FToolbarMenuEntry Entry;
		Entry.Category = Category;
		Entry.Label = Label;
		Entry.CanExecute = [this]() { return !PlayWorld && EditorWorld; };
		Entry.Execute = [this, Class]() { PlaceActorFromMenu(Class); };
		return Entry;
	};
	// 패널을 켜고 앞으로 가져온다.
	auto FocusPanelEntry = [](const char* Category, const char* Label, IEditorPanel* Panel,
		EEditorIcon Icon = EEditorIcon::None) -> FToolbarMenuEntry
	{
		FToolbarMenuEntry Entry;
		Entry.Category = Category;
		Entry.Label = Label;
		Entry.Icon = Icon;
		Entry.Execute = [Panel]()
		{
			if (!Panel) return;
			Panel->SetOpen(true);
			ImGui::SetWindowFocus(Panel->GetPanelName());
		};
		return Entry;
	};

	// UE5 "Quickly add to the project" 메뉴: 검색, GET CONTENT, PLACE ACTORS 분류 하위 메뉴, RECENT.
	PlaceActorsMenu.SetCanPlace([this]() { return CanEditLevelHistory() && EditorWorld; });
	PlaceActorsMenu.SetPlaceFunction([this](const FPlaceableActor& Item)
	{
		return PlaceActorFromMenu(Item.Class, Item.MeshPath) != nullptr;
	});
	PlaceActorsMenu.SetImportContent([](bool bSkeletal)
	{
		FEditorFileUtils::ImportFbx(bSkeletal ? EFbxImportMode::Skeletal : EFbxImportMode::Static);
	});
	PlaceActorsMenu.SetOpenContentBrowser([this]() { if (ContentDrawerPanel) ContentDrawerPanel->OpenDrawer(); });

	FToolbarMenu AddMenu;
	AddMenu.Icon = EEditorIcon::AddActor;
	AddMenu.Label = "Add";
	AddMenu.Tooltip = "Quickly add to the project";
	AddMenu.DrawContents = [this]() { PlaceActorsMenu.Draw(); };

	// UE5 Blueprints 메뉴: 새 Blueprint 클래스 (Pick Parent Class 창), 이미 있는 Blueprint 열기.
	BlueprintsToolbarMenu.SetNewBlueprint([this]() { if (ContentDrawerPanel) ContentDrawerPanel->OpenCreateBlueprintDialog(); });
	BlueprintsToolbarMenu.SetOpenBlueprint([this](const FString& Path) { EditorManager->OpenEditor(Path); });

	FToolbarMenu BlueprintsMenu;
	BlueprintsMenu.Icon = EEditorIcon::Blueprint;
	BlueprintsMenu.Label = "Blueprints";
	BlueprintsMenu.Tooltip = "Create and edit Blueprints";
	BlueprintsMenu.DrawContents = [this]() { BlueprintsToolbarMenu.Draw(); };

	FToolbarMenu CinematicsMenu;
	CinematicsMenu.Icon = EEditorIcon::Cinematics;
	CinematicsMenu.Label = "Cinematics";
	CinematicsMenu.Entries = {
		SpawnEntry("Level Sequence", "Add Level Sequence Actor", ALevelSequenceActor::StaticClass()),
		FocusPanelEntry("Level Sequence", "Open Sequencer", SequencerPanel, EEditorIcon::Cinematics),
	};

	FToolbarMenu SettingsMenu;
	SettingsMenu.Icon = EEditorIcon::Settings;
	SettingsMenu.Label = "Settings";
	SettingsMenu.Tooltip = "Editor & Rendering Settings";
	SettingsMenu.bShowLabel = true;
	SettingsMenu.DrawContents = [this]()
	{
		if (SettingsPanel)
			SettingsPanel->DrawPopupContents();
	};

	FLevelEditorToolbar& LevelEditorToolbar = *LevelEditorTab->GetToolbar();
	LevelEditorToolbar.SetSaveCommand(Save);
	LevelEditorToolbar.SetModeTools(&GLevelEditorModeTools());
	LevelEditorToolbar.SetCreateMenus({ AddMenu, BlueprintsMenu, CinematicsMenu });
	LevelEditorToolbar.SetCommands({ Play, Resume, Pause, StepFrame, Stop, Simulate, Eject, Possess });
	LevelEditorToolbar.SetRightMenus({ SettingsMenu });
	LevelEditorToolbar.SetPlayModeBinding(
		[this]() { return PlayMode; },
		[this](EPlayModeType Mode) { PlayMode = Mode; },
		[this]() { return !IsPlaying(); });
}

// 프레임 시작·View 상태·월드 갱신 후 View별 오프스크린 렌더와 UI 합성을 진행한다.
// 입력·창 메시지는 FEngineLoop가 먼저 처리하고 Present는 호출 직후에 한다.
void UEditorEngine::Tick(const float DeltaTime)
{
	// 메인 창 닫기 요청 처리
	if (MainWindow->ConsumeCloseRequest())
		RequestCloseEditor([] { RequestEngineExit("main window closed"); });
	// PIE 창 닫기 요청 처리
	if (PIEWindow && PIEWindow->ConsumeCloseRequest())
		RequestEndPlayMap();
	// 에디터 단축키 (UE와 같은 키: Ctrl+N, Ctrl+O, Ctrl+S, Ctrl+Alt+S, Alt+P, Pause).
	// Stop(Esc)은 PIE 입력 처리에서 따로 받으므로 여기서 빼서 두 번 실행되지 않게 한다.
	// 확인 창이 떠 있으면 뒤의 레벨이 바뀌지 않도록 단축키를 받지 않는다.
	const bool bDialogOpen = EditorDialogs::IsOpen() || PendingEditorClose;
	if (!bDialogOpen)
		EditorCommandUI::ProcessShortcuts({ &NewScene, &OpenSceneCommand, &Play, &Simulate, &Pause, &Resume });
	// 에셋 에디터 탭도 Ctrl+Z, Ctrl+S를 쓰므로 레벨 에디터 탭에 포커스가 있을 때만 레벨을 저장하고 되돌린다.
	{
		if (!bDialogOpen && IsLevelEditorFocused())
			EditorCommandUI::ProcessShortcuts({ &Save, &SaveAs, &UndoCommand, &RedoCommand, &CopyCommand, &PasteCommand, &DuplicateCommand, &ToggleNavigationCommand });
	}

	if (bRequestEndPlayMapQueued) { bRequestEndPlayMapQueued = false; EndPlayMap(); }
	StartQueuedPlaySessionRequest();
	// PIE 중 OpenLevel 요청 처리. 월드 Tick 전에 해야 지운 월드를 Tick하지 않는다.
	if (PlayWorld)
		if (FWorldContext* PIEContext = GetWorldContextFromWorld(PlayWorld))
			TickWorldTravel(*PIEContext);

	// 패키징 진행, 통계 표시, 패널에 넘길 DeltaTime을 갱신하고 Delete 키를 처리한다.
	Packager.Tick();
	FStatOverlay::Tick(DeltaTime);

	if (!bDialogOpen && !ImGui::GetIO().WantTextInput && FInputSystem::IsKeyPressed(EKeyCode::Delete))
		DeleteSelectedActors();

	// F: 선택한 액터로 카메라를 옮긴다. 우클릭 비행 중이거나 수식키를 누르고 있으면 다른 조작이므로 넘긴다.
	if (!bDialogOpen && !ImGui::GetIO().WantTextInput && IsLevelEditorFocused() &&
		FInputSystem::IsKeyPressed(EKeyCode::F) && !FInputSystem::IsMouseDown(EMouseButton::Right) &&
		!ImGui::GetIO().KeyCtrl && !ImGui::GetIO().KeyAlt && !ImGui::GetIO().KeyShift)
		FocusSelection();

	// 뷰포트 레이아웃과 에디터 카메라를 갱신한다. 패널의 요청(레이아웃 변경, 분할선 드래그)을 적용하고,
	// 어느 View 위에 마우스가 있는지 찾아 활성 View를 정한 뒤 View마다 카메라 입력을 처리한다.
	{
		SCOPE_CYCLE_COUNTER(STAT_ViewportUpdate);

		const FVector2 ViewportSize = ViewportsPanel->GetContentSize();
		const FVector2 LocalMousePosition = ViewportsPanel->GetLocalMousePosition();

		if (ViewportsPanel->ConsumeLayoutRequest(ViewportLayout))
		{
			FEditorSettings& Settings = SettingsPanel->GetMutableSettings();
			Settings.ViewportLayout = ViewportLayout.Layout;
			Settings.bMultipleViewportsSingle = ViewportLayout.bMaximized;
			Settings.MultipleViewportsSingleViewIndex = ViewportLayout.MaximizedViewIndex;
		}

		if (ViewportsPanel->ConsumeSplitRatio(ViewportSplitRatio))
		{
			FEditorSettings& Settings = SettingsPanel->GetMutableSettings();
			Settings.MultipleViewportsHorizontal = ViewportSplitRatio.Horizontal;
			Settings.MultipleViewportsVertical = ViewportSplitRatio.Vertical;
			Settings.MultipleViewportsThird0 = ViewportSplitRatio.Third0;
			Settings.MultipleViewportsThird1 = ViewportSplitRatio.Third1;
		}

		// 배치(One~Four Panes)와 최대화 상태로 View별 사각형을 구한다. 쓰지 않는 View는 크기 0이라 꺼진다.
		FRect ViewRects[4]{};
		ComputeViewRects(ViewportLayout, ViewportSplitRatio, ViewportSize, ViewRects);
		ViewportsPanel->SetLayoutState(ViewportLayout, ViewportSplitRatio);
		for (int32 i = 0; i < 4; ++i)
			ViewportsPanel->SetView(i, ViewRects[i], true);

		// 마우스 호버 감지
		int32 HoveredViewIndex = -1;
		if (ViewportsPanel->IsHovered())
		{
			for (int32 i = 0; i < 4; ++i)
			{
				if (ViewRects[i].Width > 0.0f && ViewRects[i].Height > 0.0f &&
					LocalMousePosition.X >= ViewRects[i].X &&
					LocalMousePosition.X < ViewRects[i].X + ViewRects[i].Width &&
					LocalMousePosition.Y >= ViewRects[i].Y &&
					LocalMousePosition.Y < ViewRects[i].Y + ViewRects[i].Height)
				{
					HoveredViewIndex = i;
					break;
				}
			}
		}

		// 마우스 캡처 및 활성 뷰 결정
		static int32 CapturedViewportIndex = -1;
		if (FInputSystem::IsMouseReleased(EMouseButton::Right))
		{
			CapturedViewportIndex = -1;
		}
		if (FInputSystem::IsMousePressed(EMouseButton::Right) && HoveredViewIndex != -1)
		{
			CapturedViewportIndex = HoveredViewIndex;
			ImGui::SetWindowFocus("Viewports");
		}
		if (CapturedViewportIndex != -1)
		{
			ViewportsPanel->SetActiveViewIndex(CapturedViewportIndex);
		}
		else if (FInputSystem::IsMousePressed(EMouseButton::Left) && HoveredViewIndex != -1)
		{
			ViewportsPanel->SetActiveViewIndex(HoveredViewIndex);
		}

		int32 WheelDelta = FInputSystem::GetWheelDelta();
		const bool bAnyMouseForSpeed = (CapturedViewportIndex != -1)
			|| (HoveredViewIndex != -1 && FInputSystem::IsMouseDown(EMouseButton::Left) && (!Gizmo || !Gizmo->IsUsing()));
		if (bAnyMouseForSpeed && WheelDelta != 0)
		{
			FEditorSettings& MutSettings = SettingsPanel->GetMutableSettings();
			MutSettings.CameraSpeed = FMath::Clamp(MutSettings.CameraSpeed * powf(1.2f, static_cast<float>(WheelDelta) / 120.0f), 0.1f, 100.0f);
			WheelDelta = 0;
		}
		const float MoveSpeed = 10.0f * SettingsPanel->GetSettings().CameraSpeed;
		const float MouseSens = 0.2f * SettingsPanel->GetSettings().MouseSensitivity;

		// PIE 게임 화면을 보여 주는 뷰의 카메라는 게임이 소유한다.
		// 여기서 에디터 카메라까지 움직이면 같은 마우스 입력이 두 번 적용된다.
		// SIE에서는 그 뷰도 에디터 뷰포트로 돌아와 있으므로 다른 뷰처럼 에디터 카메라를 움직인다.
		const bool bSimulating = IsSimulatingInEditor();
		const int32 GameOwnedViewIndex = (PlayWorld && !bSimulating) ? PIEViewIndex : InvalidViewIndex;

		for (int32 i = 0; i < 4; ++i)
		{
			FEditorViewportClient* Client = ViewportsPanel->GetViewportClient(i);
			if (!Client || !Client->IsActive() || i == GameOwnedViewIndex)
				continue;

			Client->TickInput(DeltaTime, i == CapturedViewportIndex,
				i == HoveredViewIndex, WheelDelta, MoveSpeed, MouseSens);
		}

		// 활성 뷰포트 시점 동기화
		// SIE 중에는 PlayWorld의 MainCamera를 건드리지 않는다. 게임으로 돌아갔을 때 게임 카메라가 그대로 있어야 한다.
		const int32 ActiveIndex = ViewportsPanel->GetActiveViewIndex();
		if (FEditorViewportClient* ActiveClient = bSimulating ? nullptr : ViewportsPanel->GetViewportClient(ActiveIndex))
		{
			if (ACameraActor* MainCam = GetActiveWorld()->GetMainCamera())
			{
				if (UCameraComponent* CamCom = MainCam->GetCameraComponent())
				{
					CamCom->SetRelativeLocation(ActiveClient->GetViewLocation());
					CamCom->SetRelativeRotation(ActiveClient->GetViewRotation());
					CamCom->SetFieldOfView(ActiveClient->GetViewFOV());
					CamCom->SetOrthoWidth(ActiveClient->GetOrthoWidth());
					CamCom->SetIsOrthogonal(!ActiveClient->IsPerspective());
				}
			}
		}
	}

	// 월드를 Tick한다. PIE 중이면 게임 입력을 먼저 넘긴다. 이어서 에셋 에디터 Tick, 피킹과 기즈모 조작을 처리한다.
	// 게임 입력 처리
	if (PlayWorld)
	{
		TickPIEInput(DeltaTime);
	}

	{
		SCOPE_CYCLE_COUNTER(STAT_WorldTick);
		if (bStepRequested && bIsPaused)
		{
			GetActiveWorld()->SetPaused(false);
			GetActiveWorld()->Tick(1.0f / 60.0f);
			GetActiveWorld()->SetPaused(true);
			bStepRequested = false;
		}
		else if (!bIsPaused)
			GetActiveWorld()->Tick(DeltaTime);

	}
	if (PlayWorld && !bIsPaused)
	{
		FWorldContext* Context = GetWorldContextFromWorld(PlayWorld);
		if (Context && Context->GameViewport)
			Context->GameViewport->TickUI(DeltaTime);
	}
	{
		SCOPE_CYCLE_COUNTER(STAT_EditorTick);
		EditorManager->Tick(DeltaTime);
	}
	UpdateGizmoAndPicking();
	EditorWorld->GetScene().UpdateAllTransforms();
	if (PlayWorld && bIsPaused)
		PlayWorld->GetScene().UpdateAllTransforms();

	// 오디오 리스너 위치를 넘기고 오디오 장치를 갱신한다.
	if (FAudioDevice* AudioDevice = GetMainAudioDevice())
	{
		APlayerController* PC = PlayWorld ? PlayWorld->GetPlayerController() : nullptr;
		if (PC)
		{
			FVector Location, Front, Right;
			//PC->GetAudioListenerPosition(Location, Front, Right);
			AudioDevice->SetListener(PlayWorld, Location, Front, Right);
		}
		else
		{
			// 에디터 뷰포트 카메라: 활성 FEditorViewportClient의 GetViewLocation() / 회전으로 채운다.
			// (뷰포트 레이아웃 재구성 작업과 겹치므로, 그 작업에서 "활성 뷰포트 클라이언트" 접근자를 쓰는 게 깔끔하다)
		}
		AudioDevice->Update(!bIsPaused);
	}

	// 뷰포트를 그린다. UE의 UEditorEngine::Tick도 이 자리에서 뷰포트를 돌며 UpdateSingleViewportClient를 부른다.
	// 먼저 그림자 미리보기 상태를 지우고, 이번 프레임에 미리 볼 라이트와 PIE 화면의 표시 설정을 넘겨 둔다.
	const bool bIsPIE = (PlayWorld != nullptr);
	const ULightComponent* PreviewLight = DetailsPanel ? DetailsPanel->GetSelectedLight() : nullptr;
	// Invalidate skipped views too: never expose a previous frame's atlas range.
	for (FEditorViewportClient* Client : AllViewportClients)
	{
		if (!Client) continue;
		Client->GetRenderData().PreviewLight = PreviewLight;
		Client->GetRenderData().PreviewShadowRange = {};
	}
	if (bIsPIE)
	{
		if (FWorldContext* Context = GetPIEWorldContext())
		{
			if (Context->GameViewport)
			{
				Context->GameViewport->GetRenderData().PreviewLight = PreviewLight;
				Context->GameViewport->GetRenderData().PreviewShadowRange = {};

				// PIE 게임 화면은 에디터 설정 창의 값으로 그린다. 게임 뷰포트는 에디터를 모르므로 여기서 넘겨 준다.
				if (SettingsPanel)
				{
					const FEditorSettings& S = SettingsPanel->GetSettings();
					FEngineShowFlags& ShowFlags = Context->GameViewport->EngineShowFlags;
					FSceneRenderOptions& Options = Context->GameViewport->RenderOptions;
					ShowFlags.AntiAliasing = S.ShowFlags.AntiAliasing;
					Options.bCacheShadows = S.bCacheShadows;
					Options.PcfMode = S.PcfMode;
					Options.RenderingPath = S.RenderingPath;
					Options.LightingModel = S.LightingModel;
					Options.LightCullingMode = S.LightCullingMode;
					Options.DirectionalShadowMapSize = S.GetDirectionalShadowMapSize();
					Options.PointShadowMapSize = S.GetPointShadowMapSize();
					Options.SpotShadowMapSize = S.GetSpotShadowMapSize();
					Options.bGammaCorrection = S.bGammaCorrection;
					Options.DisplayGamma = S.DisplayGamma;
					Options.ExposureCompensation = S.ExposureCompensation;
					ShowFlags.LensFlares = S.ShowFlags.LensFlares;
					ShowFlags.EyeAdaptation = S.ShowFlags.EyeAdaptation;
					ShowFlags.DepthOfField = S.ShowFlags.DepthOfField;
					ShowFlags.VisualizeDOF = S.ShowFlags.VisualizeDOF;
					ShowFlags.Vignette = S.ShowFlags.Vignette;
					ShowFlags.CameraOverlay = S.ShowFlags.CameraOverlay;
					ShowFlags.SkeletalMeshes = S.ShowFlags.SkeletalMeshes;
					ShowFlags.Decals = S.ShowFlags.Decals;
					ShowFlags.Particles = S.ShowFlags.Particles;
				}
			}
		}
	}

	// 지금 편집 중인 뷰포트를 전역에 알려 둔다. 선택 외곽선과 기즈모는 그 뷰포트의 Draw만 그린다.
	GCurrentLevelEditingViewportClient = ViewportsPanel
		? ViewportsPanel->GetViewportClient(ViewportsPanel->GetActiveViewIndex())
		: nullptr;

	// View마다 UpdateSingleViewportClient를 불러 그린다.
	for (int32 ViewIndex = 0; ViewIndex < AllViewportClients.Num(); ++ViewIndex)
	{
		UpdateSingleViewportClient(AllViewportClients[ViewIndex], ViewIndex);
	}

	// 별도 창(FWindow) 모드인 경우 PIE 창 타깃에 렌더링하고 스왑체인 백버퍼로 복사한다.
	bPIEWindowRendered = false;
	if (bIsPIE && IsPIEInWindow() && UpdatePIEWindowTargets())
	{
		FWorldContext* Context = GetPIEWorldContext();
		if (Context && Context->GameViewport && Context->World())
		{
			// 타깃 크기는 UpdatePIEWindowTargets가 PIE 창 크기에 맞춰 두었다.
			if (PlayInEditorViewport && PlayInEditorViewport->GetSizeXY().X > 0 && PlayInEditorViewport->GetSizeXY().Y > 0)
			{
				PlayInEditorViewport->Draw();

				CopyPIEWindowToBackbuffer();
			}
		}
	}

	// 열려 있는 에셋 에디터의 미리보기를 그린다.
	EditorManager->RenderPreview();

	// 콘텐츠 드로어의 대기 중인 3D 메시/머티리얼 썸네일을 프레임당 1개씩 렌더한다.
	if (ContentDrawerPanel)
		ContentDrawerPanel->RenderPendingThumbnails(*this, Renderer);

	// 네 View의 결과 텍스처와 ImGui를 메인 창의 백버퍼에 합성한다. Present는 FEngineLoop가 한다.
	// Swapchain 렌더링
	RenderCommand::BeginRenderPass(MainWindowSC->GetBackbuffer(), nullptr,
		MainWindow ? MainWindow->GetWidth() : 0,
		MainWindow ? MainWindow->GetHeight() : 0);

	{
		SCOPE_CYCLE_COUNTER(STAT_ImGui);

		ImGuiRenderer->Begin();

		EditorManager->DrawEditorUI();

		ImGuiRenderer->End();
	}

	RenderCommand::EndRenderPass();

	// 이번 프레임의 편집(패널, 기즈모)이 모두 끝났으면 실행 취소 단계로 확정한다.
	TickLevelUndo();

	// 메인 Swapchain은 FEngineLoop가 VSync 설정대로 Present하므로 PIE 창은 기다리지 않고 올린다.
	if (bPIEWindowRendered && PIESwapchain)
		PIESwapchain->SwapBuffers(0);
	// UI 변경 후 설정을 복사해 종료 시 카메라 수명에 의존하지 않는다.
	SettingsPanel->CaptureViewportSettings();
	// 프로파일러 반영
	FStatRegistry::EndFrame();

	// 이번 프레임의 편집까지 확정된 뒤에 저장할 것이 있는지 본다.
	TickCloseRequest();
	EditorManager->LateTick();
}

bool UEditorEngine::IsSceneDirty() const
{
	if (UndoHistory.IsDirty())
		return true;
	ULevel* Level = EditorWorld ? EditorWorld->GetPersistentLevel() : nullptr;
	if (!Level)
		return false;
	for (AActor* Actor : Level->GetActors())
	{
		const ALandscape* Terrain = Cast<ALandscape>(Actor);
		if (Terrain && (Terrain->AreHeightsModified() || Terrain->IsSplatModified()))
			return true;
	}
	return false;
}

void UEditorEngine::RequestCloseEditor(std::function<void()> OnProceed)
{
	// 최소화된 채 작업 표시줄에서 닫으면 확인 창이 보이지 않으므로 창을 먼저 되살린다.
	const HWND Handle = MainWindow->GetHandle();
	if (IsIconic(Handle))
		ShowWindow(Handle, SW_RESTORE);
	SetForegroundWindow(Handle);

	// 이미 묻고 있으면 그 창의 답을 기다린다.
	if (PendingEditorClose || EditorDialogs::IsOpen())
		return;

	// PIE 중에는 레벨을 저장할 수 없고 마우스도 게임이 잡고 있다. UE처럼 플레이를 먼저 끝낸다.
	bPlaySessionRequested = false;
	if (PlayWorld)
		RequestEndPlayMap();

	// 입력 중이던 칸은 여기서 끝내고, 패널이 그 값을 반영해 변경으로 표시할 때까지 몇 프레임 기다린 뒤 묻는다.
	ImGui::ClearActiveID();
	PendingEditorClose = std::move(OnProceed);
	PendingEditorCloseFrames = 3;
}

void UEditorEngine::TickCloseRequest()
{
	if (!PendingEditorClose || --PendingEditorCloseFrames > 0)
		return;
	// 드래그가 끝나야 편집이 기록된다. 마우스가 눌린 채로 남는 경우를 대비해 무한정 기다리지는 않는다.
	constexpr int32 MaxWaitFrames = 120;
	if (PendingEditorCloseFrames > -MaxWaitFrames && (PlayWorld || ImGui::IsMouseDown(ImGuiMouseButton_Left)))
		return;

	std::function<void()> OnProceed = std::move(PendingEditorClose);
	PendingEditorClose = nullptr;
	EditorManager->PromptSaveAll(std::move(OnProceed));
}

void UEditorEngine::CollectUnsavedLevelItems(TArray<FUnsavedAssetItem>& OutItems)
{
	if (IsSceneDirty())
	{
		const std::filesystem::path ScenePath(FEditorFileUtils::CurrentScenePath);
		FUnsavedAssetItem Item;
		Item.Name = ScenePath.empty() ? FString("Untitled") : FPaths::ToUtf8(ScenePath.filename());
		Item.TypeName = "Level";
		Item.Path = FPaths::ToUtf8(ScenePath);
		Item.Save = [this] { return SaveLevel(); };
		OutItems.Add(std::move(Item));
	}

	if (SequencerPanel && SequencerPanel->HasUnsavedChanges())
	{
		FUnsavedAssetItem Item;
		Item.Path = SequencerPanel->GetSequencePath();
		Item.Name = FPaths::ToUtf8(FPaths::FromUtf8(Item.Path).filename());
		Item.TypeName = "LevelSequence";
		Item.Save = [this] { return SequencerPanel->SaveSequence(); };
		OutItems.Add(std::move(Item));
	}
}


void UEditorEngine::PreLoadMap(FWorldContext& Context)
{
	if (Context.WorldType == EWorldType::PIE)
	{
		ResetSceneSelection();
		// 월드가 바뀌면 SIE를 끝내고 게임 화면으로 돌아간다.
		if (bIsSimulatingInEditor)
			ToggleBetweenPIEandSIE();
	}
}

void UEditorEngine::PostLoadMap(FWorldContext& Context)
{
	if (Context.WorldType != EWorldType::PIE) return;
	// GameViewport 객체는 그대로라 ViewportsPanel 연결은 다시 하지 않아도 된다.
	PlayWorld = Context.World();
	OnActiveWorldChanged();
}

// View 하나를 그린다. PIE를 시작한 View는 게임 뷰포트로, 나머지는 에디터 뷰포트로 그린다.
// UE의 UEditorEngine::UpdateSingleViewportClient와 같은 자리다. UE처럼 어느 쪽이든 뷰포트 클라이언트의 Draw가 그린다.
void UEditorEngine::UpdateSingleViewportClient(FEditorViewportClient* ViewClient, int32 ViewIndex)
{
	const bool bIsPIE = (PlayWorld != nullptr);
	if (!ViewClient || !ViewClient->IsActive())
		return;

	const FRect& ViewRect = ViewClient->GetRect();
	if (ViewRect.Width <= 0.0f || ViewRect.Height <= 0.0f)
		return;

	bool bIsGameView = false;
	int32 TargetPlayerIndex = -1;

	// SIE에서는 이 View도 에디터 뷰포트로 그린다. UE도 Simulate 화면은 레벨 에디터 뷰포트 클라이언트가 그린다.
	if (bIsPIE && !bIsSimulatingInEditor && !IsPIEInWindow() && PlayMode == EPlayModeType::InViewport &&
		ViewIndex == PIEStartEditorViewIndex)
	{
		bIsGameView = true;
		TargetPlayerIndex = 0;
	}

	if (bIsGameView && TargetPlayerIndex >= 0)
	{
		FGameViewportClient* GameClient = nullptr;
		for (int32 WorldIdx = 0; WorldIdx < WorldContextlist.Num(); ++WorldIdx)
		{
			if (WorldContextlist[WorldIdx].WorldType == EWorldType::PIE &&
				WorldContextlist[WorldIdx].PIEInstance == TargetPlayerIndex &&
				WorldContextlist[WorldIdx].GameViewport)
			{
				GameClient = WorldContextlist[WorldIdx].GameViewport.get();
				// PIE 뷰포트의 타깃 크기를 이 View의 영역에 맞춘 뒤 그린다. 뷰포트가 게임 뷰포트 클라이언트의 Draw를 부른다.
				if (PlayInEditorViewport && PlayInEditorViewport->GetClient() == GameClient)
				{
					PlayInEditorViewport->UpdateViewportRHI(false,
						static_cast<uint32>(std::max(ViewRect.Width, 1.0f)),
						static_cast<uint32>(std::max(ViewRect.Height, 1.0f)));
					PlayInEditorViewport->Draw();
				}

				break;
			}
		}
	}
	else if (ViewClient->Viewport)
	{
		// 뷰포트가 자기 클라이언트의 Draw를 부른다. UE도 여기서 Viewport->Draw()를 부른다.
		ViewClient->Viewport->Draw();
	}
}

FWorldContext& UEditorEngine::GetEditorWorldContext()
{
	for (int32 i = 0; i < WorldContextlist.Num(); ++i)
	{
		if (WorldContextlist[i].WorldType == EWorldType::Editor)
		{
			return WorldContextlist[i];
		}
	}

	return CreateNewWorldContext(EWorldType::Editor);
}

FWorldContext* UEditorEngine::GetPIEWorldContext(int32 WorldPIEInstance)
{
	for (FWorldContext& WorldContext : WorldContextlist)
	{
		if (WorldContext.WorldType == EWorldType::PIE && WorldContext.PIEInstance == WorldPIEInstance)
		{
			return &WorldContext;
		}
	}

	return nullptr;
}



void UEditorEngine::UpdateGizmoAndPicking()
{
	const bool bLandscapeMode = GLevelEditorModeTools().IsModeActive(EEditorModeID::Landscape) && LandscapeModePanel;
	const bool bFoliageMode = GLevelEditorModeTools().IsModeActive(EEditorModeID::Foliage) && FoliageModePanel;
	// 지형을 고친 뒤 NavMesh 다시 만들기 (뷰포트 밖에 있어도 돌아야 하므로 맨 앞에서)
	LandscapeEdMode.TickNavigationRebuild(EditorWorld, ImGui::GetIO().DeltaTime);
	const int32 ViewIndex = ViewportsPanel ? ViewportsPanel->GetActiveViewIndex() : -1;
	if (ViewIndex < 0 || ViewIndex >= 4 || !ViewportsPanel || !ViewportsPanel->IsHovered() || IsPlayingView(ViewIndex))
	{
		LandscapeEdMode.EndStroke();   // 뷰포트 밖으로 나가면 획을 끝낸다
		FoliageEdMode.EndStroke();
		return;
	}

	FEditorViewportClient* ViewClient = ViewportsPanel->GetViewportClient(ViewIndex);
	if (!ViewClient || !ViewClient->IsActive())
		return;

	const FVector2 LocalMousePosition = ViewportsPanel->GetLocalMousePosition();

	// Landscape 모드: 지형 위에서 왼쪽 버튼은 선택·기즈모 대신 브러시가 쓴다 (UE와 같다)
	if (bLandscapeMode)
	{
		const FRect& Rect = ViewClient->GetRect();
		const FRay Ray = ViewClient->DeprojectScreenToWorld(FVector2(LocalMousePosition.X - Rect.X, LocalMousePosition.Y - Rect.Y));
		if (LandscapeEdMode.Tick(ViewClient->GetWorld(), Ray, FInputSystem::IsMouseDown(EMouseButton::Left),
			ImGui::GetIO().KeyShift, ImGui::GetIO().DeltaTime, *LandscapeModePanel))
			return;
	}
	else
	{
		LandscapeEdMode.EndStroke();
	}

	// Foliage 모드: 표면 위에서 왼쪽 버튼은 Paint/Erase/Single/Fill이 쓴다
	if (bFoliageMode)
	{
		const FRect& Rect = ViewClient->GetRect();
		const FRay Ray = ViewClient->DeprojectScreenToWorld(FVector2(LocalMousePosition.X - Rect.X, LocalMousePosition.Y - Rect.Y));
		if (FoliageEdMode.Tick(ViewClient->GetWorld(), Ray, FInputSystem::IsMouseDown(EMouseButton::Left),
			ImGui::GetIO().KeyShift, ImGui::GetIO().DeltaTime, *FoliageModePanel))
			return;
	}
	else
	{
		FoliageEdMode.EndStroke();
	}

	// 여러 액터를 골랐고 기즈모가 주 선택 액터의 루트에 붙어 있으면, 기즈모가 옮긴 만큼 나머지 액터도 옮긴다.
	TArray<AActor*> Others;
	USceneComponent* GizmoTarget = Gizmo ? Gizmo->GetTarget() : nullptr;
	AActor* Primary = GetPrimarySelectedActor();
	const bool bMoveGroup = GizmoTarget && Primary && GizmoTarget == Primary->GetRootComponent() &&
		SelectedComponents->Num() == 0 && SelectedActors->Num() > 1;
	FMatrix Before;
	if (bMoveGroup)
	{
		Before = GizmoTarget->GetWorldMatrix();
		TArray<AActor*> Selected;
		SelectedActors->GetSelectedObjects(Selected);
		for (AActor* Actor : Selected)
		{
			if (!Actor || Actor == Primary || !Actor->GetRootComponent())
				continue;
			// 선택된 다른 액터에 붙어 있으면 부모를 따라 움직이므로 따로 옮기지 않는다.
			bool bParentSelected = false;
			for (AActor* Parent = Actor->GetAttachParentActor(); Parent; Parent = Parent->GetAttachParentActor())
				if (SelectedActors->IsSelected(Parent)) { bParentSelected = true; break; }
			if (!bParentSelected)
				Others.Add(Actor);
		}
	}

	if (Gizmo && SettingsPanel)
	{
		const FEditorSettings& S = SettingsPanel->GetSettings();
		Gizmo->SetSnapSettings({
			S.bLocationSnap, S.LocationSnapSize,
			S.bRotationSnap, S.RotationSnapDegrees,
			S.bScaleSnap, S.ScaleSnapSize
		});
	}

	// 빈 곳을 누르면 SelectedActor가 nullptr이다. Ctrl/Shift를 누르고 있으면 여러 개를 고른다.
	ViewClient->UpdateGizmoAndPicking(Gizmo.get(), LocalMousePosition, [this](AActor* SelectedActor) {
		const ImGuiIO& IO = ImGui::GetIO();
		ClickSelectActor(SelectedActor, IO.KeyCtrl, IO.KeyShift);
		});

	if (bMoveGroup && !Others.IsEmpty() && Gizmo->GetTarget() == GizmoTarget)
	{
		const FMatrix After = GizmoTarget->GetWorldMatrix();
		bool bChanged = false;
		for (int32 Row = 0; Row < 4 && !bChanged; ++Row)
			for (int32 Col = 0; Col < 4; ++Col)
				if (Before[Row][Col] != After[Row][Col]) { bChanged = true; break; }
		if (bChanged)
		{
			// 행 벡터 규칙: 새 월드 = 옛 월드 * (Before의 역) * After. 주 선택을 중심으로 함께 옮기고 돌리고 늘인다.
			const FMatrix Delta = Before.Inverse() * After;
			for (AActor* Actor : Others)
			{
				USceneComponent* Root = Actor->GetRootComponent();
				Root->SetWorldTransform(Root->GetWorldMatrix() * Delta, false);
			}
		}
	}
}

void UEditorEngine::ClickSelectActor(AActor* Actor, bool bCtrl, bool bShift)
{
	if (!SelectedActors)
		return;
	if (!Actor)
	{
		// 빈 곳: 수식키 없이 누르면 선택을 비우고, Ctrl/Shift면 지금 선택을 그대로 둔다.
		if (!bCtrl && !bShift)
			SelectNone(true);
		return;
	}

	if (bCtrl)
	{
		SelectActor(Actor, !SelectedActors->IsSelected(Actor), false);
	}
	else if (bShift)
	{
		// 이미 골랐으면 뺐다가 다시 넣어 주 선택(맨 뒤)으로 올린다.
		SelectedActors->Deselect(Actor);
		SelectActor(Actor, true, false);
	}
	else
	{
		SelectNone(false);
		SelectActor(Actor, true, false);
	}
	NoteSelectionChange();
}

//void UEditorEngine::RenderSceneText(UWorld* TargetWorld, const FSceneView& SceneView)
//{
//	if (!TextRenderer) return;
//	for (TObjectIterator<UTextRenderComponent> Text; Text; ++Text)
//	{
//		if (!Text || !Text->IsRegistered() || !Text->GetFont() || !Text->IsShown(SceneView.bGameView) || !Text->GetOwner() ||
//			Text->GetOwner()->GetWorld() != TargetWorld)
//			continue;
//		TextRenderer->OnRender(Text->GetText(), Text->GetWorldMatrix(), Text->GetTextSize(),
//			*Text->GetFont(), SceneView.ViewProjectionMatrix);
//	}
//}
//
//bool UEditorEngine::RenderHeightFog(UWorld* TargetWorld, const FSceneView& SceneView,
//	FTexture2D* DepthTarget, FTexture2D* ColorTarget)
//{
//	if (!TargetWorld || !HeightFogRenderer || !DepthTarget || !ColorTarget ||
//		!SceneView.bIsPerspective)
//		return false;
//
//	for (TObjectIterator<UExponentialHeightFogComponent> Fog; Fog; ++Fog)
//	{
//		if (!Fog || !Fog->IsRegistered() || !Fog->IsShown(SceneView.bGameView) || !Fog->GetOwner() ||
//			Fog->GetOwner()->GetWorld() != TargetWorld)
//			continue;
//
//		FHeightFogSetting Setting;
//		Setting.FogDensity = Fog->GetFogDensity();
//		Setting.FogHeightFalloff = Fog->GetFogHeightFalloff();
//		Setting.FogHeight = Fog->GetFogHeight();
//		Setting.FogColor = Fog->GetFogColor();
//		Setting.StartDistance = Fog->GetStartDistance();
//		Setting.FogMaxOpacity = Fog->GetFogMaxOpacity();
//		Setting.FogCutoffDistance = Fog->GetFogCutoffDistance();
//		if (HeightFogRenderer->OnRender(SceneView, DepthTarget, ColorTarget, Setting))
//			return true;
//	}
//	return false;
//}

// ImGui를 정리한다. UObject 일괄 삭제와 공용 자원·Device 정리는 FEngineLoop가 이어서 한다.
void UEditorEngine::PreExit()
{
	EndPlayMap();
	if (ContentDrawerPanel) ContentDrawerPanel->ReleaseThumbnails();
	// 시퀀서는 에디터 월드 액터를 가리키므로 월드보다 먼저 정리한다
	if (SequencerPanel) SequencerPanel->Shutdown();
	EditorWorld->ClearWorld();
	// PIE 창이 열린 채 종료하면 Device가 살아 있을 때 Swapchain과 타깃을 먼저 정리한다.
	DestroyPIEWindow();

	// 레벨 패널을 마지막으로 사용한 뒤 탭을 파괴하고 빌린 참조를 비운다.
	FLog::RemoveSink(OutputLogPanel);
	if (EditorManager)
	{
		EditorManager->Shutdown();
	}

	LevelEditorTab = nullptr;
	OutputLogPanel = nullptr;
	DetailsPanel = nullptr;
	WorldSettingsPanel = nullptr;
	EditorControlsPanel = nullptr;
	SettingsPanel = nullptr;
	SequencerPanel = nullptr;
	ViewportsPanel = nullptr;
	ContentDrawerPanel = nullptr;
	OutlinerPanel = nullptr;
	AllViewportClients.Empty();

	ImGuiRenderer->Shutdown();

	delete SelectedActors;
	delete SelectedComponents;
	SelectedActors = nullptr;
	SelectedComponents = nullptr;

	GEditor = nullptr;
}

// 선택과 Gizmo 참조를 정리한 뒤 Actor를 삭제한다.
void UEditorEngine::DeleteActor(AActor* Actor)
{
	if (!Actor)
		return;
	// 실행 중 삭제는 게임 로직이 들고 있는 참조를 깨뜨릴 수 있어 Pause 상태에서만 허용한다.
	if (IsPlaying() && !bIsPaused && !IsSimulatingInEditor())
		return;

	SelectNone(true);
	DetailsPanel->SelectComponent(nullptr);

	// 붙어 있던 자식 액터는 지우지 않고 지금 자리에 남긴다 (UE와 같다).
	TArray<AActor*> AttachedActors;
	Actor->GetAttachedActors(AttachedActors);
	for (AActor* Child : AttachedActors)
		Child->DetachFromActor(EAttachmentRule::KeepWorld);

	Actor->Destroy();
	FLevelUndoHistory::MarkDirty();
}

void UEditorEngine::DeleteSelectedActors()
{
	if (!SelectedActors)
		return;
	// DeleteActor가 선택을 비우므로 먼저 목록을 복사한다.
	TArray<AActor*> Actors;
	SelectedActors->GetSelectedObjects(Actors);
	for (AActor* Actor : Actors)
		DeleteActor(Actor);
}

void UEditorEngine::DeleteComponent(UActorComponent* Component)
{
	if (!Component)
		return;
	if (IsPlaying() && !bIsPaused && !IsSimulatingInEditor())
		return;
	// 지울 컴포넌트를 가리키는 참조를 먼저 모두 끊는다.
	SelectedComponents->DeselectAll();
	DetailsPanel->SelectComponent(nullptr);
	Gizmo->SetTarget(nullptr, false);
	Outline->SetTarget(nullptr);
	Component->GetOwner()->DestroyComponent(Component);
	FLevelUndoHistory::MarkDirty();
	// 남은 선택(액터)에 맞춰 기즈모와 외곽선 대상을 다시 정한다.
	NoteSelectionChange();
}

void UEditorEngine::OnActiveWorldChanged()
{
	ResetSceneSelection();
	UWorld* ActiveWorld = GetActiveWorld();

	// 피킹 대상 월드도 렌더링 대상 월드에 맞춘다.
	if (ViewportsPanel)
	{
		for (int32 ViewIndex = 0; ViewIndex < 4; ++ViewIndex)
		{
			FEditorViewportClient* Client =
				ViewportsPanel->GetViewportClient(ViewIndex);

			if (Client)
			{
				Client->SetWorld(ActiveWorld);
			}
		}
	}

	if (OutlinerPanel) OutlinerPanel->SetWorld(ActiveWorld);
	if (DetailsPanel) DetailsPanel->SetWorld(ActiveWorld);
	if (WorldSettingsPanel) WorldSettingsPanel->SetWorld(ActiveWorld);
	if (EditorControlsPanel) EditorControlsPanel->SetWorld(ActiveWorld);
	if (SettingsPanel) SettingsPanel->SetWorld(ActiveWorld);
	if (SequencerPanel) SequencerPanel->SetWorld(ActiveWorld, ActiveWorld == EditorWorld);
}

// 씬 변경으로 무효화된 에디터의 선택 참조를 모두 해제한다.
void UEditorEngine::ResetSceneSelection()
{
	SelectNone(true);
}

void UEditorEngine::SelectActor(AActor* Actor, bool bInSelected, bool bNotify)
{
	if (!Actor || !SelectedActors) return;

	if (bInSelected)
	{
		SelectedActors->Select(Actor);
		HTR_LOG(Info, "{} UUID {} is selected", Actor->GetName(), Actor->GetUUID());
	}
	else
	{
		SelectedActors->Deselect(Actor);
	}
	// 컴포넌트 선택은 선택된 액터 안에서만 뜻이 있으므로 액터 선택이 바뀌면 비운다.
	SelectedComponents->DeselectAll();

	if (bNotify) NoteSelectionChange();
}

void UEditorEngine::SelectComponent(UActorComponent* Component, bool bInSelected, bool bNotify)
{
	if (!Component || !SelectedComponents) return;

	// 컴포넌트도 한 번에 하나만 선택한다.
	SelectedComponents->DeselectAll();
	if (bInSelected)
		SelectedComponents->Select(Component);

	if (bNotify) NoteSelectionChange();
}

void UEditorEngine::SelectNone(bool bNoteSelectionChange)
{
	if (!SelectedActors || !SelectedComponents) return;

	SelectedActors->DeselectAll();
	SelectedComponents->DeselectAll();

	if (bNoteSelectionChange) NoteSelectionChange();
}

void UEditorEngine::NoteSelectionChange()
{
	if (!SelectedActors || !SelectedComponents) return;

	// 여러 개를 골랐으면 마지막에 고른 액터(주 선택)에 기즈모와 디테일 패널을 맞춘다.
	AActor* Actor = GetPrimarySelectedActor();
	UActorComponent* Component = SelectedComponents->GetTop<UActorComponent>();
	USceneComponent* Root = Actor ? Actor->GetRootComponent() : nullptr;

	// 기즈모는 선택된 컴포넌트에 붙는다. 컴포넌트를 따로 고르지 않았으면 액터의 루트에 붙는다.
	// 위치가 없는 컴포넌트(USceneComponent가 아닌 것)를 고르면 기즈모를 숨긴다.
	if (Gizmo)
	{
		if (Component)
		{
			USceneComponent* SceneComponent = Cast<USceneComponent>(Component);
			AActor* Owner = SceneComponent ? SceneComponent->GetOwner() : nullptr;
			Gizmo->SetTarget(SceneComponent, Owner && SceneComponent == Owner->GetRootComponent());
		}
		else
		{
			Gizmo->SetTarget(Root, true);
		}
	}

	SelectedActors->NotifyChanged();

	// 외곽선은 선택된 액터마다 그 메시에 그린다. 루트가 메시가 아니면 액터의 첫 번째 메시 컴포넌트를 쓴다.
	TArray<AActor*> Selected;
	SelectedActors->GetSelectedObjects(Selected);
	if (Outline)
	{
		TArray<UPrimitiveComponent*> Primitives;
		for (AActor* Each : Selected)
		{
			UPrimitiveComponent* Primitive = Cast<UPrimitiveComponent>(Each->GetRootComponent());
			if (!Primitive)
			{
				for (UActorComponent* C : Each->GetComponents())
					if ((Primitive = Cast<UPrimitiveComponent>(C))) break;
			}
			if (Primitive)
				Primitives.Add(Primitive);
		}
		Outline->SetTargets(Primitives);
	}

	// 디테일 패널은 선택된 액터(다중 선택 포함)를 보여 준다. 컴포넌트를 고른 경우에는 패널이 이미 그 컴포넌트를 보여 주고 있으므로 건드리지 않는다.
	if (DetailsPanel && !Component)
		DetailsPanel->SetTargets(Selected);
}

// 새 씬 생성이 성공하면 에디터 선택 상태를 초기화한다.
void UEditorEngine::CreateNewScene()
{
	if (IsPlaying())
	{
		HTR_LOG(Warning, "Cannot create a new scene during PIE. Stop the play session first.");
		return;
	}
	if (!FEditorFileUtils::NewScene(EditorWorld))
		return;

	ResetSceneSelection();
	LevelUndo.Reset(EditorWorld);
	UndoHistory.Clear();
	UndoHistory.MarkSaved();
	LevelUndoScenePath = FEditorFileUtils::CurrentScenePath;
	LevelEditorTab->OnLevelLoaded.Broadcast(FEditorFileUtils::CurrentScenePath);
}

// 씬 불러오기가 성공하면 에디터 선택 상태를 초기화한다.
void UEditorEngine::OpenScene()
{
	if (IsPlaying())
	{
		HTR_LOG(Warning, "Cannot open a scene during PIE. Stop the play session first.");
		return;
	}
	if (!FEditorFileUtils::LoadScene(EditorWorld))
		return;

	OnSceneOpened();
}

void UEditorEngine::OpenSceneFromPath(const FString& Path)
{
	if (IsPlaying())
	{
		HTR_LOG(Warning, "Cannot open a scene during PIE. Stop the play session first.");
		return;
	}
	if (!FEditorFileUtils::LoadSceneFromPath(EditorWorld, Path))
		return;

	OnSceneOpened();
}

void UEditorEngine::OnSceneOpened()
{
	ResetSceneSelection();
	LevelUndo.Reset(EditorWorld);
	// 앞 씬의 편집 기록이 남으면 방금 연 씬이 변경된 것으로 보인다.
	UndoHistory.Clear();
	UndoHistory.MarkSaved();
	LevelUndoScenePath = FEditorFileUtils::CurrentScenePath;

	LevelEditorTab->OnLevelLoaded.Broadcast(FEditorFileUtils::CurrentScenePath);
}

bool UEditorEngine::IsLevelEditorFocused() const
{
	const IEditorTab* FocusedTab = EditorManager ? EditorManager->GetFocusedTab() : nullptr;
	return !FocusedTab || FocusedTab == LevelEditorTab;
}

// ---------------- 카메라 포커스 ----------------

void UEditorEngine::FocusSelection()
{
	AActor* Actor = GetPrimarySelectedActor();
	if (!Actor || !ViewportsPanel)
		return;

	const int32 ViewIndex = ViewportsPanel->GetActiveViewIndex();
	// PIE 게임 화면의 카메라는 게임이 갖는다.
	if (IsPlayingView(ViewIndex))
		return;
	FEditorViewportClient* Client = ViewportsPanel->GetViewportClient(ViewIndex);
	if (!Client || !Client->IsActive())
		return;

	// 컴포넌트를 골랐으면 그 컴포넌트를, 아니면 액터의 모든 메시를 합친 경계를 본다.
	TArray<USceneComponent*> Targets;
	if (USceneComponent* Selected = SelectedComponents ? SelectedComponents->GetTop<USceneComponent>() : nullptr)
	{
		Targets.Add(Selected);
	}
	else
	{
		// 여러 액터를 골랐으면 모두가 화면에 들어오게 한다.
		TArray<AActor*> SelectedList;
		SelectedActors->GetSelectedObjects(SelectedList);
		for (AActor* Each : SelectedList)
			for (UActorComponent* Component : Each->GetComponents())
				if (USceneComponent* SceneComponent = Cast<USceneComponent>(Component))
					Targets.Add(SceneComponent);
	}

	bool bHasBox = false;
	FVector Min, Max;
	for (USceneComponent* Target : Targets)
	{
		// 메시가 없는 컴포넌트(라이트 본체, 빈 루트)는 크기가 0인 점이라 건너뛴다.
		if (!Cast<UPrimitiveComponent>(Target))
			continue;
		const FBox Box = Target->CalcBounds();
		const FVector Size = Box.Max - Box.Min;
		if (Size.X <= 1e-4f && Size.Y <= 1e-4f && Size.Z <= 1e-4f)
			continue;

		if (!bHasBox)
		{
			Min = Box.Min;
			Max = Box.Max;
			bHasBox = true;
			continue;
		}
		Min = FVector(std::min(Min.X, Box.Min.X), std::min(Min.Y, Box.Min.Y), std::min(Min.Z, Box.Min.Z));
		Max = FVector(std::max(Max.X, Box.Max.X), std::max(Max.Y, Box.Max.Y), std::max(Max.Z, Box.Max.Z));
	}

	FBoxSphereBounds Bounds;
	if (bHasBox)
	{
		Bounds.Origin = (Min + Max) * 0.5f;
		Bounds.BoxExtent = (Max - Min) * 0.5f;
		Bounds.SphereRadius = Bounds.BoxExtent.Size();
	}
	else
	{
		// 메시가 없으면 위치만 있는 액터다. 작은 구로 보고 그 자리로 간다.
		USceneComponent* Anchor = Targets.IsEmpty() ? Actor->GetRootComponent() : Targets[0];
		if (!Anchor)
			return;
		Bounds.Origin = Anchor->GetWorldLocation();
		Bounds.BoxExtent = FVector(0.5f, 0.5f, 0.5f);
		Bounds.SphereRadius = 1.0f;
	}

	Client->StartFocusOnBounds(Bounds);
}

// ---------------- 복사 / 붙여넣기 ----------------

void UEditorEngine::CopySelectedActor()
{
	// PIE 중에도 복사는 된다. 게임 중 상태를 에디터에 붙여 넣을 수 있다.
	AActor* Actor = GetPrimarySelectedActor();
	if (FActorClipboard::CopyToClipboard(Actor))
		HTR_LOG(Info, "Copied actor {}", Actor->GetName());
}

void UEditorEngine::PlaceBlueprint(int32 ViewIndex, const FVector2& ViewLocalPos, const FString& AssetPath)
{
	if (!CanEditLevelHistory())
	{
		HTR_LOG(Warning, "Cannot place blueprints while playing");
		return;
	}
	FEditorViewportClient* Client = ViewportsPanel ? ViewportsPanel->GetViewportClient(ViewIndex) : nullptr;
	if (!Client)
		return;

	// 엔진 시작 뒤에 만든 BP는 여기서 처음 등록될 수 있다.
	const std::filesystem::path File = FPaths::FromUtf8(AssetPath);
	UClass* Class = FindClass(FPaths::ToUtf8(File.stem()));
	if (!Class || !FBlueprint::IsBlueprintClass(Class))
		Class = FBlueprint::LoadBlueprint(File);
	if (!Class)
		return;
	if (FBlueprint::IsComponentBlueprint(Class))
	{
		HTR_LOG(Warning, "{} is a Component Blueprint; add it to an actor with + Add in the Details panel", Class->Name);
		return;
	}

	// 마우스 아래 물체에 닿는 곳에 놓는다. 닿는 것이 없으면 카메라 앞 일정 거리에 놓는다.
	const FRay Ray = Client->DeprojectScreenToWorld(ViewLocalPos);
	FHitResult Hit;
	const FVector Location = EditorWorld->LineTraceSingle(Ray, Hit) ? Hit.ImpactPoint : Ray.PointAt(10.0f);
	FTransform Transform = FTransform::Identity;
	Transform.Location = Location;

	AActor* Actor = EditorWorld->SpawnActor(Class, NAME_None, &Transform);
	if (!Actor)
		return;
	SelectNone(false);
	SelectActor(Actor, true, true);
	FLevelUndoHistory::MarkDirty();
	HTR_LOG(Info, "Placed {} as {}", Class->Name, Actor->GetName());
}

AActor* UEditorEngine::PlaceActorFromMenu(UClass* Class, const FString& StaticMeshPath)
{
	if (!Class || !EditorWorld || !CanEditLevelHistory())
		return nullptr;

	// UE처럼 활성 뷰 가운데가 가리키는 곳에 놓는다. 닿는 것이 없으면 카메라 앞 일정 거리에 놓는다.
	FTransform Transform = FTransform::Identity;
	FEditorViewportClient* Client = ViewportsPanel ? ViewportsPanel->GetViewportClient(ViewportsPanel->GetActiveViewIndex()) : nullptr;
	if (Client && Client->GetWidth() > 0 && Client->GetHeight() > 0)
	{
		const FRay Ray = Client->DeprojectScreenToWorld(
			FVector2(static_cast<float>(Client->GetWidth()) * 0.5f, static_cast<float>(Client->GetHeight()) * 0.5f));
		FHitResult Hit;
		Transform.Location = EditorWorld->LineTraceSingle(Ray, Hit) ? Hit.ImpactPoint : Ray.PointAt(10.0f);
	}

	AActor* Actor = EditorWorld->SpawnActor(Class, NAME_None, &Transform);
	if (!Actor)
		return nullptr;
	if (!StaticMeshPath.empty())
	{
		AStaticMeshActor* MeshActor = Cast<AStaticMeshActor>(Actor);
		UStaticMesh* Mesh = UAssetManager::GetAssetByPath<UStaticMesh>(StaticMeshPath);
		if (MeshActor && MeshActor->GetStaticMeshComponent() && Mesh)
			MeshActor->GetStaticMeshComponent()->SetStaticMesh(Mesh);
	}

	SelectNone(false);
	SelectActor(Actor, true, true);
	FLevelUndoHistory::MarkDirty();
	return Actor;
}

bool UEditorEngine::CanPasteActor() const
{
	return CanEditLevelHistory() && FActorClipboard::LooksLikeActorText(ImGui::GetClipboardText());
}

void UEditorEngine::PasteActor()
{
	if (!CanEditLevelHistory())
		return;
	OnActorPasted(FActorClipboard::PasteFromClipboard(EditorWorld));
}

void UEditorEngine::DuplicateSelectedActor()
{
	if (!CanEditLevelHistory() || !SelectedActors)
		return;
	TArray<AActor*> Sources;
	SelectedActors->GetSelectedObjects(Sources);
	if (Sources.Num() <= 1)
	{
		AActor* Actor = Sources.IsEmpty() ? nullptr : Sources[0];
		if (Actor && Actor->GetWorld() == EditorWorld)
			OnActorPasted(FActorClipboard::Duplicate(Actor, EditorWorld));
		return;
	}

	// 여러 개: 모두 복제하고 복제본을 같은 순서로 선택한다 (마지막 것이 주 선택).
	TArray<AActor*> Copies;
	for (AActor* Actor : Sources)
		if (Actor && Actor->GetWorld() == EditorWorld)
			if (AActor* Copy = FActorClipboard::Duplicate(Actor, EditorWorld))
				Copies.Add(Copy);
	if (Copies.IsEmpty())
		return;
	SelectNone(false);
	for (AActor* Copy : Copies)
		SelectActor(Copy, true, false);
	NoteSelectionChange();
	FLevelUndoHistory::MarkDirty();
	HTR_LOG(Info, "Duplicated {} actors", Copies.Num());
}

void UEditorEngine::OnActorPasted(AActor* NewActor)
{
	if (!NewActor)
		return;
	// UE처럼 원래 자리에 만들고 새 액터를 선택한다. 기즈모로 바로 옮길 수 있다.
	SelectNone(false);
	SelectActor(NewActor, true, true);
	FLevelUndoHistory::MarkDirty();
	HTR_LOG(Info, "Pasted actor {}", NewActor->GetName());
}

// ---------------- 레벨 실행 취소 ----------------

bool UEditorEngine::CanEditLevelHistory() const
{
	return !PlayWorld && EditorWorld;
}

void UEditorEngine::TickLevelUndo()
{
	if (!CanEditLevelHistory())
	{
		// PIE 중 요청은 버린다. PIE 중 패널 편집은 PIE 월드를 바꾼 것이라 기록하지 않는다.
		PendingLevelHistoryStep = 0;
		return;
	}

	// 열기·새로 만들기 말고 다른 경로로 씬이 바뀌었으면 이전 씬의 기록은 뜻이 없다.
	if (FEditorFileUtils::CurrentScenePath != LevelUndoScenePath)
	{
		LevelUndoScenePath = FEditorFileUtils::CurrentScenePath;
		LevelUndo.Reset(EditorWorld);
		UndoHistory.Clear();
		UndoHistory.MarkSaved();
		bGizmoDragTracking = false;
		PendingLevelHistoryStep = 0;
		return;
	}

	// 기즈모 드래그는 경량 FTransformUndoCommand로 기록해 월드 전체 직렬화를 피한다.
	if (Gizmo && Gizmo->IsUsing())
	{
		if (!bGizmoDragTracking)
		{
			if (USceneComponent* Target = Gizmo->GetTarget())
			{
				if (AActor* Owner = Target->GetOwner())
				{
					bGizmoDragTracking = true;
					GizmoDragActorName = FName(Owner->GetName());
					GizmoDragComponentName = FName(Target->GetName());
					GizmoDragStartTransform = Target->GetTransform();
					GizmoDragStartNavigationBounds = EditorUndoUtils::GetNavigationBounds(*Target);
				}
			}
		}
		return;
	}
	if (bGizmoDragTracking)
	{
		bGizmoDragTracking = false;
		if (USceneComponent* Target = Cast<USceneComponent>(
			EditorUndoUtils::FindComponentByNames(EditorWorld, GizmoDragActorName, GizmoDragComponentName)))
		{
			const FTransform EndTransform = Target->GetTransform();
			const bool bChanged =
				(EndTransform.Location - GizmoDragStartTransform.Location).SizeSquared() > 1e-8f ||
				(EndTransform.Scale - GizmoDragStartTransform.Scale).SizeSquared() > 1e-8f ||
				std::fabs(EndTransform.Rotation.X - GizmoDragStartTransform.Rotation.X) > 1e-5f ||
				std::fabs(EndTransform.Rotation.Y - GizmoDragStartTransform.Rotation.Y) > 1e-5f ||
				std::fabs(EndTransform.Rotation.Z - GizmoDragStartTransform.Rotation.Z) > 1e-5f ||
				std::fabs(EndTransform.Rotation.W - GizmoDragStartTransform.Rotation.W) > 1e-5f;
			if (bChanged)
			{
				UndoHistory.Push(EditorUndoUtils::MakeTransformCommand(
					GizmoDragActorName, GizmoDragComponentName, GizmoDragStartTransform, EndTransform, "Transform"));
				EditorUndoUtils::RebuildNavigationAfterTransform(*EditorWorld, GizmoDragStartNavigationBounds, *Target);
				LevelUndo.Reset(EditorWorld);
			}
		}
	}

	// 드래그나 글자 입력이 끝나지 않았으면 미룬다.
	if (ImGui::IsAnyItemActive() || ImGui::IsMouseDown(ImGuiMouseButton_Left))
		return;

	// 미지원 복합 편집(Details/Outliner/Delete/Duplicate 등)은 스냅샷 폴백 커맨드로 UndoHistory에 쌓는다.
	TArray<uint8> BeforeSnapshot, AfterSnapshot;
	if (LevelUndo.CaptureDiff(EditorWorld, BeforeSnapshot, AfterSnapshot))
	{
		UndoHistory.Push(EditorUndoUtils::MakeSnapshotCommand(
			std::move(BeforeSnapshot), std::move(AfterSnapshot), "Level Edit"));
	}

	const int32 Step = PendingLevelHistoryStep;
	PendingLevelHistoryStep = 0;
	if (Step < 0)      UndoLevelEdit();
	else if (Step > 0) RedoLevelEdit();
}

void UEditorEngine::UndoLevelEdit()
{
	if (!CanEditLevelHistory() || !UndoHistory.CanUndo()) return;
	UndoHistory.Undo(*this);
	LevelUndo.Reset(EditorWorld);
}

void UEditorEngine::RedoLevelEdit()
{
	if (!CanEditLevelHistory() || !UndoHistory.CanRedo()) return;
	UndoHistory.Redo(*this);
	LevelUndo.Reset(EditorWorld);
}

void UEditorEngine::ApplyLevelSnapshot(const TArray<uint8>& Snapshot)
{
	// 복원하면 액터와 컴포넌트가 모두 새로 만들어진다. 이름은 스냅샷에 남으므로 이름으로 선택을 되살린다.
	AActor* OldActor = GetPrimarySelectedActor();
	UActorComponent* OldComponent = SelectedComponents ? SelectedComponents->GetTop<UActorComponent>() : nullptr;
	const FString ActorName = OldActor ? OldActor->GetName() : FString();
	const FString ComponentName = OldComponent ? OldComponent->GetName() : FString();
	// 함께 골라 둔 다른 액터도 이름으로 되살린다 (주 선택은 맨 뒤에 다시 넣는다).
	TArray<FString> OtherNames;
	if (SelectedActors)
	{
		TArray<AActor*> Selected;
		SelectedActors->GetSelectedObjects(Selected);
		for (AActor* Each : Selected)
			if (Each != OldActor)
				OtherNames.Add(Each->GetName());
	}

	// 지워질 오브젝트를 가리키는 참조를 먼저 모두 끊는다.
	SelectNone(true);
	if (DetailsPanel) DetailsPanel->SelectComponent(nullptr);
	if (Gizmo) Gizmo->SetTarget(nullptr, false);
	if (Outline) Outline->SetTarget(nullptr);

	if (!FJsonArchive::LoadWorldFromBytes(EditorWorld, Snapshot))
	{
		HTR_LOG(Error, "Level undo: failed to restore snapshot");
		return;
	}

	// 실행 취소는 월드를 통째로 다시 읽는다(ClearWorld → 언로드). 지형·NavMesh를 다시 만들게 알린다.
	EditorWorld->NotifyLevelLoaded(FEditorFileUtils::CurrentScenePath);

	if (ActorName.empty())
		return;

	ULevel* Level = EditorWorld->GetPersistentLevel();
	if (!Level)
		return;

	for (const FString& Name : OtherNames)
		for (AActor* Actor : Level->GetActors())
			if (Actor && Actor->GetName() == Name)
			{
				SelectActor(Actor, true, false);
				break;
			}

	for (AActor* Actor : Level->GetActors())
	{
		if (!Actor || Actor->GetName() != ActorName)
			continue;

		SelectActor(Actor, true, true);
		if (!ComponentName.empty())
		{
			for (UActorComponent* Component : Actor->GetComponents())
			{
				if (Component && Component->GetName() == ComponentName)
				{
					if (DetailsPanel) DetailsPanel->SetTargetComponent(Component);
					SelectComponent(Component, true, true);
					break;
				}
			}
		}
		break;
	}
}

// 공통 파일 유틸리티로 현재 씬을 저장한다.
void UEditorEngine::SaveCurrentScene()
{
	SaveLevel();
}

bool UEditorEngine::SaveLevel()
{
	if (IsPlaying())
	{
		HTR_LOG(Warning, "Cannot save during PIE. Stop the play session first.");
		return false;
	}
	const bool bSaved = FEditorFileUtils::SaveScene(EditorWorld);
	// 처음 저장하면 경로가 생기지만 같은 씬이므로 실행 취소 기록은 그대로 둔다.
	// 지형 파일만 실패해도 씬 경로는 이미 정해졌으므로 성공 여부와 상관없이 맞춘다.
	LevelUndoScenePath = FEditorFileUtils::CurrentScenePath;
	if (!bSaved)
		return false;
	UndoHistory.MarkSaved();
	CaptureProjectThumbnail(false);
	return true;
}

void UEditorEngine::CaptureProjectThumbnail(bool bReport)
{
	if (!FPaths::HasProject() || !ViewportsPanel)
		return;
	// 지금 고른(마지막으로 누른) 레벨 뷰포트의 화면. 기즈모·격자도 화면에 보이는 그대로 찍힌다.
	FViewport* Viewport = ViewportsPanel->GetViewport(ViewportsPanel->GetActiveViewIndex());
	FTexture2D* Target = Viewport ? Viewport->GetRenderTargetTexture() : nullptr;
	FRenderDevice* RenderDevice = GetEngineLoop().GetRenderDevice();
	if (!Target || !RenderDevice)
		return;

	const std::filesystem::path File = ProjectThumbnail::AutoScreenshotPath(FPaths::ProjectDir());
	FString Error;
	if (ProjectThumbnail::Capture(RenderDevice->GetDevice(), RenderDevice->GetContext(), Target->GetRawPtr(), File, Error))
	{
		if (bReport)
			HTR_LOG(Info, "Project thumbnail saved: {}", FPaths::ToUtf8(File));
	}
	else
	{
		HTR_LOG(Warning, "Project thumbnail not saved ({})", Error);
	}
}

// 공통 파일 유틸리티로 새 경로에 씬을 저장한다.
void UEditorEngine::SaveSceneAs()
{
	if (IsPlaying())
	{
		HTR_LOG(Warning, "Cannot save during PIE. Stop the play session first.");
		return;
	}
	// 다른 이름으로 저장해도 같은 씬이므로 실행 취소 기록은 그대로 둔다.
	const bool bSaved = FEditorFileUtils::SaveSceneAs(EditorWorld);
	LevelUndoScenePath = FEditorFileUtils::CurrentScenePath;
	if (bSaved)
	{
		UndoHistory.MarkSaved();
		CaptureProjectThumbnail(false);
	}
}

// PIE 디버그 표시 (Settings > Debug Draw (PIE))
void UEditorEngine::DrawPIEDebug(UWorld* World, const FMatrix& ViewProjection)
{
	const FEditorSettings& Settings = SettingsPanel->GetSettings();
	GShowSkeletalRootDebug = Settings.ShowFlags.RootBone;  // 런타임 "root" 라벨 표시용

	FLineBatcher* LineBatcher = World->LineBatcher.get();
	LineBatcher->BeginFrame();
	if (Settings.ShowFlags.Collision)
		DrawCollisionShapes(World, LineBatcher, nullptr);

	// [B] PIE 화면에도 DrawDebug* 선과 NavMesh 오버레이를 그린다. 켜고 끄는 값은 Settings > Debug Draw (PIE)에 있다.
	DrawWorldDebugToLineBatcher(World, *LineBatcher, Settings.ShowFlags, EDebugDepthPriority::World);
	LineBatcher->OnRender(ViewProjection);

	LineBatcher->BeginFrame();
	DrawWorldDebugToLineBatcher(World, *LineBatcher, Settings.ShowFlags, EDebugDepthPriority::Foreground);
	LineBatcher->SetDepthTest(false);
	LineBatcher->OnRender(ViewProjection);
	LineBatcher->SetDepthTest(true);

	// root는 바닥 높이라 가려지기 쉬우므로 깊이 테스트 없이 따로 그린다 (항상 위에 보임)
	if (Settings.ShowFlags.RootBone)
	{
		LineBatcher->BeginFrame();
		DrawSkeletalRootDebug(World, LineBatcher);
		LineBatcher->SetDepthTest(false);
		LineBatcher->OnRender(ViewProjection);
		LineBatcher->SetDepthTest(true);
	}
}
