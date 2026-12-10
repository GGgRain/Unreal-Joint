# Joint 파일 연결: Joint 매니저와 파일을 잇는 하나의 인터페이스

상태: 1~4단계 구현(커밋 전, 3단계는 직접 확인 대기). 2-F는 범위 밖(D12). 브랜치: `feature/joint-text-integration` (`aef31bf` 이후).

> 이 문서는 [JointFileLinkPlan.md](JointFileLinkPlan.md)의 한국어판입니다. 두 문서의 내용은 같습니다.

이 계획은 Joint 매니저를 에셋 밖의 파일과 잇는 두 가지 방식을 하나로 대체합니다.

- **Script Linker**(Joint 2.13): 파서가 파일을 Joint 매니저로 가져오고, 나중에 다시 가져옵니다.
- **텍스트 시스템**(Joint Text API, PR #41): Joint 매니저를 `joint-text` 문서 하나와 동기화합니다.

결과는 운영체제의 인터페이스처럼 설계한 하나의 인터페이스입니다. **연산은 적고 단순하게, 그 뒤의 보장은 강하게** 만듭니다. 어떤 언어로 쓴 파일이든 **형식(format)**을 거쳐 Joint에 들어옵니다. 형식은 파일을 `joint-text` 문서로, 또 문서를 파일로 바꾸는 작은 드라이버입니다. JointDSL은 Joint 밖에서 만든 첫 형식이고, 이 설계의 기준입니다.

Script Linker에서 호환성 때문에 남기는 것은 없습니다. 쓸모 있던 발상인 "갈아 끼울 수 있는 파서"는 형식 인터페이스가 됩니다. 나머지는 모두 대체하거나 제거합니다.

## 목차

1. [배경](#1-배경)
2. [목표와 범위 밖](#2-목표와-범위-밖)
3. [원칙](#3-원칙)
4. [인터페이스](#4-인터페이스)
5. [인터페이스의 내부](#5-인터페이스의-내부)
6. [기준 형식 JointDSL](#6-기준-형식-jointdsl)
7. [제거하거나 대체하는 것](#7-제거하거나-대체하는-것)
8. [단계](#8-단계)
9. [테스트](#9-테스트)
10. [위험](#10-위험)
11. [결정 사항](#11-결정-사항)
12. [보류: 섹션과 부분 소유](#12-보류-섹션과-부분-소유)
13. [함께 고칠 문서와 사용처](#13-함께-고칠-문서와-사용처)
14. [부록: 현재 코드](#14-부록-현재-코드)

## 1. 배경

### 1.1 Script Linker

```text
파일 선택 → 파서 선택(+옵션) → UJointScriptParser::HandleImporting
   └ 파일을 줄 단위로 나눔 → 줄마다 ParseTextData
        └ 파서가 직접 노드를 만듦, 예) GetOrCreateBaseNodesById(File, "Row1")
        └ LinkNodeWithScript가 노드 ↔ 매핑 키를 기록
→ MarkPackageDirty
```

- 연결 정보가 두 곳에 나뉘어 있습니다.
  - 프로젝트 설정(`UJointScriptSettings::ScriptLinkData`, `Config/DefaultJointScriptSettings.ini`): 파일마다 파서 클래스, 파서 옵션(파서를 `SaveGame` 바이너리로 직렬화한 것), Joint 매니저마다 "매핑 키 → 노드 guid" 표를 둡니다.
  - 각 에디터 노드: `UJointEdGraphNode::ExternalSourceEntry`, 즉 그 노드가 어느 파일에서 왔는지.
- 함께 배포되는 파서는 Joint Native의 CSV/TSV 파서(`JSP_CSVTSVParser`, 블루프린트) 하나뿐입니다. 실험적인 파서이며, 나머지와 함께 제거합니다(7장).
- 코드에서 확인한 약점:
  - 파일 경로가 파일 선택 창에서 고른 절대 경로입니다. 다른 PC나 CI에서는 다시 가져오기가 깨집니다.
  - 프로젝트의 모든 연결이 설정 파일 하나에 있습니다. 병합 충돌이 나고, 에셋 이름을 바꾸면 연결이 따라가지 않습니다.
  - 바꾸기 전에 검사하지 않습니다. 파서가 줄마다 노드를 만들기 때문에, 중간에 실패하면 일부만 가져온 상태로 남습니다(에디터 트랜잭션으로만 되돌릴 수 있음).
  - 가져온 뒤 컴파일하지 않고, 미리 보기(드라이런)도 없습니다.
  - 다시 가져오기가 상세 패널 커스터마이징 코드(`Reimport_FJointScriptLinkerDataElement`) 안에 있고, 명령줄 진입점이 없습니다.
  - 썸네일 오버레이가 Joint 매니저 썸네일을 그릴 때마다 설정 전체를 읽습니다.

### 1.2 텍스트 시스템

```text
문서 읽기 → 구조·값 검사 → 계획(create/remove/update/link…) → 적용 → 컴파일 → 저장
   어느 단계에서 실패하든 아무것도 바뀌지 않음
```

- 연결 정보는 에셋 안에 있습니다: `UJointEdGraph::TextSource`(상대 경로), `bTextSourceReadOnly`, `NodeTextIds`(에디터 노드 guid → id). 에셋 레지스트리 태그 `JointTextSource`로 연결을 노출합니다.
- `UJointTextSyncSubsystem`이 연결된 파일을 감시하다가 바뀐 문서를 적용하고, 저장한 에셋을 문서로 내보내고, 이름 변경과 삭제를 따라가고, 저장하지 않은 변경을 백업합니다.
- 도구: `JointScript` 커맨드릿, `JointScript.ps1`, `joint_text.py`(오프라인), `joint_scripting`(에디터 Python), 카탈로그와 JSON 스키마.
- 강점: 검사, 원자적 적용, 컴파일 검사, 드라이런, id·guid·번역 키 유지, 에디터 없이 사용 가능, 자동화 테스트 24개.
- 약점:
  - 형식이 JSON 하나뿐입니다.
  - 필요할 때마다 기능을 붙여 API가 커졌습니다(`UJointScriptingLibrary` 함수 19개, 커맨드릿 작업 7개와 옵션 15개).
  - 같은 일을 하는 진입점이 겹칩니다(`ApplyTextToJointManager`와 `ApplyTextFileToJointManager`, `GetTextFilePath`·`GetLinkedTextFilePath`·`GetDefaultTextFilePath`, `validate`와 `apply -DryRun`).
  - 에디터 UI가 없습니다.
- 아직 릴리스 전(`dev`에 병합만 됨)이라, 호환성 부담 없이 API를 바꿀 수 있습니다.

### 1.3 지금의 JointDSL

JointDSL(별도 플러그인, 저장소 `Unreal-Joint-DSL`)은 Joint 그래프를 위한 언어입니다. 객체, 템플릿, 공유 어휘(`JointScripts/_dsl/*.jdsl`) import, 대본 형식의 대사 줄을 지원합니다. Joint의 텍스트 입력 수단 가운데 가장 완성도가 높고, 이 계획이 기반으로 삼는 프로젝트입니다(6장).

JointDSL은 텍스트 시스템을 거쳐 Joint에 들어오는데, 텍스트 시스템이 못 하는 부분을 우회해서 메우고 있습니다.

```text
JM_A.jdsl ──joint_dsl.py compile──▶ JM_A.joint.json ──읽기 전용 연결──▶ JM_A (Joint 매니저)
   ▲ _dsl/*.jdsl을 import
   └ UJointDslSubsystem이 .jdsl 파일과 어휘 파일을 감시해 JM_A.joint.json을 다시 만들고,
     UJointTextSyncSubsystem이 새 문서를 보고 적용
```

- `.jdsl` 파일마다 중간 파일 `.joint.json`이 생깁니다.
- 에디터가 컴파일된 문서를 덮어쓰지 않도록 읽기 전용 플래그를 씁니다.
- `.jdsl` 파일과 그 파일이 import하는 어휘를 감시하는 두 번째 파일 감시기(`UJointDslSubsystem`)가 있습니다.
- Joint의 `JointScript`와 별도로 `check`, `build`, `apply`용 커맨드릿(`JointDsl`)과 래퍼(`JointDsl.ps1`)를 따로 가집니다.

### 1.4 문제

- Script Linker와 텍스트 시스템은 서로를 모릅니다. Joint 매니저 하나를 양쪽에 연결할 수 있고, 그러면 서로의 노드를 지웁니다.
- 목적과 이름이 겹칩니다(`JointScriptLinker`, `JointScriptParser`, `JointScriptSettings` 옆에 `JointScriptingLibrary`와 `JointScript` 커맨드릿).
- JointDSL 같은 언어가 Joint에 끼울 자리가 없어서, 중간 파일을 중심으로 감시기·커맨드릿·연결 방식을 다시 만들고 있습니다.

## 2. 목표와 범위 밖

목표:

- Joint 매니저를 파일로 내보내고 파일에서 들여오는 **작은 인터페이스 하나**. C++, 블루프린트, Python, 커맨드릿, 에디터 UI에서 같은 연산을 같은 이름과 같은 결과로 씁니다.
- **모든 연산 뒤에 강한 보장**(4.1)을 둡니다. 누가 호출하든 같습니다.
- 확장 지점은 **형식** 하나뿐입니다. 형식은 파일을 `joint-text` 문서로, 또 문서를 파일로 바꿉니다. Joint가 직접 제공하는 형식은 `joint-text` 하나입니다.
- JointDSL은 형식이 됩니다. 중간 문서, 두 번째 감시기, 두 번째 커맨드릿이 필요 없어집니다.

범위 밖:

- Script Linker와의 호환성: 연결 이전, 파서 함수 지원, 사용 중단 유예 기간 모두 없습니다.
- 디스크에 저장되는 `joint-text` v1 문서 형식의 변경.
- 양쪽에서 동시에 고친 내용의 병합(3-way merge).
- 런타임(에디터 밖)에서의 연결 사용.
- 섹션(파일 하나 → Joint 매니저 여러 개)과 부분 소유(파일이 그래프의 일부만 맡음). 12장에 방향만 적고 일정에는 넣지 않습니다.

## 3. 원칙

1. **연산은 적게, 각 연산은 완전하게.** 연산 하나는 한 가지 일을 모든 검사와 함께 끝까지 합니다. 같은 일을 하는 두 번째 방법도, 검사를 건너뛰는 축약판도 없습니다.
2. **보장은 인터페이스 아래에 둡니다.** 검사, 원자성, 컴파일 검사, 충돌 방지, 동기화는 구현의 몫입니다. 호출하는 쪽이 빠뜨릴 수 없고, 형식이 우회할 수 없습니다.
3. **데이터 모델은 하나입니다.** Joint가 적용하고 내보내는 것은 `joint-text`뿐입니다. 형식의 일은 문서를 만들면 끝납니다.
4. **단순한 경우에는 비용이 없어야 합니다.** `.joint.json`이나 `.jdsl` 파일 연결은 에셋에 경로 하나를 적는 것으로 끝납니다. 그 확장자를 읽는 형식이 하나뿐이면 그 형식을 제안하고, 연결에 함께 저장합니다.
5. **모든 정보는 에셋과 파일에서 나옵니다.** 연결은 에셋에, id는 문서에 있고, 의존 파일은 형식이 알려 줍니다. 프로젝트 전체에 걸친 표는 없습니다.
6. **모든 노드의 출처는 정확해야 합니다.** 연결은 파일을 읽은 정확한 형식과 형식 버전을 기록하고, 모든 노드는 자기를 쓴 연결·형식·버전을 기록합니다. 같은 종류의 파일을 여러 형식이, 또는 한 형식의 여러 버전이 읽을 수 있습니다. 연결의 형식이나 버전은 절대 몰래 바뀌지 않습니다.

## 4. 인터페이스

### 4.1 보장

4.2의 모든 연산은 어느 진입점에서 호출하든 다음을 보장합니다.

| 보장 | 뜻 |
|---|---|
| 바꾸기 전 검사 | 입력 전체(형식 출력, 구조, 클래스, 값, 첨부 규칙, 참조)를 먼저 검사한 뒤에야 바꿉니다. |
| 원자성 | 실패한 연산은 아무것도 바꾸지 않습니다. 에셋, 연결, 파일이 모두 그대로입니다. |
| 컴파일 | 바뀐 Joint 매니저는 컴파일합니다. 컴파일 오류는 실패이며, 변경을 되돌립니다. |
| 식별 유지 | 노드 id, guid, 번역 키를 내보내기와 적용을 거쳐도 유지합니다. 다른 에셋에서의 참조도 계속 동작합니다. 적용이 정한 guid와 번역 키는 연결이 쓸 수 있는 파일에 다시 씁니다. |
| 몰래 덮어쓰지 않음 | 에셋에 없는 변경이 있는 파일은 덮어쓰지 않습니다. 저장하지 않은 변경이 있는 에셋은 파일을 적용하기 전에 백업합니다. |
| 미리 보기 | 바꾸는 연산에는 모두 드라이런이 있어, 계획을 돌려주고 결과를 컴파일해 봅니다. 드라이런은 에셋, 파일, 에디터의 Undo 기록을 바이트 단위까지 그대로 둡니다. |
| 어디서나 같은 결과 | 에디터, 커맨드릿, Python이 같은 코드를 실행하고 같은 결과 구조를 돌려줍니다. |
| 이식성 | 경로는 프로젝트 기준 상대 경로로 저장합니다. 특정 PC에 기대는 것이 없습니다. |
| 정확한 출처 | 파일은 항상 연결에 기록된 형식 클래스와 버전으로 읽습니다. 다른 형식이나 형식의 새 버전은 요청할 때만 씁니다. 모든 노드는 자기를 쓴 연결·형식·버전을 기록합니다. |

### 4.2 연산

연산은 15개이고 다섯 그룹으로 나뉩니다. C++와 블루프린트에서는 `UJointScriptingLibrary`의 정적 함수입니다. Python과 커맨드릿도 같은 이름을 씁니다.

| 그룹 | 연산 | 하는 일 |
|---|---|---|
| 에셋 | `CreateManager(PackagePath)` | 빈 Joint 매니저 에셋을 만듭니다. |
| | `Compile(Manager)` | 컴파일하고 메시지를 돌려줍니다. |
| | `Save(Manager)` | 저장합니다. 컴파일 오류가 있는 Joint 매니저는 거부합니다. |
| 문서 | `ExportText(Manager)` | Joint 매니저를 `joint-text` 문서로 돌려줍니다(메모리). |
| | `ApplyText(Manager, Text, Options)` | `joint-text` 문서를 적용합니다(메모리). |
| 파일 | `Export(Manager, File, Options)` | Joint 매니저를 형식을 거쳐 파일로 씁니다. `File`이 없으면 연결된 파일. |
| | `Apply(Manager, File, Options)` | 파일을 형식을 거쳐 적용합니다. `File`이 없으면 연결된 파일. |
| | `Validate(Manager, File)` | 아무것도 바꾸지 않고 파일을 Joint 매니저에 대해 검사·컴파일합니다. `bDryRun`과 `bCreateMissing`으로 부른 `Apply`와 같고, 적용·저장·파일 쓰기·동기화 기록을 하지 않습니다(D11). |
| | `Status(Manager, File)` | Joint 매니저를 파일과 비교합니다(기본 파일은 아래 "어느 파일인가" 참고): 일치, 어긋남, 파일 없음, 에셋 없음, 형식 변경, 오류. 아무것도 바꾸지 않습니다. |
| 연결 | `Link(Manager, File, Options)` | Joint 매니저를 형식과 함께 파일에 연결합니다. 옵션에 형식이 없으면, 확장자가 맞는 형식이 하나뿐일 때 그 형식을 씁니다. 여럿이면 후보를 나열한 `InvalidInput` 오류입니다. 형식 클래스와 버전은 연결에 저장합니다. |
| | `Unlink(Manager)` | 연결을 끊습니다. |
| | `GetLink(Manager)` | 연결 정보(`FJointFileLink`)를 돌려줍니다. 없으면 빈 값. |
| | `FindLinkedManagers(File)` | 그 파일에 연결된 Joint 매니저들. `File`이 비어 있으면 연결된 전부. 에셋 레지스트리를 씁니다. |
| | `GetNodeSource(Manager, NodeGuid)` | 노드의 출처(`FJointNodeSource`, 5.2): 파일, 형식, 형식 버전, 문서 id, 그리고 형식이 알려 준 경우 파일 안의 위치. 에디터 노드 guid와 노드 인스턴스 guid를 모두 받습니다. |
| 카탈로그 | `WriteCatalog(Directory)` | `joint-catalog.json`과 `joint-text.schema.json`을 씁니다. |
| | `GetScriptsDirectory()` | 프로젝트의 `JointScripts` 폴더(기본 문서와 카탈로그 위치). `-root`를 주면 그 폴더. |

옵션:

```cpp
struct FJointApplyOptions
{
	bool bDryRun = false;
	bool bSave = false;
	bool bCreateMissing = false;       // 문서가 가리키는 Joint 매니저를 새로 만듦
	bool bAllowAssetMismatch = false;  // `asset`이 다른 Joint 매니저를 가리키는 문서도 적용
	bool bAcceptFormatChange = false;  // 연결의 버전과 호환되지 않는 형식 버전으로 읽기(5.1)
	bool bWriteBack = true;            // 적용 뒤 표준 형태의 문서를 쓸 수 있는 파일에 다시 씀
};
struct FJointExportOptions
{
	bool bDryRun = false;
	bool bIncludeLayout = true;        // false: 노드 레이아웃을 뺌(diff 축소, decompile)
	TSoftClassPtr<UJointFileFormat> Format;   // 연결되지 않은 파일의 형식
	bool bOverwrite = false;           // Joint 매니저에 없는 변경이 있거나 그 문서가 아닌 파일도 덮어씀
};
struct FJointLinkOptions    { TSoftClassPtr<UJointFileFormat> Format; TMap<FName, FString> FormatOptions; bool bReadOnly = false; };
```

- 연결된 파일로 `Export`하면 그 파일을 갱신합니다(형식의 `Write`, 5.1). 다른 파일로 `Export`하면 새로 만듭니다. **몰래 덮어쓰지 않습니다:**
  - 다른 Joint 매니저에 연결된 파일은 `bOverwrite`여도 쓰지 않습니다(`Conflict`).
  - 연결된 파일이 마지막 동기화 이후 바뀌었고, 대기 중인 동기화도 아니며, Joint 매니저와 다르면 거부합니다(`Conflict`). 동기화도 저장할 때 같은 검사를 씁니다.
  - 연결되지 않은 기존 파일은 이 Joint 매니저를 가리키는 `joint-text` 문서일 때만 씁니다. 그 밖에는 `Conflict`입니다.
  - `bOverwrite`(`-force`)는 뒤의 두 경우를 덮어씁니다.
- **연결되지 않은 파일의 형식:** `FJointExportOptions::Format`, 없으면 `.json` 파일은 `joint-text`, 그 밖에는 확장자가 맞는 유일한 형식. 맞는 형식이 없거나 여럿이면 `InvalidInput`(여럿이면 목록을 보여 줌). `None` 형식은 거부하고, `CreateOnly` 형식은 새로 만들기만 합니다. 연결된 파일은 연결의 형식으로만 쓰며, 다른 `Format`은 `InvalidInput`("다시 연결하세요")입니다.
- 저장한 적용 뒤의 다시 쓰기는 파일이 적용이 읽은 내용 그대로일 때만 `bOverwrite`를 씁니다. 그 사이에 바뀌었으면 `Conflict`("적용 중에 바뀜")를 알립니다.
- **어느 파일인가.** `Export`, `Apply`, `Status`는 주어진 `File`을 씁니다. 없으면 연결된 파일, 연결도 없으면 `joint-text` 형식의 기본 문서 `JointScripts/<패키지 경로>.joint.json`을 씁니다(지금의 규칙, 예: `/Game/Narrative/JM_A` → `JointScripts/Game/Narrative/JM_A.joint.json`). 연결하지 않은 문서도 지금처럼 쓸 수 있습니다. 연결되지 않은 파일은 확장자가 맞는 유일한 형식(`.json`은 `joint-text`)으로 읽고, 맞는 형식이 없거나 여럿이면 `InvalidInput`이며 그때는 형식을 정해 연결해야 합니다.
- `Apply`와 `ApplyText`는 어떤 모드에서든 검사와 컴파일을 하며, 컴파일은 끌 수 없습니다. `bDryRun`은 하나의 트랜잭션 안에서 적용·컴파일한 뒤 되돌리며, 실행 취소 기록은 그대로 남습니다. `Validate`는 `bCreateMissing`을 더한 그 드라이런이며, 따로 연산으로 둡니다(D11).
- `Save`는 항상 먼저 컴파일하고, 컴파일 오류가 있는 Joint 매니저는 저장하지 않습니다(D11).
- 아직 Joint 매니저가 없는 문서의 드라이런(`bCreateMissing`)은 임시 Joint 매니저에서 검사하고 컴파일합니다. JointDSL이 새 파일을 검사할 때 이 경로를 씁니다.
- **다시 쓰기.** 저장한 적용(`bSave`)이 끝나면, 적용이 정한 guid와 번역 키를 담은 표준 형태의 문서를 연결이 쓸 수 있는 파일에 다시 씁니다(`bWriteBack`, 명령줄에서는 `-noexport`로 끔). 읽기 전용 형식은 이 값을 담을 수 없습니다. 대신 id가 안정적이고 번역 키는 에셋·노드 id·속성 경로로 정해지므로, 같은 파일을 다시 적용하면 같은 키가 나옵니다. 저장하지 않은 적용은 이 쓰기를 에셋 저장 때 동기화에 맡깁니다(D11). 파일을 읽은 형식은 파일을 갱신할 수 있어야 합니다(`EJointFormatWrite::Full`). 만들기만 하는 형식(`.jdsl`처럼 텍스트가 원본인 DSL)은 파일을 그대로 둡니다. 적용이 방금 만든 Joint 매니저(`bCreateMissing`)도 같습니다. 다시 쓰기가 돌 때는 아직 연결되지 않았기 때문입니다.
- `bCreateMissing`을 켜면, 문서가 가리키는 Joint 매니저가 없을 때 `Apply`가 새로 만듭니다(이때 `Manager`는 null이고 에셋 이름은 문서가 정합니다).
- `bAcceptFormatChange`를 켜면, 연결된 형식의 현재 버전이 연결에 기록된 버전과 호환되지 않을 때에도(5.1) `Apply`가 현재 버전으로 파일을 읽고 새 버전을 기록합니다(5.3). 형식 클래스 자체를 바꾸려면 다시 `Link`합니다.
- `Link`는 매번 `FJointLinkOptions::bReadOnly`대로 읽기 전용 여부를 정하며, 이전 상태를 유지하지 않습니다(D11). 같은 파일을 형식 없이 다시 연결하면 형식은 유지됩니다. `FormatOptions`는 형식에 대해 검사하며(5.4), 같은 파일을 같은 형식으로 다시 연결하면 옵션만 바뀝니다.
- `Status`는 계획만 세웁니다. 컴파일하지 않고, 비교를 할 수 있었으면 상태와 상관없이 성공합니다. 일치하는 파일은 동기화된 것으로 기록합니다.

결과 타입은 하나입니다.

```cpp
USTRUCT(BlueprintType)
struct FJointScriptResult
{
	bool bSucceeded;
	FString Message;                     // 한 줄 요약(지금과 같음)
	EJointScriptErrorCode ErrorCode;     // None, InvalidInput, Drift, FormatChanged, ApplyFailed, CompileFailed, SaveFailed, Conflict, Environment
	TArray<FJointScriptMessage> Messages;
	FString Plan;                        // 계획된 작업의 JSON (apply, 드라이런, status)
	EJointLinkState State;               // Status: InSync, Drift, MissingFile, MissingAsset, FormatChanged, Error
	UJointManager* Manager;              // 작업한 Joint 매니저(예: Apply가 만든 것)
	bool bCreated;                       // Apply가 Joint 매니저를 만들었음
	FString File;                        // 읽거나 쓴 파일(절대 경로)
	TArray<FString> Dependencies;        // Apply, Validate, Status: 형식이 함께 읽은 다른 파일(절대 경로)
};

USTRUCT(BlueprintType)
struct FJointScriptMessage
{
	EJointScriptSeverity Severity;       // Info, Warning, Error
	FString Message;
	FString File;  int32 Line; int32 Column;   // 형식이 알려 준 원본 위치
	FGuid NodeGuid;                            // 검사·적용·컴파일이 알려 준 노드 인스턴스(D11)
};
```

### 4.3 진입점

| 진입점 | 모양 |
|---|---|
| C++ / 블루프린트 | `UJointScriptingLibrary::<연산>` |
| Python | `joint_scripting.<연산>` (`export`, `apply`, `status`, `link`, `unlink`, …). 실패하면 결과를 담은 `JointScriptError`를 발생. 문서는 사전(dict)으로도 줄 수 있음(`apply(document_dict, …)`는 `ApplyText`를 호출) |
| 커맨드릿 | `-run=JointScript -op=<연산>`: `create`, `compile`, `export`, `apply`, `validate`, `status`, `link`, `unlink`, `catalog`. 옵션 `-asset=`, `-path=`(파일 또는 폴더), `-format=`(`link`, `export`), `-force`(`export`), `-dryrun`, `-create`, `-readonly`, `-allowmismatch`, `-acceptformat`, `-noexport`, `-nolayout`, `-root=`, 대상 선택 `-linked`, `-all`, `-under=`. 지금의 옵션 이름을 유지(D9). 바꾸는 작업은 항상 저장. `-path=`는 에셋 하나의 파일(`export`, `link`)과 카탈로그 폴더도 지정 |
| `JointScript.ps1` | 커맨드릿과 같은 이름. 에디터가 프로젝트를 열고 있으면 바꾸는 작업을 거부 |
| 에디터 | Joint Script Management 탭, 가져오기 팝업, 에셋 메뉴, 썸네일 오버레이. 모두 위의 연산을 호출(5.6) |
| 오프라인 | `joint_text.py`(카탈로그 조회, 문서 검사). 엔진 불필요, 변경 없음 |

커맨드릿 보고서(`-report=`)는 지금의 구조(`format`, `version`, `op`, `exitCode`, `results[]`의 `asset`, `file`, `status`, `succeeded`, `errorCode`, `message`, `messages`, `operations`)를 `version` 2로 유지합니다. 메시지에 `file`, `line`, `column`, `nodeGuid`가, 결과에 `state`와 `format`이 추가되고, `errorCode`는 `EJointScriptErrorCode` 이름이 됩니다. 종료 코드는 오류 코드에서 정해집니다: 0 성공, 1 잘못된 입력·어긋남·형식 변경·충돌, 2 적용·컴파일·저장 실패, 3 환경 오류. `inSync`가 아닌 `status`는 1로 끝납니다.

## 5. 인터페이스의 내부

### 5.1 형식

`UJointScriptParser`를 유일한 확장 지점인 `UJointFileFormat`으로 교체합니다.

```cpp
UENUM() enum class EJointFormatWrite : uint8
{
	None,        // 읽기 전용: 이런 파일로의 연결은 읽기 전용
	CreateOnly,  // Joint 매니저로 새 파일은 쓸 수 있지만(예: decompile), 연결된 파일은 갱신하지 못함
	Full,        // 연결된 파일을 갱신할 수 있음: 연결이 양방향
};

UCLASS(Abstract, Blueprintable)
class JOINTEDITOR_API UJointFileFormat : public UObject
{
	/** 이 형식이 읽는 확장자. 예) ".jdsl". 연결할 때의 후보일 뿐이며, 여러 형식이 같은 확장자를 읽을 수 있습니다. */
	UPROPERTY(EditDefaultsOnly) TArray<FString> Extensions;

	/** 같은 파일이 다른 문서로 읽힐 수 있게 바뀔 때마다 형식 작성자가 올립니다. */
	UPROPERTY(EditDefaultsOnly) int32 FormatVersion = 1;

	/** 이 버전이 검토 없이 읽을 수 있는 가장 오래된 연결 버전. 검토가 필요한 변경이면 FormatVersion과 같게 둡니다. */
	UPROPERTY(EditDefaultsOnly) int32 CompatibleSinceVersion = 1;

	UPROPERTY(EditDefaultsOnly) EJointFormatWrite WriteSupport = EJointFormatWrite::None;

	/** 파일을 joint-text 문서로 바꿉니다. */
	UFUNCTION(BlueprintNativeEvent) FJointFormatResult Read(const FString& File);

	/** joint-text 문서를 파일로 씁니다. bNewFile: 기존 파일 갱신이 아니라 새로 만드는 경우. */
	UFUNCTION(BlueprintNativeEvent) FJointFormatResult Write(const FString& Document, const FString& File, bool bNewFile);

	/** 확장자가 맞는 파일이 문서인지(예: 어휘 파일은 아님). 폴더 검색은 문서가 아닌 파일을 건너뜁니다. 기본값: true. */
	UFUNCTION(BlueprintNativeEvent) bool IsDocument(const FString& File) const;
};

USTRUCT(BlueprintType)
struct FJointFormatResult
{
	bool bSucceeded;
	EJointScriptErrorCode ErrorCode;        // 실패 원인. None이면 Read는 InvalidInput, Write는 Environment(예: 도구가 없으면 Environment)
	FString Document;                       // Read가 만든 joint-text v1 문서
	TArray<FJointScriptMessage> Messages;   // 원본 위치 포함
	TArray<FString> Dependencies;           // 문서를 만드는 데 읽은 다른 파일(import, 어휘)
	TMap<FString, FJointSourceLocation> SourceMap;   // 선택: 노드 id → 그 노드가 쓰인 파일·줄·열
};
```

- **옵션**은 형식의 `EditAnywhere` 속성입니다. 연결에는 클래스 기본값과 다른 것만 저장합니다(5.4).
- **형식의 식별:** 형식은 클래스와 `FormatVersion`의 조합입니다. 같은 종류의 파일을 읽는 다른 파서는 다른 클래스이고, 한 클래스의 파서가 바뀌면 `FormatVersion`이 올라갑니다. 형식은 클래스 레지스트리(C++와 블루프린트 하위 클래스)에서 찾습니다. 전역 등록이나 확장자 표는 없으므로, 여러 형식이 같은 확장자를 읽을 수 있습니다.
- **연결할 때의 선택:** `Link`에 준 형식을 쓰고, 없으면 `Extensions`가 파일과 맞는 형식이 하나뿐일 때 그 형식을 씁니다. 여럿이면 후보를 나열한 오류이고, 에디터는 이를 선택지로 보여 줍니다. 그 뒤로는 연결이 형식을 지정하며, 확장자를 다시 보지 않습니다.
- **버전:** 버전 V로 기록된 연결은 V ≥ `CompatibleSinceVersion`이면 검토 없이 읽고, 기록된 버전을 갱신합니다. `FormatVersion`은 읽은 결과가 달라질 수 있을 때만 올립니다. `Write` 쪽 변경(예: 표준 형태의 배치)은 해당하지 않습니다. 검토가 필요한 변경이면 `CompatibleSinceVersion`도 함께 올립니다. 이 규칙이 없으면, 내장 형식의 버전을 올리는 Joint 업데이트 하나로 프로젝트의 모든 연결이 멈춥니다.
- **의존 파일:** 형식이 읽은 다른 파일을 알려 주면, 동기화가 그 파일들을 감시하고 `Status`가 해시를 비교합니다(5.5).
- 형식은 C++, 블루프린트, 또는 외부 도구를 부르는 C++로 만들 수 있습니다(JointDSL은 Python 컴파일러를 부릅니다).
- 형식은 Joint 매니저를 절대 직접 건드리지 않습니다. 매니저를 바꾸는 것은 4.2의 연산뿐입니다.
- **내장 형식** `UJointFileFormat_JointText`: 확장자 `.joint.json`, `WriteSupport = Full`. `Read`는 파일을 그대로 돌려주고, `Write`는 표준 형태로 씁니다.

### 5.2 파일 연결

> 이 절의 노드 출처는 노드 기록(노드마다 기록 하나: id, origin, meta)으로 바뀌었습니다. [JointNodeRecordsPlan.md](JointNodeRecordsPlan.md) 3.1을 보세요.

Joint 매니저의 루트 그래프에 저장합니다.

```cpp
USTRUCT(BlueprintType)
struct JOINTEDITOR_API FJointFileLink
{
	FString File;                                // 프로젝트 기준 경로. 비어 있으면 연결 없음
	TSoftClassPtr<UJointFileFormat> Format;      // 정확한 형식 클래스. 연결에는 항상 지정됨
	int32 FormatVersion = 0;                     // 파일을 마지막으로 적용할 때 쓴 형식 버전
	TMap<FName, FString> FormatOptions;          // 형식의 기본값과 다른 옵션
	bool bReadOnly = false;                      // 형식이 쓸 수 있어도 파일에 쓰지 않음
};

// UJointEdGraph (루트 그래프에만)
UPROPERTY() FJointFileLink FileLink;
```

- Joint 매니저마다 연결은 하나이고, 연결된 파일이 Joint 매니저 전체를 기술합니다.
- 파일 하나는 Joint 매니저 하나에만 연결됩니다. 다른 Joint 매니저가 가진 파일에 `Link`하면 실패합니다(그 Joint 매니저가 더는 없을 때는 예외). 이름을 바꾸거나 옮긴 Joint 매니저는 연결과 동기화 상태를 그대로 가져갑니다(지금의 소유권 이전).
- 연결은 항상 형식 클래스를 지정합니다. 클래스가 없으면(예: 플러그인을 뺀 경우) `Environment` 오류이고, 클래스가 돌아오거나 Joint 매니저를 다시 연결할 때까지 아무것도 읽거나 쓰지 않습니다.
- 연결된 파일에 쓰는 것(`Export`와 저장 시)은 형식의 `WriteSupport`가 `Full`이고 `bReadOnly`가 false일 때만입니다.
- 에셋 레지스트리 태그 `JointFileLink`(`file|format`)로 노출합니다. 그래서 `FindLinkedManagers`와 에디터 UI는 에셋을 열지 않아도 됩니다.
- 기존 에셋의 `TextSource`와 `bTextSourceReadOnly`는 불러올 때 내장 `joint-text` 형식의 `FileLink`로 바뀝니다(5.7).

노드 출처:

```cpp
USTRUCT(BlueprintType)
struct FJointNodeSource
{
	FString File;                               // 노드를 쓸 때의 연결 파일
	TSoftClassPtr<UJointFileFormat> Format;
	int32 FormatVersion = 0;
	FJointSourceLocation Location;              // 형식이 알려 준 경우 파일·줄·열(SourceMap)
	FString NodeId;                             // 문서 안의 노드 id
};

// UJointEdGraph (루트 그래프에만), NodeTextIds 옆에
UPROPERTY() TMap<FGuid, FJointNodeSource> NodeSources;   // 에디터 노드 guid → 출처
```

- `Apply`는 자기가 만들거나 바꾼 모든 노드의 출처를 기록합니다. 에디터에서 직접 만든 노드에는 출처가 없습니다.
- 나중에 연결이 바뀌어도 출처는 노드에 남습니다. 그래서 각 노드를 어느 파일·형식·버전이 만들었는지 그래프에서 알 수 있습니다.
- 그래프 에디터는 노드의 출처를 보여 주고, 파일의 해당 위치를 엽니다(5.6). `ExternalSourceEntry`를 대체합니다.

### 5.3 적용과 내보내기 순서

```text
적용:      파일(4.2 "어느 파일인가")과 그 형식 클래스 → [클래스 없음: 중단, Environment]
           → [연결의 버전이 호환되지 않고 bAcceptFormatChange가 아님: 중단, FormatChanged]
           → format.Read(파일) → [오류: 중단] → 검사 → 계획
           → [드라이런: 컴파일 후 중단. 에셋·파일·Undo 기록은 바이트 단위까지 그대로]
           → 저장하지 않은 변경이 있으면 백업 → 한 트랜잭션으로 적용 → 컴파일
           → [오류: 전부 되돌림] → 노드 출처와 연결의 형식 버전 기록
           → [bWriteBack이고 연결에 쓸 수 있음: 표준 형태의 문서를 다시 씀]
           → (bSave) 저장 → 동기화 상태 기록

내보내기:  Joint 매니저를 문서로 내보냄 → [드라이런: 중단]
           → 적용과 같은 방식으로 연결의 형식 클래스와 버전 확인
           → 충돌 확인(4.2: 다른 Joint 매니저에 연결됨, Joint 매니저에 없는 변경, 그 문서가 아님) → format.Write(문서, 파일)
           → 동기화 상태 기록
```

- `Read` 다음과 `Write` 이전의 모든 단계는 지금의 `JointTextApplier`, `JointTextWriter`, `JointScriptingLibrary` 코드입니다.
- 형식이 낸 메시지는 원본 파일 위치를 가리키고, 검사·적용·컴파일이 낸 메시지는 노드 id를 가리킵니다. 둘 다 같은 결과에 담겨 돌아옵니다.

### 5.4 형식 옵션

연결에는 형식의 클래스 기본값과 다른 옵션만, 속성 이름 → 내보낸 텍스트(`FProperty::ExportText`)로 저장합니다. `joint-text`의 `props`와 같은 규칙입니다. `Read`나 `Write` 전에 형식 클래스로 인스턴스를 만들고 옵션을 넣습니다. 모르는 옵션이나 잘못된 값은 `InvalidInput` 오류입니다. 옵션은 인스턴스에서 고칠 수 있는 속성입니다: `EditAnywhere`이면서 `EditConst`, `DisableEditOnInstance`, deprecated가 아닌 것. 같은 파일을 같은 형식으로 다시 연결하면 옵션만 바뀝니다.

### 5.5 동기화

> 동기화 기록은 에셋 안(링크와 `JointFileSync` 태그)으로 옮겨졌고, `SyncState.json`은 미러가 되었으며, 에디터가 시작할 때 링크를 검사합니다. [JointNodeRecordsPlan.md](JointNodeRecordsPlan.md) 3.4, 3.5를 보세요.

`UJointTextSyncSubsystem`이 모든 연결의 동기화를 맡고, 4.2의 연산을 호출합니다.

- 연결된 파일과 **그 의존 파일들**이 있는 폴더를 감시합니다(각 연결의 마지막 동기화에 기록된 의존 파일. 새 동기화가 `FJointTextSync::OnSyncRecorded`로 갱신).
- 파일이나 의존 파일이 바뀌면(의존 파일 삭제 포함): 그 파일을 쓰는 Joint 매니저마다 변경 이벤트당 한 번 `Apply`(Undo 한 단계, 저장하지 않음). 파일과 기록된 모든 의존 파일의 해시가 그대로일 때만 감시 이벤트를 무시합니다. 기록된 형식 버전이 호환되지 않는(5.1) 연결은 적용하지 않습니다. 에디터가 `FormatChanged`를 알리고, 드라이런과 `bAcceptFormatChange` 적용을 제안합니다.
- Joint 매니저를 저장하면: 연결에 쓸 수 있을 때 연결된 파일로 `Export`.
- 연결에 쓸 수 없는(읽기 전용이거나 형식이 `None`·`CreateOnly`) Joint 매니저가 파일과 다른 상태로 저장되면: 경고를 띄우고, 원본으로 옮길 수 있도록 문서 사본을 `Saved/JointText/Exports`에 남깁니다(지금의 동작).
- `Saved/JointText/SyncState.json`에 연결마다 파일과 각 의존 파일의 해시를 기록합니다(`"dependencies": {파일: 해시}`, 없는 파일은 `missing`). 쓰기는 마지막 읽기의 의존 파일을 유지합니다. `Status`는 형식을 거쳐 파일을 읽으므로, 문서를 바꾸는 의존 파일 변경은 어긋남이고, 문서를 바꾸지 않는 변경은 일치로 보고하며 새 해시를 기록합니다.
- 이름 변경, 삭제, 백업은 지금처럼 동작합니다.

### 5.6 에디터 UI

| UI | 쓰는 연산 |
|---|---|
| Joint Script Management 탭 | `FindLinkedManagers`, `Status`. 파일·형식·상태·메시지를 보여 주고, `Apply`(드라이런 미리 보기 포함), `Export`, `Link`, `Unlink` 버튼 제공 |
| 가져오기 팝업과 연결 대화상자 | 파일 선택 → 그 확장자를 읽는 형식 중에서 선택(하나뿐이면 미리 선택) → `bCreateMissing`으로 `Apply`, 그리고 `Link` |
| 그래프 에디터 | 노드의 출처(`GetNodeSource`): 툴팁에 파일·형식·버전, "Open Source"로 파일의 해당 위치 열기 |
| Joint 매니저 에셋 메뉴 | "파일에 연결…", "파일로 내보내기…"(형식을 골라 `Export`, 예: `.jdsl` 파일 만들기) |
| 썸네일 오버레이 | `JointFileLink` 태그 |
| 다른 플러그인의 동작 | `FJointFileLinkActions`(`Public/Editor/FileLink/JointFileLinkActions.h`): 플러그인이 동작과 그 표시 위치를 등록하면 Joint가 자기 위젯으로 보여 줌(아래) |

다른 플러그인은 위치마다 위젯이나 툴 메뉴를 만들지 않고, API 하나로 파일 연결 UI를 확장합니다. 동작(`FJointFileLinkAction`)은 이름, 소유자(플러그인), 레이블, 툴팁, 아이콘, `Execute`와 선택 사항인 `CanExecute`, 그리고 표시 위치(`EJointFileLinkActionPlace`)를 가집니다.

| 위치 | 표시 | 컨텍스트 |
|---|---|---|
| `FileLinksTab` | File Links 탭 동작 막대의 버튼. 소유자별로 묶이고 Joint 묶음이 먼저 | `PackagePath` `/Game` |
| `ContentBrowserFolder` | 콘텐츠 브라우저 폴더 메뉴의 "Joint Files" 섹션 항목 | 폴더의 `PackagePath` |
| `LinkedManager` | File Links 탭 각 행의 아이콘 버튼(Joint 버튼 뒤, 툴팁에 소유자 표시)과 에셋 메뉴 "Joint File Link" 섹션의 항목. 동작에 `Format`이 있으면 그 형식(또는 자식 클래스)의 연결에만 | `Manager`(불러옴), `Link` |

`StartupModule`에서 등록하고 `ShutdownModule`에서 `UnregisterOwner`를 부릅니다. 열린 탭은 변경을 따라갑니다(`OnActionsChanged`). Joint도 자기 Import File…을 같은 방식으로 등록합니다. JointDSL은 New Joint DSL File…을 등록합니다(`FileLinksTab`, `ContentBrowserFolder`).

### 5.7 텍스트 시스템 데이터

> `NodeTextIds`와 `NodeSources`는 변환 없이 제거되었습니다(초기 개발). [JointNodeRecordsPlan.md](JointNodeRecordsPlan.md) 4를 보세요.

- `UJointEdGraph::PostLoad`가 `TextSource`와 `bTextSourceReadOnly`를 `FileLink`로 바꿉니다. 패키지를 "변경됨"으로 표시하지 않고, 다음 저장 때 새 데이터가 쓰입니다. 4단계에서 제거합니다.
- `JointTextSource` 태그는 4단계까지 `JointFileLink` 옆에 함께 등록합니다.
- 둘 다 4단계에서 제거했습니다(2026-12-08 완료).
- `joint-text` v1 문서는 바뀌지 않습니다.

## 6. 기준 형식 JointDSL

JointDSL은 Joint 밖에서 만든 첫 형식이고, 인터페이스를 설계하고 테스트하는 기준입니다. Joint는 JointDSL에 의존하지 않습니다. JointDSL이 Joint에 의존하고 자기 형식을 등록합니다.

### 6.1 형식

JointDSL 플러그인 안의 `UJointDslFormat : UJointFileFormat`:

| | JointDSL |
|---|---|
| `Extensions` | `.jdsl` |
| `FormatVersion` | 컴파일러의 언어 버전. 같은 파일이 다른 문서로 컴파일될 수 있게 바뀌면 올림(예: 템플릿의 기본값 변경). |
| `WriteSupport` | `CreateOnly`. `.jdsl` 파일은 사람이 쓰는 파일이라, 에셋에서 다시 써넣으면 객체와 템플릿이 사라집니다. 그래서 `.jdsl` 연결은 읽기 전용입니다. |
| `Read` | `FJointDslCompiler`를 거친 `joint_dsl.py compile`(지금과 같은 단일 컴파일러). 메시지는 `file:line:col`을 유지합니다. 의존 파일: import한 파일과, 그 파일들이 import하는 어휘. `SourceMap`: 각 노드를 정의한 줄(컴파일러가 `analyze`를 위해 이미 정의 위치를 추적함). |
| `Write`(`bNewFile`일 때만) | `joint_dsl.py decompile`. 같은 id와 번역 키를 가진 일반 DSL 파일을 만들어, 기존 Joint 매니저를 DSL로 옮길 때 씁니다. |
| 옵션 | 없음. 파일 옆에 컴파일된 문서를 쓰지 않음(D6). 디버깅에 필요하면 `joint_dsl.py compile`이 출력함. |

- 어휘 파일(`_dsl` 폴더의 파일)은 문서가 아닙니다. `Read`가 메시지와 함께 거부하고, `IsDocument`가 false라서 폴더 검색에서 빠집니다.
- 의존 파일은 import가 실제로 찾은 파일입니다. 존재했다면 먼저 찾혔을 파일(import의 다른 후보 폴더)은 감시하지 않습니다.
- 컴파일러가 쓰는 카탈로그는 지금처럼 JointDSL이 관리합니다.

### 6.2 JointDSL에서 필요 없어지는 것

| 지금 | 이후 |
|---|---|
| `.jdsl` 파일마다 옆에 생기는 `JM_A.joint.json` | 제거(D6). 디버깅에는 `joint_dsl.py compile`이 문서를 출력 |
| 컴파일된 문서로의 읽기 전용 연결 | `.jdsl` 파일로 직접 연결. `CreateOnly`라서 읽기 전용 |
| `UJointDslSubsystem` | 제거. 동기화가 의존 파일을 감시 |
| `JointDsl` 커맨드릿과 `JointDsl.ps1`(`check`, `status`, `build`, `apply`, `link`) | 제거(D4). `check` → `JointScript -op validate`, `status`·`apply`·`link` → `.jdsl` 파일에 `JointScript`, `build`는 컴파일 문서와 함께 없어짐(D6). 엔진이 필요 없는 작업(compile, check, analyze, format, new, upgrade, decompile 등)은 `joint_dsl.py`에 남음 |
| `UJointDslLibrary::ApplyFile` / `CheckFile` / `BuildFile` / `GetLinkedFiles` | `Apply`, `Status`, `FindLinkedManagers`. 라이브러리에는 `CompileFile`만 남음 |
| `joint_dsl.py`, VS Code 확장, 언어 기능 | 변경 없음. 에디터 없이 `.jdsl` 파일에서 동작 |

### 6.3 JointDSL 사용 중인 에셋 옮기기

JointDSL 플러그인에 한 번만 쓰는 스크립트를 두어, Joint 매니저의 연결을 컴파일된 문서에서 `.jdsl` 파일로 바꿉니다.

1. 옆에 `.jdsl` 파일이 있는 `.joint.json`에 읽기 전용으로 연결된 Joint 매니저를 찾습니다.
2. `.jdsl` 파일이 에셋 내용과 같게 컴파일되는지 확인합니다(새 형식으로 `Status`). 하나라도 다르면 멈춥니다.
3. Joint 매니저를 `.jdsl` 파일에 `Link`하고, 저장하고, 컴파일된 문서를 지웁니다.

CookingGame에서는 `DM_*` Joint 매니저 7개가 해당합니다.

이 스크립트와 `UJointDslLibrary::RelinkCompiledDocument(s)`는 `DM_*` 재연결(2026-12-08)을 마친 뒤 2026-12-10에 지웠습니다.

### 6.4 JointDSL이 인터페이스에 요구하는 것

다음 요구가 4장과 5장의 모양을 정했고, JointDSL 테스트가 이를 확인합니다.

- 원본 언어 기준의 오류와 위치.
- 다른 파일에 대한 의존. 감시하고 해시를 기록합니다.
- 플래그가 아니라 형식 때문에 읽기 전용인 연결.
- 연결된 파일 갱신과 구분되는, Joint 매니저에서 새 파일 만들기.
- 외부 도구(Python)를 실행하는 형식. 에디터에서처럼 커맨드릿에서도 동작해야 합니다.

### 6.5 JointDSL에서 Joint로 옮기는 것(D4)

지금 JointDSL이 하는 일 중 모든 형식에 필요한 것은 Joint가 맡고, JointDSL에는 언어만 남깁니다.

| 지금 JointDSL | Joint에서 |
|---|---|
| `UJointDslSubsystem`이 `.jdsl` 파일과 `_dsl` 어휘를 감시 | sync가 연결된 파일과, 형식이 보고한 의존 파일을 감시(5.5) |
| `JointDsl -op check`: 컴파일한 뒤 에셋과 비교해 계획 | `Validate`(`bDryRun`과 `bCreateMissing`으로 부른 `Apply`, 4.2) |
| `.jdsl` 경로·폴더에 대한 `JointDsl -op status`, `apply`, `link` | 형식이 읽는 모든 파일에 `JointScript` 사용. `-path` 폴더는 `*.joint.json`만이 아니라 모든 형식의 확장자로 찾음 |
| `.jdsl` 파일의 에셋은 컴파일 문서의 `asset` | 경로로 주어진 파일은 Joint 매니저를 알기 전에 읽음: 연결된 Joint 매니저가 있으면 그 연결로, 없으면 `-format=`으로, 그것도 없으면 확장자가 맞는 유일한 형식으로. 에셋은 문서가 지정 |
| `JointDsl.ps1`이 에디터를 기다리고 보고서를 읽음 | `JointScript.ps1`(그대로) |
| 생성된 문서에 대한 읽기 전용 연결 | `.jdsl` 연결은 형식이 `CreateOnly`라서 읽기 전용(5.1) |

## 7. 제거하거나 대체하는 것

호환 계층도, 사용 중단 유예 기간도 없습니다. 각 제거는 그 대체 기능이 들어오는 단계에 함께 들어갑니다.

| 대상 | 처리 | 단계 |
|---|---|---|
| `UJointScriptParser` | `UJointFileFormat`으로 교체 | 2 |
| `HandleImporting`, `ParseTextData` | 제거. `Read`(파일 → 문서)와 공용 적용 순서(문서 → 노드)가 대체 | 2 |
| `CheckIsSupportedExtension`, `bCheckExtensionOnImport` | `Extensions`(연결할 때의 후보)로 대체 | 2 |
| `CheckIsSupportedTextFormat`, `bCheckTextFormatOnImport` | 제거. 읽을 수 없으면 `Read`가 알려 줌 | 2 |
| `UJointScriptParserFactory`, `JointScriptParserActions` | 제거. 형식은 일반 C++ 또는 블루프린트 클래스 | 2 |
| `UJointScriptSettings`, `FJointScriptLinker*` 구조체, `Config/DefaultJointScriptSettings.ini` 데이터 | 제거. 설정 섹션은 무시 | 2 |
| `UJointEdGraphNode::ExternalSourceEntry`, `GetExternalSourceEntry`, `IsLinkedWithExternalSource` | 노드 출처(`NodeSources`, `GetNodeSource`, 노드 하나는 `UJointEdGraphNode::GetNodeSource()`)로 대체. 노드의 연결 표시는 노드 출처를 보여 줌 | 2 |
| 그래프 에디터 명령 "Unlink Script From Selected Nodes" | 제거 | 2 |
| `UJointEditorFunctionLibrary`의 스크립트 연결 함수(`LinkNodeWithScript`, `LinkParserWithScript`, `UnlinkNodeFromScript`, `…Bulk`, `GetBaseNodesById`, `GetOrCreate…ById`, `GetFragmentNodesById`, `GetManagerFragmentNodesById`, `RemoveNodesByMappingKey`, `RemoveAllNodesLinkedWithScript`, `ClearIdKeyFromScriptLinkage`, `ClearNodeGuidFromScriptLinkage`, `GetNodeGuidsLinkedWithScript`, `GetAllNodeGuidsLinkedWithScript`, `ImportFileToJointManager`) | 제거. 노드 함수(`AddBaseNode`, `AddFragment`, `AddManagerFragment`, `RemoveNode`, `RemoveNodesByGuids`, `ResizeNode`, …)는 적용기가 쓰므로 유지 | 2 |
| `FJointEdUtils`의 스크립트 함수(`ImportFileToJointManager`, `OpenJointScriptFileSelectionWindow`, …) | 제거하거나 연산 뒤로 옮김 | 2 |
| 상세 패널 커스터마이징의 다시 가져오기(`Reimport_FJointScriptLinkerDataElement…`) | 제거 | 2 |
| Joint Script Management 탭, `SJointManagerImportingPopup`, 썸네일 오버레이 | 2단계에서 제거(오버레이는 Joint 매니저 아이콘만 남김), 3단계에서 인터페이스 위에 다시 만듦 | 2, 3 |
| Joint Native `JSP_CSVTSVParser` | 제거(Joint Native 저장소) | 2 |
| 4.2에 없는 `UJointScriptingLibrary` 함수(`ApplyTextFileToJointManager`, `ExportJointManagerToFile`, `GetTextFilePath`, `GetDefaultTextFilePath`, `GetDefaultTextFilePathForPackage`, `GetJointScriptsDirectory`, `LinkJointManagerToTextFile`, `SetLinkedTextFileReadOnly`, `IsLinkedTextFileReadOnly`, `GetLinkedTextFilePath`, `GetLinkedJointManagers`, `ReadDocumentFile`, `CreateTransientJointManager`) | 4.2의 연산으로 대체(기본 경로는 `Export`/`Link`의 인자 기본값이 되고, 임시 매니저는 내부 구현이 됨) | 1, 2 |
| 커맨드릿 `validate -compile`, `-out` | `validate`는 유지하며 항상 컴파일(D11). `-out` 대신 `export -path=`. 나머지 옵션은 이름 유지 | 2 |
| 테스트 `Joint.Editor.Scripting.ParserInstanceKeepsSavedOptions` | 9.2의 옵션 테스트로 대체 | 2 |
| `TextSource`, `bTextSourceReadOnly`, `JointTextSource` 태그 | 불러올 때 변환(5.7) 후 제거 | 4 |

릴리스 노트에 제거 목록을 적고, Script Linker 연결은 변환하지 않고 버린다고 밝힙니다. 이미 가져온 노드는 에셋에 그대로 남습니다.

### 7.1 Joint Text API에서 옮기기

13장의 사용처(JointDSL, VS Code 확장, sjrk의 프로젝트, 에이전트 스크립트)를 위한 대응표입니다.

| 지금 | 이후 |
|---|---|
| `ExportJointManagerToText(M, Options, OutText)` | `ExportText(M, Options, OutText)`. `bIncludeLayout`은 `FJointExportOptions`에 |
| `ExportJointManagerToFile(M, File, Options)` | `Export(M, File, Options)` |
| `ApplyTextToJointManager(M, Text, Options, OutPlan)` | `ApplyText(M, Text, Options)`. 계획은 결과에 |
| `ApplyTextFileToJointManager(M, File, Options, OutPlan)` | `Apply(M, File, Options)` |
| `FJointTextApplyOptions::bDryRun`, `bAllowAssetMismatch` | `FJointApplyOptions::bDryRun`, `bAllowAssetMismatch` |
| `FJointTextApplyOptions::bCompile` | 제거. 적용은 항상 컴파일 |
| `FJointTextExportOptions::bIncludeLayout` | `FJointExportOptions::bIncludeLayout` |
| `CreateJointManager`, `CompileJointManager`, `SaveJointManager` | `CreateManager`, `Compile`, `Save` |
| `CreateTransientJointManager` + `ApplyTextToJointManager`(에셋 없이 문서 검사) | `bDryRun`과 `bCreateMissing`으로 `ApplyText`/`Apply` |
| `GetDefaultTextFilePath`, `GetDefaultTextFilePathForPackage`, `GetTextFilePath`, `GetLinkedTextFilePath` | `GetLink(M).File`과 4.2의 "어느 파일인가" 규칙 |
| `GetJointScriptsDirectory` | `GetScriptsDirectory` |
| `ExportCatalog(Directory)` | `WriteCatalog(Directory)` |
| `LinkJointManagerToTextFile(M, File, bExportIfMissing)` | `Link(M, File, Options)`. 파일이 없고 형식이 만들 수 있으면 씀 |
| `SetLinkedTextFileReadOnly`, `IsLinkedTextFileReadOnly` | `FJointLinkOptions::bReadOnly`로 다시 `Link`, `GetLink(M).bReadOnly` |
| `SaveJointManager(M, bRequireCompileSuccess)` | 항상 컴파일하는 `Save(M)` |
| `JointScriptErrorCodes::InvalidArgument`, `MissingGraph`, `TransientPackage`, `InvalidText`, `AssetMismatch`, `Unsupported`, `AssetExists` | `EJointScriptErrorCode::InvalidInput` |
| `JointScriptErrorCodes::FileReadFailed`, `FileWriteFailed` | `EJointScriptErrorCode::Environment` |
| `UnlinkJointManager` | `Unlink(M)` |
| `GetLinkedJointManagers` | `FindLinkedManagers("")` |
| `ReadDocumentFile` | 내부 구현(`joint-text` 형식의 `Read`) |
| `FJointScriptResult::ErrorCode`(`FName`) | `EJointScriptErrorCode` |
| `UJointEdGraph::TextSource`, `bTextSourceReadOnly` | `FileLink`(불러올 때 변환) |
| 에셋 레지스트리 태그 `JointTextSource` | `JointFileLink`(`JointTextSource`는 더 이상 쓰지 않음) |
| 커맨드릿 `validate [-compile]` | `validate`(항상 컴파일) |
| 커맨드릿 `export -out=`, `catalog -out=` | `export -path=`, `catalog -path=` |
| 보고서 `version` 1 | `version` 2(4.3) |
| Python `validate(document)` | `validate(document)`. 파일과 패키지 경로도 받음 |
| Python `linked_managers()` | `find_linked_managers()` |
| Python `linked_file(asset)`, `document_path(asset)`, `default_path(asset)` | `get_link(asset)`. `export(asset)`가 쓴 파일을 반환 |
| Python `apply(…, rewrite=, compile=)` | `apply(…, write_back=)`. 적용은 항상 컴파일 |
| Python `save(asset, require_compile_success)` | `save(asset)` |
| Python `status(asset)` → `{in_sync, operations}` | `{state, in_sync, operations, messages}` |

## 8. 단계

각 단계는 그 자체로 배포할 수 있습니다. 다음 단계로 가기 전에 그 단계의 테스트를 통과해야 합니다.

### 1단계: 에셋에 연결 정보 두기

- `FJointFileLink`, `UJointEdGraph::FileLink`, `JointFileLink` 태그, `TextSource`를 불러올 때 변환(5.7).
- `UJointFileFormat`(`FormatVersion` 포함)과 `UJointFileFormat_JointText` 하나. 연결에 형식 클래스와 버전 저장.
- 동기화 서브시스템이 `FileLink`를 읽음.
- 완료 조건: 현재 테스트가 모두 통과하고 9.1의 테스트가 통과.

### 2단계: 인터페이스, 형식, JointDSL, 제거

세부 단계(각각 빌드되고 테스트를 통과):

- **2-A(완료, 커밋 전):** 4장의 연산·옵션·결과·오류 코드를 C++/블루프린트, Python, 커맨드릿, `JointScript.ps1`에 구현. 테스트와 JointDSL을 새 연산으로 옮김.
- **2-B (완료, 2026-12-07):** 5.3의 순서: 충돌 검사, 노드 출처와 `GetNodeSource`, 형식 옵션(5.4), 연결되지 않은 새 파일의 형식, 그리고 `Validate`(D11).
- **2-C (완료, 2026-12-07):** 동기화의 의존 파일과 해시(5.5). 커맨드릿이 모든 형식의 확장자를 찾음. 연결되지 않은 파일은 확장자의 형식으로 읽음. 2-E로 넘김: JointDSL 어휘 파일을 문서로 찾지 않게 하기.
- **2-D (완료, 2026-12-07):** Script Linker 제거(7장, Joint Native의 `JSP_CSVTSVParser`와 테스트 `ParserInstanceKeepsSavedOptions` 포함). 에디터 UI는 3단계까지 비어 있음.
- **2-E (완료, 2026-12-07):** JointDSL을 `UJointDslFormat`으로, 그 제거(D4, D6)와 재연결 스크립트(6.3: `UJointDslLibrary::RelinkCompiledDocument(s)`, 헤드리스 실행은 `Tools/relink_compiled_documents.py`, `--apply`가 없으면 드라이런). Joint에 추가: `FJointFormatResult::ErrorCode`, `UJointFileFormat::IsDocument`(폴더 검색이 어휘 파일을 건너뜀), 커맨드릿에서 `FindLinkedManagers`가 에셋 레지스트리 검색을 끝까지 기다림. CookingGame에서 드라이런은 `DM_*` 7개 모두 재연결 가능. `status -All`이 이제 `JointScripts/JointScriptTesting`의 샘플 `.jdsl`도 읽으며, 깨진 샘플 블루프린트 클래스 때문에 실패함(이 계획의 범위 밖).
- **2-F (범위 밖, D12):** VS Code 확장, CookingGame 문서, `DM_*` Joint 매니저 재연결. 각 소유자에게 맡김: 재연결 스크립트(6.3)는 준비되어 있고 `DM_*` 7개의 드라이런이 통과함. `DM_*` 7개는 4단계에서 `TextSource` 변환을 지우기 전에 2026-12-08 재연결함(사용자 선택). VS Code 확장과 나머지 CookingGame 문서는 소유자에게 맡김.

범위:

- 먼저 현재 테스트를 단언 하나 잃지 않고 새 연산으로 옮김(9장).
- 4장의 연산·옵션·결과를 C++/블루프린트, Python, 커맨드릿에 구현. 5.3의 순서, 형식 옵션(5.4), 동기화의 의존 파일 처리(5.5).
- 7장에서 2단계로 표시한 제거를 그 대체 기능과 같은 변경 묶음으로 넣음.
- JointDSL: `UJointDslFormat`, 재연결 스크립트(6.3). `UJointDslSubsystem`, `JointDsl` 커맨드릿, `JointDsl.ps1` 제거(D4, 6.5), 컴파일 문서 제거(D6).
- 완료 조건: 9.2와 9.3의 테스트 통과. CookingGame에서 `status -linked`가 연결된 모든 Joint 매니저를 일치로 보고.

### 3단계: 에디터 UI

- Joint Script Management 탭, 가져오기 팝업, 에셋 메뉴, 썸네일 오버레이를 인터페이스 위에 구현(5.6).
- 완료 조건: 9.4의 테스트 통과. `.joint.json` 연결과 `.jdsl` 연결로 직접 확인.
- **구현(2026-12-08, `Private/Editor/FileLink/`):**
  - Joint Management 창의 **File Links** 하위 탭(`SJointFileLinksTab`): 목록은 에셋 레지스트리(`FindLinkedManagers`)에서 만들고 레지스트리 이벤트로 갱신. Check(`Status`)·Check All이 상태, 메시지, 계획, 의존 파일을 보여 줌. 행마다 Apply…(드라이런 미리 보기 후 저장하지 않는 Undo 한 단계), Export(충돌이면 덮어쓸지 물음), Link…(다른 파일·형식), Unlink(물은 뒤 저장), Open, Find. 위쪽에 Import File….
  - 연결·가져오기·내보내기 대화상자 `SJointFileLinkDialog`: 파일(입력 또는 선택), 확장자가 맞는 형식을 먼저 보여 줌(하나면 미리 선택, 자기 연결 파일이면 연결의 형식), Read only 또는 Overwrite, Dry Run(가져오기·내보내기). 연결과 가져오기는 Joint 매니저를 저장.
  - 에셋 메뉴("Joint File Link" 구역): Link to File…, Export to File…(에셋 하나), Apply Linked File…, Open Linked File, Unlink File(연결된 에셋).
  - 그래프 에디터: 노드의 연결 표시가 파일·줄·형식·버전을 보여 줌. 노드 메뉴 "Open Source"가 프로젝트의 소스 코드 편집기(`ISourceCodeAccessor::OpenFileAtLine`)로 노드 위치를 열고, 안 되면 파일 종류의 기본 프로그램으로 엶.
  - 썸네일 오버레이: `JointFileLink` 태그로 파일과 형식이 담긴 연결 아이콘을 보여 줌. 더 이상 에셋을 불러오지 않음.
  - 가져오기 대화상자에 필요해 추가: `FJointApplyOptions::Format`(연결되지 않은 파일의 형식, 커맨드릿 `apply -format=`, Python `apply(..., format=)`).
  - 이후(2026-12-08): 탭이 Joint 위젯을 씀(`SJointOutlineButton`: 헤더와 동작 막대의 레이블 버튼, 행의 아이콘 버튼, 상태 아이콘). 툴 메뉴 `JointEditor.FileLinks.Toolbar`는 `FJointFileLinkActions`(5.6)로 바뀌었고, 이 API가 콘텐츠 브라우저 폴더 메뉴의 "Joint Files" 섹션과 연결된 Joint 매니저의 에셋 메뉴도 채움. 에셋 메뉴의 "Joint File Link" 섹션은 예전 방식의 `FJointManagerActions::GetActions`에서 `ContentBrowser.AssetContextMenu.JointManager`의 툴 메뉴 섹션으로 옮김: 콘텐츠 브라우저는 `GetActions`를 자기 섹션 안에서 부르는데, 그 안에서 `BeginSection`이 assert에 걸려 Joint 매니저를 우클릭하면 에디터가 멈췄음. 이 섹션은 에셋 레지스트리 태그(또는 불러온 Joint 매니저)에서 링크를 읽고, 항목을 실행할 때만 Joint 매니저를 불러옴.

### 4단계: 정리

- 연결된 에셋이 한 번씩 저장된 뒤, `TextSource` 변환과 `JointTextSource` 태그를 제거.
- **완료(2026-12-08):** `UJointEdGraph::TextSource_DEPRECATED`, `bTextSourceReadOnly_DEPRECATED`, `PostLoad` 변환, `JointTextSource` 태그를 제거. 테스트 `Links.UpgradeTextSource`도 함께 제거하고, `Links.RegistryTag`가 옛 태그가 더는 쓰이지 않음을 확인. 옛 연결로 저장된 뒤 1단계 이후 한 번도 저장되지 않은 에셋은 연결을 잃으므로, 먼저 1~3단계 버전에서 한 번 열고 저장해야 함. CookingGame의 `DM_*` 7개는 먼저 `.jdsl` 파일로 재연결(6.3)해 `FileLink`로 저장함.
- 13장의 문서를 갱신.

## 9. 테스트

2단계에서는 동작을 바꾸기 전에, 현재의 `Joint.Editor.Scripting.*` 테스트를 단언을 하나도 빼지 않고 4.2의 연산으로 기계적으로 옮깁니다. 그래야 PR #41의 회귀 테스트가 남습니다: 실패하면 아무것도 바뀌지 않음, 드라이런 컴파일이 Undo 기록과 파일을 바이트 단위까지 유지, 소유권 이전, 번역 키 규칙. 4.1의 보장마다 테스트를 하나 이상 둡니다.

### 9.1 1단계

- `Links.UpgradeTextSource`: `TextSource`와 `bTextSourceReadOnly`가 있는 에셋을 불러오면, 같은 파일과 같은 읽기 전용 상태의 연결이 됨.
- `Links.RegistryTag`: 저장한 에셋의 연결을 태그가 그대로 나타냄.
- `Links.FormatStored`: 형식 없이 만든 연결에 확장자가 맞는 유일한 형식과 그 버전이 저장되고, 이후에는 확장자를 보지 않음.
- `Links.AmbiguousExtension`: 한 확장자에 형식이 둘이면 형식 없는 `Link`는 실패하며 둘을 나열하고, 형식을 주면 그 형식으로 연결.

### 9.2 2단계 (Joint)

외부 언어를 대신할 테스트 형식을 `JointScriptingTestTypes.h`에 둡니다(노드 하나에 한 줄, `include` 줄 지원).

- `Interface.CheckedBeforeChange`: 형식 오류, 모르는 클래스, 잘못된 값, 거부된 첨부가 각각 아무것도 바꾸지 않고 모든 오류를 보고.
- `Interface.Atomic`: 컴파일 오류가 적용을 되돌리고, 연결과 파일도 그대로.
- `Interface.StableIdentity`: 내보내기 → 적용 → 내보내기를 거쳐도 id, guid, 번역 키가 유지.
- `Interface.NoSilentOverwrite`: `Export`가 마지막 동기화 이후 바뀐 파일, 이 Joint 매니저의 문서가 아닌 파일, 그리고 (`bOverwrite`여도) 다른 Joint 매니저에 연결된 파일을 거부.
- `Interface.Validate`: 컴파일 오류는 `CompileFailed`로 실패하고, 올바른 문서는 계획을 돌려줌. 에셋·파일·패키지 상태·노드 출처·동기화 기록은 그대로. 없는 Joint 매니저는 만들지 않고 검사.
- `Interface.DryRun`: 바꾸는 연산을 `bDryRun`으로 부르면 모두 계획을 돌려주고 컴파일하며, 에셋·파일·Undo 기록을 바이트 단위까지 그대로 둠. `bCreateMissing`이면 에셋 없이도 동작.
- `Interface.WriteBack`: 적용이 정한 guid와 번역 키를 쓸 수 있는 파일에 다시 씀. `bWriteBack`을 끄면 쓰지 않고, 읽기 전용 파일에는 절대 쓰지 않음.
- `Interface.DefaultFile`: 연결이 없는 Joint 매니저도 기본 문서로 내보내기·적용·상태 확인이 됨.
- `Interface.SameResult`: 같은 적용에 대해 커맨드릿 보고서와 라이브러리 결과가 같음.
- `Formats.ReadOnlyWhenCreateOnly`: `CreateOnly` 형식은 저장 시 쓰이지 않고, 새 파일로 `Export`할 때는 `bNewFile`로 `Write`.
- `Formats.SourcePositions`: 형식 오류가 파일과 줄 위치를 유지.
- `Formats.Dependencies`: include한 파일을 바꾸면 연결이 다시 적용되고, 의존 파일만 바뀌어도 `Status`가 어긋남을 보고. 문서를 바꾸지 않는 변경은 일치, 의존 파일 삭제는 변경.
- `Formats.UnlinkedFileFormat`: 연결되지 않은 파일은 확장자의 유일한 형식으로 읽고, 여럿이거나 없으면 거부.
- `Formats.OptionsDiffOnly`: 바뀐 옵션만 저장되고, `Read` 전에 복원. 옵션이 아닌 속성은 거부. 연결되지 않은 파일로의 `Export`는 4.2의 형식 규칙을 따름.
- `Formats.SameExtensionTwoFormats`: 두 Joint 매니저가 같은 확장자의 파일을 서로 다른 형식으로 연결하면, 각각 항상 자기 형식으로 읽힘.
- `Formats.VersionChangeNotSilent`: 형식이 `CompatibleSinceVersion`을 연결의 버전보다 높게 올리면 동기화는 적용하지 않고, `Status`는 `FormatChanged`를 보고하며, `bAcceptFormatChange`로 `Apply`하면 적용하고 버전을 기록.
- `Formats.MissingFormatClass`: 형식 클래스가 없는 연결은 아무것도 읽거나 쓰지 않고 `Environment`를 보고.
- `Formats.CompatibleVersion`: `CompatibleSinceVersion`은 그대로 두고 `FormatVersion`만 올리면 적용되고, 기록된 버전이 갱신됨.
- `Links.OneManagerPerFile`: 다른 Joint 매니저가 가진 파일에 연결하면 실패하고, 가진 쪽의 이름을 바꿔도 연결이 유지됨.
- `Sync.ReadOnlySaveCopy`: 읽기 전용 파일과 다른 Joint 매니저를 저장하면 경고하고 `Saved/JointText/Exports`에 사본을 씀.
- `Sources.RecordedOnApply`: 만들거나 바꾼 노드에 파일·형식·버전·`SourceMap` 위치가 기록되고, 에디터에서 만든 노드에는 없음.

### 9.3 2단계 (JointDSL)

- `.jdsl` 연결이 적용되고, 컴파일 오류를 위치와 함께 보고하며, 읽기 전용.
- 어휘를 바꾸면, 그 어휘를 import하는 모든 Joint 매니저가 다시 적용.
- 새 `.jdsl` 파일로 `Export`하면 decompile하고, 그 파일을 다시 적용하면 같은 Joint 매니저가 됨.
- 재연결 스크립트가 id, guid, 번역 키를 유지하고, 에셋과 다른 파일은 거부.

### 9.4 3단계

- `Ui.ListsWithoutLoading`: File Links 탭이 불러오지 않은 Joint 매니저의 저장된 연결을 에셋 레지스트리로 나열하고, 그 뒤에도 Joint 매니저는 불러와지지 않음(완료).
- `Ui.AssetMenu`: 예전 방식의 에셋 동작이 열린 섹션 안에서 실행되고, 툴 메뉴에 연결된 Joint 매니저용 항목이 있는 "Joint File Link" 섹션이 있음(완료).
- `Ui.PluginActions`: 플러그인의 동작이 위치별로 나열되고, 연결의 형식으로 걸러지며(자식 형식도 맞음), Joint 동작이 먼저 옴. 같은 이름은 동작을 바꾸고, `UnregisterOwner`는 지우며, 변경마다 알림(완료).

## 10. 위험

| 위험 | 영향 | 대응 |
|---|---|---|
| 외부 도구(Python)를 실행하는 형식이 느리거나 도구가 없음 | 적용 실패 또는 지연 | 도구가 없으면 `Read`가 `Environment` 오류로 보고. 동기화는 지금처럼 변경을 잠시 모아서 처리 |
| 감시 폴더 밖의 의존 파일이 바뀜 | 에디터의 Joint 매니저가 오래된 상태로 남음 | 의존 파일을 해시로 기록하므로 `Status`는 어긋남을 보고 |
| CSV/TSV 파서나 직접 만든 파서를 쓰던 프로젝트 | 연결과 파서가 동작하지 않음 | 릴리스 노트에 명시. 가져온 노드는 에셋에 남음. 직접 만든 파서는 `Read`를 구현한 형식으로 옮기면 됨 |
| 2단계의 큰 변경 묶음 | 리뷰가 어려움 | 영역별(인터페이스, 형식, 제거, JointDSL) 커밋으로 나누고, 각 커밋이 빌드와 테스트를 통과 |
| 의존 파일 감시보다 먼저 `UJointDslSubsystem`을 제거 | 어휘 변경이 적용되지 않음 | 의존 파일 감시와 같은 변경 묶음에서 제거하고, 9.3 테스트로 확인 |
| Joint 업데이트가 내장 형식의 버전을 올림 | 모든 연결이 `FormatChanged`로 멈춤 | `CompatibleSinceVersion`. `Write` 쪽 변경은 `FormatVersion`을 올리지 않음(5.1) |
| 이 저장소 밖의 Joint Text API 사용처 | 빌드와 스크립트가 깨짐 | 대응표(7.1), 보고서 `version` 2, 옵션 이름 유지(D9). 2단계 커밋으로 결과를 보여 줌(D10) |
| 테스트를 옮기다 회귀 검사를 잃음 | 고친 버그가 다시 생김 | 테스트를 먼저, 단언 단위로 옮김(9장) |

## 11. 결정 사항

| Id | 질문 | 결정 |
|---|---|---|
| D1 | Script Linker 연결과 CSV/TSV 파서를 이전할까? | **아니요.** 제거(7장). |
| D2 | 설계는 어떤 형식을 기준으로 할까? | **JointDSL**(6장). |
| D3 | 레거시 파서 함수나 이름을 남길까? | **아니요.** `UJointScriptParser`는 `UJointFileFormat`이 되고, `HandleImporting`/`ParseTextData`는 `Read`와 적용 순서로 대체. |
| D8 | 파일의 형식은 어떻게 정할까? | **연결이 정확히 정함:** 연결할 때 형식 클래스와 `FormatVersion`을 저장. 확장자는 후보를 제안할 뿐. 같은 종류의 파일을 여러 형식과 버전이 읽을 수 있고, 버전 변경은 절대 몰래 적용되지 않음. 모든 노드가 출처를 기록. |
| D9 | 명령줄 이름을 유지할까? | **예:** `-Path`, `-Asset`, `-DryRun`, `-Create`, `-Linked`, `-All`, `-Under`, `-NoExport`, `-NoLayout`, `-Root`는 유지하고, `-Compile`, `-Out`만 없앰. `validate`는 따로 연산으로 유지(D11). |
| D10 | sjrk와 7.1의 다른 사용처에는 언제 알릴까? | **작업 후:** 2단계를 먼저 진행하고, 결과를 대응표와 함께 커밋으로 보여 줌(2026-12-07). |
| D11 | 2-A를 만들며 정한 동작(2026-12-07 확정) | `Save`는 항상 컴파일. 드라이런은 하나의 트랜잭션에서 적용·컴파일 후 되돌림(실행 취소 기록 유지). `Link`는 매번 옵션대로 읽기 전용 여부를 정함. 다시 쓰기는 저장한 적용 뒤에만. `Status`는 계획만 세우고 일치하는 파일을 기록. 메시지는 노드 id 대신 `NodeGuid`(+ `File`, `Line`, `Column`). 커맨드릿의 바꾸는 작업은 항상 저장(`-save` 없음). 검토에서 추가: 검사·컴파일만 하는 `Validate`(적용·저장·쓰기·동기화 기록 없음). |
| D4 | `JointDsl.ps1`과 `JointDsl` 커맨드릿을 남길까? | **아니요:** 둘 다 제거. 모든 형식에 필요한 것은 Joint로 옮기고(6.5), 엔진이 필요 없는 작업은 `joint_dsl.py`에 남김. |
| D5 | JointScriptLanguage(`.joint`, tree-sitter 문법)를 남길까? | **무시**(2026-12-07): 쓰지 않는 낡은 프로젝트. 언어는 JointDSL 하나뿐이며, JointScriptLanguage에서 가져오는 것도 없고 이 계획은 그 저장소를 다루지 않음. |
| D6 | `.jdsl` 파일의 컴파일 결과 `.joint.json`을 남길까? | **아니요:** 옵션으로도 쓰지 않음. 디버깅에는 `joint_dsl.py compile`이 출력. |
| D12 | 이 계획이 Joint와 JointDSL 밖에서 바꾸는 것은? (2026-12-07) | **없음:** 작업은 Joint 자체(와 그 기준 형식인 JointDSL)에 집중. VS Code 확장, CookingGame 문서와 에셋(`DM_*` 재연결)은 대응표(7.1)와 재연결 스크립트(6.3)로 각 소유자가 고침. |
| D7 | JointDSL이 비공개이므로 Joint에 공개 예제 형식을 넣을까? | **지금은 아니요:** 테스트의 형식(9.1, 9.2)이 예제 역할. |

## 12. 보류: 섹션과 부분 소유

JointDSL에는 둘 다 필요 없어서 일정에 넣지 않습니다. 인터페이스에는 나중에 넣을 자리를 남겨 둡니다.

- **섹션**(파일 하나 → Joint 매니저 여러 개): 연결에 `Section`을 추가하고, 형식이 섹션 목록을 알려 주고, Joint 매니저마다 섹션 하나에 연결합니다. 연결은 여전히 "파일의 섹션 하나 ↔ Joint 매니저 하나"입니다.
- **부분 소유**(파일이 그래프의 일부만 맡음): 연결에 `Scope`를 추가하고, 노드가 자기를 만든 연결을 기록합니다. 적용은 소유한 노드만 바꾸고, 다른 노드와의 링크는 유지하며, 다른 노드는 guid로 가리킵니다. 부분 소유 연결은 항상 읽기 전용입니다.

## 13. 함께 고칠 문서와 사용처

문서:

- `Docs/JointTextFormat.md`: 연결, 형식, 인터페이스.
- `Docs/JointAgentGuide.md`: 연산과 작업 경로 표.
- `Tools/README.md`: 커맨드릿 작업과 옵션.
- 온라인 가이드 "Importing External Files As Joint Manager": 파일 연결과 형식 가이드로 대체.
- JointDSL `README.md`(언어 문서는 2026-12-10에 설계 문서 `Docs/JointDslGrammar.md`로 대체됨).

현재 API의 사용처(2단계에서 함께 수정):

- JointDSL: `JointDslLibrary.cpp`, `JointDslCommandlet.cpp`, `JointDslCompiler.cpp`, `JointDslSubsystem.cpp`, `Tests/JointDslTests.cpp`.
- CookingGame: `.agent/CGGAME_ARCHITECTURE.md`, `Plugins/Developer/CGAgentToolkit/Docs/Catalog/external.md`.
- VS Code 확장(`JointScriptVSCodeExtension`): `src/engine/runner.ts`와 `commands.ts`가 `JointScript.ps1`과 `JointDsl.ps1`을 호출하고(`status`, `apply`, `link`, `unlink`, `catalog`, 옵션 `-Path`, `-Asset`, `-DryRun`, `-Create`, `-Linked`, `-All`) 보고서를 읽음. `.jdsl` 파일은 `JointScript.ps1`로 옮겨 가고(D4), 보고서는 `version` 2가 됨.
- sjrk의 프로젝트: 여기서는 알 수 없음. 대응표(7.1)는 이들을 위한 것.

## 14. 부록: 현재 코드

| 영역 | 파일 |
|---|---|
| Script Linker 데이터 | `Public/Editor/Script/JointScriptLinker.h`, `Private/Editor/Script/JointScriptLinker.cpp`, `Public/Editor/Script/JointScriptSettings.h` |
| 파서 | `Public/Asset/JointScriptParser.h`, `Private/Asset/JointScriptParser.cpp`, `Private/Asset/Factory/JointScriptParserFactory.cpp`, `Private/Asset/Action/JointScriptParserActions.cpp`, Joint Native `Content/ScriptParser/JSP_CSVTSVParser` |
| Script Linker API | `Public/JointEditorFunctionLibrary.h`, `Public/Editor/JointEdUtils.h` |
| Script Linker UI | `Private/Editor/Management/JointManagementTabs.cpp`, `Private/Editor/Slate/EditorWidget/SJointManagerImportingPopup.cpp`, `Private/Editor/Toolkit/JointEdGraphNodesCustomization.cpp`, `Private/Asset/Action/JointManagerActions.cpp` |
| 노드 출처 | `UJointEdGraphNode::ExternalSourceEntry` (`Public/Node/JointEdGraphNode.h`) |
| 텍스트 연결 데이터 | `UJointEdGraph::TextSource`, `bTextSourceReadOnly`, `NodeTextIds` (`Public/Editor/Graph/JointEdGraph.h`) |
| 텍스트 처리 | `Private/Editor/Text/` (`JointTextReader`, `JointTextApplier`, `JointTextWriter`, `JointPropertyCodec`, `JointCatalogExporter`) |
| 텍스트 동기화 | `Private/Editor/Text/JointTextSync.*`, `JointTextSyncSubsystem.*` |
| 텍스트 API와 커맨드릿 | `Public/Editor/Script/JointScriptingLibrary.h`, `Public/Editor/Script/JointScriptingTypes.h`, `Private/Commandlets/JointScriptCommandlet.cpp`, `Tools/JointScript.ps1`, `Content/Python/joint_scripting` |
| 테스트 | `Private/Tests/JointScriptingTests.cpp`, `JointTextApplyTests.cpp`, `JointTextSyncTests.cpp`, `JointScriptingTestTypes.h` |
| JointDSL (`Unreal-Joint-DSL`) | `Source/JointDSL/Public/JointDslLibrary.h`, `JointDslSubsystem.h`, `Private/JointDslCompiler.*`, `JointDslCommandlet.*`, `Tools/joint_dsl.py`, `Tools/JointDsl.ps1`, `Docs/`(그때의 언어 문서. 지금은 설계 문서 `Docs/JointDslGrammar.md`) |
