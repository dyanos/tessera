# Tessera 전체 리팩토링 계획

## 요청과 앞선 맥락
최근 컴파일러 회귀 수정, 계약 기반 디스패치, 셀프호스트와 CI 작업이 이어졌다. 사용자는 저장소 전체의 리팩토링 계획을 요청했다.

## 확인한 범위
유지보수성과 회귀 방지, 컴파일 및 실행 성능을 함께 개선한다. 문법·API·ABI 호환성 변경도 허용한다. 이번 작업은 계획 작성까지다.

## 결과
`docs/refactoring-plan.md`에 구조 진단, 독립 변경 단위와 의존 관계, 성능 측정, 호환성 이전과 복구, 검증 기준을 기록했다. 기존 소스와 CI 명령을 대조했다. 구현·빌드·벤치마크 실행은 후속 단계다.

## 1차 구현

사용자가 계획 실행을 요청했다. 구현 기준은 `8225211`이다. 계획 이후 macOS 워커와 CI 순서가 변경됐다. 호환성을 깨는 변경은 이번 차수에 포함하지 않았다.

- 0단계에서 `tests/bench_compiler.py`를 추가했다. 프로세스별 IR 생성 시간과 해시를 비교하고 `--profile`로 공유 패스별 시간을 별도로 측정한다. 첫 기준판 복사 시 Windows import 라이브러리를 누락해 Debug 런타임과 섞인 결과는 폐기했다. Release 라이브러리를 맞춘 뒤 기존 디스패치 벤치 12개 조합이 통과했다.
- 1단계에서 `src/main.cpp`의 옵션 해석과 파일 출력·링크를 `compiler_options.cpp`, `compiler_output.cpp`로 옮겼다. Visual Studio 소스 목록도 갱신했다. `CodegenSession`이 요청별 생성기를 소유하고 중첩 요청이 끝나면 이전 생성기로 돌아간다. REPL과 JIT의 소유권 이전은 유지한다.
- 검증 옵션, 지연 람다, 매크로 깊이, 엄격한 소유권 설정을 요청 시작 시 초기화한다. 디버그 메타데이터는 모듈 수명 안에서 정리한다. `tests/compiler_session.py`를 기본 회귀 검사에 연결했다. 기준판의 검증 옵션 잔류와 중간 빌드의 LLVM 모듈 플래그 중복을 재현했고 수정 후 연속 요청이 통과했다.
- 2단계에서 `src/type_checker.cpp`의 if·match 분기 종료 판정을 통합했다. if의 분기별 소유권 상태는 이동하고 합류 시 이동 여부·초기화·shape를 한 번에 처리한다. continue는 이동 판정에만 반영한다.
- 증분 빌드가 Invocation 크기 변경 후 일부 번역 단위를 재사용해 충돌했다. 헤더를 직접 포함하는 드라이버와 브리지, 옵션 구현을 다시 컴파일한 후 정상화했다. 기존 빌드 디렉터리에서 헤더 의존성이 누락되는 경우 전체 재빌드가 필요하다.

### 재현 명령

```powershell
python tests/bench_compiler.py x64/ref-baseline/tess.exe --compare x64/Release/tess.exe --profile --output .worklog/ref-profile.json
python tests/bench_dispatch.py x64/Release/tess.exe
python tests/compiler_session.py x64/Release/tess.exe
```

첫 교대 측정에서 작은 입력은 19.90 → 20.66 ms, 셀프호스트는 3,116.77 → 3,351.44 ms였다. 두 입력의 IR이 일치했다. 첫 표본에서는 성능 향상이 확인되지 않았다.

### 심벌 조회와 최종 결과

`src/symbol_table.cpp`에서 단순 이름을 검색할 때 문자열 분리와 해시맵 전체 순회를 없앴다. 안쪽 스코프부터 키로 조회한다. 점이 있는 이름은 기존의 클래스 우선순위와 멤버 탐색 순서를 유지한다.

- Windows x64 Release, LLVM 23에서 기준판과 변경판을 각 1회 예열하고 순서를 바꾸어 7회 측정했다. `.worklog/ref-profile.json`에 원시 표본과 IR 해시가 있다. 작은 예제는 22.70 → 23.02 ms, 셀프호스트는 3,126.60 → 2,177.32 ms로 각각 1.4% 증가, 30.4% 단축됐다. 두 입력의 IR은 매번 같았다. 별도 단일 측정에서 셀프호스트 타입 검사 1,959 → 1,156 ms, 코드 생성 602 → 409 ms였다.
- 기존 디스패치 벤치의 12개 조합이 모두 실행됐다. selected 경로의 7회 교대 비교에서 행렬곱·attention·guard 실행 시간은 2% 이내 차이였다. 정렬은 추가 40회 중앙값이 19.40 → 22.95 ms였다. IR과 PE의 모든 섹션, System.Native.dll과 zstd.dll이 같았다. 시간 차이의 원인은 미확정이며 실행 성능 목표 달성을 주장하지 않는다. 원시값은 `.worklog/ref-dispatch-paired.json`, `.worklog/ref-sort.json`, `.worklog/ref-sort-sections.json`에 있다.
- 심벌 조회 변경 전에는 기본 스위트 전체, 핫 리로드 20개 시나리오, 4단계 부트스트랩, `--strict --require-verifier` 검사가 통과했다. 각 단계 897건 중 실행 589건의 IR과 출력이 일치했고 최종 AOT 비교는 377/377이었다. 상세 결과는 `.worklog/ref-validation.log`와 `.worklog/ref-reports`에 있다.
- 조회 변경 후 별도 링크한 네이티브와 기존 stage4의 진단·IR 897건을 대조해 통과했다. 최종 CMake 빌드에서 stage2와 check-script-engine, 세션 격리, 빠른 비교 17건과 드라이버별 64개 조합이 통과했다. 최종판의 전체 strict 재실행, Linux와 macOS 검사는 수행하지 않았다.
- 다음 차수에는 컴파일러 자체 재빌드·메모리와 캐시 비용 측정, 남아 있는 공유 상태의 수명, 호출 대상·인자 변환 규칙 일원화를 다룬다. LLVM·검증기, 런타임과 표준 라이브러리, 셀프호스트 내부 분리 및 도구 통합은 남았다.
