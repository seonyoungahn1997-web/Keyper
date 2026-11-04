# Keyper — C 입력 분석 프로그램

제공된 「Keyper C 프로그램 기능명세서」를 바탕으로 만든 **Windows 11 x64 / C17 / Win32 프로그램**입니다. 키보드 HID 이벤트를 장치별로 받아 분석하고, 홈·활동 로그·설정 화면에서 관리합니다.

**AI는 아직 제작 중이므로 학습 모델을 포함하지 않았습니다.** 일반 실행은 AI 미연결을 오류 상태로 표시합니다. DEMO는 화면과 데이터 흐름을 시험하는 모의 점수이며 실제 공격 탐지 성능을 의미하지 않습니다. ONNX Runtime 연결 코드는 구현되어 있습니다.

## 바로 실행하기

- **`데모_실행.cmd`**: 학습 모델 없이 실행합니다. 홈에서 `DEMO 정상 입력`, `DEMO 의심 입력`을 눌러 시험하세요. 이 실행 파일은 `--no-raw`를 사용하여 실제 키보드 입력을 수집하지 않습니다.
- **`Keyper_실행.cmd`** 또는 **`build/Keyper.exe`**: Windows Raw Input 수신을 준비합니다. AI 모델이 없으므로 보호 오류가 표시되며 로그·설정은 사용할 수 있습니다.
- 데모와 일반 프로그램은 동시에 실행하지 않습니다. 이미 실행 중이면 기존 창을 표시합니다. 다른 모드로 바꾸려면 현재 프로그램을 종료한 뒤 실행하세요.

프로그램은 입력을 차단하지 않습니다. 창 최소화 중에는 분석을 계속하고, 닫기에서는 종료를 확인합니다. 입력 문장·비밀번호·원시 키 목록을 활동 로그에 저장하지 않습니다.

2026-11-04 변경: 보관 기간을 5시간·1일·3일(기본 1일)로 바꾸고, 경고를 제공된 `Shell_NotifyIconW` 예제 기반의 Windows 트레이 알림으로 전환했습니다. 실행 중에는 트레이 아이콘을 유지하며 클릭하면 Keyper 창을 엽니다. 경고 알림을 클릭하면 해당 로그 상세로 이동합니다. Windows 알림 설정·방해 금지 상태에 따라 실제 표시가 제한될 수 있습니다.

### 실행했는데 '아무 키나 누르세요'만 나오면

실행 스크립트가 같은 폴더의 `build/Keyper.exe`를 찾지 못한 경우입니다. 채팅에서 `.cmd` 파일 하나만 저장하거나 다른 폴더로 옮기지 말고, 전체 ZIP을 압축 해제한 폴더에서 실행하세요. `데모_실행.cmd`와 `build` 폴더가 함께 있어야 합니다. 현재 컴퓨터의 원본 작업 폴더에는 실행 파일이 있으므로 탐색기에서 그 폴더를 열어 실행하면 됩니다.

## 구현된 기능

| 영역 | 동작 |
| --- | --- |
| 입력 | Raw Input 또는 공개 C API, 장치별 버퍼, 순번·버전·시간 검증, 누락·큐 초과 감지 |
| AI | 명시적 DEMO, 미연결 오류, ONNX Runtime C API, 모델 계약 검증, 잘못된 출력 거부 |
| 홈 | 보호 상태, 장치별 판정, 분석 횟수, 중복을 제외한 의심 이벤트 수, 최근 로그, 중지·재개 |
| 로그 | SQLite 영구 저장, 정상 30초 요약, 연속 의심 묶기, 분류·장치·기간 검색, 50건 페이지, 상세 보기 |
| 설정 | 알림, 민감도, Windows 로그인 자동 실행, 허용 장치, 5시간/1일/3일 보관(기본 1일), 전체 로그 삭제 |
| 알림 | Windows 시스템 트레이 경고, 장치별 30초 제한, 알림 클릭 시 해당 로그 상세 연결 |
| 동시 처리 | 추론 작업 스레드, 중지·허용·삭제 경계에서 오래된 결과 취소, 제한된 로그 재시도 큐 |

민감도가 바뀌면 다음 추론부터 새 기준을 적용합니다. 의심 상태 도중 기준이 바뀌는 경우 기록을 기준별 구간으로 나누어 당시 임계값을 보존하며, 의심 이벤트 통계와 경고는 새로 발생시키지 않습니다. 로그 삭제 후에도 현재 의심 상태를 기억하여 삭제 조작만으로 중복 경고가 발생하지 않습니다.

