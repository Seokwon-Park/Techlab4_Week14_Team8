#pragma once

#include "Core/EngineString.h"
#include "Containers/Array.h"
#include "Math/Vector.h"

#include <functional>
#include <memory>

class AActor;
class UClass;
class UObject;

// Blueprint 노드 그래프 (UE의 EventGraph / Construction Script).
//
// 그래프는 노드(FBPNode), 핀(FBPPin), 선(FBPLink)으로 된 데이터다. .bp 파일의 "Graphs"에 JSON으로 들어간다.
// 실행은 컴파일하지 않고 그래프를 그대로 따라가며 해석한다 (인터프리터).
//   - 실행 핀(흰 화살표)을 따라 노드를 하나씩 실행한다. 노드가 "다음은 이 실행 핀"을 고른다 (Branch, Sequence).
//   - 데이터 핀은 필요할 때 거꾸로 따라가 값을 구한다. 순수 노드(Make Vector, + 등)는 물어볼 때마다 계산하고,
//     실행 노드의 출력(Event Tick의 Delta Seconds 등)은 그 노드가 실행될 때 저장해 둔 값을 쓴다.
//
// 노드 종류는 FBlueprintNodeLibrary에 이름(예: "PrintString")으로 등록된다. 파일에는 이 이름과
// 입력 핀 기본값만 저장하고, 핀 목록은 불러올 때 라이브러리 정의로 다시 만든다.
//
// BP 함수 (UE의 Function Graph): BP 하나가 자기 함수를 여러 개 가질 수 있다 (FBPFunction).
//   - 함수마다 자기 그래프가 있고, 그 안에 시작 노드(FunctionEntry)와 반환 노드(FunctionResult)가 있다.
//   - 입력(Inputs)은 시작 노드의 출력 핀, 출력(Outputs)은 반환 노드의 입력 핀이 된다.
//   - 다른 그래프에서는 "CallBPFunction"(Param = 함수 이름) 노드로 부른다. 순수 함수는 "CallBPPureFunction".
//   - 지역 변수(Locals)는 그 함수 그래프에서만 보이고, 함수를 부를 때마다 기본값으로 새로 만든다.
//     "GetLocalVar" / "SetLocalVar"(Param = 변수 이름) 노드로 읽고 쓴다.
// 이 노드들의 핀은 라이브러리만으로는 알 수 없다 (함수 시그니처가 BP마다 다르다). 그래서 핀을 만드는 곳에
// FBPGraphScope(어느 BP의 어느 함수 그래프인가)를 함께 넘긴다.

enum class EBPPinType : uint8
{
	Exec,
	Bool,
	Float,
	String,
	Vector,
	Object,   // 액터나 컴포넌트 참조
	Int,      // 정수 (int32). Int 출력은 Float 입력에 이을 수 있다 (자동 변환, UE와 같다). 반대는 Truncate/Round 노드로
};

struct FBPValue
{
	EBPPinType Type = EBPPinType::Float;
	bool Bool = false;
	float Float = 0.0f;
	int32 Int = 0;
	FString String;
	FVector Vector = FVector(0.0f, 0.0f, 0.0f);
	UObject* Object = nullptr;

	static FBPValue MakeBool(bool V) { FBPValue R; R.Type = EBPPinType::Bool; R.Bool = V; return R; }
	static FBPValue MakeFloat(float V) { FBPValue R; R.Type = EBPPinType::Float; R.Float = V; return R; }
	static FBPValue MakeInt(int32 V) { FBPValue R; R.Type = EBPPinType::Int; R.Int = V; return R; }
	static FBPValue MakeString(const FString& V) { FBPValue R; R.Type = EBPPinType::String; R.String = V; return R; }
	static FBPValue MakeVector(const FVector& V) { FBPValue R; R.Type = EBPPinType::Vector; R.Vector = V; return R; }
	static FBPValue MakeObject(UObject* V) { FBPValue R; R.Type = EBPPinType::Object; R.Object = V; return R; }
};

struct FBPPin
{
	int32 Id = 0;
	FString Name;
	EBPPinType Type = EBPPinType::Exec;
	bool bOutput = false;
	FBPValue Default;   // 연결되지 않은 입력 핀의 값 (노드 위에서 고친다)
};

