#include "EnginePCH.h"
#include "Editor/SkeletalPreviewEditor/SkeletalPreviewEditor.h"
#include "Editor/Viewports/EditorViewportClient.h"   
#include "Editor/HitoriEd/EditorEngine.h"
#include "Launch/LaunchEngineLoop.h"            
#include "Components/SkeletalMeshComponent.h"        
#include "Render/SkeletalMesh.h"                     
#include "Render/LineBatcher.h"                      
#include "Math/BoxSphereBounds.h"                    
#include "Collision/Ray.h"                           
#include "Editor/AssetEditor/EditorManager.h"
#include "Editor/EditorUI/EditorIcons.h"
#include "Editor/EditorUI/EditorStyle.h"
#include "Animation/AnimBlueprintFile.h"
#include "Animation/Skeleton.h"
#include "Animation/AnimBlueprintData.h"
#include "Animation/AnimSequenceFile.h"
#include "Asset/AssetUtils.h"
#include "Core/Misc/Paths.h"
#include <filesystem>


namespace
{
	// 원근 나눗셈 전에 선분을 깊이 범위(0 <= Z <= W)로 잘라냅니다.
	bool ClipBoneSegmentToView(FVector4& Start, FVector4& End)
	{
		const auto ClipPlane = [&](float StartDistance, float EndDistance)
			{
				if (StartDistance < 0.0f && EndDistance < 0.0f)
				{
					return false;
				}

				if (StartDistance < 0.0f || EndDistance < 0.0f)
				{
					const float Alpha = StartDistance / (StartDistance - EndDistance);
					const FVector4 Intersection = Start + (End - Start) * Alpha;
					(StartDistance < 0.0f ? Start : End) = Intersection;
				}

				return true;
			};

		return ClipPlane(Start.Z, End.Z) &&
			ClipPlane(Start.W - Start.Z, End.W - End.Z) &&
			Start.W >= 0.0001f && End.W >= 0.0001f;
	}

	FString GetBoneDisplayName(const FString& BoneName)
	{
		const auto Separator = BoneName.find_last_of(':');

		if (Separator == FString::npos)
		{
			return BoneName;
		}

		return BoneName.substr(Separator + 1);
	}
}

void FSkeletalPreviewEditor::Tick(float DeltaTime)
{
	if (!ViewportClient || !ViewportClient->GetWorld()) return;
	// 뷰포트가 보이면 카메라 이동을 적용 (Kurisu 방식: 우클릭+휠 속도 조절, 원근/직교/좌드래그 모두 지원)
	if (bViewportVisible && !IsViewportInteractionBusy())
	{
		FViewportCameraInput AdjustedCameraInput = CameraInput;
		if (AdjustedCameraInput.bCaptured && AdjustedCameraInput.Wheel != 0.0f)
		{
			CameraSpeed = FMath::Clamp(CameraSpeed * powf(1.2f, AdjustedCameraInput.Wheel / 120.0f), 0.1f, 100.0f);
			AdjustedCameraInput.Wheel = 0.0f;
		}
		FViewportCameraState Camera{
			.Location = ViewportClient->GetViewLocation(),
			.Rotation = ViewportClient->GetViewRotation(),
			.OrthoWidth = ViewportClient->GetOrthoWidth(),
			.ViewWidth = static_cast<float>(ViewportWidth),
			.bPerspective = ViewportClient->IsPerspective()
		};
		ApplyViewportCameraMovement(Camera, AdjustedCameraInput, DeltaTime, CameraSpeed, 0.2f);
		ViewportClient->SetViewLocation(Camera.Location);
		ViewportClient->SetViewRotation(Camera.Rotation);
		ViewportClient->SetOrthoWidth(Camera.OrthoWidth);
	}

	TickBeforeWorld(DeltaTime);              // Animation 에디터: 재생 시간 진행 후 포즈 적용
	FAssetEditor::Tick(DeltaTime);           // 프리뷰 월드 틱 (스킨 컴포넌트도 여기서 틱)
	TickAfterWorld(DeltaTime);               // 기본: 피킹 / 메시 에디터: 기즈모, 피킹, SyncBoneGizmo 순

	CameraInput = {};
	PointerInput = {};
}

void FSkeletalPreviewEditor::SetWeightHeatmap(bool bEnable)
{
	bShowWeightHeatmap = bEnable;
	RefreshHeatmap();
}

