# 표준 라이브러리와 네이티브 함수 대응표

저장소 루트에서 다음 명령으로 현재 소스의 대응표를 만든다. `--library`를 지정하면 빌드한 라이브러리에서도 각 심벌을 찾는다.

```sh
python tests/runtime_api.py --csv runtime-api.csv --library x64/Release/System.Native.dll
```

다른 OS에서는 해당 빌드의 공유 라이브러리 경로를 사용한다. 인자 없이 실행하면 소스만 검사한다. 제공자를 찾지 못한 표준 라이브러리 선언이 있거나 지정한 라이브러리에 필요한 심벌이 없으면 실패한다.

## 선언과 제공자

2026-12-29 기준 `lib/std`에는 외부 선언이 523개, 고유 이름이 522개 있다. `csec_string_release`를 `io.csec`와 `dataframe.csec`에서 각각 선언한다.

| 제공자 | 고유 이름 수 | 소스 근거 | 호출 예시 |
|---|---:|---|---|
| System.Native | 461 | `src/NativeRuntime.h`, `src/native_runtime/*.inc`의 `CSEC_NATIVE_API` | `std.io`의 `fileSize` → `csec_io_file_size` |
| 게임 라이브러리 | 26 | `native/game/game.c`의 `API` | `std.window`가 `windowOpen`을 직접 노출 |
| 컴파일러 내장 함수 | 14 | `[@Intrinsic]` | `std.thread`의 `threadStart` |
| 매크로 JIT | 21 | `src/macro_proc.cpp`의 함수 등록표 | `std.macro`의 `tess_ts_len` |

System.Native의 공개 심벌 780개를 Windows x64 DLL에서 확인했다. 이 중 319개는 `lib/std`의 외부 선언을 거치지 않는다. 예를 들어 `String.replace`는 `src/MethodCallNode.cpp`가 `csec_string_replace` 호출을 생성한다. `csec_sym_num`처럼 구현 파일에서 직접 노출한 함수도 검사한다.

CSV의 `binding`은 심벌을 제공하는 위치, `std_declarations`는 표준 라이브러리의 선언 위치다. `references`는 `lib/std` 아래의 `.csec` 파일, `src/*.cpp`, `selfhost/src/*.csec`에서 찾은 함수 이름과 호출 모양의 참조 위치다. 여러 위치는 세미콜론으로 구분한다. 정적 검색에는 등록 코드나 이름이 같은 다른 함수가 포함될 수 있고 동적으로 만든 이름은 빠질 수 있다. 실제 호출 여부와 매개변수 ABI는 별도로 확인한다.

## 중첩 실행과 호환성

`csec_swap_command_line_args(int* argc, char*** argv)`는 호출자가 보관한 인자 개수와 배열을 런타임의 현재 값과 교환한다. 두 포인터 모두 유효해야 한다. 문자열과 배열은 복사하거나 해제하지 않는다. 호출자는 실행이 끝날 때까지 메모리를 유지하고, 두 번째 교환으로 바깥 실행의 인자를 복원한다. 이 규칙은 한 실행 흐름 안에서 중첩한 호출에 적용된다.

이전 779개 심벌과 AOT 프로그램의 `csec_set_command_line_args` 호출은 그대로 지원한다. 새 드라이버의 `--run`과 `--run-ir`에는 추가 심벌이 필요하다. 누락 진단이 나오면 `tess-selfhost-stage2` 대상을 다시 빌드해 실행 파일과 System.Compiler, System.Native를 함께 교체한다. 복구할 때도 세 파일을 같은 빌드에서 가져온다.

## 셀프호스트 IR 생성과 메모리

`NativeRuntime.h`의 C 선언이 내보낼 이름을 결정한다. 문자열을 조립하는 C++ 함수는 내부에서 `std::string`을 주고받고 C 호출자에게 넘길 때 결과 버퍼를 만든다. MSVC와 Clang에서는 C 연결 함수가 C++ 객체를 값으로 반환하면 런타임 빌드가 실패한다. `csec_llvm_lexer_helper_definition`은 작업 폴더에 추적 파일을 쓰지 않는다.