struct FBPNode
{
	int32 Id = 0;
	FString Type;       // 라이브러리 이름 ("PrintString")
	FString Param;      // 노드별 추가 값. "GetComponent"면 컴포넌트 이름
	float X = 0.0f;
	float Y = 0.0f;
	TArray<FBPPin> Pins;

	const FBPPin* FindPin(const FString& Name, bool bOutput) const;
	FBPPin* FindPin(const FString& Name, bool bOutput);
};

struct FBPGraphSet;
struct FBPFunction;

// 노드 핀을 만들 때 보는 문맥: 이 그래프가 속한 BP 그래프 묶음과, 함수 그래프면 그 함수.
// 함수 호출 / 시작 / 반환 / 지역 변수 노드의 핀은 이것으로 정한다. 다른 노드는 보지 않는다.
struct FBPGraphScope
{
	const FBPGraphSet* Graphs = nullptr;
	const FBPFunction* Function = nullptr;
};

struct FBPLink
{
	int32 Id = 0;
	int32 FromPin = 0;   // 출력 핀
	int32 ToPin = 0;     // 입력 핀
};

struct FBPGraph
{
	FString Name;
	TArray<FBPNode> Nodes;
	TArray<FBPLink> Links;
	int32 NextId = 1;

	int32 NewId() { return NextId++; }

	FBPNode* FindNode(int32 Id);
	const FBPNode* FindNode(int32 Id) const;
	// 핀 Id로 핀과 그 노드를 찾는다.
	const FBPPin* FindPin(int32 PinId, const FBPNode** OutNode = nullptr) const;
	bool IsPinLinked(int32 PinId) const;

	// 라이브러리 정의대로 노드를 만들어 넣는다. 모르는 종류면 nullptr.
	FBPNode* AddNode(const FString& Type, float InX, float InY, const FString& Param = FString(), const FBPGraphScope& Scope = {});
	// 노드의 핀을 지금 정의대로 다시 만든다. 이름과 방향이 같은 핀은 Id와 기본값을 지킨다.
	// 정의를 찾지 못하면 false (노드는 그대로). 맞지 않게 된 선은 RemoveInvalidLinks로 지운다.
	bool ReconstructNode(FBPNode& Node, const FBPGraphScope& Scope);
	// 없어진 핀이나 타입이 맞지 않게 된 핀에 걸린 선을 지운다.
	void RemoveInvalidLinks();
	bool HasNodeOfType(const FString& Type) const;
	void RemoveNode(int32 NodeId);
	// 두 핀을 잇는다. 순서는 상관없다. 이을 수 없으면 false.
	// 타입이 같아야 하고, 예외로 Int 출력 -> Float 입력은 된다 (값을 읽을 때 float로 바꾼다).
	bool CanConnect(int32 PinA, int32 PinB, FString* OutReason = nullptr) const;
	bool Connect(int32 PinA, int32 PinB);
	void RemoveLink(int32 LinkId);
	// 출력 데이터 핀 / 입력 실행 핀은 여러 선을 가질 수 있고, 나머지는 하나만 갖는다.
	void BreakPinLinks(int32 PinId);
};

// 함수 입력·출력 / 지역 변수 하나. 타입은 Exec이 아닌 데이터 타입이다.
struct FBPVariable
{
	FString Name;
	EBPPinType Type = EBPPinType::Float;
	FBPValue Default;   // 입력: 호출 노드 핀의 처음 값, 지역 변수: 함수를 부를 때마다 처음 값. 출력은 쓰지 않는다.
};

// BP 함수 (UE의 Function Graph). 시그니처(입력·출력)와 지역 변수, 그리고 몸체 그래프.
struct FBPFunction
{
	int32 Id = 0;          // 에디터가 함수를 가리킬 때 쓰는 번호. 이름이 바뀌어도 그대로다 (파일에는 쓰지 않는다)
	FString Name;
	bool bPure = false;    // 실행 핀 없이 값만 내는 함수 (UE의 Pure 체크)
	TArray<FBPVariable> Inputs;
	TArray<FBPVariable> Outputs;
	TArray<FBPVariable> Locals;
	FBPGraph Graph;

	const FBPVariable* FindLocal(const FString& InName) const;
};

// BP 하나의 그래프 묶음
struct FBPGraphSet
{
	FBPGraph EventGraph;
	FBPGraph ConstructionScript;
	TArray<FBPFunction> Functions;
	int32 NextFunctionId = 1;

