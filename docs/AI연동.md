# Keyper AI 연동 안내

AI가 제작 중이므로 기본 실행은 **모델 준비 안 됨**으로 표시합니다. 실제 모델이 없을 때 정상 판정이나 보호 활성화를 꾸며 내지 않습니다. 화면·이벤트 흐름을 확인할 때만 명시적으로 DEMO 모드를 선택합니다. `KP_AI_ONNX` 실패 시 DEMO로 자동 전환하지 않습니다.

## 현재 어댑터의 지원 범위

`src/keyper_ai.c`에는 ONNX Runtime C API를 실제 호출하는 선택 백엔드와 모델 없이 동작하는 데모 백엔드가 있습니다. 기본 빌드에는 외부 SDK가 필요 없습니다. ONNX 선택 빌드에는 SDK 헤더가 필요하며 실행 시 CPU용 Windows x64 `onnxruntime.dll`을 실행 파일과 같은 폴더에서 로드합니다. 실행 중 외부 AI 서버로 입력을 전송하지 않습니다. Runtime telemetry도 비활성화합니다.

현재 ONNX 어댑터는 다음 **제한된 계약**을 지원합니다. 이 규격은 학습 중인 모델의 확정 규격이라는 뜻이 아닙니다.

| 항목 | 지원 규격 |
| --- | --- |
| 입력 | 이름이 계약과 일치하는 float32 텐서 한 개, 고정 차원 `[1, N, 2]` |
| 출력 | 이름이 계약과 일치하는 float32 텐서 한 개, 고정 차원 `[1, 1]` |
| 구간 | `2 <= N <= 512`, `1 <= stride <= N` |
| 특징 순서 | 정규화한 이벤트 간격, 누름·해제 값 |
| 출력 해석 | `identity`: 이미 0~1인 점수, `sigmoid`: 의심 클래스의 단일 로짓 |
| 상태 | 구간마다 독립 추론하는 stateless 모델 |
| 미지원 | 동적 차원, 여러 입출력, 클래스 벡터, float64/int64 입력, 외부 GRU/LSTM 상태, 변경 가능한 initializer |

GRU/LSTM 연산이 모델 내부에 있어도 각 구간에서 독립 실행되는 단일 입출력 모델이면 연결할 수 있습니다. 이전 구간의 hidden/cell state를 다음 구간으로 전달해야 하는 모델은 현재 연결하지 않습니다. 그 경우 장치별 상태 관리와 초기화 규칙을 추가 구현해야 합니다. 알 수 없는 규격을 추측해서 처리하지 않고 시작 단계에서 오류로 알립니다.

## AI 담당자에게 받을 자료

1. ONNX 모델, 모델 버전, opset 및 검증한 ONNX Runtime 버전.
2. 정확한 입출력 이름·자료형·차원, N, stride, 입력 공백 처리 기준.
3. 특징 순서, 시간 단위, 정규화, 첫 간격, 반복 down 처리, 패딩·누락 처리 규칙.
4. 출력 점수가 의심 클래스에 대응하는지와 로짓 변환 여부.
5. 상태 유지 여부와 낮음·중간·높음 민감도의 검증된 임계값.
6. 여러 장치·짧은 간격·긴 공백·반복 입력을 포함한 테스트 이벤트, 전처리 텐서, Python 기준 출력, 허용 오차.

학습 규격이 위 지원 범위와 다르면 **모델의 학습 전처리에 맞게 C 어댑터를 수정**합니다. C 규격에 맞춰 계약 파일의 이름이나 차원만 바꾸는 것으로 연동이 완료되지는 않습니다.

## 계약 파일 확정하기

`models/model-contract.example.ini`를 별도 파일로 복사하여 AI 담당자와 항목을 확인합니다. 예제의 `confirmed=0`은 의도적인 실행 방지 장치입니다. 이름·규격·전처리·임계값과 기준 출력 비교를 끝낸 뒤 실제 계약 파일만 `confirmed=1`로 바꿉니다.

파일은 UTF-8(BOM 허용) `key=value` 형식이며 섹션이 없습니다. 빈 줄 및 첫 문자가 `#`/`;`인 주석 줄을 허용합니다. 항목 뒤의 같은 줄 주석은 지원하지 않습니다. 모든 항목은 필수이며 중복·오타·알 수 없는 항목을 거부합니다. 버전·이름도 임의 기본값으로 채우지 않습니다.

