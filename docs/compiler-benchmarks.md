# 컴파일러 성능 측정

## Tessera 소스 컴파일

같은 입력과 LLVM 버전으로 비교한다. 각 Release 실행 파일 옆에 해당 버전의 System.Compiler와 System.Native를 둔다. 저장소 루트에서 CPython 3.9 이상으로 실행한다.

```sh
python tests/bench_compiler.py x64/Release/tess.exe --repeats 7 --rss --profile --link-profile --batch --macro-cache --output results.json
```

Linux와 macOS에서는 첫 인자에 실제 실행 파일 경로를 넣는다. 비교판은 `--compare 경로`로 지정한다. 같은 버전끼리 먼저 두 차례 측정해 중앙값의 변동 폭을 기록한다. 이후 기준판과 변경판의 순서를 바꿔 재측정한다. 커밋, LLVM 버전, 빌드 옵션과 전원 설정을 결과에 함께 남긴다.

| 항목 | 측정 구간과 해석 |
|---|---|
| 기본값 | 작은 함수 예제와 셀프호스트 원본을 각각 한 번 예열한다. 이후 새 프로세스에서 `--emit-ir` 시작부터 종료까지 걸린 시간을 기록한다. 두 판의 순서는 매 회차 뒤집는다. 출력 파일 삭제와 IR 해시 검사는 측정에서 제외한다. IR이 다르면 비교를 중단한다. |
| `--rss` | CLI 호출별 최고 메모리를 바이트로 기록한다. Windows는 주 프로세스의 PeakWorkingSetSize, Linux와 macOS는 `wait4`의 ru_maxrss다. 하위 프로세스 처리 방식은 OS마다 다르다. 프로세스 트리 메모리 합계로 해석하지 않는다. |
| `--profile` | 별도 Python 프로세스에서 System.Compiler 패스별 시간을 한 번 기록한다. DLL 로드와 요청 초기화·종료는 제외된다. 병목 후보를 고르는 데 쓴다. |
| `--link-profile` | 작은 예제를 `--emit-exe`로 예열 후 교대 측정하고 매번 종료 코드 22를 확인한다. 링크 패스에는 오브젝트 출력과 외부 링커 실행이 포함된다. `link_profile_ms`는 패스별 중앙값, `link_profile_samples_ms`는 각 회차의 시간이다. |
| `--batch` | 프로세스마다 라이브러리를 로드하고 요청 한 번을 예열한다. 같은 프로세스에서 요청 시작부터 종료까지 Python과 C API 사이의 호출 비용을 포함해 측정한다. 두 판을 2회 이상 비교하면 각 판의 표본을 두 세션으로 나눠 실행 순서를 뒤집는다. 예를 들어 7회라면 4회씩 측정 후 역순으로 3회씩 측정한다. 매번 IR이 같고 CLI 결과와도 같은지 확인한다. |
| `--macro-cache` | CLI에서 매크로 모듈이 두 파일을 순차적으로 import하는 예제를 컴파일한다. cold는 매번 새 `CSEC_CACHE`를 쓰고 warm은 예열 때 생성된 IR의 경로와 수정 시간이 유지되는지 검사한다. OS 파일 캐시는 유지한다. 두 경우의 출력 IR도 대조한다. |

매크로 캐시 측정은 기준판도 지원하는 CLI로 한정한다. 시간은 `perf_counter_ns`로 측정하고 밀리초로 저장한다. 컴파일러의 표준 출력은 버리고 표준 오류는 유지한다. 디버그 옵션, 상세 진단, 동시 빌드를 끄고 측정한다. CLI 시간에서 배치 시간을 빼도 순수 시작 비용이 되지는 않는다.

## 텐서 shape 계약 검증

Z3를 포함한 Release 빌드로 저장소 루트에서 실행한다. 아래 명령은 고정 축 크기, 기호 축 수, 스칼라 대조군, 제약 수, 호출 깊이, 분기 수와 `reshape`를 측정한다.

```sh
python -B tests/benchmark_tensor_shapes.py x64/Release/tess.exe --build-label "Release" --warmups 1 --repeats 10 --timeout-ms 10000 --output tensor-shapes.json
```

`--family axes --family scalar_axes`를 추가하면 같은 축 상한 조건을 텐서와 정수로 표현한 두 집단만 실행한다. 텐서 경로는 함수별로 솔버를 재사용하므로 시간 차이에는 솔버 생성 비용도 포함된다. `reshape` 사례에는 스크립트가 `--experimental-verify-shapes`를 추가한다.

각 사례는 정상 계약과 반례가 나와야 하는 계약을 짝지어 검사한다. 예상 판정과 다르면 표본과 진단을 JSON에 남기고 종료 코드 1을 반환한다. `--verify-stats`의 `type_us`는 타입 검사 단계, `verify_us`는 검증 전체, `solver_us`는 그중 솔버 검사 시간이다. 세 항목은 마이크로초 단위다. `process_us`에는 프로세스 시작과 종료 비용도 포함된다. [측정 결과와 해석](tensor-shape-verification-plan.md)에서 조건별 중앙값과 P95를 확인할 수 있다.

## 생성 프로그램 실행

### 디스패치