	FBPGraphSet();   // 기본 노드 (Event BeginPlay, Event Tick, Construction Script) 를 넣는다
	bool IsEmpty() const;

	FBPFunction* FindFunction(const FString& Name);
	const FBPFunction* FindFunction(const FString& Name) const;
	FBPFunction* FindFunctionById(int32 Id);
	const FBPFunction* FindFunctionById(int32 Id) const;
	// 이 그래프의 문맥. Graph가 함수 그래프면 그 함수도 담는다.
	FBPGraphScope GetScope(const FBPGraph& Graph) const;
	// 모든 그래프 (EventGraph, Construction Script, 함수 그래프들)
	TArray<FBPGraph*> GetAllGraphs();
	TArray<const FBPGraph*> GetAllGraphs() const;

	// ---- 함수 / 지역 변수 편집 (에디터의 My Blueprint, Details가 부른다) ----
	// 이름은 비었거나 겹치거나 고정 핀 이름("In", "Then")이면 실패하고 OutError에 이유를 쓴다.
	// 시그니처가 바뀌면 그 함수를 쓰는 노드(호출 / 시작 / 반환 / 지역 변수)의 핀을 다시 만든다.

	// 새 함수를 만든다 (시작 노드 하나). 이름이 겹치면 "NewFunction_1"처럼 번호를 붙인다.
	FBPFunction& AddFunction(const FString& BaseName = "NewFunction");
	// 함수와 그 함수를 부르는 노드를 모두 지운다.
	void RemoveFunction(int32 FunctionId);
	bool RenameFunction(int32 FunctionId, const FString& NewName, FString* OutError = nullptr);
	void SetFunctionPure(int32 FunctionId, bool bPure);
	// 입력/출력을 더한다. 출력을 처음 더하면 반환 노드도 놓는다.
	void AddFunctionParam(int32 FunctionId, bool bOutput);
	void RemoveFunctionParam(int32 FunctionId, bool bOutput, int32 Index);
	bool RenameFunctionParam(int32 FunctionId, bool bOutput, int32 Index, const FString& NewName, FString* OutError = nullptr);
	void SetFunctionParamType(int32 FunctionId, bool bOutput, int32 Index, EBPPinType Type);

	// 지역 변수. 지우면 그 변수의 Get/Set 노드도 지운다.
	void AddLocalVariable(int32 FunctionId, const FString& BaseName = "NewVar");
	void RemoveLocalVariable(int32 FunctionId, int32 Index);
	bool RenameLocalVariable(int32 FunctionId, int32 Index, const FString& NewName, FString* OutError = nullptr);
	void SetLocalVariableType(int32 FunctionId, int32 Index, EBPPinType Type);

	// 그 함수를 부르는 노드 수 (지우기 전에 알린다)
	int32 CountFunctionCalls(const FString& Name) const;

	// 함수와 관련된 노드(호출 / 시작 / 반환 / 지역 변수)의 핀을 모두 지금 시그니처대로 다시 만들고,
	// 맞지 않게 된 선을 지운다.
	void RefreshFunctionNodes();
};

// 핀 타입 이름 ("Float", "Vector" ...). Details의 타입 고르기와 로그에 쓴다.
const char* BPPinTypeName(EBPPinType Type);

// 이 노드 종류가 BP 함수 / 지역 변수 노드인가 (핀이 FBPGraphScope에 달렸다)
bool IsBPFunctionCallNode(const FString& Type);   // CallBPFunction, CallBPPureFunction
bool IsBPLocalVariableNode(const FString& Type);  // GetLocalVar, SetLocalVar

namespace FBlueprintGraphSerializer
{
	// FBPGraphSet <-> JSON 문자열. 읽을 때 모르는 노드 종류는 건너뛰고 로그를 남긴다.
	FString ToJson(const FBPGraphSet& Graphs);
	bool FromJson(const FString& Json, FBPGraphSet& OutGraphs);
}

// ---------------- 노드 라이브러리 ----------------

class FBlueprintExecContext;

struct FBPPinDef
{
	FString Name;
	EBPPinType Type;
	bool bOutput;
	FBPValue Default;
};

enum class EBPNodeKind : uint8
{
	Event,      // 실행이 시작되는 곳 (출력 실행 핀 하나)
	Function,   // 실행 핀이 있는 노드
	Pure,       // 실행 핀 없이 값만 내는 노드
};