| 호출 결과 | 수명과 해제 |
|---|---|
| `csec_tokenize_source` | 토큰을 사용하는 연산이 끝나면 `csec_token_buffer_release`를 호출한다. 관련 캐시도 이때 정리된다. |
| `csec_token_text_at`, `csec_lookup_function_return_type` | 토큰이나 캐시가 소유하는 값을 참조한다. 별도로 해제하지 않는다. 토큰 해제 후에도 필요하면 먼저 복사한다. |
| `csec_function_return_type_at` | 반환형을 생략한 선언의 `Unit`도 새 버퍼로 반환한다. 새 런타임에서는 성공한 호출의 결과를 `csec_free`로 해제한다. 구형 런타임의 기본값은 정적 문자열일 수 있다. |
| `csec_llvm_lexer_helper_definition`, `csec_generate_llvm_function_definition`, `csec_llvm_selfhost_scope` | 비어 있는 결과를 포함해 반환 버퍼를 `csec_free`로 해제한다. |
| `csec_generate_llvm_module_into` | 호출자가 만든 문자열 빌더에 IR을 추가한다. `csec_string_builder_finish`가 빌더를 소모하며 반환한 버퍼는 `csec_free`로 해제한다. |

다음 명령은 공개 심벌을 대조하고 별도 프로세스에서 셀프호스트의 독립 IR 생성 경로를 검사한다. `--compiler`를 지정하면 같은 빌드로 생성된 각 모듈의 실행 결과도 확인한다.

```sh
python tests/runtime_api.py --library x64/Release/System.Native.dll --compiler x64/Release/tess.exe
```

[회귀 검사](../tests/runtime_llvm.py)에는 필드와 인자의 이름 충돌, `this`·`super` 호출, 식 본문과 블록 본문의 함수 인자, 클로저, 분기 후 반환, 8개 반환형의 빈 본문이 포함된다. 생성 중에 원래 작업 파일이 바뀌거나 종료 시 `CSEC_LEAK_CHECK`에 미해제 버퍼가 남으면 실패한다. 이 검사는 System.Native가 추적하는 할당을 대상으로 한다.

## 문자열 치환 검증

단일 바이트 두 개를 서로 치환할 때는 길이가 변하지 않는다. `csec_string_replace`는 결과 버퍼를 한 번 할당하고 바로 채운다. 입력과 결과의 수명은 독립적이다. 여러 바이트, 삭제, 빈 패턴의 처리 규칙은 유지한다. C 호출자는 반환된 버퍼를 `csec_free`로 해제한다.

Windows x64용 Visual Studio 개발자 명령 프롬프트에서 다음과 같이 같은 구성의 라이브러리와 벤치를 함께 실행한다.

```bat
cl /nologo /std:c++17 /EHsc /O2 /MD tests\bench_string_runtime.cpp x64\Release\System.Native.lib /Fo:x64\Release\bench_string_runtime.obj /Fe:x64\Release\bench_string_runtime.exe
x64\Release\bench_string_runtime.exe
```

벤치는 null·빈 패턴·연속 일치·UTF-8·길이 변경을 검사하고 81,920바이트의 경로 목록에서 `/`를 `.`으로 바꾼 전체 결과를 확인한다. `replace_ms`는 같은 입력을 2,000회 치환하고 해제한 시간이다. 일반 문자열 연산 전체의 성능으로 해석하지 않는다.

2026-12-29 Windows x64에서 MSVC 14.52 `/O2 /MD`로 같은 소스의 치환 구현만 바꿔 두 DLL을 빌드했다. 각 1회 예열 후 순서를 바꾸며 7회씩 측정한 중앙값은 142ms에서 19ms로 줄었다. 측정 범위는 변경 전 138~184ms, 변경 후 14~21ms였다. 두 버전의 체크섬은 모두 245164000이었다.
