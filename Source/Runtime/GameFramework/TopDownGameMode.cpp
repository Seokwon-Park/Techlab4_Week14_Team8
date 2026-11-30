#include "EnginePCH.h"
#include "GameFramework/TopDownGameMode.h"

ATopDownGameMode::ATopDownGameMode()
{
	PlayerControllerClass = "ATopDownPlayerController";
	DefaultPawnClass = "AMyCharacter";
}