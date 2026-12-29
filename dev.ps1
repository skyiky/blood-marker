# Runs Blood with the per-user toolchain: .\dev.ps1 test | .\dev.ps1 build pen.main -o blood-marker.exe
$env:BLOOD_CC = "$env:LOCALAPPDATA\Programs\LLVM-23\bin\clang.exe"
$env:PATH = "$env:LOCALAPPDATA\Programs\Blood\bin;$env:LOCALAPPDATA\Programs\LLVM-23\bin;$env:PATH"
Push-Location $PSScriptRoot
try { blood @args } finally { Pop-Location }
exit $LASTEXITCODE