```sh
python tests/bench_dispatch.py x64/ref-baseline/tess.exe --compare x64/Release/tess.exe --build-repeats 7 --repeats 7 --output dispatch.json
```

일반 구현(`general`), 디스패치로 선택한 구현(`selected`), 특수화 함수를 직접 호출하는 구현(`direct`)을 각각 빌드한다. 두 판의 실행 파일과 런타임 디렉터리를 분리한다. 빌드와 실행을 각각 한 번 예열하고 매 회차 순서를 뒤집는다. 컴파일·링크 시간에는 컴파일러 실행과 의존 파일 복사가 들어간다. 빌드할 때마다 측정 구간 밖에서 런타임 해시와 실행 결과를 확인한다. 실행 시간은 프로세스 시작, 할당, 결과 확인과 종료를 포함한다. 테스트 프로그램이 잘못된 결과를 반환하면 측정을 중단한다.

행렬곱과 attention은 `-O2`, 정렬과 런타임 가드는 `-O0`로 고정한다. 과거 Windows 도구 조합에서 정렬 예제의 AOT 링크가 실패해 정한 조건을 유지했다. LLVM 23.1.5를 사용한 Windows x64 환경에서는 기준판과 변경판의 세 가지 정렬 호출 방식 모두 `-O2`로 빌드하고 실행할 수 있었다. 이 확인은 `-O0` 성능 표본에서 제외했다.

재측정할 때는 `--case sorting --mode selected`처럼 범위를 지정할 수 있다. `--compare`를 생략하면 한 판만 측정한다. 기본값은 빌드 5회, 실행 7회다.

### 문자열 런타임

`tess-runtime-tests` 실행 파일 하나를 두 임시 디렉터리에 복사하고 각 컴파일러 옆의 System.Native를 배치한다. 컴파일러 경로는 런타임을 찾는 데만 사용한다. 빌드한 벤치마크가 변경판 컴파일러와 다른 폴더에 있으면 `--benchmark`로 실행 파일을 지정한다.

```sh
cmake --build build --target tess-runtime-tests
python tests/bench_strings.py x64/ref-baseline/tess.exe --compare x64/Release/tess.exe --repeats 7 --output strings.json
```

각 판을 한 번 예열한 다음 회차별로 순서를 바꾼다. 각 연산의 내부 시간, 프로세스 전체 실행 시간, 최대 메모리의 중앙값·최솟값·최댓값을 출력한다. 결과 파일에는 반복별 측정값과 실행 파일·런타임의 SHA-256을 기록한다. [치환 결과 검사](runtime-api.md#문자열-치환-검증)에 실패하거나 회차별 체크섬이 달라지면 중단한다.

### 병렬 줄 수 세기

`examples/parallel_wc.csec`를 각 컴파일러로 한 번씩 `-O3` 빌드한다. 실행 파일 옆에 해당 판의 System.Native를 놓고 원본과 해시를 대조한다. Windows에서는 컴파일러 옆에 System.Native.lib도 필요하다.

```sh
python tests/bench_word_count.py x64/ref-baseline/tess.exe --compare x64/Release/tess.exe --threads 4 --size-mib 128 --repeats 7 --output mapped.json
python tests/bench_word_count.py x64/ref-baseline/tess.exe --compare x64/Release/tess.exe --threads 4 --size-mib 128 --chunk-bytes 4194304 --repeats 7 --output chunked.json
```

두 명령은 각각 메모리 매핑과 4 MiB 단위 읽기를 사용한다. 데이터 생성과 컴파일을 마친 뒤 한 번 예열하고 실행 순서를 번갈아 바꾼다. 프로세스 시작부터 종료까지 걸린 초, GiB/s, 최대 메모리와 줄 수를 기록한다. 줄 수가 Python으로 센 개행 문자 수와 다르면 중단한다.

## 컴파일러 자체의 전체·증분 빌드

각 판의 별도 소스 복사본에서 실행한다. CMake 설정에 따라 산출물이 소스 트리에 생길 수 있다. 기존 LLVM·Z3 설정과 같은 옵션으로 Ninja Release를 구성하고 병렬 작업 수를 고정한다. 아래는 작업 수 4의 예다.

```sh
cmake -S . -B build-measure -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-measure --target clean
cmake -E time cmake --build build-measure --target tess --parallel 4
cmake -E touch_nocreate src/type_checker.cpp
cmake -E time cmake --build build-measure --target tess --parallel 4
cmake -E touch_nocreate src/native_runtime/symbolic_runtime.inc
cmake -E time cmake --build build-measure --target tess --parallel 4
```

구성은 한 번만 실행한다. clean부터 마지막 빌드까지 최소 세 번 반복하고 각 단계의 경과 시간과 Ninja가 실제 컴파일한 오브젝트 수를 기록한다. 파일 시간만 바꿔 동일한 코드로 빌드를 유도하므로 컴파일러 캐시는 끈다. 증분 빌드에서 해당 소스가 다시 컴파일되지 않으면 시간을 제외하고 의존성 및 파일 시간 해상도를 확인한다. 짧은 증분 작업은 `cmake -E time`의 표시 정밀도가 부족할 수 있으므로 Python의 `perf_counter_ns`로 빌드 명령 실행 전후를 잰다.