void FSkeletalPreviewEditor::RefreshHeatmap()
{
	if (MeshComponent)
	{
		MeshComponent->SetDebugWeightBone(bShowWeightHeatmap ? SelectedBoneIndex : -1);
	}
}

// 기존 SelectBone에 RefreshHeatmap() 한 줄을 더한다
void FSkeletalPreviewEditor::SelectBone(int32 BoneIndex)
{
	if (BoneIndex < -1 || BoneIndex >= BoneItems.Num()) return;
	SelectedBoneIndex = BoneIndex;
	RefreshHeatmap();
	OnBoneSelected();
}

void FSkeletalPreviewEditor::SetViewportState(uint32 Width, uint32 Height, const FViewportCameraInput& Input,
	const FViewportPointerInput& InPointer)
{
	ViewportWidth = Width;
	ViewportHeight = Height;
	bViewportVisible = Width > 0 && Height > 0;
	CameraInput = Input;
	PointerInput = InPointer;
}

void FSkeletalPreviewEditor::FocusMesh()
{
	CancelViewportInteraction();

	if (!ViewportClient)
	{
		return;
	}

	if (!Mesh)
	{
		return;
	}

	// 메시의 AABB를 가져와서 BoxSphereBounds로 변환
	const FBox Box = GetPreviewBounds();
	const FVector Extent = (Box.Max - Box.Min) * 0.5f;
	FBoxSphereBounds Bound
	{
		.Origin = (Box.Min + Box.Max) * 0.5f,
		.BoxExtent = Extent,
		.SphereRadius = Extent.Size()
	};

	// 작은 메시는 가까이 다가가면 기본 NearClip(0.1)에 잘리므로 크기에 비례해 줄인다.
	// FarClip / NearClip이 1e5를 넘으면 ExtractFrustumPlanes의 Far 평면 법선 길이가 1e-6 아래로 떨어져 assert에 걸린다
	const float NearClip = FMath::Clamp(Bound.SphereRadius * 0.01f, 0.001f, 0.1f);
	ViewportClient->SetNearClip(NearClip);
	ViewportClient->SetFarClip(NearClip * 1.0e5f);

	// AABB로 ViewportClient의 카메라를 메시에 포커싱
	ViewportClient->FocusOnBounds(Bound);
}

namespace
{
	bool HasPreviewGeometry(const USkeletalMesh* Mesh)
	{
		if (!Mesh) return false;
		const auto& LODs = Mesh->GetRenderData().LODRenderData;
		return !LODs.IsEmpty() && !LODs[0].BindVertices.IsEmpty() && !LODs[0].Indices.IsEmpty();
	}
}

bool FSkeletalPreviewEditor::InitializePreview()
{
	return HasPreviewGeometry(Mesh)
		&& FAssetEditor::InitializeResources()                   // 프리뷰 씬·뷰포트 클라이언트
		&& ShowPreviewMesh(Mesh);
}

bool FSkeletalPreviewEditor::ShowPreviewMesh(USkeletalMesh* InMesh)
{
	if (!HasPreviewGeometry(InMesh)) return false;
	if (!MeshComponent)
	{
		MeshComponent = Cast<USkeletalMeshComponent>(PreviewScene.AddComponent(USkeletalMeshComponent::StaticClass()));
		if (!MeshComponent) return false;
	}
	Mesh = InMesh;
	MeshComponent->SetSkeletalMesh(Mesh);
	MeshComponent->SetRelativeScale3D(FVector(PreviewScale, PreviewScale, PreviewScale));
	MeshComponent->RefreshBoneTransformsNow();

	const FBox MeshBox = GetPreviewBounds();
	BoneSphereSize = FMath::Max((MeshBox.Max - MeshBox.Min).Size() * 0.0025f, 0.001f);

	BuildBoneItems();
	FocusMesh();
	return true;
}

void FSkeletalPreviewEditor::ShutdownResources()
{
	SelectedBoneIndex = -1;
	MeshComponent = nullptr;
	Mesh = nullptr;
	FAssetEditor::ShutdownResources();
}


FBox FSkeletalPreviewEditor::GetPreviewBounds() const
{
	const FBox& BindBox = Mesh->GetRenderData().LODRenderData[0].BindAABB;
	return MeshComponent ? BindBox.GetWorldAABB(MeshComponent->GetWorldMatrix()) : BindBox;
}

