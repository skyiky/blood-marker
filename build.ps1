# Tests, then builds blood-marker.exe. With blood-marker.pdb next to it, crashes in the log name the functions.
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\dev.ps1" test
if ($LASTEXITCODE) { exit $LASTEXITCODE }
& "$PSScriptRoot\dev.ps1" build pen.main -o blood-marker.exe --symbols
if ($LASTEXITCODE) { exit $LASTEXITCODE }

# Blood 0.0.22 can't set the Windows subsystem, so mark the exe as a GUI app here (3 = console, 2 = GUI).
$exe = "$PSScriptRoot\blood-marker.exe"
$bytes = [IO.File]::ReadAllBytes($exe)
$field = [BitConverter]::ToInt32($bytes, 0x3C) + 0x5C
if ($bytes[$field] -notin 2, 3) { throw "Unexpected subsystem $($bytes[$field])" }
$bytes[$field] = 2
[IO.File]::WriteAllBytes($exe, $bytes)