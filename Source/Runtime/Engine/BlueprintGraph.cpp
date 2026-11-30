#include "EnginePCH.h"
#include "Engine/BlueprintGraph.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>
#include <unordered_map>
#include <vector>

#include "Components/ActorComponent.h"
#include "Components/SceneComponent.h"
#include "Core/EngineLog.h"
#include "Engine/Blueprint.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Json/Dom/JsonObject.h"
#include "Math/Rotator.h"
#include "UObject/Class.h"
#include "UObject/Function.h"
#include "UObject/UObjectHash.h"

#include <cctype>
#include <variant>

// ---------------- 그래프 데이터 ----------------

const FBPPin* FBPNode::FindPin(const FString& Name, bool bOutput) const
{
	for (const FBPPin& Pin : Pins)
		if (Pin.bOutput == bOutput && Pin.Name == Name)
			return &Pin;
	return nullptr;
}

FBPPin* FBPNode::FindPin(const FString& Name, bool bOutput)
{
	for (FBPPin& Pin : Pins)
		if (Pin.bOutput == bOutput && Pin.Name == Name)
			return &Pin;
	return nullptr;
}

FBPNode* FBPGraph::FindNode(int32 Id)
{
	for (FBPNode& Node : Nodes)
		if (Node.Id == Id)
			return &Node;
	return nullptr;
}

const FBPNode* FBPGraph::FindNode(int32 Id) const
{
	for (const FBPNode& Node : Nodes)
		if (Node.Id == Id)
			return &Node;
	return nullptr;
}

const FBPPin* FBPGraph::FindPin(int32 PinId, const FBPNode** OutNode) const
{
	for (const FBPNode& Node : Nodes)
		for (const FBPPin& Pin : Node.Pins)
			if (Pin.Id == PinId)
			{
				if (OutNode) *OutNode = &Node;
				return &Pin;
			}
	return nullptr;
}

bool FBPGraph::IsPinLinked(int32 PinId) const
{
	for (const FBPLink& Link : Links)
		if (Link.FromPin == PinId || Link.ToPin == PinId)
			return true;
	return false;
}

bool FBPGraph::HasNodeOfType(const FString& Type) const
{
	for (const FBPNode& Node : Nodes)
		if (Node.Type == Type)
			return true;
	return false;
}

bool FBPGraph::ReconstructNode(FBPNode& Node, const FBPGraphScope& Scope)
{
	TArray<FBPPinDef> PinDefs;
	if (!FBlueprintNodeLibrary::GetPinDefs(Node.Type, Node.Param, PinDefs, Scope))
		return false;
	const TArray<FBPPin> OldPins = Node.Pins;
	Node.Pins.Empty();
	for (const FBPPinDef& PinDef : PinDefs)
	{
		FBPPin Pin;
		Pin.Id = 0;
		Pin.Name = PinDef.Name;
		Pin.Type = PinDef.Type;
		Pin.bOutput = PinDef.bOutput;
		Pin.Default = PinDef.Default;
		Pin.Default.Type = PinDef.Type;
		// 이름과 방향이 같은 옛 핀의 Id를 지킨다 (이어진 선이 그대로 남는다). 타입이 같으면 고친 기본값도 지킨다.
		for (const FBPPin& Old : OldPins)
		{
			if (Old.Name != Pin.Name || Old.bOutput != Pin.bOutput)
				continue;
			Pin.Id = Old.Id;
			if (Old.Type == Pin.Type)
				Pin.Default = Old.Default;
			break;
		}
		if (Pin.Id == 0)
			Pin.Id = NewId();
		Node.Pins.Add(Pin);
	}
	return true;
}

void FBPGraph::RemoveInvalidLinks()
{
	for (int32 Index = Links.Num() - 1; Index >= 0; --Index)
		if (!CanConnect(Links[Index].FromPin, Links[Index].ToPin))
			Links.RemoveAt(Index);
}

FBPNode* FBPGraph::AddNode(const FString& Type, float InX, float InY, const FString& Param, const FBPGraphScope& Scope)
{
	TArray<FBPPinDef> PinDefs;
	if (!FBlueprintNodeLibrary::GetPinDefs(Type, Param, PinDefs, Scope))
		return nullptr;
	FBPNode Node;
	Node.Id = NewId();
	Node.Type = Type;
	Node.Param = Param;
	Node.X = InX;
	Node.Y = InY;
	for (const FBPPinDef& PinDef : PinDefs)
	{
		FBPPin Pin;
		Pin.Id = NewId();
		Pin.Name = PinDef.Name;
		Pin.Type = PinDef.Type;
		Pin.bOutput = PinDef.bOutput;
		Pin.Default = PinDef.Default;
		Pin.Default.Type = PinDef.Type;
		Node.Pins.Add(Pin);
	}
	Nodes.Add(std::move(Node));
	return &Nodes.Last();
}

void FBPGraph::RemoveNode(int32 NodeId)
{
	const FBPNode* Node = FindNode(NodeId);
	if (!Node)
		return;
	for (const FBPPin& Pin : Node->Pins)
		BreakPinLinks(Pin.Id);
	for (int32 Index = Nodes.Num() - 1; Index >= 0; --Index)
		if (Nodes[Index].Id == NodeId)
			Nodes.RemoveAt(Index);
}

bool IsImplicitConversion(const FBPPin& From, const FBPPin& To)
{
	return From.Type == EBPPinType::Int && To.Type == EBPPinType::Float;
}

bool FBPGraph::CanConnect(int32 PinA, int32 PinB, FString* OutReason) const
{
	auto Fail = [OutReason](const char* Reason) { if (OutReason) *OutReason = Reason; return false; };
	const FBPNode* NodeA = nullptr;
	const FBPNode* NodeB = nullptr;
	const FBPPin* A = FindPin(PinA, &NodeA);
	const FBPPin* B = FindPin(PinB, &NodeB);
	if (!A || !B)
		return Fail("Unknown pin");
	if (NodeA == NodeB)
		return Fail("Both pins are on the same node");
	if (A->bOutput == B->bOutput)
		return Fail(A->bOutput ? "Both pins are outputs" : "Both pins are inputs");
	if (A->Type != B->Type && !IsImplicitConversion(A->bOutput ? *A : *B, A->bOutput ? *B : *A))
		return Fail("Pin types do not match");
	return true;
}

bool FBPGraph::Connect(int32 PinA, int32 PinB)
{
	if (!CanConnect(PinA, PinB))
		return false;
	const FBPPin* A = FindPin(PinA);
	const int32 From = A->bOutput ? PinA : PinB;
	const int32 To = A->bOutput ? PinB : PinA;
	const FBPPin* FromPin = FindPin(From);

	// 데이터 입력 핀은 값 하나만 받고, 실행 출력 핀은 다음 노드 하나만 가리킨다 (UE와 같다).
	for (int32 Index = Links.Num() - 1; Index >= 0; --Index)
	{
		const FBPLink& Link = Links[Index];
		if (Link.FromPin == From && Link.ToPin == To)
			return true;
		if ((FromPin->Type != EBPPinType::Exec && Link.ToPin == To) ||
			(FromPin->Type == EBPPinType::Exec && Link.FromPin == From))
			Links.RemoveAt(Index);
	}
	Links.Add(FBPLink{ NewId(), From, To });
	return true;
}

void FBPGraph::RemoveLink(int32 LinkId)
{
	for (int32 Index = Links.Num() - 1; Index >= 0; --Index)
		if (Links[Index].Id == LinkId)
			Links.RemoveAt(Index);
}

void FBPGraph::BreakPinLinks(int32 PinId)
{
	for (int32 Index = Links.Num() - 1; Index >= 0; --Index)
		if (Links[Index].FromPin == PinId || Links[Index].ToPin == PinId)
			Links.RemoveAt(Index);
}

FBPGraphSet::FBPGraphSet()
{
	EventGraph.Name = "EventGraph";
	ConstructionScript.Name = "Construction Script";
	// UE의 새 BP처럼 자주 쓰는 이벤트를 미리 놓는다.
	EventGraph.AddNode("EventBeginPlay", 0.0f, 0.0f);
	EventGraph.AddNode("EventActorBeginOverlap", 0.0f, 160.0f);
	EventGraph.AddNode("EventTick", 0.0f, 320.0f);
	ConstructionScript.AddNode("ConstructionScript", 0.0f, 0.0f);
}

bool FBPGraphSet::IsEmpty() const
{
	return EventGraph.Links.IsEmpty() && ConstructionScript.Links.IsEmpty() && Functions.IsEmpty();
}

// ---------------- BP 함수 / 지역 변수 ----------------

const char* BPPinTypeName(EBPPinType Type)
{
	switch (Type)
	{
	case EBPPinType::Exec:   return "Exec";
	case EBPPinType::Bool:   return "Boolean";
	case EBPPinType::Float:  return "Float";
	case EBPPinType::String: return "String";
	case EBPPinType::Vector: return "Vector";
	case EBPPinType::Object: return "Object";
	case EBPPinType::Int:    return "Integer";
	}
	return "Float";
}

bool IsBPFunctionCallNode(const FString& Type) { return Type == "CallBPFunction" || Type == "CallBPPureFunction"; }
bool IsBPLocalVariableNode(const FString& Type) { return Type == "GetLocalVar" || Type == "SetLocalVar"; }

namespace
{
	bool IsFunctionScopedNode(const FString& Type)
	{
		return IsBPFunctionCallNode(Type) || IsBPLocalVariableNode(Type) || Type == "FunctionEntry" || Type == "FunctionResult";
	}

	FBPValue TypedDefault(EBPPinType Type) { FBPValue V; V.Type = Type; return V; }

	// 이름 검사: 비지 않았고, 실행 핀 이름("In", "Then")과 겹치지 않는다.
	bool CheckName(const FString& Name, FString* OutError)
	{
		if (Name.empty())
		{
			if (OutError) *OutError = "Name is empty";
			return false;
		}
		if (Name == "In" || Name == "Then")
		{
			if (OutError) *OutError = "'" + Name + "' is reserved for execution pins";
			return false;
		}
		return true;
	}

	bool HasVariableNamed(const TArray<FBPVariable>& List, const FString& Name, int32 IgnoreIndex = INDEX_NONE)
	{
		for (int32 Index = 0; Index < List.Num(); ++Index)
			if (Index != IgnoreIndex && List[Index].Name == Name)
				return true;
		return false;
	}

	// "NewVar", "NewVar_1", "NewVar_2" ... 중 처음 비는 이름
	template <typename TIsTaken>
	FString MakeUniqueName(const FString& Base, TIsTaken IsTaken)
	{
		if (!IsTaken(Base))
			return Base;
		for (int32 Suffix = 1;; ++Suffix)
		{
			const FString Candidate = Base + "_" + std::to_string(Suffix);
			if (!IsTaken(Candidate))
				return Candidate;
		}
	}

	// 노드에서 이름이 OldName이고 방향이 bOutput인 핀의 이름을 바꾼다 (Id는 그대로라 선이 남는다).
	void RenamePins(FBPNode& Node, const FString& OldName, const FString& NewName, bool bOutput)
	{
		for (FBPPin& Pin : Node.Pins)
			if (Pin.bOutput == bOutput && Pin.Name == OldName && Pin.Type != EBPPinType::Exec)
				Pin.Name = NewName;
	}

	void RemoveNodesIf(FBPGraph& Graph, const std::function<bool(const FBPNode&)>& Predicate)
	{
		TArray<int32> Ids;
		for (const FBPNode& Node : Graph.Nodes)
			if (Predicate(Node))
				Ids.Add(Node.Id);
		for (int32 Id : Ids)
			Graph.RemoveNode(Id);
	}
}

const FBPVariable* FBPFunction::FindLocal(const FString& InName) const
{
	for (const FBPVariable& Var : Locals)
		if (Var.Name == InName)
			return &Var;
	return nullptr;
}

FBPFunction* FBPGraphSet::FindFunction(const FString& Name)
{
	for (FBPFunction& Function : Functions)
		if (Function.Name == Name)
			return &Function;
	return nullptr;
}

const FBPFunction* FBPGraphSet::FindFunction(const FString& Name) const
{
	for (const FBPFunction& Function : Functions)
		if (Function.Name == Name)
			return &Function;
	return nullptr;
}

