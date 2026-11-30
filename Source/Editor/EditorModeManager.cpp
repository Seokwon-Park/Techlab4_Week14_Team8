#include "EnginePCH.h"
#include "Editor/EditorModeManager.h"

const char* GetEditorModeDisplayName(EEditorModeID Mode)
{
	switch (Mode)
	{
	case EEditorModeID::Landscape: return "Landscape Mode";
	case EEditorModeID::Foliage:   return "Foliage Mode";
	default:                       return "Selection Mode";
	}
}

FEditorModeTools& GLevelEditorModeTools()
{
	static FEditorModeTools LevelEditorModeTools;
	return LevelEditorModeTools;
}