| 필드 | 의미 |
| --- | --- |
| `contract_version` | 현재 `1` |
| `confirmed` | `0`: 미확정, `1`: 팀에서 확정한 실제 계약 |
| `model_version` | 결과와 로그에 남길 모델 버전, UTF-8 최대 63바이트 |
| `preprocess_version` | 현재 `delta_action_v1`만 구현 |
| `state_mode` | 현재 `stateless`만 구현 |
| `input_name`, `output_name` | ONNX 파일에 실제 저장된 텐서 이름, 각각 최대 127바이트 |
| `input_dtype`, `output_dtype` | 현재 모두 `float32` |
| `input_shape`, `output_shape` | 예: `1,32,2` 및 `1,1`; N은 window_size와 같아야 함 |
| `window_size`, `stride` | 한 구간의 이벤트 수와 다음 구간으로 이동하는 이벤트 수 |
| `max_gap_us` | 이 값보다 큰 이벤트 간격은 구간을 끊음; 양의 정수, 마이크로초 |
| `feature_order` | `delta_ms,key_action` |
| `delta_scale_ms` | 간격을 나누는 양의 유한 실수 |
| `first_delta` | 현재 `zero`; **각 구간 첫 이벤트의 간격을 0으로 계산** |
| `key_down`, `key_up` | 각각 `1`, `0` |
| `repeat_policy` | `keep`; 눌림 반복도 각각의 down 이벤트로 유지 |
| `missing_policy` | `reject`; 누락 구간 거부, 임의 패딩 없음 |
| `score_transform` | `identity` 또는 `sigmoid` |
| `threshold_low`, `threshold_medium`, `threshold_high` | `1 >= 낮음 >= 중간 >= 높음 >= 0`; 높음 민감도에서 더 낮은 점수부터 의심 |

예제 N=32, stride=16, 3초 공백, 100ms 스케일, 임계값 0.85/0.70/0.55는 연동 설명용 값입니다. 실제 탐지 성능을 검증한 권장값이 아닙니다.

## 정확한 전처리

장치·수집 세션별로 검증된 N개 이벤트를 받습니다. 이벤트 스키마 버전은 1, action은 0 또는 1이어야 합니다. 장치 ID와 수집 세션이 섞이면 오류입니다. 순번은 정확히 1씩 증가하고 시각은 비감소해야 합니다. 같은 마이크로초의 이벤트는 허용합니다.

```text
features[0][0] = 0
features[i][0] = ((timestamp_us[i] - timestamp_us[i-1]) / 1000.0) / delta_scale_ms
features[i][1] = key_action[i]    # down=1, up=0
```

각 값을 float32로 변환하여 행 우선 순서 `[간격0, action0, 간격1, action1, ...]`로 배치합니다. 윈도우가 겹쳐도 **새 구간 첫 간격은 다시 0**입니다. 키 코드/입력 문자열은 모델 특징에 넣지 않습니다. 평균 제거·표준편차 정규화·클리핑·패딩·입력 간격 보간은 하지 않습니다. 학습 시 다른 계산을 사용하면 새 전처리 구현과 버전이 필요합니다.

`identity` 출력은 유한한 0~1 값이어야 합니다. `sigmoid`는 단일 유한 로짓 `z`에 수치적으로 안정적인 `1 / (1 + exp(-z))`를 적용합니다. NaN, 무한대, 다른 shape/dtype, 범위 밖 점수를 오류로 처리합니다. 성공할 때만 호출자 score를 갱신합니다. 점수의 실제 공격 확률 의미는 검증 자료 없이는 주장하지 않습니다.

## 데모의 의미

DEMO는 모델명이 `DEMO-timing-heuristic-v1`인 **일정한 속도 규칙**입니다. 입력 간격의 평균이 작고 분산이 작을수록 높은 예시 점수를 냅니다. 학습 모델이나 보안 탐지 성능을 구현한 것이 아니며 악성 입력 판정 근거로 사용하면 안 됩니다.

구간 첫 이벤트를 뺀 간격의 평균을 `m` ms, 표준편차를 `s` ms라 하면:

```text
demo_score = (1 / (1 + m/20)) * (1 / (1 + s/(m+1)))
```