FBPFunction* FBPGraphSet::FindFunctionById(int32 Id)
{
	for (FBPFunction& Function : Functions)
		if (Function.Id == Id)
			return &Function;
	return nullptr;
}

const FBPFunction* FBPGraphSet::FindFunctionById(int32 Id) const
{
	for (const FBPFunction& Function : Functions)
		if (Function.Id == Id)
			return &Function;
	return nullptr;
}

FBPGraphScope FBPGraphSet::GetScope(const FBPGraph& Graph) const
{
	FBPGraphScope Scope;
	Scope.Graphs = this;
	for (const FBPFunction& Function : Functions)
		if (&Function.Graph == &Graph)
			Scope.Function = &Function;
	return Scope;
}

TArray<FBPGraph*> FBPGraphSet::GetAllGraphs()
{
	TArray<FBPGraph*> Result;
	Result.Add(&EventGraph);
	Result.Add(&ConstructionScript);
	for (FBPFunction& Function : Functions)
		Result.Add(&Function.Graph);
	return Result;
}

TArray<const FBPGraph*> FBPGraphSet::GetAllGraphs() const
{
	TArray<const FBPGraph*> Result;
	Result.Add(&EventGraph);
	Result.Add(&ConstructionScript);
	for (const FBPFunction& Function : Functions)
		Result.Add(&Function.Graph);
	return Result;
}

FBPFunction& FBPGraphSet::AddFunction(const FString& BaseName)
{
	FBPFunction Function;
	Function.Id = NextFunctionId++;
	Function.Name = MakeUniqueName(BaseName.empty() ? FString("NewFunction") : BaseName,
		[this](const FString& Name) { return FindFunction(Name) != nullptr; });
	Function.Graph.Name = Function.Name;
	Functions.Add(std::move(Function));
	FBPFunction& Added = Functions.Last();
	Added.Graph.AddNode("FunctionEntry", 0.0f, 0.0f, Added.Name, GetScope(Added.Graph));
	return Added;
}

void FBPGraphSet::RemoveFunction(int32 FunctionId)
{
	const FBPFunction* Function = FindFunctionById(FunctionId);
	if (!Function)
		return;
	const FString Name = Function->Name;
	// 이 함수를 부르는 노드는 핀을 정할 수 없게 되므로 함께 지운다.
	for (FBPGraph* Graph : GetAllGraphs())
		RemoveNodesIf(*Graph, [&Name](const FBPNode& Node) { return IsBPFunctionCallNode(Node.Type) && Node.Param == Name; });
	for (int32 Index = Functions.Num() - 1; Index >= 0; --Index)
		if (Functions[Index].Id == FunctionId)
			Functions.RemoveAt(Index);
}

bool FBPGraphSet::RenameFunction(int32 FunctionId, const FString& NewName, FString* OutError)
{
	FBPFunction* Function = FindFunctionById(FunctionId);
	if (!Function || !CheckName(NewName, OutError))
		return false;
	if (Function->Name == NewName)
		return true;
	if (FindFunction(NewName))
	{
		if (OutError) *OutError = "A function named '" + NewName + "' already exists";
		return false;
	}
	const FString OldName = Function->Name;
	for (FBPGraph* Graph : GetAllGraphs())
		for (FBPNode& Node : Graph->Nodes)
			if (IsBPFunctionCallNode(Node.Type) && Node.Param == OldName)
				Node.Param = NewName;
	Function->Name = NewName;
	Function->Graph.Name = NewName;
	for (FBPNode& Node : Function->Graph.Nodes)
		if (Node.Type == "FunctionEntry")
			Node.Param = NewName;
	return true;
}

void FBPGraphSet::SetFunctionPure(int32 FunctionId, bool bPure)
{
	FBPFunction* Function = FindFunctionById(FunctionId);
	if (!Function || Function->bPure == bPure)
		return;
	Function->bPure = bPure;
	// 호출 노드 종류를 바꾸고 핀(실행 핀 유무)을 다시 만든다. 실행 핀에 걸린 선은 사라진다.
	for (FBPGraph* Graph : GetAllGraphs())
		for (FBPNode& Node : Graph->Nodes)
			if (IsBPFunctionCallNode(Node.Type) && Node.Param == Function->Name)
				Node.Type = bPure ? "CallBPPureFunction" : "CallBPFunction";
	RefreshFunctionNodes();
}

void FBPGraphSet::AddFunctionParam(int32 FunctionId, bool bOutput)
{
	FBPFunction* Function = FindFunctionById(FunctionId);
	if (!Function)
		return;
	TArray<FBPVariable>& List = bOutput ? Function->Outputs : Function->Inputs;
	FBPVariable Param;
	Param.Name = MakeUniqueName(bOutput ? "ReturnValue" : "NewParam", [&List](const FString& Name) { return HasVariableNamed(List, Name); });
	Param.Type = EBPPinType::Float;
	Param.Default = TypedDefault(Param.Type);
	List.Add(Param);

	// UE처럼 출력을 처음 만들면 반환 노드를 놓고 시작 노드에 잇는다.
	if (bOutput && !Function->Graph.HasNodeOfType("FunctionResult"))
	{
		FBPNode* Entry = nullptr;
		for (FBPNode& Node : Function->Graph.Nodes)
			if (Node.Type == "FunctionEntry")
				Entry = &Node;
		const float X = Entry ? Entry->X + 400.0f : 400.0f;
		const float Y = Entry ? Entry->Y : 0.0f;
		const int32 EntryId = Entry ? Entry->Id : 0;
		if (FBPNode* Result = Function->Graph.AddNode("FunctionResult", X, Y, FString(), GetScope(Function->Graph)))
		{
			const int32 ResultIn = Result->FindPin("In", false)->Id;
			const FBPNode* EntryNode = Function->Graph.FindNode(EntryId);
			const FBPPin* EntryThen = EntryNode ? EntryNode->FindPin("Then", true) : nullptr;
			if (EntryThen && !Function->Graph.IsPinLinked(EntryThen->Id))
				Function->Graph.Connect(EntryThen->Id, ResultIn);
		}
	}
	RefreshFunctionNodes();
}

void FBPGraphSet::RemoveFunctionParam(int32 FunctionId, bool bOutput, int32 Index)
{
	FBPFunction* Function = FindFunctionById(FunctionId);
	if (!Function)
		return;
	TArray<FBPVariable>& List = bOutput ? Function->Outputs : Function->Inputs;
	if (Index < 0 || Index >= List.Num())
		return;
	List.RemoveAt(Index);
	RefreshFunctionNodes();
}

bool FBPGraphSet::RenameFunctionParam(int32 FunctionId, bool bOutput, int32 Index, const FString& NewName, FString* OutError)
{
	FBPFunction* Function = FindFunctionById(FunctionId);
	if (!Function || !CheckName(NewName, OutError))
		return false;
	TArray<FBPVariable>& List = bOutput ? Function->Outputs : Function->Inputs;
	if (Index < 0 || Index >= List.Num())
		return false;
	if (List[Index].Name == NewName)
		return true;
	if (HasVariableNamed(List, NewName, Index))
	{
		if (OutError) *OutError = "A parameter named '" + NewName + "' already exists";
		return false;
	}
	const FString OldName = List[Index].Name;
	// 핀 이름을 먼저 바꿔 두면 다시 만들 때 Id가 이어져 선이 끊기지 않는다.
	//   입력: 시작 노드의 출력 핀, 호출 노드의 입력 핀 / 출력: 반환 노드의 입력 핀, 호출 노드의 출력 핀
	for (FBPNode& Node : Function->Graph.Nodes)
	{
		if (!bOutput && Node.Type == "FunctionEntry")
			RenamePins(Node, OldName, NewName, true);
		if (bOutput && Node.Type == "FunctionResult")
			RenamePins(Node, OldName, NewName, false);
	}
	for (FBPGraph* Graph : GetAllGraphs())
		for (FBPNode& Node : Graph->Nodes)
			if (IsBPFunctionCallNode(Node.Type) && Node.Param == Function->Name)
				RenamePins(Node, OldName, NewName, bOutput);
	List[Index].Name = NewName;
	RefreshFunctionNodes();
	return true;
}

void FBPGraphSet::SetFunctionParamType(int32 FunctionId, bool bOutput, int32 Index, EBPPinType Type)
{
	FBPFunction* Function = FindFunctionById(FunctionId);
	if (!Function || Type == EBPPinType::Exec)
		return;
	TArray<FBPVariable>& List = bOutput ? Function->Outputs : Function->Inputs;
	if (Index < 0 || Index >= List.Num() || List[Index].Type == Type)
		return;
	List[Index].Type = Type;
	List[Index].Default = TypedDefault(Type);
	RefreshFunctionNodes();   // 타입이 달라진 핀의 선은 RemoveInvalidLinks가 지운다
}

void FBPGraphSet::AddLocalVariable(int32 FunctionId, const FString& BaseName)
{
	FBPFunction* Function = FindFunctionById(FunctionId);
	if (!Function)
		return;
	FBPVariable Var;
	Var.Name = MakeUniqueName(BaseName.empty() ? FString("NewVar") : BaseName,
		[Function](const FString& Name) { return HasVariableNamed(Function->Locals, Name); });
	Var.Type = EBPPinType::Float;
	Var.Default = TypedDefault(Var.Type);
	Function->Locals.Add(Var);
}

void FBPGraphSet::RemoveLocalVariable(int32 FunctionId, int32 Index)
{
	FBPFunction* Function = FindFunctionById(FunctionId);
	if (!Function || Index < 0 || Index >= Function->Locals.Num())
		return;
	const FString Name = Function->Locals[Index].Name;
	RemoveNodesIf(Function->Graph, [&Name](const FBPNode& Node) { return IsBPLocalVariableNode(Node.Type) && Node.Param == Name; });
	Function->Locals.RemoveAt(Index);
}

bool FBPGraphSet::RenameLocalVariable(int32 FunctionId, int32 Index, const FString& NewName, FString* OutError)
{
	FBPFunction* Function = FindFunctionById(FunctionId);
	if (!Function || !CheckName(NewName, OutError) || Index < 0 || Index >= Function->Locals.Num())
		return false;
	if (Function->Locals[Index].Name == NewName)
		return true;
	if (HasVariableNamed(Function->Locals, NewName, Index))
	{
		if (OutError) *OutError = "A local variable named '" + NewName + "' already exists";
		return false;
	}
	const FString OldName = Function->Locals[Index].Name;
	for (FBPNode& Node : Function->Graph.Nodes)
	{
		if (!IsBPLocalVariableNode(Node.Type) || Node.Param != OldName)
			continue;
		Node.Param = NewName;
		RenamePins(Node, OldName, NewName, true);
		RenamePins(Node, OldName, NewName, false);
	}
	Function->Locals[Index].Name = NewName;
	RefreshFunctionNodes();
	return true;
}

void FBPGraphSet::SetLocalVariableType(int32 FunctionId, int32 Index, EBPPinType Type)
{
	FBPFunction* Function = FindFunctionById(FunctionId);
	if (!Function || Type == EBPPinType::Exec || Index < 0 || Index >= Function->Locals.Num() || Function->Locals[Index].Type == Type)
		return;
	Function->Locals[Index].Type = Type;
	Function->Locals[Index].Default = TypedDefault(Type);
	RefreshFunctionNodes();
}

int32 FBPGraphSet::CountFunctionCalls(const FString& Name) const
{
	int32 Count = 0;
	for (const FBPGraph* Graph : GetAllGraphs())
		for (const FBPNode& Node : Graph->Nodes)
			Count += IsBPFunctionCallNode(Node.Type) && Node.Param == Name ? 1 : 0;
	return Count;
}

void FBPGraphSet::RefreshFunctionNodes()
{
	for (FBPGraph* Graph : GetAllGraphs())
	{
		const FBPGraphScope Scope = GetScope(*Graph);
		TArray<int32> Broken;
		for (FBPNode& Node : Graph->Nodes)
			if (IsFunctionScopedNode(Node.Type) && !Graph->ReconstructNode(Node, Scope))
				Broken.Add(Node.Id);
		// 가리키던 함수나 변수가 없어진 노드
		for (int32 Id : Broken)
			Graph->RemoveNode(Id);
		Graph->RemoveInvalidLinks();
	}
}