bool FSkeletalPreviewEditor::CanProcessViewportInput() const
{
	if (// 뷰포트 클라이언트가 없으면 입력을 무시
		!ViewportClient ||
		// 뷰포트가 보이지 않으면 입력을 무시
		!bViewportVisible ||
		// 뷰포트가 포커싱되지 않으면 입력을 무시
		!PointerInput.bFocused ||
		// 뷰포트 너비가 변경되면 입력을 무시
		ViewportClient->GetWidth() != ViewportWidth ||
		// 뷰포트 높이가 변경되면 입력을 무시
		ViewportClient->GetHeight() != ViewportHeight)
	{
		return false;
	}

	return true;
}

void FSkeletalPreviewEditor::OnRenderPreview()
{
	// Viewport가 보이지 않으면 렌더링하지 않음
	const bool bRender = bViewportVisible;
	bViewportVisible = false;
	if (!bRender)
	{
		return;
	}

	if (!ViewportClient)
	{
		return;
	}

	if (!ViewportClient->GetWorld() || !Viewport)
	{
		return;
	}

	// 뷰포트 크기 변경. 크기가 같으면 아무것도 하지 않는다.
	Viewport->UpdateViewportRHI(false, ViewportWidth, ViewportHeight);

	// 뷰포트의 타깃이 없다면 렌더링하지 않음
	if (!Viewport->GetViewTargets().IsValidFor(ViewportWidth, ViewportHeight))
	{
		return;
	}

	// FocusMesh가 아직 호출되지 않았다면 호출
	if (bInitialFocusPending)
	{
		FocusMesh();
		bInitialFocusPending = false;
	}

	// 뷰포트를 그린다. 뷰포트가 자기 클라이언트의 Draw를 부른다.
	Viewport->Draw();
}

void FSkeletalPreviewEditor::UpdateBonePicking()
{
	if (!CanProcessViewportInput() || // 공통 뷰포트 입력 조건을 만족하지 않으면 입력을 무시
		!Mesh || // 스켈레탈 메시가 없으면 입력을 무시
		!MeshComponent || // 프리뷰 메시 컴포넌트가 없으면 입력을 무시
		!bShowBoneVisualizer || // 본 시각화가 꺼져 있으면 입력을 무시
		!PointerInput.bHovered || // 마우스가 뷰포트 위에 없으면 입력을 무시
		!PointerInput.bMousePressed || // 좌클릭이 시작된 프레임이 아니면 입력을 무시
		PointerInput.bCancel || // 취소 입력이 들어오면 입력을 무시
		CameraInput.bCaptured || // 카메라를 조작 중이면 입력을 무시
		IsViewportInteractionBusy() || // 다른 뷰포트 조작(메시 에디터의 기즈모 드래그 등) 중이면 입력을 무시
		ViewportWidth == 0 || // 뷰포트 너비가 0이면 입력을 무시
		ViewportHeight == 0) // 뷰포트 높이가 0이면 입력을 무시
	{
		return;
	}

	const FVector2 MousePosition(PointerInput.MouseUV.X * ViewportWidth,
		PointerInput.MouseUV.Y * ViewportHeight);
	SelectBone(PickBone(MousePosition));
}

