#pragma once

#include <functional>

#include "Containers/Array.h"
#include "Core/EngineString.h"
#include "Core/Types.h"

enum class EEditorDialogType : uint8
{
	Info,
	Question,
	Warning,
	Error
};

// 저장 확인 창의 한 줄 (저장하지 않은 에셋 하나)
struct FUnsavedAssetItem
{
	FString Name;      // 목록에 보이는 이름
	FString TypeName;  // 에셋 종류
	FString Path;      // 마우스를 올리면 보이는 전체 경로
	// 저장에 성공하면 true. 실패하면 확인 창이 닫히지 않고 이 줄만 남는다
	std::function<bool()> Save;
	// 저장하지 않기로 했을 때 메모리의 편집을 되돌린다. 없어도 된다
	std::function<void()> Discard;
	bool bSelected = true;
	bool bSaveFailed = false;
};

// 에디터가 띄우는 확인·알림 창. Win32 MessageBox 대신 ImGui 모달로 그린다 (UE의 FMessageDialog, Save Content 창 자리).
// MessageBox와 달리 부른 자리에서 멈추지 않는다. 요청만 쌓고 결과는 콜백으로 받는다.
// 콜백은 UI를 다 그린 뒤(ProcessResults)에 불리므로 에셋을 다시 읽거나 탭을 지워도 된다.
namespace EditorDialogs
{
	// OK 버튼 하나짜리 알림
	void ShowMessage(EEditorDialogType Type, const FString& Title, const FString& Message);

	// 확인 / 취소. 취소하면 아무 일도 일어나지 않는다
	void ShowConfirm(EEditorDialogType Type, const FString& Title, const FString& Message,
		const FString& ConfirmLabel, std::function<void()> OnConfirm);

	// 목록에서 하나를 고르고 확인 / 취소. OnConfirm은 고른 번호를 받는다
	void ShowChoice(const FString& Title, const FString& Message, TArray<FString> Choices,
		const FString& ConfirmLabel, std::function<void(int32)> OnConfirm);

	// 저장 / 저장 안 함 / 취소. 취소가 아니고 저장도 모두 성공했을 때만 OnProceed를 부른다.
	// bOnMainWindow면 떼어 낸 탭 창이 아니라 메인 창 가운데에 띄운다
	void ShowUnsavedAssets(const FString& Title, const FString& Message, TArray<FUnsavedAssetItem> Items,
		std::function<void()> OnProceed, bool bOnMainWindow);

	// 창이 떠 있거나 뜨기를 기다린다. 그동안 에디터 단축키를 막을 때 쓴다
	bool IsOpen();

	// 매 프레임 다른 UI를 다 그린 뒤, 어떤 창에도 들어가지 않은 상태에서 부른다
	void Draw();
	// ImGui 프레임이 끝난 뒤 부른다. 이번 프레임에 누른 버튼을 처리한다
	void ProcessResults();
	// 에디터 종료 때 남은 창과 콜백을 버린다
	void Clear();
}