// ---------------- JSON ----------------

namespace
{
	FJsonObject ValueToJson(const FBPValue& Value)
	{
		switch (Value.Type)
		{
		case EBPPinType::Bool:   return Value.Bool;
		case EBPPinType::Float:  return Value.Float;
		case EBPPinType::Int:    return Value.Int;
		case EBPPinType::String: return Value.String;
		case EBPPinType::Vector: return FJsonObject::array({ Value.Vector.X, Value.Vector.Y, Value.Vector.Z });
		default:                 return nullptr;
		}
	}

	void JsonToValue(const FJsonObject& Json, FBPValue& Value)
	{
		switch (Value.Type)
		{
		case EBPPinType::Bool:   if (Json.is_boolean()) Value.Bool = Json.get<bool>(); break;
		case EBPPinType::Float:  if (Json.is_number()) Value.Float = Json.get<float>(); break;
		case EBPPinType::Int:    if (Json.is_number()) Value.Int = static_cast<int32>(Json.get<double>()); break;
		case EBPPinType::String: if (Json.is_string()) Value.String = Json.get<std::string>(); break;
		case EBPPinType::Vector:
			if (Json.is_array() && Json.size() == 3)
				Value.Vector = FVector(Json[0].get<float>(), Json[1].get<float>(), Json[2].get<float>());
			break;
		default: break;
		}
	}

	FJsonObject GraphToJson(const FBPGraph& Graph)
	{
		FJsonObject Nodes = FJsonObject::array();
		for (const FBPNode& Node : Graph.Nodes)
		{
			FJsonObject Pins = FJsonObject::array();
			for (const FBPPin& Pin : Node.Pins)
			{
				FJsonObject PinJson = { { "Id", Pin.Id }, { "Name", Pin.Name }, { "Out", Pin.bOutput } };
				if (!Pin.bOutput && Pin.Type != EBPPinType::Exec && Pin.Type != EBPPinType::Object)
					PinJson["Default"] = ValueToJson(Pin.Default);
				Pins.push_back(std::move(PinJson));
			}
			FJsonObject NodeJson = { { "Id", Node.Id }, { "Type", Node.Type }, { "X", Node.X }, { "Y", Node.Y }, { "Pins", std::move(Pins) } };
			if (!Node.Param.empty())
				NodeJson["Param"] = Node.Param;
			Nodes.push_back(std::move(NodeJson));
		}
		FJsonObject Links = FJsonObject::array();
		for (const FBPLink& Link : Graph.Links)
			Links.push_back({ { "Id", Link.Id }, { "From", Link.FromPin }, { "To", Link.ToPin } });
		return { { "NextId", Graph.NextId }, { "Nodes", std::move(Nodes) }, { "Links", std::move(Links) } };
	}

	EBPPinType PinTypeFromName(const FString& Name)
	{
		for (EBPPinType Type : { EBPPinType::Bool, EBPPinType::Int, EBPPinType::Float, EBPPinType::String, EBPPinType::Vector, EBPPinType::Object })
			if (Name == BPPinTypeName(Type))
				return Type;
		return EBPPinType::Float;
	}

	FJsonObject VariablesToJson(const TArray<FBPVariable>& List, bool bWithDefault)
	{
		FJsonObject Array = FJsonObject::array();
		for (const FBPVariable& Var : List)
		{
			FJsonObject VarJson = { { "Name", Var.Name }, { "Type", BPPinTypeName(Var.Type) } };
			if (bWithDefault && Var.Type != EBPPinType::Object)
				VarJson["Default"] = ValueToJson(Var.Default);
			Array.push_back(std::move(VarJson));
		}
		return Array;
	}

	void JsonToVariables(const FJsonObject& Json, const char* Key, TArray<FBPVariable>& OutList)
	{
		OutList.Empty();
		if (!Json.contains(Key) || !Json[Key].is_array())
			return;
		for (const FJsonObject& VarJson : Json[Key])
		{
			FBPVariable Var;
			Var.Name = VarJson.value("Name", std::string());
			Var.Type = PinTypeFromName(VarJson.value("Type", std::string("Float")));
			Var.Default.Type = Var.Type;
			if (VarJson.contains("Default"))
				JsonToValue(VarJson["Default"], Var.Default);
			bool bDuplicate = false;
			for (const FBPVariable& Existing : OutList)
				bDuplicate |= Existing.Name == Var.Name;
			if (Var.Name.empty() || Var.Name == "In" || Var.Name == "Then" || bDuplicate)
			{
				HTR_LOG(Warning, "Blueprint graph: invalid variable name '{}' skipped", Var.Name);
				continue;
			}
			OutList.Add(Var);
		}
	}

	void JsonToGraph(const FJsonObject& Json, FBPGraph& Graph, const FBPGraphScope& Scope)
	{
		Graph.Nodes.Empty();
		Graph.Links.Empty();
		Graph.NextId = Json.value("NextId", 1);
		int32 MaxId = 0;

		if (Json.contains("Nodes") && Json["Nodes"].is_array())
		{
			for (const FJsonObject& NodeJson : Json["Nodes"])
			{
				const FString Type = NodeJson.value("Type", std::string());
				const FString Param = NodeJson.value("Param", std::string());
				TArray<FBPPinDef> PinDefs;
				if (!FBlueprintNodeLibrary::GetPinDefs(Type, Param, PinDefs, Scope))
				{
					// 지워졌거나 이름이 바뀐 UFUNCTION도 여기로 온다.
					HTR_LOG(Warning, "Blueprint graph: unknown node '{}' {} skipped", Type, Param);
					continue;
				}
				FBPNode Node;
				Node.Id = NodeJson.value("Id", 0);
				Node.Type = Type;
				Node.Param = Param;
				Node.X = NodeJson.value("X", 0.0f);
				Node.Y = NodeJson.value("Y", 0.0f);
				MaxId = (std::max)(MaxId, Node.Id);

				// 핀은 지금 라이브러리 정의대로 만들고, 저장된 핀은 이름으로 짝지어 Id와 기본값을 되살린다.
				for (const FBPPinDef& PinDef : PinDefs)
				{
					FBPPin Pin;
					Pin.Id = 0;
					Pin.Name = PinDef.Name;
					Pin.Type = PinDef.Type;
					Pin.bOutput = PinDef.bOutput;
					Pin.Default = PinDef.Default;
					Pin.Default.Type = PinDef.Type;
					if (NodeJson.contains("Pins"))
					{
						for (const FJsonObject& PinJson : NodeJson["Pins"])
						{
							if (PinJson.value("Name", std::string()) != Pin.Name || PinJson.value("Out", false) != Pin.bOutput)
								continue;
							Pin.Id = PinJson.value("Id", 0);
							if (PinJson.contains("Default"))
								JsonToValue(PinJson["Default"], Pin.Default);
							break;
						}
					}
					MaxId = (std::max)(MaxId, Pin.Id);
					Node.Pins.Add(Pin);
				}
				Graph.Nodes.Add(std::move(Node));
			}
		}
		Graph.NextId = (std::max)(Graph.NextId, MaxId + 1);
		// 새로 생긴 핀(정의에 핀이 늘어난 경우)에 Id를 준다.
		for (FBPNode& Node : Graph.Nodes)
			for (FBPPin& Pin : Node.Pins)
				if (Pin.Id == 0)
					Pin.Id = Graph.NewId();

		if (Json.contains("Links") && Json["Links"].is_array())
		{
			for (const FJsonObject& LinkJson : Json["Links"])
			{
				FBPLink Link{ LinkJson.value("Id", 0), LinkJson.value("From", 0), LinkJson.value("To", 0) };
				if (Graph.CanConnect(Link.FromPin, Link.ToPin))
				{
					Graph.NextId = (std::max)(Graph.NextId, Link.Id + 1);
					Graph.Links.Add(Link);
				}
			}
		}
	}
}

FString FBlueprintGraphSerializer::ToJson(const FBPGraphSet& Graphs)
{
	FJsonObject Root = {
		{ "EventGraph", GraphToJson(Graphs.EventGraph) },
		{ "ConstructionScript", GraphToJson(Graphs.ConstructionScript) },
	};
	// 함수가 없으면 키를 쓰지 않는다 (함수 기능 전의 .bp와 같은 모양).
	if (!Graphs.Functions.IsEmpty())
	{
		FJsonObject Functions = FJsonObject::array();
		for (const FBPFunction& Function : Graphs.Functions)
		{
			Functions.push_back({
				{ "Name", Function.Name },
				{ "Pure", Function.bPure },
				{ "Inputs", VariablesToJson(Function.Inputs, true) },
				{ "Outputs", VariablesToJson(Function.Outputs, false) },
				{ "Locals", VariablesToJson(Function.Locals, true) },
				{ "Graph", GraphToJson(Function.Graph) },
			});
		}
		Root["Functions"] = std::move(Functions);
	}
	return Root.dump();
}

bool FBlueprintGraphSerializer::FromJson(const FString& Json, FBPGraphSet& OutGraphs)
{
	const FJsonObject Root = FJsonObject::parse(Json, nullptr, false);
	if (Root.is_discarded() || !Root.is_object())
		return false;
	// 함수 시그니처를 먼저 읽는다. 그래프의 호출 노드가 핀을 만들 때 시그니처를 보기 때문이다.
	OutGraphs.Functions.Empty();
	const bool bHasFunctions = Root.contains("Functions") && Root["Functions"].is_array();
	if (bHasFunctions)
	{
		for (const FJsonObject& FunctionJson : Root["Functions"])
		{
			FBPFunction Function;
			Function.Name = FunctionJson.value("Name", std::string());
			if (Function.Name.empty() || Function.Name == "In" || Function.Name == "Then" || OutGraphs.FindFunction(Function.Name))
			{
				HTR_LOG(Warning, "Blueprint graph: invalid function name '{}' skipped", Function.Name);
				continue;
			}
			Function.Id = OutGraphs.NextFunctionId++;
			Function.bPure = FunctionJson.value("Pure", false);
			JsonToVariables(FunctionJson, "Inputs", Function.Inputs);
			JsonToVariables(FunctionJson, "Outputs", Function.Outputs);
			JsonToVariables(FunctionJson, "Locals", Function.Locals);
			Function.Graph.Name = Function.Name;
			OutGraphs.Functions.Add(std::move(Function));
		}
	}

	if (Root.contains("EventGraph"))
		JsonToGraph(Root["EventGraph"], OutGraphs.EventGraph, OutGraphs.GetScope(OutGraphs.EventGraph));
	if (Root.contains("ConstructionScript"))
		JsonToGraph(Root["ConstructionScript"], OutGraphs.ConstructionScript, OutGraphs.GetScope(OutGraphs.ConstructionScript));
	if (bHasFunctions)
	{
		for (const FJsonObject& FunctionJson : Root["Functions"])
		{
			FBPFunction* Function = OutGraphs.FindFunction(FunctionJson.value("Name", std::string()));
			if (!Function || !FunctionJson.contains("Graph"))
				continue;
			JsonToGraph(FunctionJson["Graph"], Function->Graph, OutGraphs.GetScope(Function->Graph));
		}
	}
	// 함수 그래프에는 시작 노드가 언제나 하나 있고, 그 Param은 함수 이름이다 (노드 제목).
	for (FBPFunction& Function : OutGraphs.Functions)
	{
		bool bHasFunctionEntry = false;
		for (FBPNode& Node : Function.Graph.Nodes)
			if (Node.Type == "FunctionEntry")
			{
				Node.Param = Function.Name;
				bHasFunctionEntry = true;
			}
		if (!bHasFunctionEntry)
			Function.Graph.AddNode("FunctionEntry", 0.0f, 0.0f, Function.Name, OutGraphs.GetScope(Function.Graph));
	}
	// Construction Script 시작 노드는 언제나 하나 있어야 한다.
	bool bHasEntry = false;
	for (const FBPNode& Node : OutGraphs.ConstructionScript.Nodes)
		bHasEntry |= Node.Type == "ConstructionScript";
	if (!bHasEntry)
		OutGraphs.ConstructionScript.AddNode("ConstructionScript", 0.0f, 0.0f);
	return true;
}