## AI 모델이 완성되면

1. AI 담당자에게 `.onnx`, 입력·출력 규격, 전처리, 임계값, Python 기준 입력·출력을 받습니다.
2. `models/model-contract.example.ini`를 복사해서 합의한 규격을 기록합니다. 예제의 `confirmed=0`을 임의로 바꾸어 실제 검증을 대신하지 마세요.
3. 현재 어댑터는 **float32 `[1,N,2]` 입력 → `[1,1]` 점수**, 상태를 외부로 주고받지 않는 모델을 지원합니다. 특징은 입력 간격과 누름/해제이며 다른 규격이면 `src/keyper_ai.c`를 수정해야 합니다. GRU/LSTM 자체는 모델 내부에서 상태를 처리하는 경우 연결할 수 있습니다.
4. ONNX 지원 실행 파일과 같은 SDK의 `onnxruntime.dll`을 같은 폴더에 둡니다. 제공한 실행 파일은 ONNX Runtime 1.23.2로 빌드·시험한 버전입니다.
5. 아래처럼 실행하고 Python 기준 출력과 비교합니다.

```powershell
.\build\Keyper.exe --onnx "C:\models\keyper.onnx" "C:\models\keyper-contract.ini"
```

실제 모델을 넣기 전에는 보안 탐지 정확도나 임계값이 검증된 상태가 아닙니다. 상세 규칙은 [AI 연동 안내](docs/AI연동.md)를 확인하세요. 외부 서버에 입력을 보내거나 실행 중 Python 서버를 요구하지 않습니다.

사용한 [명세서 원본 사본](docs/Keyper_C프로그램_기능명세서.md)과 [전체 파일별 기능 설명](docs/파일별_기능설명.md)도 함께 제공합니다.

## 다시 빌드하기

Windows x64 GCC(MSYS2 UCRT64)를 사용한 빌드를 검증했습니다. 프로젝트 루트에서:

```powershell
# 모델과 SDK 없이 빌드하고 기본 테스트 실행
powershell -ExecutionPolicy Bypass -File .\build.ps1 -Test

# 공식 Windows x64 ONNX Runtime SDK를 사용하는 빌드
powershell -ExecutionPolicy Bypass -File .\build.ps1 -OnnxRoot "C:\sdk\onnxruntime-win-x64-1.23.2" -Test
```

WSL(Ubuntu)에서는 MinGW-w64 크로스 컴파일러로 빌드하고 바로 실행할 수 있습니다.

```bash
sudo apt install -y gcc-mingw-w64-x86-64
bash wsl_run.sh            # 빌드 후 DEMO 화면 실행 (실제 키보드 수집 안 함)
bash wsl_run.sh --normal   # 빌드 후 일반 실행
bash wsl_run.sh --build    # 빌드만
```

화면(`src/win_main.c`)은 Figma "Keyper — UI" 시안(사이드바, 홈·활동 로그·설정)을 GDI로 직접 그립니다. 감지 경고는 확정된 Windows 시스템 트레이 알림을 사용합니다. 시안에 있지만 C 프로그램에 없는 기능(장치 차단, 차단됨 분류)은 빼고 배치했으며, DEMO 입력 버튼은 DEMO 실행일 때만 홈 상단에 임시로 표시됩니다. 확인·안내·오류 창과 선택 메뉴도 Windows 기본 창 대신 같은 스타일의 Keyper 창(Figma "Frame 11 · 기본 창 · 오류 창")으로 그립니다.

`-Compiler`로 GCC 경로를 지정할 수 있습니다. 결과는 `build/Keyper.exe`입니다. `-OnnxRoot`를 생략해서 다시 빌드하면 ONNX 기능이 꺼진 기본 빌드가 됩니다. 기본 기능은 별도 SQLite 설치 없이 Windows 시스템의 `winsqlite3.dll`을 사용합니다.

Visual Studio/CMake용 `CMakeLists.txt`도 제공합니다. CMake 또는 MSVC 빌드는 이 환경에서 직접 검증하지 않았습니다. Visual Studio에서는 폴더를 열고 x64 구성을 사용하세요. ONNX를 쓰려면 `KP_WITH_ONNX=ON`, `ONNX_ROOT`를 지정합니다.

## 프로젝트 구조

