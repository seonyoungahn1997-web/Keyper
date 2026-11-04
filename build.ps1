param(
    [switch]$Test,
    [string]$OnnxRoot = '',
    [string]$Compiler = 'gcc'
)
$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
if (-not (Get-Command $Compiler -ErrorAction SilentlyContinue)) {
    if (Test-Path -LiteralPath 'C:\msys64\ucrt64\bin\gcc.exe') {
        $Compiler = 'C:\msys64\ucrt64\bin\gcc.exe'
    } else { throw 'GCC x64 compiler not found. Install MSYS2 UCRT64 GCC or pass -Compiler.' }
}
New-Item -ItemType Directory -Force -Path 'build' | Out-Null
$flags = @('-std=c17','-O2','-Wall','-Wextra','-Wpedantic','-Werror','-Iinclude','-static-libgcc')
$aiFlags = @()
if ($OnnxRoot) {
    $sdk = (Resolve-Path -LiteralPath $OnnxRoot).Path
    if (-not (Test-Path -LiteralPath "$sdk\include\onnxruntime_c_api.h")) { throw 'ONNX SDK include directory not found.' }
    $aiFlags = @('-DKP_WITH_ONNX', "-I$sdk\include")
    Copy-Item -LiteralPath "$sdk\lib\onnxruntime.dll" -Destination 'build\onnxruntime.dll' -Force
    Copy-Item -LiteralPath "$sdk\LICENSE" -Destination 'build\ONNX-Runtime-LICENSE.txt' -Force
    Copy-Item -LiteralPath "$sdk\ThirdPartyNotices.txt" -Destination 'build\ONNX-Runtime-ThirdPartyNotices.txt' -Force
}
$core = @('src/keyper.c','src/keyper_store.c','src/keyper_ai.c')
& $Compiler @flags @aiFlags @core 'src/raw_input.c' 'src/tray_notify.c' 'src/win_main.c' '-municode' '-mwindows' '-lcomctl32' '-lshell32' '-ladvapi32' '-lgdi32' '-luser32' '-o' 'build/Keyper.exe'
if ($LASTEXITCODE -ne 0) { throw 'Application build failed.' }
if ($Test) {
    $tests = @(
        @{ Name = 'test_store'; Sources = @('tests/test_store.c','src/keyper_store.c') },
        @{ Name = 'test_ai'; Sources = @('tests/test_ai.c','src/keyper_ai.c') },
        @{ Name = 'test_core'; Sources = @('tests/test_core.c') + $core },
        @{ Name = 'test_core_races'; Sources = @('tests/test_core_races.c','src/keyper.c','src/keyper_store.c') },
        @{ Name = 'test_tray'; Sources = @('tests/test_tray.c','src/tray_notify.c') }
    )
    foreach ($case in $tests) {
        if (-not (Test-Path -LiteralPath $case.Sources[0])) { throw "Missing test: $($case.Name)" }
        $output = "build/$($case.Name).exe"
        & $Compiler @flags @($case.Sources) '-ladvapi32' '-lshell32' '-luser32' '-o' $output
        if ($LASTEXITCODE -ne 0) { throw "Test build failed: $($case.Name)" }
        & ".\$output"
        if ($LASTEXITCODE -ne 0) { throw "Test failed: $($case.Name)" }
    }
    $smoke = Start-Process -FilePath (Join-Path $PSScriptRoot 'build\Keyper.exe') -ArgumentList '--demo','--no-raw','--smoke-test' -WindowStyle Hidden -PassThru
    if (-not $smoke.WaitForExit(20000)) { Stop-Process -Id $smoke.Id; throw 'UI smoke test timed out.' }
    if ($smoke.ExitCode -ne 0) { throw "UI smoke test failed: $($smoke.ExitCode)" }
    Write-Host 'All tests passed.'
}
Write-Host "Built: $PSScriptRoot\build\Keyper.exe"