// ---------------- 노드 라이브러리 ----------------

namespace
{
	FBPValue DefaultOf(EBPPinType Type) { FBPValue V; V.Type = Type; return V; }

	FBPPinDef ExecIn() { return { "In", EBPPinType::Exec, false, DefaultOf(EBPPinType::Exec) }; }
	FBPPinDef ExecOut(const char* Name = "Then") { return { Name, EBPPinType::Exec, true, DefaultOf(EBPPinType::Exec) }; }
	FBPPinDef InPin(const char* Name, EBPPinType Type) { return { Name, Type, false, DefaultOf(Type) }; }
	FBPPinDef InFloat(const char* Name, float V) { return { Name, EBPPinType::Float, false, FBPValue::MakeFloat(V) }; }
	FBPPinDef InBool(const char* Name, bool V) { return { Name, EBPPinType::Bool, false, FBPValue::MakeBool(V) }; }
	FBPPinDef InString(const char* Name, const char* V) { return { Name, EBPPinType::String, false, FBPValue::MakeString(V) }; }
	FBPPinDef InVector(const char* Name, const FVector& V) { return { Name, EBPPinType::Vector, false, FBPValue::MakeVector(V) }; }
	FBPPinDef OutPin(const char* Name, EBPPinType Type) { return { Name, Type, true, DefaultOf(Type) }; }
	// 연결하지 않으면 Self(액터) 또는 Self의 루트 컴포넌트를 쓰는 Target 핀
	FBPPinDef TargetPin() { return InPin("Target", EBPPinType::Object); }

	FVector VAdd(const FVector& A, const FVector& B) { return FVector(A.X + B.X, A.Y + B.Y, A.Z + B.Z); }
	FVector VSub(const FVector& A, const FVector& B) { return FVector(A.X - B.X, A.Y - B.Y, A.Z - B.Z); }
	FVector VScale(const FVector& A, float S) { return FVector(A.X * S, A.Y * S, A.Z * S); }

	// 회전 핀은 UE의 FRotator 표시처럼 (X=Roll, Y=Pitch, Z=Yaw) 벡터로 다룬다.
	FRotator ToRotator(const FVector& V) { return FRotator(V.Y, V.Z, V.X); }
	FVector FromRotator(const FRotator& R) { return FVector(R.Roll, R.Pitch, R.Yaw); }

	FString FloatToString(float Value)
	{
		char Buffer[64];
		std::snprintf(Buffer, sizeof(Buffer), "%g", Value);
		return Buffer;
	}

	AActor* TargetActor(FBlueprintExecContext& Ctx, const FBPNode& Node)
	{
		UObject* Object = Ctx.GetObject(Node, "Target");
		if (AActor* Actor = Cast<AActor>(Object))
			return Actor;
		if (UActorComponent* Component = Cast<UActorComponent>(Object))
			return Component->GetOwner();
		return Ctx.GetSelf();
	}

	USceneComponent* TargetScene(FBlueprintExecContext& Ctx, const FBPNode& Node)
	{
		UObject* Object = Ctx.GetObject(Node, "Target");
		if (USceneComponent* Scene = Cast<USceneComponent>(Object))
			return Scene;
		if (AActor* Actor = Cast<AActor>(Object))
			return Actor->GetRootComponent();
		return Ctx.GetSelf() ? Ctx.GetSelf()->GetRootComponent() : nullptr;
	}

	// ---- UFUNCTION 호출 ----

	// "ACharacter::Jump" -> 클래스와 함수. 함수는 그 클래스나 부모가 선언한 것이다.
	const FFunction* ResolveFunction(const FString& Param, UClass** OutClass = nullptr)
	{
		const size_t Split = Param.find("::");
		if (Split == FString::npos)
			return nullptr;
		UClass* Class = FindClass(Param.substr(0, Split));
		if (!Class)
			return nullptr;
		if (OutClass)
			*OutClass = Class;
		const FFunction* Function = Class->FindFunction(Param.substr(Split + 2));
		return Function && Function->HasAnyFlags(FUNC_BlueprintCallable | FUNC_BlueprintPure) ? Function : nullptr;
	}

	// ---- Cast To ----

	bool IsCastNode(const FString& Type) { return Type == "CastTo" || Type == "CastToPure"; }

	// "ACharacter" -> "As Character". 클래스가 아직 로드되지 않은 BP여도 이름만으로 만든다.
	FString CastOutputPinName(const FString& ClassName)
	{
		return "As " + FBlueprintNodeLibrary::ToDisplayName(ClassName, true);
	}

	// Object가 Param 클래스(또는 그 자식)면 그대로, 아니면 nullptr. 클래스는 실행할 때 찾는다
	// (그래프를 불러오는 시점에는 대상 BP 클래스가 아직 등록되지 않았을 수 있다).
	UObject* CastObject(FBlueprintExecContext& Ctx, const FBPNode& Node)
	{
		UObject* Object = Ctx.GetObject(Node, "Object");
		UClass* Class = FindClass(Node.Param);
		if (!Class)
		{
			HTR_LOG(Warning, "Blueprint graph: Cast To class {} not found", Node.Param);
			return nullptr;
		}
		return Object && Object->IsA(Class) ? Object : nullptr;
	}

	// 함수 인자 타입 -> 핀 타입. int32는 Float 핀으로 받아 반올림하고, FRotator는 (Roll, Pitch, Yaw) 벡터 핀으로 받는다.
	EBPPinType ToPinType(EScriptValueType Type)
	{
		switch (Type)
		{
		case EScriptValueType::Bool:    return EBPPinType::Bool;
		case EScriptValueType::String:  return EBPPinType::String;
		case EScriptValueType::Vector:
		case EScriptValueType::Rotator: return EBPPinType::Vector;
		default:                        return EBPPinType::Float;
		}
	}

	FString ParamPinName(const FFunction& Function, int32 Index)
	{
		FString Name;
		if (Function.ParamNames.Num() == Function.ParamTypes.Num())
			Name = FBlueprintNodeLibrary::ToDisplayName(Function.ParamNames[Index]);
		// 이름이 없거나 고정 핀과 겹치면 번호로 쓴다.
		if (Name.empty() || Name == "Target" || Name == "In" || Name == "Then" || Name == "Return Value")
			Name = "Arg " + std::to_string(Index);
		return Name;
	}

	FScriptValue ToScriptValue(EScriptValueType Type, const FBPValue& Value)
	{
		switch (Type)
		{
		case EScriptValueType::Bool:    return Value.Bool;
		case EScriptValueType::Int:     return static_cast<int32>(std::lround(Value.Float));
		case EScriptValueType::Float:   return Value.Float;
		case EScriptValueType::String:  return Value.String;
		case EScriptValueType::Vector:  return Value.Vector;
		case EScriptValueType::Rotator: return ToRotator(Value.Vector);
		default:                        return {};
		}
	}

	FBPValue FromScriptValue(const FScriptValue& Value)
	{
		if (const bool* V = std::get_if<bool>(&Value)) return FBPValue::MakeBool(*V);
		if (const int32* V = std::get_if<int32>(&Value)) return FBPValue::MakeFloat(static_cast<float>(*V));
		if (const float* V = std::get_if<float>(&Value)) return FBPValue::MakeFloat(*V);
		if (const FString* V = std::get_if<FString>(&Value)) return FBPValue::MakeString(*V);
		if (const FVector* V = std::get_if<FVector>(&Value)) return FBPValue::MakeVector(*V);
		if (const FRotator* V = std::get_if<FRotator>(&Value)) return FBPValue::MakeVector(FromRotator(*V));
		return FBPValue();
	}

	// 함수를 부를 객체. Target이 그 클래스면 그대로, 액터인데 함수가 컴포넌트 것이면 그 액터의 첫 컴포넌트,
	// 컴포넌트인데 함수가 액터 것이면 그 주인. Target을 비우면 Self에서 같은 규칙으로 찾는다.
	UObject* ResolveCallTarget(FBlueprintExecContext& Ctx, const FBPNode& Node, UClass* Class)
	{
		UObject* Object = Ctx.GetObject(Node, "Target");
		if (!Object)
			Object = Ctx.GetSelf();
		if (!Object || !Class)
			return nullptr;
		if (Object->IsA(Class))
			return Object;
		if (AActor* Actor = Cast<AActor>(Object))
		{
			for (UActorComponent* Component : Actor->GetComponents())
				if (Component && Component->IsA(Class))
					return Component;
		}
		if (UActorComponent* Component = Cast<UActorComponent>(Object))
			if (AActor* Owner = Component->GetOwner(); Owner && Owner->IsA(Class))
				return Owner;
		return nullptr;
	}

	// 함수를 부르고 반환값을 낸다. 실패하면 경고를 남기고 false.
	bool CallReflected(FBlueprintExecContext& Ctx, const FBPNode& Node, FBPValue& OutReturn)
	{
		UClass* Class = nullptr;
		const FFunction* Function = ResolveFunction(Node.Param, &Class);
		if (!Function)
		{
			HTR_LOG(Warning, "Blueprint graph: function {} not found", Node.Param);
			return false;
		}
		UObject* Target = ResolveCallTarget(Ctx, Node, Class);
		if (!Target)
		{
			HTR_LOG(Warning, "Blueprint graph: {} needs a {} target", Node.Param, Class->Name);
			return false;
		}
		TArray<FScriptValue> Args;
		for (int32 Index = 0; Index < Function->ParamTypes.Num(); ++Index)
			Args.Add(ToScriptValue(Function->ParamTypes[Index], Ctx.GetInput(Node, ParamPinName(*Function, Index))));
		FScriptValue Return;
		FString Error;
		if (!Function->Invoke(Target, Args, Return, Error))
		{
			HTR_LOG(Warning, "Blueprint graph: {}", Error);
			return false;
		}
		OutReturn = FromScriptValue(Return);
		return true;
	}

	struct FLibrary
	{
		std::vector<std::unique_ptr<FBPNodeDef>> Storage;
		TArray<const FBPNodeDef*> All;
		std::unordered_map<FString, const FBPNodeDef*> ByType;

		FBPNodeDef& Add(const char* Type, const char* Title, const char* Category, EBPNodeKind Kind, std::initializer_list<FBPPinDef> Pins,
			const char* Tooltip = "")
		{
			auto Def = std::make_unique<FBPNodeDef>();
			Def->Type = Type;
			Def->Title = Title;
			Def->Category = Category;
			Def->Kind = Kind;
			Def->Tooltip = Tooltip;
			for (const FBPPinDef& Pin : Pins)
				Def->Pins.Add(Pin);
			FBPNodeDef& Ref = *Def;
			ByType[Type] = Def.get();
			All.Add(Def.get());
			Storage.push_back(std::move(Def));
			return Ref;
		}

		FBPNodeDef& Event(const char* Type, const char* Title, std::initializer_list<FBPPinDef> Outputs, const char* Tooltip)
		{
			FBPNodeDef& Def = Add(Type, Title, "Events", EBPNodeKind::Event, { ExecOut() }, Tooltip);
			for (const FBPPinDef& Pin : Outputs)
				Def.Pins.Add(Pin);
			Def.bEventGraphOnly = true;
			Def.bUnique = true;
			Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node) { Ctx.Continue(Node, "Then"); };
			return Def;
		}

		// 실행 핀 In/Then이 있고 Body를 실행한 뒤 Then으로 넘어가는 노드
		FBPNodeDef& Action(const char* Type, const char* Title, const char* Category, std::initializer_list<FBPPinDef> Inputs,
			std::function<void(FBlueprintExecContext&, const FBPNode&)> Body, const char* Tooltip = "")
		{
			FBPNodeDef& Def = Add(Type, Title, Category, EBPNodeKind::Function, { ExecIn(), ExecOut() }, Tooltip);
			for (const FBPPinDef& Pin : Inputs)
				Def.Pins.Add(Pin);
			Def.Execute = [Body = std::move(Body)](FBlueprintExecContext& Ctx, const FBPNode& Node)
			{
				Body(Ctx, Node);
				if (!Ctx.HasFailed())
					Ctx.Continue(Node, "Then");
			};
			return Def;
		}

