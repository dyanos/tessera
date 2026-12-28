# ScriptEngine Host 바인딩

- 요청 — Host 바인딩 확장안을 리뷰하고 결과를 반영한 뒤 검증, 커밋, 푸시한다.
- 이전 상황 — C API는 Int 단항 함수에 Host 문맥을 연결할 수 있다. Tessera 래퍼는 캡처 없는 단항 함수만 지원한다. 앞선 객체 바인딩 예시는 미구현 제안이다.
- 검토 — Full은 JIT 호출 규약과 세션 보존 타입을 확인하고, 제한 모드는 워커의 값 표현과 Host의 권한 검사를 확인한다. Isolated는 Host 호출을 금지한다.
- 기준 검증 — Windows Debug에서 기존 check-script-engine 통과.

## 리뷰와 변경

- 기존 Full 경로는 Int 단항 함수 선언을 생성하고 세션에 스칼라와 문자열만 보존했다. 워커는 Int 전용 평가기였다. 두 경로에서 타입을 확인하고 JIT 어댑터와 길이가 제한된 IPC로 호출하도록 변경했다.
- C API에 타입별 결과, 최대 32개 인자, 구조체 필드 복사와 객체별 콜백 등록을 추가했다. Isolated는 모든 Host 등록을 거부한다. 등록 전 권한, 이름, 시그니처, 중복, 읽기와 쓰기 타입을 검사한다.
- Tessera에서는 ScriptStruct 파생 매크로로 구조체 필드를 복사한다. 클래스는 인터페이스를 캡처한 콜백으로 필요한 멤버만 공개한다. 소유권이 있는 클로저를 엔진 종료까지 유지하며 스택 캡처는 거부한다. 문자열 평가와 오류 반환의 소유권 처리도 보완했다.
- docs/script-engine.md와 두 통합 테스트에 사용법 및 제약을 반영했다. 중첩 필드와 객체 자체의 인자·반환, 클래스 전체 자동 공개는 지원하지 않는다. 매크로로 필드를 순서대로 등록하다 실패하면 세션을 닫아야 한다.

## 검증

Windows Debug에서 check-script-engine, tess-selfhost-stage2 --run tests/script_engine.t, tess --leak-check --run tests/script_engine.t를 통과했다. 다른 운영체제는 실행하지 않았다.

## 후속 요청

- 기존에는 단일 단계 필드만 복사하고 등록한 멤버만 호출했다. 중첩 구조체와 객체 자체의 인자 및 반환을 Full에서만 허용하도록 요청받았다.
- ScriptStruct와 C의 TessRecord를 중첩 경로로 복사한다. C 객체는 엔진의 ID로 원본 포인터를 조회하며 Tessera에서는 Host가 관리하는 양의 ID를 등록한다. 콜백 인자와 결과를 세션에 등록된 ID와 대조한다.
- Isolated, Restricted, MemoryLimited에서는 중첩 경로와 객체 등록을 차단한다. 기존 단일 단계 멤버 권한은 유지한다. 객체 ID는 워커 직렬화 대상에서 제외한다.
- Windows Debug에서 check-script-engine, selfhost stage2, --leak-check와 git diff --check를 통과했다. 원본 포인터 일치, 중첩 문자열 복사, 미등록 ID 거부, 세 제한 모드에서 부분 등록 방지를 확인했다.