struct FBPNodeDef
{
	FString Type;
	FString Title;
	FString Category;
	FString Tooltip;
	EBPNodeKind Kind = EBPNodeKind::Function;
	TArray<FBPPinDef> Pins;
	bool bConstructionScriptOnly = false;   // Construction Script 그래프에만 놓을 수 있다
	bool bEventGraphOnly = false;            // EventGraph에만 놓을 수 있다 (이벤트, Delay)
	bool bFunctionGraphOnly = false;         // 함수 그래프에만 놓을 수 있다 (Return Node, 지역 변수)
	bool bHiddenInMenu = false;              // 노드 메뉴의 카테고리 목록에 나오지 않는다 (따로 만든 항목으로 놓는다)
	bool bUnique = false;                    // 그래프에 하나만 (이벤트)

	// Function/Event: 실행한다. 다음 실행 핀은 Ctx.Continue로 고른다.
	std::function<void(FBlueprintExecContext&, const FBPNode&)> Execute;
	// Pure: 출력 핀 하나의 값을 낸다.
	std::function<FBPValue(FBlueprintExecContext&, const FBPNode&, const FBPPin&)> Evaluate;
};

// C++ UFUNCTION(BlueprintCallable / BlueprintPure)을 부르는 노드.
// 노드 종류는 "CallFunction"(실행 핀 있음) 또는 "CallPureFunction"(값만)이고, Param에 "클래스::함수" 이름을 둔다.
// 핀은 FFunction의 인자 타입·이름으로 만든다: Target(비우면 self) + 인자들 + Return Value.
struct FBPCallableFunction
{
	UClass* Class = nullptr;
	const struct FFunction* Function = nullptr;
	FString Type;    // "CallFunction" / "CallPureFunction"
	FString Param;   // "ACharacter::Jump"
};

namespace FBlueprintNodeLibrary
{
	const FBPNodeDef* Find(const FString& Type);
	const TArray<const FBPNodeDef*>& GetAll();
	// 이 노드의 핀 정의. 보통은 정의(FBPNodeDef::Pins) 그대로이고, 함수 호출 노드는 그 함수를 보고 만든다.
	// 모르는 종류이거나 함수를 찾지 못하면 false.
	// BP 함수 / 지역 변수 노드는 Scope로 시그니처를 찾는다.
	bool GetPinDefs(const FString& Type, const FString& Param, TArray<FBPPinDef>& OutPins, const FBPGraphScope& Scope = {});
	// 노드 제목. "GetComponent"는 컴포넌트 이름, 함수 호출은 "Add Movement Input"처럼 띄어 쓴 함수 이름이다.
	FString GetTitle(const FBPNode& Node);
	// 제목 아래 작은 글씨 ("Target is Character"). 없으면 빈 문자열.
	FString GetSubtitle(const FBPNode& Node);
	// 노드로 부를 수 있는 모든 UFUNCTION (BlueprintCallable / BlueprintPure). 클래스마다 자기가 선언한 것만 넣는다.
	void GetCallableFunctions(TArray<FBPCallableFunction>& OutFunctions);
	// "AddMovementInput" -> "Add Movement Input", "ACharacter" -> "Character"
	FString ToDisplayName(const FString& Name, bool bStripClassPrefix = false);
}

// ---------------- 실행 ----------------

class FBlueprintExecContext
{
public:
	struct FStoredOutput { int32 PinId; FBPValue Value; };

	// Owner는 Graph가 들어 있는 묶음이다. Delay가 나중에 이어서 실행할 때까지 그래프를 살려 둔다.
	FBlueprintExecContext(AActor* InSelf, const FBPGraph& InGraph, std::shared_ptr<const FBPGraphSet> InOwner)
		: Self(InSelf), Graph(InGraph), Owner(std::move(InOwner)) {}

	AActor* GetSelf() const { return Self; }
	const FBPGraph& GetGraph() const { return Graph; }

	// 입력 핀 값: 선이 있으면 따라가서 구하고, 없으면 핀 기본값
	FBPValue GetInput(const FBPNode& Node, const FString& PinName);
	float GetFloat(const FBPNode& Node, const FString& PinName) { return GetInput(Node, PinName).Float; }
	bool GetBool(const FBPNode& Node, const FString& PinName) { return GetInput(Node, PinName).Bool; }
	int32 GetInt(const FBPNode& Node, const FString& PinName) { return GetInput(Node, PinName).Int; }
	FVector GetVector(const FBPNode& Node, const FString& PinName) { return GetInput(Node, PinName).Vector; }
	FString GetString(const FBPNode& Node, const FString& PinName) { return GetInput(Node, PinName).String; }
	UObject* GetObject(const FBPNode& Node, const FString& PinName) { return GetInput(Node, PinName).Object; }