		// 출력 하나("Return Value")를 내는 순수 노드
		FBPNodeDef& Pure(const char* Type, const char* Title, const char* Category, std::initializer_list<FBPPinDef> Inputs, EBPPinType ReturnType,
			std::function<FBPValue(FBlueprintExecContext&, const FBPNode&)> Body, const char* Tooltip = "")
		{
			FBPNodeDef& Def = Add(Type, Title, Category, EBPNodeKind::Pure, Inputs, Tooltip);
			Def.Pins.Add(OutPin("Return Value", ReturnType));
			Def.Evaluate = [Body = std::move(Body)](FBlueprintExecContext& Ctx, const FBPNode& Node, const FBPPin&) { return Body(Ctx, Node); };
			return Def;
		}

		FLibrary()
		{
			using T = EBPPinType;

			// ---- 이벤트 ----
			Event("EventBeginPlay", "Event BeginPlay", {}, "Called when play begins for this actor");
			Event("EventTick", "Event Tick", { OutPin("Delta Seconds", T::Float) }, "Called every frame");
			Event("EventEndPlay", "Event EndPlay", {}, "Called when this actor is removed from play");
			Event("EventActorBeginOverlap", "Event ActorBeginOverlap", { OutPin("Other Actor", T::Object) },
				"Called when another actor begins to overlap this actor");
			Event("EventActorEndOverlap", "Event ActorEndOverlap", { OutPin("Other Actor", T::Object) },
				"Called when another actor stops overlapping this actor");
			{
				FBPNodeDef& Def = Add("ConstructionScript", "Construction Script", "Events", EBPNodeKind::Event, { ExecOut() },
					"Runs when this blueprint is spawned or placed, before BeginPlay");
				Def.bConstructionScriptOnly = true;
				Def.bUnique = true;
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node) { Ctx.Continue(Node, "Then"); };
			}

