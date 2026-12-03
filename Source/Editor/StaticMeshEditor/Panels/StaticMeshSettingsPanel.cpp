#include "EnginePCH.h"
#include "StaticMeshSettingsPanel.h"
#include "Editor/StaticMeshEditor/StaticMeshEditor.h"
#include "Editor/EditorUI/EditorStyle.h"

FStaticMeshSettingsPanel::FStaticMeshSettingsPanel(FStaticMeshEditor& InEditor)
	: FStaticMeshEditorPanel(InEditor, "Settings")
{
}

void FStaticMeshSettingsPanel::DrawContent()
{
	if (FEditorViewportClient* Client = Editor.GetViewportClient())
	{
		bool bWireframe = Client->IsWireframe();
		if (EditorStyle::Checkbox("Wireframe", &bWireframe))
		{
			Client->SetViewMode(bWireframe ? VMI_Wireframe : VMI_Lit);
		}
	}
}
