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

## macOS 추가 요청
기존 Windows·Linux 구현을 cf7b0c2로 푸시한 뒤 검토한 macOS 계획을 적용해 달라는 요청이다. 기존 네 단계와 기본 격리를 유지하고 CLI에서도 호스트와 별도 프로세스로 실행한다.

엔진마다 TesseraScript.app을 실행하고 전용 XPC 서비스로 통신 소켓을 전달한다. 워커는 App Sandbox 권한을 확인한 뒤 입력을 처리한다. Full은 호스트 JIT을 사용한다. 기본 서명은 로컬 개발용이며 워커의 물리 메모리 256 MiB 감시는 50 ms 주기로 동작한다. CMake 번들 생성, macOS CI, 서명 및 실패 경로 테스트와 배포 문서를 추가했다.

Windows check-script-engine과 WSL Linux 워커의 3개 격리 단계가 통과했다. WSL에서 Darwin 대상 CMake 구성과 Ninja 파일 생성, plist 및 Python 구문을 확인했다. Apple SDK가 없는 환경이라 macOS 네이티브 빌드, 서명, XPC 실행, Full JIT 동작 검증은 macos-15 CI에 남아 있다.