			// ---- 흐름 제어 ----
			{
				FBPNodeDef& Def = Add("Branch", "Branch", "Flow Control", EBPNodeKind::Function,
					{ ExecIn(), InBool("Condition", true), ExecOut("True"), ExecOut("False") }, "Runs True or False depending on Condition");
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					Ctx.Continue(Node, Ctx.GetBool(Node, "Condition") ? "True" : "False");
				};
			}
			{
				FBPNodeDef& Def = Add("Sequence", "Sequence", "Flow Control", EBPNodeKind::Function,
					{ ExecIn(), ExecOut("Then 0"), ExecOut("Then 1"), ExecOut("Then 2") }, "Runs each output in order");
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					for (const char* Pin : { "Then 0", "Then 1", "Then 2" })
					{
						if (Ctx.HasFailed())
							break;
						Ctx.Continue(Node, Pin);
					}
				};
			}
			{
				FBPNodeDef& Def = Add("ForLoop", "For Loop", "Flow Control", EBPNodeKind::Function,
					{ ExecIn(), InFloat("First Index", 0.0f), InFloat("Last Index", 3.0f),
					  ExecOut("Loop Body"), OutPin("Index", T::Float), ExecOut("Completed") }, "Runs Loop Body once for each index");
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					const int32 First = static_cast<int32>(Ctx.GetFloat(Node, "First Index"));
					const int32 Last = static_cast<int32>(Ctx.GetFloat(Node, "Last Index"));
					for (int32 Index = First; Index <= Last && !Ctx.HasFailed(); ++Index)
					{
						Ctx.SetOutput(Node, "Index", FBPValue::MakeFloat(static_cast<float>(Index)));
						Ctx.Continue(Node, "Loop Body");
					}
					if (!Ctx.HasFailed())
						Ctx.Continue(Node, "Completed");
				};
			}
			{
				FBPNodeDef& Def = Add("Delay", "Delay", "Flow Control", EBPNodeKind::Function,
					{ ExecIn(), InFloat("Duration", 1.0f), ExecOut("Completed") },
					"Continues from Completed after Duration seconds. Calling it again while waiting is ignored");
				Def.bEventGraphOnly = true;
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					Ctx.ScheduleDelay(Node, "Completed", Ctx.GetFloat(Node, "Duration"));
				};
			}

			// ---- 유틸리티 ----
			Action("PrintString", "Print String", "Utilities", { InString("In String", "Hello") },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					const FString Owner = Ctx.GetSelf() ? Ctx.GetSelf()->GetName() : FString("?");
					HTR_LOG(Info, "[{}] {}", Owner, Ctx.GetString(Node, "In String"));
				}, "Prints a message to the Output Log");

			// ---- 액터 ----
			Pure("Self", "Self", "Actor", {}, T::Object,
				[](FBlueprintExecContext& Ctx, const FBPNode&) { return FBPValue::MakeObject(Ctx.GetSelf()); },
				"A reference to this actor");
			Pure("GetActorLocation", "Get Actor Location", "Actor", { TargetPin() }, T::Vector,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					AActor* Actor = TargetActor(Ctx, Node);
					return FBPValue::MakeVector(Actor ? Actor->GetActorLocation() : FVector(0.0f, 0.0f, 0.0f));
				});
			Pure("GetActorRotation", "Get Actor Rotation", "Actor", { TargetPin() }, T::Vector,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					AActor* Actor = TargetActor(Ctx, Node);
					return FBPValue::MakeVector(Actor ? FromRotator(Actor->GetActorRotation()) : FVector(0.0f, 0.0f, 0.0f));
				}, "Rotation as (Roll, Pitch, Yaw) in degrees");
			Action("SetActorLocation", "Set Actor Location", "Actor", { TargetPin(), InVector("New Location", FVector(0.0f, 0.0f, 0.0f)) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (AActor* Actor = TargetActor(Ctx, Node); Actor && Actor->GetRootComponent())
						Actor->GetRootComponent()->SetWorldLocation(Ctx.GetVector(Node, "New Location"), false);
				});
			Action("AddActorWorldOffset", "Add Actor World Offset", "Actor", { TargetPin(), InVector("Delta Location", FVector(0.0f, 0.0f, 0.0f)) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (AActor* Actor = TargetActor(Ctx, Node); Actor && Actor->GetRootComponent())
						Actor->GetRootComponent()->SetWorldLocation(VAdd(Actor->GetActorLocation(), Ctx.GetVector(Node, "Delta Location")), false);
				});
			Action("SetActorRotation", "Set Actor Rotation", "Actor", { TargetPin(), InVector("New Rotation", FVector(0.0f, 0.0f, 0.0f)) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (AActor* Actor = TargetActor(Ctx, Node); Actor && Actor->GetRootComponent())
						Actor->GetRootComponent()->SetWorldRotation(ToRotator(Ctx.GetVector(Node, "New Rotation")), false);
				}, "Rotation as (Roll, Pitch, Yaw) in degrees");
			Action("AddActorWorldRotation", "Add Actor World Rotation", "Actor", { TargetPin(), InVector("Delta Rotation", FVector(0.0f, 0.0f, 0.0f)) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (AActor* Actor = TargetActor(Ctx, Node); Actor && Actor->GetRootComponent())
						Actor->GetRootComponent()->SetWorldRotation(
							ToRotator(VAdd(FromRotator(Actor->GetActorRotation()), Ctx.GetVector(Node, "Delta Rotation"))), false);
				}, "Rotation as (Roll, Pitch, Yaw) in degrees");
			Action("SetActorScale3D", "Set Actor Scale 3D", "Actor", { TargetPin(), InVector("New Scale 3D", FVector(1.0f, 1.0f, 1.0f)) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (AActor* Actor = TargetActor(Ctx, Node); Actor && Actor->GetRootComponent())
						Actor->GetRootComponent()->SetWorldScale3D(Ctx.GetVector(Node, "New Scale 3D"));
				});
			Action("SetActorHiddenInGame", "Set Actor Hidden In Game", "Actor", { TargetPin(), InBool("New Hidden", true) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (AActor* Actor = TargetActor(Ctx, Node); Actor && Actor->GetRootComponent())
						Actor->GetRootComponent()->SetHiddenInGame(Ctx.GetBool(Node, "New Hidden"), true);
				});
			{
				FBPNodeDef& Def = Add("DestroyActor", "Destroy Actor", "Actor", EBPNodeKind::Function, { ExecIn(), TargetPin() },
					"Destroys the target actor. Nothing after this node runs when the target is Self");
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					AActor* Actor = TargetActor(Ctx, Node);
					if (!Actor)
						return;
					const bool bSelf = Actor == Ctx.GetSelf();
					Actor->Destroy();
					if (bSelf)
						Ctx.Halt();
				};
			}

			// ---- C++ UFUNCTION 호출 (핀은 GetPinDefs가 함수를 보고 만든다) ----
			{
				FBPNodeDef& Def = Add("CallFunction", "Call Function", "Functions", EBPNodeKind::Function, {});
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					FBPValue Return;
					if (CallReflected(Ctx, Node, Return))
						Ctx.SetOutput(Node, "Return Value", Return);
					Ctx.Continue(Node, "Then");
				};
			}
			{
				FBPNodeDef& Def = Add("CallPureFunction", "Call Pure Function", "Functions", EBPNodeKind::Pure, {});
				Def.Evaluate = [](FBlueprintExecContext& Ctx, const FBPNode& Node, const FBPPin& Pin)
				{
					FBPValue Return;
					if (!CallReflected(Ctx, Node, Return))
						Return = DefaultOf(Pin.Type);
					return Return;
				};
			}

			// ---- 컴포넌트 ----
			{
				// Param = 컴포넌트 이름. My Blueprint의 Components 변수를 그래프로 끌어오면 만들어진다.
				FBPNodeDef& Def = Add("GetComponent", "Get Component", "Variables", EBPNodeKind::Pure, { OutPin("Component", T::Object) });
				Def.Evaluate = [](FBlueprintExecContext& Ctx, const FBPNode& Node, const FBPPin&)
				{
					AActor* Self = Ctx.GetSelf();
					return FBPValue::MakeObject(Self ? Self->FindComponentByName(FName(Node.Param)) : nullptr);
				};
			}
			// ---- 형 변환 (UE K2Node_DynamicCast). Param = 대상 클래스 이름, 핀은 GetPinDefs가 만든다 ----
			{
				FBPNodeDef& Def = Add("CastTo", "Cast To", "Casting", EBPNodeKind::Function, {},
					"Runs Cast Succeeded if Object is of the class (or a child of it), otherwise Cast Failed");
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					UObject* Result = CastObject(Ctx, Node);
					Ctx.SetOutput(Node, CastOutputPinName(Node.Param), FBPValue::MakeObject(Result));
					Ctx.Continue(Node, Result ? "Cast Succeeded" : "Cast Failed");
				};
			}
			{
				// UE의 "Convert to pure cast". 실행 핀 대신 Success 값을 낸다.
				FBPNodeDef& Def = Add("CastToPure", "Cast To (Pure)", "Casting", EBPNodeKind::Pure, {},
					"Outputs the object as the class, or None. Success tells whether the cast worked");
				Def.Evaluate = [](FBlueprintExecContext& Ctx, const FBPNode& Node, const FBPPin& Pin)
				{
					UObject* Result = CastObject(Ctx, Node);
					if (Pin.Type == EBPPinType::Bool)
						return FBPValue::MakeBool(Result != nullptr);
					return FBPValue::MakeObject(Result);
				};
			}

			// ---- BP 함수 / 지역 변수 (핀은 GetPinDefs가 FBPGraphScope의 시그니처를 보고 만든다) ----
			{
				// 함수 그래프의 시작점. Param = 함수 이름 (제목). 출력 핀 = 함수 입력.
				FBPNodeDef& Def = Add("FunctionEntry", "Function Entry", "Functions", EBPNodeKind::Event, {},
					"Where this function starts. Its outputs are the function inputs");
				Def.bFunctionGraphOnly = true;
				Def.bHiddenInMenu = true;
				Def.bUnique = true;
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node) { Ctx.Continue(Node, "Then"); };
			}
			{
				FBPNodeDef& Def = Add("FunctionResult", "Return Node", "Functions", EBPNodeKind::Function, {},
					"Ends the function and returns these values to the caller");
				Def.bFunctionGraphOnly = true;
				Def.bHiddenInMenu = true;
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					TArray<FBPValue> Values;
					if (const FBPFunction* Function = Ctx.GetFunction())
						for (const FBPVariable& Output : Function->Outputs)
							Values.Add(Ctx.GetInput(Node, Output.Name));
					Ctx.Return(Values);
				};
			}
			{
				// 이 BP의 함수를 부른다. Param = 함수 이름.
				FBPNodeDef& Def = Add("CallBPFunction", "Call Blueprint Function", "Functions", EBPNodeKind::Function, {});
				Def.bHiddenInMenu = true;
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					const FBPGraphSet* Owner = Ctx.GetOwner();
					const FBPFunction* Function = Owner ? Owner->FindFunction(Node.Param) : nullptr;
					TArray<FBPValue> Args;
					TArray<FBPValue> Returns;
					if (Function)
						for (const FBPVariable& Input : Function->Inputs)
							Args.Add(Ctx.GetInput(Node, Input.Name));
					if (Ctx.CallFunction(Node.Param, Args, Returns) && Function)
						for (int32 Index = 0; Index < Function->Outputs.Num() && Index < Returns.Num(); ++Index)
							Ctx.SetOutput(Node, Function->Outputs[Index].Name, Returns[Index]);
					if (!Ctx.HasFailed())
						Ctx.Continue(Node, "Then");
				};
			}
			{
				FBPNodeDef& Def = Add("CallBPPureFunction", "Call Blueprint Pure Function", "Functions", EBPNodeKind::Pure, {});
				Def.bHiddenInMenu = true;
				// 출력 핀을 물어볼 때마다 함수를 처음부터 실행한다 (UE의 순수 함수와 같다).
				Def.Evaluate = [](FBlueprintExecContext& Ctx, const FBPNode& Node, const FBPPin& Pin)
				{
					const FBPGraphSet* Owner = Ctx.GetOwner();
					const FBPFunction* Function = Owner ? Owner->FindFunction(Node.Param) : nullptr;
					if (!Function)
						return DefaultOf(Pin.Type);
					TArray<FBPValue> Args;
					TArray<FBPValue> Returns;
					for (const FBPVariable& Input : Function->Inputs)
						Args.Add(Ctx.GetInput(Node, Input.Name));
					if (!Ctx.CallFunction(Node.Param, Args, Returns))
						return DefaultOf(Pin.Type);
					for (int32 Index = 0; Index < Function->Outputs.Num() && Index < Returns.Num(); ++Index)
						if (Function->Outputs[Index].Name == Pin.Name)
							return Returns[Index];
					return DefaultOf(Pin.Type);
				};
			}
			{
				// 지역 변수 읽기. Param = 변수 이름. 출력 핀 이름도 변수 이름이다.
				FBPNodeDef& Def = Add("GetLocalVar", "Get Local Variable", "Variables", EBPNodeKind::Pure, {});
				Def.bFunctionGraphOnly = true;
				Def.bHiddenInMenu = true;
				Def.Evaluate = [](FBlueprintExecContext& Ctx, const FBPNode& Node, const FBPPin&) { return Ctx.GetLocal(Node.Param); };
			}
			{
				// 지역 변수 쓰기. 입력 핀(새 값)과 출력 핀(쓴 값) 이름이 모두 변수 이름이다.
				FBPNodeDef& Def = Add("SetLocalVar", "Set Local Variable", "Variables", EBPNodeKind::Function, {});
				Def.bFunctionGraphOnly = true;
				Def.bHiddenInMenu = true;
				Def.Execute = [](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					const FBPValue Value = Ctx.GetInput(Node, Node.Param);
					Ctx.SetLocal(Node.Param, Value);
					Ctx.SetOutput(Node, Node.Param, Value);
					Ctx.Continue(Node, "Then");
				};
			}

			Pure("GetWorldLocation", "Get World Location", "Components", { TargetPin() }, T::Vector,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					USceneComponent* Scene = TargetScene(Ctx, Node);
					return FBPValue::MakeVector(Scene ? Scene->GetWorldLocation() : FVector(0.0f, 0.0f, 0.0f));
				});
			Pure("GetRelativeLocation", "Get Relative Location", "Components", { TargetPin() }, T::Vector,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					USceneComponent* Scene = TargetScene(Ctx, Node);
					return FBPValue::MakeVector(Scene ? Scene->GetRelativeLocation() : FVector(0.0f, 0.0f, 0.0f));
				});
			Action("SetRelativeLocation", "Set Relative Location", "Components", { TargetPin(), InVector("New Location", FVector(0.0f, 0.0f, 0.0f)) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (USceneComponent* Scene = TargetScene(Ctx, Node))
						Scene->SetRelativeLocation(Ctx.GetVector(Node, "New Location"));
				});
			Action("AddLocalOffset", "Add Local Offset", "Components", { TargetPin(), InVector("Delta Location", FVector(0.0f, 0.0f, 0.0f)) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (USceneComponent* Scene = TargetScene(Ctx, Node))
						Scene->SetRelativeLocation(VAdd(Scene->GetRelativeLocation(), Ctx.GetVector(Node, "Delta Location")));
				});
			Action("SetRelativeRotation", "Set Relative Rotation", "Components", { TargetPin(), InVector("New Rotation", FVector(0.0f, 0.0f, 0.0f)) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (USceneComponent* Scene = TargetScene(Ctx, Node))
						Scene->SetRelativeRotation(ToRotator(Ctx.GetVector(Node, "New Rotation")));
				}, "Rotation as (Roll, Pitch, Yaw) in degrees");
			Action("AddLocalRotation", "Add Local Rotation", "Components", { TargetPin(), InVector("Delta Rotation", FVector(0.0f, 0.0f, 0.0f)) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (USceneComponent* Scene = TargetScene(Ctx, Node))
						Scene->SetRelativeRotation(ToRotator(VAdd(FromRotator(Scene->GetRelativeRotation()), Ctx.GetVector(Node, "Delta Rotation"))));
				}, "Rotation as (Roll, Pitch, Yaw) in degrees");
			Action("SetRelativeScale3D", "Set Relative Scale 3D", "Components", { TargetPin(), InVector("New Scale 3D", FVector(1.0f, 1.0f, 1.0f)) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (USceneComponent* Scene = TargetScene(Ctx, Node))
						Scene->SetRelativeScale3D(Ctx.GetVector(Node, "New Scale 3D"));
				});
			Action("SetVisibility", "Set Visibility", "Components", { TargetPin(), InBool("New Visibility", true) },
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					if (USceneComponent* Scene = TargetScene(Ctx, Node))
						Scene->SetVisibility(Ctx.GetBool(Node, "New Visibility"), true);
				});

			// ---- 수학 ----
			auto FloatOp = [this](const char* Type, const char* Title, float (*Op)(float, float))
			{
				Pure(Type, Title, "Math|Float", { InFloat("A", 0.0f), InFloat("B", 0.0f) }, EBPPinType::Float,
					[Op](FBlueprintExecContext& Ctx, const FBPNode& Node)
					{
						return FBPValue::MakeFloat(Op(Ctx.GetFloat(Node, "A"), Ctx.GetFloat(Node, "B")));
					});
			};
			FloatOp("AddFloat", "+ (Float)", [](float A, float B) { return A + B; });
			FloatOp("SubtractFloat", "- (Float)", [](float A, float B) { return A - B; });
			FloatOp("MultiplyFloat", "x (Float)", [](float A, float B) { return A * B; });
			FloatOp("DivideFloat", "/ (Float)", [](float A, float B) { return B != 0.0f ? A / B : 0.0f; });
			FloatOp("MinFloat", "Min (Float)", [](float A, float B) { return A < B ? A : B; });
			FloatOp("MaxFloat", "Max (Float)", [](float A, float B) { return A > B ? A : B; });

			auto CompareOp = [this](const char* Type, const char* Title, bool (*Op)(float, float))
			{
				Pure(Type, Title, "Math|Float", { InFloat("A", 0.0f), InFloat("B", 0.0f) }, EBPPinType::Bool,
					[Op](FBlueprintExecContext& Ctx, const FBPNode& Node)
					{
						return FBPValue::MakeBool(Op(Ctx.GetFloat(Node, "A"), Ctx.GetFloat(Node, "B")));
					});
			};
			CompareOp("GreaterFloat", "> (Float)", [](float A, float B) { return A > B; });
			CompareOp("LessFloat", "< (Float)", [](float A, float B) { return A < B; });
			CompareOp("EqualFloat", "== (Float)", [](float A, float B) { return std::fabs(A - B) <= 1e-4f; });

			Pure("Sin", "Sin (Radians)", "Math|Trig", { InFloat("Value", 0.0f) }, T::Float,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeFloat(std::sin(Ctx.GetFloat(Node, "Value"))); });
			Pure("Cos", "Cos (Radians)", "Math|Trig", { InFloat("Value", 0.0f) }, T::Float,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeFloat(std::cos(Ctx.GetFloat(Node, "Value"))); });
			Pure("Lerp", "Lerp", "Math|Float", { InFloat("A", 0.0f), InFloat("B", 1.0f), InFloat("Alpha", 0.5f) }, T::Float,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					const float A = Ctx.GetFloat(Node, "A");
					return FBPValue::MakeFloat(A + (Ctx.GetFloat(Node, "B") - A) * Ctx.GetFloat(Node, "Alpha"));
				});
			Pure("RandomFloatInRange", "Random Float in Range", "Math|Random", { InFloat("Min", 0.0f), InFloat("Max", 1.0f) }, T::Float,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					static std::mt19937 Engine{ std::random_device{}() };
					const float Min = Ctx.GetFloat(Node, "Min");
					const float Max = Ctx.GetFloat(Node, "Max");
					std::uniform_real_distribution<float> Dist(Min < Max ? Min : Max, Min < Max ? Max : Min);
					return FBPValue::MakeFloat(Dist(Engine));
				});
			Pure("GetGameTimeInSeconds", "Get Game Time in Seconds", "Utilities|Time", {}, T::Float,
				[](FBlueprintExecContext& Ctx, const FBPNode&)
				{
					UWorld* World = Ctx.GetSelf() ? Ctx.GetSelf()->GetWorld() : nullptr;
					return FBPValue::MakeFloat(World ? World->GetTimeSeconds() : 0.0f);
				});

			Pure("MakeVector", "Make Vector", "Math|Vector", { InFloat("X", 0.0f), InFloat("Y", 0.0f), InFloat("Z", 0.0f) }, T::Vector,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					return FBPValue::MakeVector(FVector(Ctx.GetFloat(Node, "X"), Ctx.GetFloat(Node, "Y"), Ctx.GetFloat(Node, "Z")));
				});
			{
				FBPNodeDef& Def = Add("BreakVector", "Break Vector", "Math|Vector", EBPNodeKind::Pure,
					{ InVector("In Vec", FVector(0.0f, 0.0f, 0.0f)), OutPin("X", T::Float), OutPin("Y", T::Float), OutPin("Z", T::Float) });
				Def.Evaluate = [](FBlueprintExecContext& Ctx, const FBPNode& Node, const FBPPin& Pin)
				{
					const FVector V = Ctx.GetVector(Node, "In Vec");
					return FBPValue::MakeFloat(Pin.Name == "X" ? V.X : Pin.Name == "Y" ? V.Y : V.Z);
				};
			}
			Pure("AddVector", "+ (Vector)", "Math|Vector", { InVector("A", FVector(0.0f, 0.0f, 0.0f)), InVector("B", FVector(0.0f, 0.0f, 0.0f)) }, T::Vector,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeVector(VAdd(Ctx.GetVector(Node, "A"), Ctx.GetVector(Node, "B"))); });
			Pure("SubtractVector", "- (Vector)", "Math|Vector", { InVector("A", FVector(0.0f, 0.0f, 0.0f)), InVector("B", FVector(0.0f, 0.0f, 0.0f)) }, T::Vector,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeVector(VSub(Ctx.GetVector(Node, "A"), Ctx.GetVector(Node, "B"))); });
			Pure("MultiplyVectorFloat", "x (Vector, Float)", "Math|Vector", { InVector("A", FVector(0.0f, 0.0f, 0.0f)), InFloat("B", 1.0f) }, T::Vector,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeVector(VScale(Ctx.GetVector(Node, "A"), Ctx.GetFloat(Node, "B"))); });

			Pure("And", "AND", "Math|Boolean", { InBool("A", false), InBool("B", false) }, T::Bool,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeBool(Ctx.GetBool(Node, "A") && Ctx.GetBool(Node, "B")); });
			Pure("Or", "OR", "Math|Boolean", { InBool("A", false), InBool("B", false) }, T::Bool,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeBool(Ctx.GetBool(Node, "A") || Ctx.GetBool(Node, "B")); });
			Pure("Not", "NOT", "Math|Boolean", { InBool("A", false) }, T::Bool,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeBool(!Ctx.GetBool(Node, "A")); });
			Pure("IsValid", "Is Valid", "Utilities", { InPin("Object", T::Object) }, T::Bool,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeBool(Ctx.GetObject(Node, "Object") != nullptr); });

			// ---- 문자열 ----
			Pure("Append", "Append", "Utilities|String", { InString("A", ""), InString("B", "") }, T::String,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeString(Ctx.GetString(Node, "A") + Ctx.GetString(Node, "B")); });
			Pure("FloatToString", "To String (Float)", "Utilities|String", { InFloat("In Float", 0.0f) }, T::String,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeString(FloatToString(Ctx.GetFloat(Node, "In Float"))); });
			Pure("BoolToString", "To String (Boolean)", "Utilities|String", { InBool("In Bool", false) }, T::String,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node) { return FBPValue::MakeString(Ctx.GetBool(Node, "In Bool") ? "true" : "false"); });
			Pure("VectorToString", "To String (Vector)", "Utilities|String", { InVector("In Vec", FVector(0.0f, 0.0f, 0.0f)) }, T::String,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					const FVector V = Ctx.GetVector(Node, "In Vec");
					return FBPValue::MakeString("X=" + FloatToString(V.X) + " Y=" + FloatToString(V.Y) + " Z=" + FloatToString(V.Z));
				});
			Pure("ObjectToString", "Get Display Name", "Utilities|String", { InPin("Object", T::Object) }, T::String,
				[](FBlueprintExecContext& Ctx, const FBPNode& Node)
				{
					UObject* Object = Ctx.GetObject(Node, "Object");
					return FBPValue::MakeString(Object ? Object->GetName() : FString("None"));
				});
		}
	};

	FLibrary& GetLibrary()
	{
		static FLibrary Library;
		return Library;
	}
}