int32 FSkeletalPreviewEditor::PickBone(const FVector2& MousePosition) const
{
	constexpr float HitPixels = 12.0f;
	const FMatrix ViewProjection = ViewportClient->GetViewProjectionMatrix();
	const FMatrix InverseViewProjection = ViewProjection.Inverse();
	const FVector CameraPosition = ViewportClient->GetViewLocation();
	const TArray<FBoneInfo>& Bones = Mesh->GetRefSkeleton();

	TArray<FVector4> ClipPositions;
	ClipPositions.SetNum(Bones.Num());
	for (int32 Index = 0; Index < Bones.Num(); ++Index)
	{
		const FVector Position = MeshComponent->GetBoneWorldMatrix(Index)
			.TransformPosition(FVector::ZeroVector);
		ClipPositions[Index] = FVector4(Position, 1.0f) * ViewProjection;
	}

	const auto ToScreen = [&](const FVector4& Clip)
		{
			return FVector2((Clip.X / Clip.W * 0.5f + 0.5f) * ViewportWidth,
				(0.5f - Clip.Y / Clip.W * 0.5f) * ViewportHeight);
		};

	int32 BestBoneIndex = -1;
	float BestCameraDistanceSquared = FLT_MAX;
	const auto ConsiderCandidate = [&](int32 Index, float ScreenDistance, const FVector4& ClipPosition)
		{
			if (ScreenDistance > HitPixels)
			{
				return;
			}

			const FVector4 World = ClipPosition * InverseViewProjection;
			const FVector Position(World.X / World.W, World.Y / World.W, World.Z / World.W);
			const float CameraDistanceSquared = (Position - CameraPosition).SizeSquared();
			if (CameraDistanceSquared < BestCameraDistanceSquared)
			{
				BestBoneIndex = Index;
				BestCameraDistanceSquared = CameraDistanceSquared;
			}
		};

	// Joint 후보 중 카메라에 가장 가까운 Joint를 선택합니다.
	for (int32 Index = 0; Index < Bones.Num(); ++Index)
	{
		const FVector4& Clip = ClipPositions[Index];
		if (Clip.W < 0.0001f || Clip.Z < 0.0f || Clip.Z > Clip.W)
		{
			continue;
		}

		const FVector2 Delta = MousePosition - ToScreen(Clip);
		ConsiderCandidate(Index, sqrtf(Delta.X * Delta.X + Delta.Y * Delta.Y), Clip);
	}

	if (BestBoneIndex >= 0)
	{
		return BestBoneIndex;
	}

	// Joint 후보가 없을 때만 Bone을 검사합니다. 연결부는 부모 본을 선택합니다.
	for (int32 Index = 0; Index < Bones.Num(); ++Index)
	{
		const int32 ParentIndex = Bones[Index].ParentIndex;
		if (ParentIndex < 0 || ParentIndex >= Bones.Num())
		{
			continue;
		}

		FVector4 Start = ClipPositions[ParentIndex];
		FVector4 End = ClipPositions[Index];
		if (!ClipBoneSegmentToView(Start, End))
		{
			continue;
		}

		const FVector2 ScreenStart = ToScreen(Start);
		const FVector2 ScreenEnd = ToScreen(End);
		const FVector2 Segment = ScreenEnd - ScreenStart;
		const FVector2 ToMouse = MousePosition - ScreenStart;
		const float LengthSquared = Segment.X * Segment.X + Segment.Y * Segment.Y;
		const float Alpha = LengthSquared > 1e-6f
			? FMath::Clamp((ToMouse.X * Segment.X + ToMouse.Y * Segment.Y) / LengthSquared, 0.0f, 1.0f)
			: 0.0f;

		// 화면에서 마우스에 가장 가까운 점을 보간하고 월드 공간의 카메라 거리로 비교합니다.
		const FVector4 ClipPosition = (Start / Start.W) * (1.0f - Alpha) + (End / End.W) * Alpha;
		ConsiderCandidate(ParentIndex, DistanceToSegment(MousePosition, ScreenStart, ScreenEnd), ClipPosition);
	}

	return BestBoneIndex;
}

void FSkeletalPreviewEditor::OnRenderLine(FLineBatcher& LineBatcher)
{
	if (!bShowBoneVisualizer)
	{
		return;
	}

	if (!Mesh)
	{
		return;
	}

	if (!MeshComponent)
	{
		return;
	}

	const TArray<FBoneInfo>& Bones = Mesh->GetRefSkeleton();

	TArray<FVector> Positions;
	Positions.SetNum(Bones.Num());

	// 각 Bone의 원점을 월드 공간으로 변환하여 Positions에 저장
	for (int32 Index = 0; Index < Bones.Num(); ++Index)
	{
		const FVector4 Position = FVector4(0.0f, 0.0f, 0.0f, 1.0f) * MeshComponent->GetBoneWorldMatrix(Index);
		Positions[Index] = FVector(Position.X, Position.Y, Position.Z);
	}

	// Bone 시각화 그리기
	for (int32 Index = 0; Index < Bones.Num(); ++Index)
	{
		const FVector4 Color = Index == SelectedBoneIndex
			? FVector4(1.0f, 1.0f, 0.0f, 1.0f)
			: BoneVisualizerColor;

		// Joint 먼저 그리기
		LineBatcher.AddSphere(Positions[Index], BoneSphereSize, Color);

		const int32 ParentIndex = Bones[Index].ParentIndex;

		// 부모가 있다면, 부모에서 자식으로 이어지는 Bone을 그리기
		if (ParentIndex >= 0 && ParentIndex < Bones.Num())
		{
			FVector4 BoneColor = BoneVisualizerColor;
			if (Index == SelectedBoneIndex)
			{
				// 현재 본이 선택한 본이면 부모 본을 노란색으로 표시
				BoneColor = FVector4(1.0f, 0.5f, 0.0f, 1.0f);
			}
			else if (ParentIndex == SelectedBoneIndex)
			{
				// 부모 Index가 선택된 본이면 부모 본을 주황색으로 표시
				BoneColor = FVector4(1.0f, 1.0f, 0.0f, 1.0f);
			}

			// ParentIndex -> Index Direction
			const FVector Direction = (Positions[Index] - Positions[ParentIndex]).Normalized();

			const FVector Start = Positions[ParentIndex] + Direction * BoneSphereSize;
			const FVector End = Positions[Index] - Direction * BoneSphereSize;

			const float Length = (Positions[Index] - Positions[ParentIndex]).Size();
			const float HalfWidth = FMath::Min(BoneSphereSize * 1.5f, Length * 0.1f);
			LineBatcher.AddPyramid(Start, End, HalfWidth, BoneColor);
		}
	}
}

