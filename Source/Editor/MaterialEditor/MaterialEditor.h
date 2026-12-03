#pragma once

#include "Editor/AssetEditor/AssetEditor.h"
#include "Editor/Viewports/EditorViewportClient.h"
#include "Camera/ViewportCameraMovement.h"

class UMaterialInterface;
class UStaticMesh;
class UStaticMeshComponent;

enum class EMaterialPreviewShape : uint8
{
	Sphere,
	Cube,
	Plane
};

class FMaterialEditor : public FAssetEditor
{
public:
	FMaterialEditor(
		class UEditorEngine& InEditorEngine,
		class FEditorManager& InEditorManager,
		const FString& InAssetPath,
		UMaterialInterface& InMaterial
	);

	void Tick(float DeltaTime) override;
	void OnRenderPreview() override;

	const char* GetEditorTypeName() const override { return "Material"; }
	bool IsDirty() const override { return bDirty; }

	void FocusPreviewMesh();
	void SetViewportState(uint32 Width, uint32 Height, const FViewportCameraInput& Input);

	UMaterialInterface* GetMaterial() const { return Material; }
	EMaterialPreviewShape GetPreviewShape() const { return PreviewShape; }
	void SetPreviewShape(EMaterialPreviewShape Shape);
	float GetCameraSpeed() const { return CameraSpeed; }
	float* GetMutableCameraSpeed() { return &CameraSpeed; }
	void SetCameraSpeed(float InSpeed) { CameraSpeed = FMath::Clamp(InSpeed, 0.1f, 100.0f); }

	void MarkDirty();
	bool Save() override;
	void DiscardChanges() override;

protected:
	TUniquePtr<IEditorTab> CreateTab() override;
	bool InitializeResources() override;
	void ShutdownResources() override;

private:
	void CaptureSavedState();
	UStaticMesh* ResolvePreviewMesh(EMaterialPreviewShape Shape) const;

	UMaterialInterface* Material = nullptr;
	UStaticMeshComponent* MeshComponent = nullptr;
	EMaterialPreviewShape PreviewShape = EMaterialPreviewShape::Sphere;

	FViewportCameraInput CameraInput;
	float CameraSpeed = 5.0f;
	uint32 ViewportWidth = 0;
	uint32 ViewportHeight = 0;
	bool bViewportVisible = false;
	bool bInitialFocusPending = true;

	bool bDirty = false;
	// 마지막으로 저장한(또는 연) 상태. 저장하지 않고 닫으면 이 값으로 되돌린다
	TArray<uint8> SavedBytes;
};