const FBPNodeDef* FBlueprintNodeLibrary::Find(const FString& Type)
{
	auto It = GetLibrary().ByType.find(Type);
	return It != GetLibrary().ByType.end() ? It->second : nullptr;
}

const TArray<const FBPNodeDef*>& FBlueprintNodeLibrary::GetAll()
{
	return GetLibrary().All;
}

bool FBlueprintNodeLibrary::GetPinDefs(const FString& Type, const FString& Param, TArray<FBPPinDef>& OutPins, const FBPGraphScope& Scope)
{
	OutPins.Empty();
	const FBPNodeDef* Def = Find(Type);
	if (!Def)
		return false;

	// ---- BP 함수 / 지역 변수: 시그니처는 Scope에 있다 ----
	auto VarPin = [](const FBPVariable& Var, bool bOutput)
	{
		FBPPinDef Pin{ Var.Name, Var.Type, bOutput, Var.Default };
		Pin.Default.Type = Var.Type;
		if (bOutput)
			Pin.Default = DefaultOf(Var.Type);
		return Pin;
	};
	if (Type == "FunctionEntry" || Type == "FunctionResult")
	{
		if (!Scope.Function)
			return false;
		if (Type == "FunctionEntry")
		{
			OutPins.Add(ExecOut());
			for (const FBPVariable& Input : Scope.Function->Inputs)
				OutPins.Add(VarPin(Input, true));
		}
		else
		{
			OutPins.Add(ExecIn());
			for (const FBPVariable& Output : Scope.Function->Outputs)
				OutPins.Add({ Output.Name, Output.Type, false, DefaultOf(Output.Type) });
		}
		return true;
	}
	if (IsBPFunctionCallNode(Type))
	{
		const FBPFunction* Function = Scope.Graphs ? Scope.Graphs->FindFunction(Param) : nullptr;
		if (!Function)
			return false;
		const bool bExec = Type == "CallBPFunction";
		if (bExec)
			OutPins.Add(ExecIn());
		for (const FBPVariable& Input : Function->Inputs)
			OutPins.Add(VarPin(Input, false));
		if (bExec)
			OutPins.Add(ExecOut());
		for (const FBPVariable& Output : Function->Outputs)
			OutPins.Add(VarPin(Output, true));
		return true;
	}
	if (IsBPLocalVariableNode(Type))
	{
		const FBPVariable* Var = Scope.Function ? Scope.Function->FindLocal(Param) : nullptr;
		if (!Var)
			return false;
		if (Type == "SetLocalVar")
		{
			OutPins.Add(ExecIn());
			OutPins.Add({ Var->Name, Var->Type, false, DefaultOf(Var->Type) });
			OutPins.Add(ExecOut());
		}
		OutPins.Add(VarPin(*Var, true));
		return true;
	}
	if (IsCastNode(Type))
	{
		// 클래스 존재는 확인하지 않는다. 다른 BP로 캐스트하는 노드가 그 BP보다 먼저 불려도 지워지지 않게 한다.
		if (Param.empty())
			return false;
		const FString AsPin = CastOutputPinName(Param);
		if (Type == "CastTo")
		{
			OutPins.Add(ExecIn());
			OutPins.Add(InPin("Object", EBPPinType::Object));
			OutPins.Add(ExecOut("Cast Succeeded"));
			OutPins.Add(ExecOut("Cast Failed"));
			OutPins.Add({ AsPin, EBPPinType::Object, true, DefaultOf(EBPPinType::Object) });
		}
		else
		{
			OutPins.Add(InPin("Object", EBPPinType::Object));
			OutPins.Add({ AsPin, EBPPinType::Object, true, DefaultOf(EBPPinType::Object) });
			OutPins.Add(OutPin("Success", EBPPinType::Bool));
		}
		return true;
	}
	if (Type != "CallFunction" && Type != "CallPureFunction")
	{
		OutPins = Def->Pins;
		return true;
	}

	const FFunction* Function = ResolveFunction(Param);
	if (!Function)
		return false;
	if (Type == "CallFunction")
		OutPins.Add(ExecIn());
	OutPins.Add(TargetPin());
	for (int32 Index = 0; Index < Function->ParamTypes.Num(); ++Index)
	{
		const EBPPinType PinType = ToPinType(Function->ParamTypes[Index]);
		OutPins.Add({ ParamPinName(*Function, Index), PinType, false, DefaultOf(PinType) });
	}
	if (Type == "CallFunction")
		OutPins.Add(ExecOut());
	if (Function->ReturnsValue())
		OutPins.Add(OutPin("Return Value", ToPinType(Function->ReturnType)));
	return true;
}

FString FBlueprintNodeLibrary::GetTitle(const FBPNode& Node)
{
	if (Node.Type == "GetComponent" || Node.Type == "GetLocalVar" || Node.Type == "FunctionEntry" || IsBPFunctionCallNode(Node.Type))
		return Node.Param;
	if (Node.Type == "SetLocalVar")
		return "Set " + Node.Param;
	if (IsCastNode(Node.Type))
		return "Cast To " + ToDisplayName(Node.Param, true);
	if (Node.Type == "CallFunction" || Node.Type == "CallPureFunction")
	{
		const size_t Split = Node.Param.find("::");
		return ToDisplayName(Split == FString::npos ? Node.Param : Node.Param.substr(Split + 2));
	}
	const FBPNodeDef* Def = Find(Node.Type);
	return Def ? Def->Title : Node.Type;
}

FString FBlueprintNodeLibrary::GetSubtitle(const FBPNode& Node)
{
	if (Node.Type != "CallFunction" && Node.Type != "CallPureFunction")
		return FString();
	const size_t Split = Node.Param.find("::");
	if (Split == FString::npos)
		return FString();
	return "Target is " + ToDisplayName(Node.Param.substr(0, Split), true);
}

void FBlueprintNodeLibrary::GetCallableFunctions(TArray<FBPCallableFunction>& OutFunctions)
{
	OutFunctions.Empty();
	TArray<UClass*> Classes;
	GetDerivedClasses(UObject::StaticClass(), Classes, true);
	for (UClass* Class : Classes)
	{
		// BP 클래스는 함수를 선언하지 않는다 (부모의 함수가 FindFunction으로 보일 뿐이다).
		if (!Class || FBlueprint::IsBlueprintClass(Class))
			continue;
		for (const FFunction& Function : Class->GetFunctions())
		{
			const bool bPure = Function.HasAnyFlags(FUNC_BlueprintPure) && Function.ReturnsValue();
			if (!bPure && !Function.HasAnyFlags(FUNC_BlueprintCallable | FUNC_BlueprintPure))
				continue;
			OutFunctions.Add(FBPCallableFunction{ Class, &Function, bPure ? "CallPureFunction" : "CallFunction", Class->Name + "::" + Function.Name });
		}
	}
}

FString FBlueprintNodeLibrary::ToDisplayName(const FString& Name, bool bStripClassPrefix)
{
	FString Source = Name;
	// "ACharacter", "UAudioComponent" -> 앞의 A/U 접두사를 뗀다
	if (bStripClassPrefix && Source.size() > 1 && (Source[0] == 'A' || Source[0] == 'U') && std::isupper(static_cast<unsigned char>(Source[1])))
		Source = Source.substr(1);
	// bool 인자의 b 접두사 ("bReset" -> "Reset")
	if (Source.size() > 1 && Source[0] == 'b' && std::isupper(static_cast<unsigned char>(Source[1])))
		Source = Source.substr(1);

	FString Result;
	for (size_t Index = 0; Index < Source.size(); ++Index)
	{
		const unsigned char C = static_cast<unsigned char>(Source[Index]);
		if (Index > 0 && std::isupper(C))
		{
			const unsigned char Prev = static_cast<unsigned char>(Source[Index - 1]);
			const bool bNextLower = Index + 1 < Source.size() && std::islower(static_cast<unsigned char>(Source[Index + 1]));
			// "AddMovement" -> "Add Movement", "HTTPRequest" -> "HTTP Request"
			if (std::islower(Prev) || std::isdigit(Prev) || (std::isupper(Prev) && bNextLower))
				Result += ' ';
		}
		if (C == '_')
		{
			Result += ' ';
			continue;
		}
		Result += static_cast<char>(C);
	}
	return Result;
}

// ---------------- 실행 ----------------

namespace
{
	constexpr int32 MaxDepth = 256;        // 순수 노드·실행 핀을 따라 들어가는 깊이
	constexpr int32 MaxSteps = 100000;     // 이벤트 한 번에 실행하는 노드 수 (무한 루프 막기)

	struct FPendingDelay
	{
		std::shared_ptr<const FBPGraphSet> Owner;
		const FBPGraph* Graph = nullptr;
		int32 NodeId = 0;
		FString ExecPin;
		float Remaining = 0.0f;
		TArray<FBlueprintExecContext::FStoredOutput> Outputs;
	};

	std::unordered_map<const AActor*, TArray<FPendingDelay>>& GetDelays()
	{
		static std::unordered_map<const AActor*, TArray<FPendingDelay>> Delays;
		return Delays;
	}

	bool HasNodeOfType(const FBPGraph& Graph, const FString& Type)
	{
		for (const FBPNode& Node : Graph.Nodes)
			if (Node.Type == Type)
				return true;
		return false;
	}

	const FBPNode* FindNodeOfType(const FBPGraph& Graph, const FString& Type)
	{
		for (const FBPNode& Node : Graph.Nodes)
			if (Node.Type == Type)
				return &Node;
		return nullptr;
	}

	// 이벤트 하나를 실행한다. SetOutputs로 이벤트 출력 핀 값을 채운다.
	void RunEvent(AActor* Actor, const FString& EventType, const std::function<void(FBlueprintExecContext&, const FBPNode&)>& SetOutputs = nullptr)
	{
		if (!Actor)
			return;
		std::shared_ptr<const FBPGraphSet> Owner = FBlueprintGraphRuntime::FindEventOwner(Actor->GetClass(), EventType);
		if (!Owner)
			return;
		const FBPNode* Event = FindNodeOfType(Owner->EventGraph, EventType);
		if (!Event)
			return;
		FBlueprintExecContext Ctx(Actor, Owner->EventGraph, Owner);
		if (SetOutputs)
			SetOutputs(Ctx, *Event);
		Ctx.ExecuteNode(*Event);
	}
}

