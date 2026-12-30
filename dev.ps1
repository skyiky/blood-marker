# Runs Blood with the per-user toolchain: .\dev.ps1 test | .\dev.ps1 build pen.main -o blood-marker.exe
$env:BLOOD_CC = "$env:LOCALAPPDATA\Programs\LLVM-23\bin\clang.exe"
$env:PATH = "$env:LOCALAPPDATA\Programs\Blood\bin;$env:LOCALAPPDATA\Programs\LLVM-23\bin;$env:PATH"
# Also runs on PCs without AVX2, which costs no speed here.
$env:BLOOD_CPU = 'x86-64-v2'
# The linker reads these two. The first one adds the icon and the version, in place of Blood's own version.
if ($env:PEN_RES) { $env:LINK = "/FORCE:MULTIPLERES $env:PEN_RES" }
# This puts Microsoft's runtime in the exe, because not every PC has it.
$env:_LINK_ = "/NODEFAULTLIB:vcruntime.lib libvcruntime.lib"
Push-Location $PSScriptRoot
try { blood @args } finally { Pop-Location; $env:LINK = $env:_LINK_ = $null }
exit $LASTEXITCODE