void FSkeletalPreviewEditor::BuildBoneItems()
{
	if (!Mesh)
	{
		return;
	}

	const TArray<FBoneInfo>& BoneData = Mesh->GetRefSkeleton();
	BoneItems.Empty();
	RootBoneIndices.Empty();
	SelectBone(-1);

	for (int32 BoneIndex = 0; BoneIndex < BoneData.Num(); ++BoneIndex)
	{
		const FBoneInfo& Bone = BoneData[BoneIndex];

		BoneItems.Add(FEditorBoneItem{
			.BoneIndex = BoneIndex,
			.Name = GetBoneDisplayName(Bone.Name),
			.ChildBoneIndices = {},
			.InverseBindPose = Bone.InverseBindPose
			});

		if (Bone.ParentIndex == -1)
		{
			RootBoneIndices.Add(BoneIndex);
		}
		else if (Bone.ParentIndex >= 0)
		{
			BoneItems[Bone.ParentIndex].ChildBoneIndices.Add(BoneIndex);
		}
	}
}

// ---------------------------------------------------------------------------
// 에디터 전환 버튼 (UE5 페르소나: Skeleton / Mesh / Animation / Blueprint / Physics)
// ---------------------------------------------------------------------------

namespace
{
	struct FEditorModeInfo
	{
		const char* Id;
		const char* Name;
		EEditorIcon Icon;
		ImU32 Color;
	};

	// UE5 버튼 아이콘 색: 해골 하늘색, 메시 분홍, 애니메이션 초록, 블루프린트 노랑, 피직스 주황
	const FEditorModeInfo& GetEditorModeInfo(ESkeletalEditorMode Mode)
	{
		static const FEditorModeInfo Infos[] =
		{
			{ "##ModeSkeleton", "Skeleton Editor", EEditorIcon::SkeletalMesh, IM_COL32(150, 215, 240, 255) },
			{ "##ModeMesh", "Skeletal Mesh Editor", EEditorIcon::ClassCharacter, IM_COL32(235, 170, 230, 255) },
			{ "##ModeAnimation", "Animation Editor", EEditorIcon::Animation, IM_COL32(120, 210, 90, 255) },
			{ "##ModeBlueprint", "Animation Blueprint Editor", EEditorIcon::Graph, IM_COL32(245, 200, 60, 255) },
			{ "##ModePhysics", "Physics Asset Editor", EEditorIcon::Shapes, IM_COL32(245, 175, 80, 255) },
		};
		return Infos[static_cast<int32>(Mode)];
	}

	float GetModeButtonWidth() { return 46.0f * EditorIcons::GetScale(); }
	float GetModeButtonHeight() { return 28.0f * EditorIcons::GetScale(); }
	float GetModeButtonGap() { return 6.0f * EditorIcons::GetScale(); }

	// 메시 파일이 있는 폴더 (애셋 경로를 실제 파일 경로로 바꾼다)
	std::filesystem::path GetMeshDirectory(const FString& MeshPath)
	{
		FString FilePath = FAssetUtils::ResolveAssetFilePath(MeshPath);
		if (FilePath.empty())
		{
			FilePath = MeshPath;
		}
		return FPaths::FromUtf8(FilePath).parent_path();
	}