	// 실행 노드가 출력 핀 값을 정한다 (Event Tick의 Delta Seconds 등)
	void SetOutput(const FBPNode& Node, const FString& PinName, const FBPValue& Value);
	// 출력 실행 핀에 이어진 노드를 실행한다
	void Continue(const FBPNode& Node, const FString& ExecPinName);

	// ---- BP 함수 ----
	// 이 BP의 함수를 부른다. Args는 Inputs 순서, OutReturns는 Outputs 순서로 채운다.
	// 함수는 새 문맥(지역 변수를 새로 만든다)에서 실행한다. 함수 안에서 실행이 멈추면(Destroy Self 등) 이 문맥도 멈춘다.
	bool CallFunction(const FString& Name, const TArray<FBPValue>& Args, TArray<FBPValue>& OutReturns);
	// 함수 문맥에서 지역 변수를 읽고 쓴다. 없으면 기본값 / false.
	FBPValue GetLocal(const FString& Name) const;
	bool SetLocal(const FString& Name, const FBPValue& Value);
	// Return Node: 반환 값을 남기고 함수 실행을 끝낸다.
	void Return(const TArray<FBPValue>& Values);
	const FBPFunction* GetFunction() const { return Function; }
	const FBPGraphSet* GetOwner() const { return Owner.get(); }

	// Delay: Seconds 뒤에 이 노드의 ExecPinName부터 이어서 실행한다
	void ScheduleDelay(const FBPNode& Node, const FString& ExecPinName, float Seconds);

	void ExecuteNode(const FBPNode& Node);
	// 실행을 멈췄다: 무한 루프 같은 문제가 생겼거나, Destroy Actor로 자기 자신을 지웠거나,
	// 함수 안에서 Return Node에 닿았다 (그 뒤로는 그 함수에서 아무것도 실행하지 않는다).
	bool HasFailed() const { return bFailed || bReturned; }
	void Halt();

	TArray<FStoredOutput> Outputs;

private:
	AActor* Self = nullptr;
	const FBPGraph& Graph;
	std::shared_ptr<const FBPGraphSet> Owner;
	int32 Depth = 0;
	int32 Steps = 0;
	bool bFailed = false;

	// 함수 문맥일 때: 그 함수, 지역 변수 값, Return Node가 남긴 값
	struct FLocalValue { FString Name; FBPValue Value; };
	const FBPFunction* Function = nullptr;
	TArray<FLocalValue> Locals;
	TArray<FBPValue> ReturnValues;
	bool bReturned = false;
};

// 액터에 BP 그래프를 붙여 실행한다. AActor와 UWorld가 부른다.
namespace FBlueprintGraphRuntime
{
	// 스폰할 때 (BP 기본값을 덮어쓴 직후). 부모 BP부터 Construction Script를 실행한다.
	// Blueprint 에디터 미리보기 월드에서는 실행하지 않는다 (그 액터의 상태가 그대로 BP 기본값으로 저장되기 때문이다).
	void RunConstructionScript(AActor* Actor);

	// 게임 월드에서 이벤트를 부른다. 이 액터의 클래스(또는 가장 가까운 부모 BP)의 EventGraph에 그 이벤트가 있을 때만 실행한다.
	void OnBeginPlay(AActor* Actor);
	void OnTick(AActor* Actor, float DeltaSeconds);
	void OnEndPlay(AActor* Actor);
	void OnActorBeginOverlap(AActor* Actor, AActor* OtherActor);
	void OnActorEndOverlap(AActor* Actor, AActor* OtherActor);

	// 이 클래스의 그래프에 Tick이나 Delay가 있어 매 프레임 불러야 하는지
	bool NeedsTick(const UClass* Class);

	// Class 또는 가장 가까운 부모 BP 중 이 종류의 이벤트 노드를 가진 그래프 묶음. 없으면 nullptr.
	std::shared_ptr<const FBPGraphSet> FindEventOwner(const UClass* Class, const FString& EventType);
}
