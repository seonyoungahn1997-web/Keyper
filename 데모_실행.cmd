@echo off
setlocal
chcp 65001 >nul
set "KEYPER_EXE=%~dp0build\Keyper.exe"
cd /d "%~dp0"
if not exist "%KEYPER_EXE%" (
    echo.
    echo [Keyper 실행 파일을 찾을 수 없습니다]
    echo 필요한 파일: "%KEYPER_EXE%"
    echo.
    echo 데모_실행.cmd만 따로 열거나 옮기면 실행할 수 없습니다.
    echo Keyper_C프로그램.zip 전체를 압축 해제한 뒤,
    echo 압축을 푼 Keyper 폴더 안의 데모_실행.cmd를 실행해 주세요.
    echo build 폴더와 이 파일을 같은 폴더에 두어야 합니다.
    echo.
    pause
    exit /b 1
)
start "Keyper Demo" "%KEYPER_EXE%" --demo --no-raw
if errorlevel 1 (
    echo Keyper를 시작하지 못했습니다. 표시된 오류를 확인해 주세요.
    pause
    exit /b 1
)
