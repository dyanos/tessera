# F1 검증 결과 재사용

이 도구의 등록 단위는 한 컴파일 입력에 대한 **검증 결과 채택 규칙**이다. 등록 전에는 재사용 가능한 요약이 없으므로 모두 UNKNOWN으로 센다. 후보는 Lean이 확인한 NO_WRITE와 MAY_WRITE 중 어떤 판정을 재사용할지 선택한다. UNKNOWN을 확정 판정으로 바꾸는 규칙은 거부한다. 조회 결과는 별도 도구의 출력이며 컴파일러나 Z3의 기본 가정을 바꾸지 않는다.

## 사용

Python 3.11 이상, Lean 4.19.0의 lean 및 lake, Z3와 `--frame-ir`을 지원하는 TESS가 필요하다. 저장소 루트에서 시작한다. PowerShell 예제의 입력 파일에는 빈 함수와 실제 쓰기 함수가 모두 있다고 가정한다.

```powershell
$tool = "scripts/frame_rules/registry.py"
$db = Join-Path $env:TEMP ([guid]::NewGuid().ToString())
$target = "example.csec"
python $tool seal $db
if ($LASTEXITCODE) { throw "seal" }
$offer = python $tool suggest $db --source $target | ConvertFrom-Json
if ($LASTEXITCODE -or !$offer.rule) { throw "no proposal" }
$offer.rule | ConvertTo-Json -Depth 4 -Compress | python $tool register $db --source $target
if ($LASTEXITCODE) { throw "register" }
python $tool proposal $db --source $target | python $tool register $db --source $target
if ($LASTEXITCODE) { throw "upgrade" }
python $tool lookup $db --source $target
if ($LASTEXITCODE) { throw "lookup" }
python $tool rollback $db --source $target
if ($LASTEXITCODE) { throw "rollback" }
```

`suggest`는 원래 UNKNOWN인 F1 행에 포함된 미지원 노드를 한 토큰짜리 재현 입력으로 줄여 다시 Lean으로 확인한다. 줄인 입력은 원래의 쓰기 경로나 소스 위치를 모두 보존하지 않는다. 새로 채택할 수 있는 판정이 없으면 rule 값은 null이다. `proposal`은 두 판정을 모두 채택하는 후보를 출력한다. `results`는 같은 순서의 `rows`에 대응한다. `rows`의 원본 판정은 후보가 채택하지 않은 경우에도 그대로 남는다.

## 신뢰 경계와 판정

- 관리자가 신뢰하는 코드와 빌드 도구로 새 디렉터리에 한 번만 `seal`을 실행한다. 검사기를 새로 빌드하고 Frame.sound 및 Replay.sound의 공리 출력을 확인한다. Lean 정리는 F1 모델에서 NO_WRITE 결과를 채택하는 규칙에 적용된다. AST 변환, Python 실행기, 바이너리와 파일시스템은 신뢰 경계에 있다.
- 후보 작성자에게는 표준 입력의 JSON만 허용한다. 소스와 컴파일러 선택, 저장소, 평가 세트, 실행기, Lean 프로젝트는 관리자가 통제하고 후보 프로세스에 쓰기 권한을 주지 않는다. 이 도구가 OS 권한 격리나 서명을 제공하지는 않는다. 후보의 코드나 경로를 실행하지 않는다. 입력은 16 KiB 이하이며 `counterexample`은 위치 0 쓰기를 나타내는 F1 본문이다.
- 각 저장소는 단일 작성자와 고정된 입력 한 개를 전제로 한다. 소스와 의존성은 검증 중 변경하지 않는다. 확장자를 명시한 상대 파일 import만 추적한다. 모듈 검색, 매크로 import 및 별칭은 거부한다. `--verify-wrap`, `--verify-overflow`는 등록과 조회 때 일치해야 한다. 입력·실행기·검사기·증명·평가 세트가 바뀌면 새 디렉터리를 사용한다.
- 등록 시 회귀 세트, 별도 평가 세트, 실제 입력 세 곳에서 모두 재사용 불가 건수가 감소해야 한다. 거짓 NO_WRITE가 한 건이라도 있거나 이전보다 판정이 약해지면 거부한다. 소스별로 일부 assertion이 실패해도 F1 요약을 독립 검사할 수 있다. 재사용 가능한 요약 수는 C++ 자체의 UNKNOWN 감소량이나 Z3 증명 수와 다르다.

## 테스트

```powershell
python tests/frame_rules/test_registry.py -v
if ($LASTEXITCODE) { throw "registry" }
python tests/frame_rules/test_proposals.py Proposals -v
if ($LASTEXITCODE) { throw "proposals" }
```