```text
include/keyper.h             수집기·GUI에서 사용하는 공개 API
include/keyper_types.h       이벤트·장치·결과·설정 구조체
src/keyper.c                 작업 큐, 상태, 판정, 요약, 설정 명령
src/keyper_ai.c              전처리, DEMO, ONNX 연결
src/keyper_store.c           SQLite 저장·검색·보관·삭제
src/raw_input.c             기본 Windows 입력 수집 어댑터
src/win_main.c              한국어 홈·로그·설정 UI
src/tray_notify.c            Windows 시스템 트레이 알림과 클릭·아이콘 수명 관리
models/                     미확정 모델 계약 예제
examples/collector_example.c 수집 모듈 함수 호출 예제
tests/                      저장·AI·통합·동시 동작 회귀 테스트
docs/                       팀원별 연동 및 사용 안내
```

## 저장 위치와 오류 처리

실행 파일 옆 `data` 폴더를 사용합니다. 일반 데이터는 `keyper.db`, DEMO 데이터는 `demo.db`로 분리합니다. 쓰기 가능한 폴더에 압축을 풀어 실행하세요. 파일·폴더를 옮기면 기존 자동 실행 등록은 다시 저장해야 합니다. 자동 실행은 현재 사용자 `Run` 등록을 통해 다음 Windows 로그인부터 적용하며 기본값은 꺼짐입니다.

설정 저장 실패는 기존 설정을 유지하고, 손상된 설정/허용 목록을 임의로 복구해 장치를 제외하지 않습니다. 로그 저장 실패는 화면에 표시하며 최대 64개 기록을 재시도합니다. 한도를 초과한 유실은 통계에 남깁니다. 강제 종료 때 아직 저장하지 않은 정상 요약은 유실될 수 있습니다.

기존 버전 DB는 시간 단위 설정으로 자동 변환하되 기존 보관 기간과 로그를 유지합니다. 기존의 7일·30일·90일 설정이면 현재 기간을 표시합니다. 새 5시간·1일·3일을 선택할 때, 기간을 줄이는 경우 삭제 대상 건수를 확인한 후 반영합니다. 새로 만드는 DB의 기본값은 1일입니다.

## 확인한 내용과 남은 검증

- 경고를 오류로 처리하는 GCC C17 빌드 통과.
- 설정·로그 재실행, 복합 검색·분류·페이지, 보관 경계, 손상 데이터, 저장 실패 롤백, 동시 저장 테스트 통과.
- 두 장치 입력, 누락·순번·세션, 중지/허용/삭제 도중 늦게 끝나는 추론, 큐 초과, 재시도, 정확한 임계값 경계, NaN/무한대/범위 오류 테스트 통과.
- ONNX Runtime 1.23.2에서 **합성 모델 기반 13개 연결 검사** 통과. 테스트용 모델은 팀의 실제 학습 모델이 아닙니다.
- 창 생성, DEMO 분석, AI 미연결 상태, Raw Input 초기화 자동 실행 확인 통과. 기본 홈 화면을 실제 창으로 확인했습니다.

실제 모델의 Python/C 출력 일치와 탐지 성능, 물리 키보드 재연결·장시간 부하, 다양한 DPI 화면, Windows 로그아웃/로그인 자동 실행은 팀 환경에서 추가 확인해야 합니다. 현재 SQLite 조회는 UI 호출에서 완료를 기다리므로 아주 느린 디스크나 대량 기록 환경은 별도 조회 작업 스레드로 확장하는 것이 좋습니다. 실제 장치 차단과 별도 프로세스 IPC는 이 구현에 포함하지 않았습니다.

수집 담당자는 [수집 모듈 연동](docs/수집모듈연동.md), 화면 담당자는 [UI 안내](docs/UI.md)를 참고하세요.

## 구현 참고

- [Microsoft Raw Input](https://learn.microsoft.com/en-us/windows/win32/inputdev/about-raw-input)
- [ONNX Runtime C API](https://onnxruntime.ai/docs/get-started/with-c.html)
- [Windows 로그인 자동 실행](https://learn.microsoft.com/en-us/windows/win32/setupapi/run-and-runonce-registry-keys)
- [Windows 시스템 SQLite](https://learn.microsoft.com/en-us/dotnet/standard/data/sqlite/custom-versions)

ONNX DLL과 함께 배포하는 `ONNX-Runtime-LICENSE.txt`, `ONNX-Runtime-ThirdPartyNotices.txt`는 해당 라이브러리의 라이선스와 고지입니다.