	// 메시 폴더의 첫 애니메이션 시퀀스 (이름 순)
	FString FindAnimationForMesh(const FString& MeshPath)
	{
		const std::filesystem::path Directory = GetMeshDirectory(MeshPath);
		if (Directory.empty())
		{
			return FString();
		}

		TArray<FString> Found;
		std::error_code Error;
		for (std::filesystem::directory_iterator It(Directory, Error), End; !Error && It != End; It.increment(Error))
		{
			const FString Path = FPaths::ToUtf8(It->path());
			if (It->is_regular_file(Error) && AnimSequenceFile::IsAnimSequencePath(Path))
			{
				Found.Add(FAssetUtils::GetAssetKey(Path));
			}
		}

		FString Best;
		for (const FString& Path : Found)
		{
			if (!Path.empty() && (Best.empty() || Path < Best))
			{
				Best = Path;
			}
		}
		return Best;
	}

	// 이 메시를 프리뷰 메시로 쓰는 .animblueprint. 메시 위쪽의 Content 폴더(없으면 메시 폴더) 아래를 찾는다
	FString FindAnimBlueprintForMesh(const FString& MeshPath)
	{
		const std::filesystem::path MeshDirectory = GetMeshDirectory(MeshPath);
		if (MeshDirectory.empty())
		{
			return FString();
		}

		std::filesystem::path Root = MeshDirectory;
		for (std::filesystem::path Dir = MeshDirectory; !Dir.empty() && Dir.has_relative_path(); Dir = Dir.parent_path())
		{
			if (_wcsicmp(Dir.filename().c_str(), L"Content") == 0)
			{
				Root = Dir;
				break;
			}
			if (Dir == Dir.parent_path())
			{
				break;
			}
		}

		const FString MeshKey = FAssetUtils::GetAssetKey(MeshPath);
		FString Best;
		std::error_code Error;
		for (std::filesystem::recursive_directory_iterator It(Root, std::filesystem::directory_options::skip_permission_denied, Error), End;
			!Error && It != End; It.increment(Error))
		{
			const FString Path = FPaths::ToUtf8(It->path());
			if (!It->is_regular_file(Error) || !AnimBlueprintFile::IsAnimBlueprintPath(Path))
			{
				continue;
			}

			FAnimBlueprintData Data;
			FString ReadError;
			if (!AnimBlueprintFile::Read(It->path(), Data, ReadError) || FAssetUtils::GetAssetKey(Data.PreviewMeshPath) != MeshKey)
			{
				continue;
			}

			const FString Key = FAssetUtils::GetAssetKey(Path);
			if (!Key.empty() && (Best.empty() || Key < Best))
			{
				Best = Key;
			}
		}
		return Best;
	}
}

float FSkeletalPreviewEditor::CalcEditorModeBarWidth()
{
	const int32 Count = static_cast<int32>(ESkeletalEditorMode::Count);
	return GetModeButtonWidth() * Count + GetModeButtonGap() * (Count - 1);
}

bool FSkeletalPreviewEditor::CanOpenEditorMode(ESkeletalEditorMode Mode) const
{
	switch (Mode)
	{
	case ESkeletalEditorMode::Skeleton:
		return Mesh && Mesh->GetSkeleton();
	case ESkeletalEditorMode::Physics:
		return Mesh && !GetPreviewMeshAssetPath().empty();
	default:
		return !GetPreviewMeshAssetPath().empty();
	}
}

void FSkeletalPreviewEditor::OpenEditorMode(ESkeletalEditorMode Mode)
{
	if (!CanOpenEditorMode(Mode))
	{
		return;
	}

	const FString MeshPath = FAssetUtils::GetAssetKey(GetPreviewMeshAssetPath());

	switch (Mode)
	{
	case ESkeletalEditorMode::Skeleton:
		EditorManager.OpenSkeletonEditor(Mesh->GetSkeleton()->GetAssetPath(), Mesh);
		break;

	case ESkeletalEditorMode::Mesh:
		EditorManager.OpenEditor(MeshPath);
		break;

	case ESkeletalEditorMode::Animation:
	{
		FString AnimationPath = GetPreferredAnimationPath();
		if (AnimationPath.empty())
		{
			AnimationPath = FindAnimationForMesh(MeshPath);
		}
		if (AnimationPath.empty())
		{
			HTR_LOG(Warning, "No animation sequence next to {}", MeshPath);
			break;
		}
		EditorManager.OpenEditor(AnimationPath);
		break;
	}

	case ESkeletalEditorMode::Blueprint:
	{
		// 이 메시를 쓰는 AnimBP가 있으면 열고, 없으면 저장 전 새 AnimBP를 연다
		const FString BlueprintPath = FindAnimBlueprintForMesh(MeshPath);
		if (BlueprintPath.empty())
		{
			EditorManager.OpenAnimBlueprintPreview(MeshPath);
		}
		else
		{
			EditorManager.OpenEditor(BlueprintPath);
		}
		break;
	}

	case ESkeletalEditorMode::Physics:
		EditorManager.OpenPhysicsAssetEditor(MeshPath, Mesh);
		break;

	default:
		break;
	}
}

