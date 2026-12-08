# Techlab4_Week14_Team8 — 지형, 폴리지, 내비게이션, 머티리얼 구조

> 크래프톤 정글 게임테크랩 4기 · 14주차 (2026-11-26 ~ 2026-12-03) · 8팀
> 13주차 엔진을 복사해서 시작했습니다 (`Week13 프로젝트 복사`).

## 개요

하이트맵 지형(Landscape)을 만들고 조각·칠하는 도구, 그 위에 나무와 풀을 심는 폴리지 도구, 지형이 바뀌면 다시 빌드되는 NavMesh를 만들었습니다.
머티리얼을 언리얼의 Interface / Material / Instance 구조로 바꾸고, 서브시스템과 블루프린트 함수를 추가했습니다.

## 팀

`SeokwonPark`(박석원), `Jonggon Kim`, `권혜원`, `minkyole`

## 주요 기능

- Landscape: 새로 만들기·가져오기, 조각(Sculpt·Smooth·Flatten·Ramp·Noise·Erosion·Hydro·Mirror), SplatMap 칠하기, 저장과 실행 취소, 모핑
- Foliage: Paint·Erase·Single·Fill, 인스턴스 선택, 인스턴싱 그리기와 거리 컬링
- NavMesh: 지형 편집 후 바뀐 타일만 다시 빌드, Splat 경로 비용
- 머티리얼: `UMaterialInterface` / `UMaterial` / `UMaterialInstance`
- 서브시스템 컬렉션, `DebugDrawSubsystem`
- 블루프린트 함수·지역 변수, `TArray` 프로퍼티, Cast To 노드
- BlendSpace 2D, Skeleton 에디터, Aim Offset

## 내가 맡은 부분

- **Landscape**: 새 지형 만들기·가져오기, 브러시 커서와 조각 도구 전부, Alpha·Pattern 브러시, SplatMap 칠하기와 Splat 블렌드 셰이더, Forward·Deferred 머티리얼 연결, 저장·실행 취소
- **Foliage**: 인스턴싱 그리기·거리 컬링·씬 저장, Paint/Erase/Single/Fill, 선택과 Reapply
- **NavMesh**: 지형 편집 후 자동 재빌드와 타일 단위 재빌드, NavMesh 오버레이 액터
- **엔진 구조**: 머티리얼 시스템 개편, 서브시스템 컬렉션과 레벨 로드·언로드 연결, `DebugDrawSubsystem`
- **블루프린트·애니메이션**: 함수 그래프와 지역 변수, `FArrayProperty`, Cast To, BlendSpace 2D, `USkeleton`·Aim Offset
- **에디터**: AnimBlueprint·SkeletalMesh·PhysicsAsset·시퀀서·UI 에디터를 UE5 레이아웃으로 개편, Compile 버튼, ShowFlag 메뉴, HitoriDark 테마
- **게임 흐름**: PlayerStart와 레벨 전환 트리거, 시연용 씬

## 구조

```mermaid
flowchart LR
    Tools["Landscape 모드<br/>Sculpt · Paint · Manage"] --> HM["Heightmap"]
    Tools --> Splat["SplatMap 레이어"]
    HM --> LC[ULandscapeComponent]
    Splat --> Mat["Splat 블렌드 머티리얼"]
    LC --> Mat
    HM -->|바뀐 타일| Nav["NavMesh 타일 재빌드"]
    FT["Foliage 모드<br/>Paint · Erase · Fill"] --> FI["Foliage 인스턴스<br/>거리 컬링 · 인스턴싱"]
    LC --> FI
```

```mermaid
classDiagram
    UMaterialInterface <|-- UMaterial
    UMaterialInterface <|-- UMaterialInstance
    UMaterialInstance --> UMaterialInterface : Parent
```

## 빌드 및 실행

1. 서브모듈을 받습니다: `git submodule update --init --recursive`
2. `SlnGenerator.bat`으로 `Hitori.slnx`를 생성합니다.
3. Visual Studio 2022에서 `x64`로 빌드하고 에디터에서 `HitoriProject`를 엽니다.

## 저장소 이력

이전: [Week13](https://github.com/Seokwon-Park/Techlab4_Week13_Team8) · 다음: [Week15](https://github.com/Seokwon-Park/Techlab4_Week15_Team7)