빠른 테스트 이벤트와 느린 테스트 이벤트로 정상·의심 UI 전환을 재현하기 위한 공식입니다. 예를 들어 모든 간격이 2ms면 약 0.9091, 300ms면 0.0625입니다. DEMO에서도 잘못된 이벤트나 누락은 검증을 통과하지 못합니다.

## ONNX 선택 빌드와 배포

공식 [ONNX Runtime Windows x64 CPU 릴리스](https://github.com/microsoft/onnxruntime/releases)에서 AI 담당자가 검증한 버전을 사용합니다. 32비트 또는 ARM64 DLL과 혼용하지 않습니다. SDK 전체 `include` 폴더를 제공해야 합니다. 버전에 따라 C 헤더가 다른 헤더를 포함합니다.

프로젝트 빌드에서 `KP_WITH_ONNX`를 정의하고 SDK의 `include` 경로를 추가합니다. 동적 로딩이므로 `onnxruntime.lib`를 링크할 필요는 없습니다. 예를 들어 AI 모듈만 컴파일 검증하려면:

```powershell
gcc -std=c11 -DKP_WITH_ONNX -Iinclude -I"C:\sdk\onnxruntime\include" -c src/keyper_ai.c -o build/keyper_ai_onnx.o
```

실행 파일 옆에 같은 배포판의 `onnxruntime.dll` 및 배포판이 요구하는 관련 DLL을 둡니다. 모델·계약 경로는 `kp_ai_open(KP_AI_ONNX, model_path, contract_path, ...)`에 전달됩니다. DLL은 실행 파일 폴더의 절대 경로로 로드하고, 의존 DLL 검색은 해당 폴더와 Windows 시스템 폴더로 제한합니다. SDK가 요구하는 API 버전을 DLL이 제공하지 않으면 오류로 종료합니다.

일반 실행 및 프로젝트 전체 빌드 방법은 루트 README를 따릅니다. 기본 빌드는 ONNX 모델을 선택해도 `KP_WITH_ONNX`가 필요하다는 오류를 표시합니다. 설치한 런타임은 [공식 요구 사항](https://onnxruntime.ai/docs/install/)에 맞는 Visual C++ 런타임 등이 필요할 수 있습니다.

## 검증과 다음 연동 단계

기본 회귀 테스트:

```powershell
gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -Iinclude src/keyper_ai.c tests/test_ai.c -o build/test_ai.exe
.\build\test_ai.exe
```

테스트는 미완성 모델 거부, 데모 점수, 장치/세션 분리, 시각/순번/누락/action 검증, 공백 경계, 계약 누락·중복·규격 오류·NaN·임계값 순서를 확인합니다. `build` 폴더가 있어야 하며 프로젝트 루트에서 실행합니다.

ONNX 실행 테스트에는 `tests/make_onnx_fixtures.py`와 `tests/test_ai_onnx.c`를 사용합니다. Python 표준 라이브러리만으로 작은 합성 ONNX 모델을 만들며, 학습 모델은 포함하지 않습니다.

```powershell
python tests/make_onnx_fixtures.py
gcc -std=c11 -Wall -Wextra -Wpedantic -Werror -DKP_WITH_ONNX -Iinclude -I"C:\sdk\onnxruntime\include" src/keyper_ai.c tests/test_ai_onnx.c -o build/test_ai_onnx.exe
# 같은 SDK의 onnxruntime.dll을 build 폴더에 둔 다음 실행
.\build\test_ai_onnx.exe
```

작성 시 ONNX Runtime 1.23.2 Windows x64 CPU SDK/DLL로 13개 통합 검사를 통과했습니다. C 전처리 텐서의 평균 출력, 점수/로짓 변환, 큰 로짓의 안정성, NaN·무한대·범위 초과 거부, 이름·자료형·차원·외부 상태 불일치 거부를 실제 Runtime에서 확인했습니다.

실제 학습 모델을 받으면 반드시 Python 전처리 텐서와 C 텐서를 비교하고 여러 입력의 출력 차이가 합의된 허용 오차 이내인지 확인합니다. 테스트용 모델에서 추론이 성공해도 실제 보안 성능 검증이 끝난 것은 아닙니다. 미지원 전처리·상태 구조가 필요하면 현재 어댑터와 계약 버전을 함께 확장합니다.

구현 참고: [ONNX Runtime C 시작 안내](https://onnxruntime.ai/docs/get-started/with-c.html), [C API 참조](https://onnxruntime.ai/docs/api/c/struct_ort_api.html).
