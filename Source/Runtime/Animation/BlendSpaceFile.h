#pragma once

#include "Core/EngineString.h"

#include <filesystem>

class UBlendSpace1D;
class UBlendSpace2D;

namespace BlendSpaceFile
{
    bool Read(const std::filesystem::path& Path, UBlendSpace1D& BlendSpace, FString& OutError);
    bool Write(const std::filesystem::path& Path, UBlendSpace1D& BlendSpace, FString& OutError);
    bool IsBlendSpacePath(const FString& Path);

    // BlendSpace 2D (.blendspace2d). 형식은 1D와 같은 JSON 아카이브이고 축 설정이 더 있다.
    bool Read(const std::filesystem::path& Path, UBlendSpace2D& BlendSpace, FString& OutError);
    bool Write(const std::filesystem::path& Path, UBlendSpace2D& BlendSpace, FString& OutError);
    bool IsBlendSpace2DPath(const FString& Path);

    // Aim Offset (.aimoffset). UBlendSpace2D를 상속하므로 위의 2D Read/Write를 그대로 쓴다.
    bool IsAimOffsetPath(const FString& Path);
}