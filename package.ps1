$ErrorActionPreference = 'Stop'
Set-Location -LiteralPath $PSScriptRoot
if (-not (Test-Path -LiteralPath 'build\Keyper.exe')) { throw 'Run build.ps1 first.' }
$packageDirectory = Join-Path $PSScriptRoot 'dist\Keyper'
New-Item -ItemType Directory -Path $packageDirectory -Force | Out-Null
foreach ($folder in @('include','src','tests','docs','models','examples')) {
    $target = Join-Path $packageDirectory $folder
    New-Item -ItemType Directory -Path $target -Force | Out-Null
    Get-ChildItem -LiteralPath (Join-Path $PSScriptRoot $folder) -File |
        Where-Object { $_.Extension -in '.c','.h','.md','.ini','.py' } |
        Copy-Item -Destination $target -Force
}
foreach ($file in @('README.md','build.ps1','package.ps1','CMakeLists.txt','데모_실행.cmd','Keyper_실행.cmd','.gitignore')) {
    Copy-Item -LiteralPath (Join-Path $PSScriptRoot $file) -Destination $packageDirectory -Force
}
$binaryDirectory = Join-Path $packageDirectory 'build'
New-Item -ItemType Directory -Path $binaryDirectory -Force | Out-Null
foreach ($file in @('Keyper.exe','onnxruntime.dll','ONNX-Runtime-LICENSE.txt','ONNX-Runtime-ThirdPartyNotices.txt')) {
    $source = Join-Path $PSScriptRoot "build\$file"
    if (Test-Path -LiteralPath $source) { Copy-Item -LiteralPath $source -Destination $binaryDirectory -Force }
}
$archive = Join-Path $PSScriptRoot 'dist\Keyper_C프로그램.zip'
Compress-Archive -LiteralPath $packageDirectory -DestinationPath $archive -Force
Get-Item -LiteralPath $archive | Select-Object FullName,Length