void FSkeletalPreviewEditor::DrawEditorModeBar(ESkeletalEditorMode ActiveMode, bool bActiveDirty)
{
	const float S = EditorIcons::GetScale();
	const float Width = GetModeButtonWidth();
	const float Height = GetModeButtonHeight();
	const float Gap = GetModeButtonGap();
	const float Rounding = 4.0f * S;

	// 같은 줄 오른쪽 끝에 붙인다. 자리가 모자라면 앞 버튼 바로 뒤에 그린다
	ImGui::SameLine();
	const float RightX = ImGui::GetWindowContentRegionMax().x - CalcEditorModeBarWidth() - 4.0f * S;
	if (ImGui::GetCursorPosX() < RightX)
	{
		ImGui::SetCursorPosX(RightX);
	}

	ImDrawList* DrawList = ImGui::GetWindowDrawList();
	ImGui::PushID("SkeletalEditorModeBar");
	for (int32 Index = 0; Index < static_cast<int32>(ESkeletalEditorMode::Count); ++Index)
	{
		const ESkeletalEditorMode Mode = static_cast<ESkeletalEditorMode>(Index);
		const FEditorModeInfo& Info = GetEditorModeInfo(Mode);
		const bool bActive = Mode == ActiveMode;
		const bool bEnabled = bActive || CanOpenEditorMode(Mode);

		if (Index > 0)
		{
			ImGui::SameLine(0.0f, Gap);
		}

		const ImVec2 Min = ImGui::GetCursorScreenPos();
		const ImVec2 Max(Min.x + Width, Min.y + Height);
		const bool bPressed = ImGui::InvisibleButton(Info.Id, ImVec2(Width, Height));
		const bool bHovered = ImGui::IsItemHovered();

		ImU32 Background = IM_COL32(56, 56, 56, 255);
		if (bActive)
		{
			Background = EditorColor::Accent;
		}
		else if (bEnabled && bHovered)
		{
			Background = IM_COL32(78, 78, 78, 255);
		}
		DrawList->AddRectFilled(Min, Max, Background, Rounding);

		ImU32 IconColor = bActive ? IM_COL32(255, 255, 255, 255) : Info.Color;
		if (!bEnabled)
		{
			IconColor = (IconColor & ~IM_COL32_A_MASK) | IM_COL32(0, 0, 0, 90);
		}
		EditorIcons::Draw(DrawList, Info.Icon, ImVec2((Min.x + Max.x) * 0.5f, (Min.y + Max.y) * 0.5f), 18.0f * S, IconColor);

		// 저장하지 않은 변경이 있으면 UE처럼 오른쪽 아래에 * 를 붙인다
		if (bActive && bActiveDirty)
		{
			const ImVec2 StarSize = ImGui::CalcTextSize("*");
			DrawList->AddText(ImVec2(Max.x - StarSize.x - 3.0f * S, Max.y - StarSize.y + 2.0f * S), IM_COL32(255, 255, 255, 255), "*");
		}

		if (bHovered)
		{
			if (bActive)
			{
				ImGui::SetTooltip("%s (current)", Info.Name);
			}
			else if (!bEnabled)
			{
				ImGui::SetTooltip(Mode == ESkeletalEditorMode::Skeleton
					? "%s is not available. Create or assign a skeleton in Asset Details of the Skeletal Mesh Editor."
					: "%s is not available for this asset.", Info.Name);
			}
			else
			{
				ImGui::SetTooltip("Open %s", Info.Name);
			}
		}

		if (bPressed && bEnabled && !bActive)
		{
			OpenEditorMode(Mode);
		}
	}
	ImGui::PopID();
}
