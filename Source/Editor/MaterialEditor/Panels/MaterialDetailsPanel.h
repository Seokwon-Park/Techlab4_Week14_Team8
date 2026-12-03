#pragma once

#include "Editor/MaterialEditor/Panels/MaterialEditorPanel.h"

class UMaterial;
class UMaterialInstanceConstant;

class FMaterialDetailsPanel : public FMaterialEditorPanel
{
public:
	explicit FMaterialDetailsPanel(FMaterialEditor& InEditor);

protected:
	void DrawContent() override;

private:
	// UMaterial: 머티리얼 속성 + 파라미터 기본값
	void DrawMaterialContent(UMaterial& Material);
	// UMaterialInstanceConstant: 부모 + 파라미터별 덮어쓰기 체크박스 (UE의 인스턴스 에디터)
	void DrawInstanceContent(UMaterialInstanceConstant& Instance);
};