void FBlueprintExecContext::Halt()
{
	bFailed = true;
}

bool FBlueprintExecContext::CallFunction(const FString& Name, const TArray<FBPValue>& Args, TArray<FBPValue>& OutReturns)
{
	OutReturns.Empty();
	if (bFailed)
		return false;
	const FBPFunction* Callee = Owner ? Owner->FindFunction(Name) : nullptr;
	if (!Callee)
	{
		HTR_LOG(Warning, "Blueprint graph: function {} not found", Name);
		return false;
	}
	for (const FBPVariable& Output : Callee->Outputs)
		OutReturns.Add(DefaultOf(Output.Type));
	const FBPNode* Entry = FindNodeOfType(Callee->Graph, "FunctionEntry");
	if (!Entry)
		return false;
	// 함수가 자기를 부르는 재귀도 같은 깊이 한도로 막는다.
	if (Depth + 1 > MaxDepth)
	{
		HTR_LOG(Warning, "Blueprint graph: function calls too deep in {} (recursion?)", Name);
		bFailed = true;
		return false;
	}

	// 함수마다 새 문맥: 자기 그래프, 새 지역 변수, 시작 노드 출력 = 인자
	FBlueprintExecContext Child(Self, Callee->Graph, Owner);
	Child.Function = Callee;
	Child.Depth = Depth + 1;
	Child.Steps = Steps;
	for (const FBPVariable& Local : Callee->Locals)
	{
		FBPValue Value = Local.Default;
		Value.Type = Local.Type;
		Child.Locals.Add(FLocalValue{ Local.Name, Value });
	}
	for (int32 Index = 0; Index < Callee->Inputs.Num(); ++Index)
		Child.SetOutput(*Entry, Callee->Inputs[Index].Name, Index < Args.Num() ? Args[Index] : Callee->Inputs[Index].Default);

	Child.ExecuteNode(*Entry);
	Steps = Child.Steps;   // 무한 루프 한도는 이벤트 하나 전체에 건다
	if (Child.bFailed)
	{
		bFailed = true;    // 함수 안에서 자기 액터를 지웠거나 한도를 넘었다: 부른 쪽도 멈춘다
		return false;
	}
	// Return Node에 닿지 않고 끝났으면 출력은 기본값이다.
	if (Child.bReturned)
		for (int32 Index = 0; Index < OutReturns.Num() && Index < Child.ReturnValues.Num(); ++Index)
			OutReturns[Index] = Child.ReturnValues[Index];
	return true;
}

FBPValue FBlueprintExecContext::GetLocal(const FString& Name) const
{
	for (const FLocalValue& Local : Locals)
		if (Local.Name == Name)
			return Local.Value;
	return FBPValue();
}

bool FBlueprintExecContext::SetLocal(const FString& Name, const FBPValue& Value)
{
	for (FLocalValue& Local : Locals)
		if (Local.Name == Name)
		{
			const EBPPinType Type = Local.Value.Type;
			Local.Value = Value;
			Local.Value.Type = Type;
			return true;
		}
	return false;
}

void FBlueprintExecContext::Return(const TArray<FBPValue>& Values)
{
	ReturnValues = Values;
	bReturned = true;
}

namespace
{
	// Int 출력이 Float 입력에 이어져 있으면 float로 바꿔 넘긴다 (UE의 자동 변환 노드와 같다).
	FBPValue ConvertForPin(const FBPValue& Value, const FBPPin& Pin)
	{
		if (Pin.Type == EBPPinType::Float && Value.Type == EBPPinType::Int)
			return FBPValue::MakeFloat(static_cast<float>(Value.Int));
		return Value;
	}
}

FBPValue FBlueprintExecContext::GetInput(const FBPNode& Node, const FString& PinName)
{
	const FBPPin* Pin = Node.FindPin(PinName, false);
	if (!Pin)
		return FBPValue();

	for (const FBPLink& Link : Graph.Links)
	{
		if (Link.ToPin != Pin->Id)
			continue;
		const FBPNode* FromNode = nullptr;
		const FBPPin* FromPin = Graph.FindPin(Link.FromPin, &FromNode);
		if (!FromPin || !FromNode)
			break;

		const FBPNodeDef* Def = FBlueprintNodeLibrary::Find(FromNode->Type);
		if (Def && Def->Kind == EBPNodeKind::Pure && Def->Evaluate)
		{
			if (bFailed || ++Depth > MaxDepth)
			{
				--Depth;
				if (!bFailed)
					HTR_LOG(Warning, "Blueprint graph: pure node chain too deep (loop?) in {}", Graph.Name);
				bFailed = true;
				return DefaultOf(Pin->Type);
			}
			FBPValue Value = Def->Evaluate(*this, *FromNode, *FromPin);
			--Depth;
			return ConvertForPin(Value, *Pin);
		}
		// 실행 노드의 출력: 그 노드가 실행될 때 남긴 값
		for (const FStoredOutput& Output : Outputs)
			if (Output.PinId == FromPin->Id)
				return ConvertForPin(Output.Value, *Pin);
		return DefaultOf(Pin->Type);
	}
	return Pin->Default;
}

void FBlueprintExecContext::SetOutput(const FBPNode& Node, const FString& PinName, const FBPValue& Value)
{
	const FBPPin* Pin = Node.FindPin(PinName, true);
	if (!Pin)
		return;
	for (FStoredOutput& Output : Outputs)
		if (Output.PinId == Pin->Id)
		{
			Output.Value = Value;
			return;
		}
	Outputs.Add(FStoredOutput{ Pin->Id, Value });
}

void FBlueprintExecContext::Continue(const FBPNode& Node, const FString& ExecPinName)
{
	const FBPPin* Pin = Node.FindPin(ExecPinName, true);
	if (!Pin || HasFailed())
		return;
	for (const FBPLink& Link : Graph.Links)
	{
		if (Link.FromPin != Pin->Id)
			continue;
		const FBPNode* Next = nullptr;
		Graph.FindPin(Link.ToPin, &Next);
		if (!Next)
			continue;
		if (++Depth > MaxDepth)
		{
			HTR_LOG(Warning, "Blueprint graph: execution too deep in {}", Graph.Name);
			bFailed = true;
		}
		else
		{
			ExecuteNode(*Next);
		}
		--Depth;
		break;   // 실행 출력 핀은 선 하나
	}
}

void FBlueprintExecContext::ScheduleDelay(const FBPNode& Node, const FString& ExecPinName, float Seconds)
{
	if (!Self || !Owner)
		return;
	TArray<FPendingDelay>& Delays = GetDelays()[Self];
	for (const FPendingDelay& Delay : Delays)
		if (Delay.Graph == &Graph && Delay.NodeId == Node.Id)
			return;   // 기다리는 중에 다시 들어오면 무시 (UE Delay와 같다)
	Delays.Add(FPendingDelay{ Owner, &Graph, Node.Id, ExecPinName, Seconds > 0.0f ? Seconds : 0.0f, Outputs });
}

void FBlueprintExecContext::ExecuteNode(const FBPNode& Node)
{
	if (HasFailed())
		return;
	if (++Steps > MaxSteps)
	{
		HTR_LOG(Warning, "Blueprint graph: more than {} nodes ran in one event of {} (infinite loop?)", MaxSteps, Graph.Name);
		bFailed = true;
		return;
	}
	const FBPNodeDef* Def = FBlueprintNodeLibrary::Find(Node.Type);
	if (Def && Def->Execute)
		Def->Execute(*this, Node);
}

std::shared_ptr<const FBPGraphSet> FBlueprintGraphRuntime::FindEventOwner(const UClass* Class, const FString& EventType)
{
	for (const UClass* It = Class; It; It = It->Super)
		if (std::shared_ptr<const FBPGraphSet> Graphs = FBlueprint::GetGraphs(It); Graphs && HasNodeOfType(Graphs->EventGraph, EventType))
			return Graphs;
	return nullptr;
}

bool FBlueprintGraphRuntime::NeedsTick(const UClass* Class)
{
	return FindEventOwner(Class, "EventTick") || FindEventOwner(Class, "Delay");
}

void FBlueprintGraphRuntime::RunConstructionScript(AActor* Actor)
{
	if (!Actor || (Actor->GetWorld() && Actor->GetWorld()->GetWorldType() == EWorldType::EditorPreview))
		return;
	// 부모 BP의 Construction Script부터 실행한다 (UE와 같다).
	TArray<std::shared_ptr<const FBPGraphSet>> Chain;
	for (const UClass* It = Actor->GetClass(); It; It = It->Super)
		if (std::shared_ptr<const FBPGraphSet> Graphs = FBlueprint::GetGraphs(It))
			Chain.Add(Graphs);
	for (int32 Index = Chain.Num() - 1; Index >= 0; --Index)
	{
		const FBPGraph& Graph = Chain[Index]->ConstructionScript;
		if (const FBPNode* Entry = FindNodeOfType(Graph, "ConstructionScript"))
		{
			// 묶음을 넘겨야 Construction Script에서도 이 BP의 함수를 부를 수 있다.
			FBlueprintExecContext Ctx(Actor, Graph, Chain[Index]);
			Ctx.ExecuteNode(*Entry);
		}
	}
}

void FBlueprintGraphRuntime::OnBeginPlay(AActor* Actor)
{
	RunEvent(Actor, "EventBeginPlay");
}

void FBlueprintGraphRuntime::OnTick(AActor* Actor, float DeltaSeconds)
{
	if (!Actor)
		return;
	RunEvent(Actor, "EventTick", [DeltaSeconds](FBlueprintExecContext& Ctx, const FBPNode& Event)
	{
		Ctx.SetOutput(Event, "Delta Seconds", FBPValue::MakeFloat(DeltaSeconds));
	});

	// 끝난 Delay를 이어서 실행한다. 실행하다 새 Delay가 생길 수 있으므로 끝난 것을 먼저 빼낸다.
	auto It = GetDelays().find(Actor);
	if (It == GetDelays().end())
		return;
	TArray<FPendingDelay> Due;
	TArray<FPendingDelay>& Delays = It->second;
	for (int32 Index = Delays.Num() - 1; Index >= 0; --Index)
	{
		Delays[Index].Remaining -= DeltaSeconds;
		if (Delays[Index].Remaining <= 0.0f)
		{
			Due.Add(std::move(Delays[Index]));
			Delays.RemoveAt(Index);
		}
	}
	if (Delays.IsEmpty())
		GetDelays().erase(It);

	for (int32 Index = Due.Num() - 1; Index >= 0; --Index)
	{
		const FPendingDelay& Delay = Due[Index];
		const FBPNode* Node = Delay.Graph->FindNode(Delay.NodeId);
		if (!Node)
			continue;
		FBlueprintExecContext Ctx(Actor, *Delay.Graph, Delay.Owner);
		Ctx.Outputs = Delay.Outputs;
		Ctx.Continue(*Node, Delay.ExecPin);
		if (Ctx.HasFailed())
			break;   // 액터가 지워졌을 수 있다
	}
}

void FBlueprintGraphRuntime::OnEndPlay(AActor* Actor)
{
	RunEvent(Actor, "EventEndPlay");
	GetDelays().erase(Actor);
}

void FBlueprintGraphRuntime::OnActorBeginOverlap(AActor* Actor, AActor* OtherActor)
{
	RunEvent(Actor, "EventActorBeginOverlap", [OtherActor](FBlueprintExecContext& Ctx, const FBPNode& Event)
	{
		Ctx.SetOutput(Event, "Other Actor", FBPValue::MakeObject(OtherActor));
	});
}

void FBlueprintGraphRuntime::OnActorEndOverlap(AActor* Actor, AActor* OtherActor)
{
	RunEvent(Actor, "EventActorEndOverlap", [OtherActor](FBlueprintExecContext& Ctx, const FBPNode& Event)
	{
		Ctx.SetOutput(Event, "Other Actor", FBPValue::MakeObject(OtherActor));
	});
}
