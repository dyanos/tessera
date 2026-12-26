# ScriptEngine 격리

## 요청
Lua처럼 임베딩하는 Tessera 엔진의 API를 검토하고 생성 시 선택하는 4단계 격리를 구현한다.

## 앞선 맥락
표준 라이브러리 eval과 기존 LLVM REPL 재사용을 비교했다. REPL은 실행 중 호스트 종료와 전역 상태 문제를 안고 있다.

## 작업 범위
기본 Isolated, 제한된 함수 허용, 메모리 접근 제한, Full을 구분한다. Full만 호스트 내부에서 실행한다. 별도 프로세스와 호스트 함수 권한 검사, C API와 Tessera 라이브러리, 오류 및 회귀 검증을 포함한다.

## 결과
기본값은 Isolated(0)이며 생성 뒤 변경할 수 없다. Restricted는 안전하다고 등록한 함수만, MemoryLimited는 명시적으로 등록한 민감 함수까지 허용한다. Full은 REPL JIT을 직접 사용한다. 격리 모드는 공용 렉서와 제한된 Int 전용 실행기를 사용한다. 상세 사양과 API 검토는 docs/script-engine.md에 기록했다.

## 검증
Windows LLVM 23 Release에서 check-script-engine의 C API와 std.script 통합 테스트가 통과했다. 워커 누락 시 생성 실패, REPL 상태 유지 및 초기화, git diff --check도 확인했다. 콜백을 추가한 뒤 이전 런타임 DLL이 남아 있던 문제를 재빌드로 해결하고 CMake에 의존성을 명시했다. WSL2에서는 별도 워커와 격리 전송 계층, 중간 단계 콜백 정책을 검증했다. Linux 전체 JIT 연결과 ARM64는 미검증이다. Full의 런타임 종료와 호스트 콜백의 부작용은 보호되지 않는다.
