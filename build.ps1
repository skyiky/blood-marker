# Tests, then builds blood-marker.exe. With blood-marker.pdb next to it, crashes in the log name the functions.
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\dev.ps1" test
if ($LASTEXITCODE) { exit $LASTEXITCODE }

# The icon and version that Windows shows for the file.
$version = [regex]::Match((Get-Content "$PSScriptRoot\main.blood" -Raw), 'VERSION: str = "([\d.]+)"').Groups[1].Value
$rc = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin\*\x64\rc.exe" | Select-Object -Last 1
$numbers = "$version.0" -replace '\.', ','
@"
1 ICON "$("$PSScriptRoot\blood-marker.ico" -replace '\\', '\\')"
1 VERSIONINFO
FILEVERSION $numbers
PRODUCTVERSION $numbers
{
  BLOCK "StringFileInfo" {
    BLOCK "040904b0" {
      VALUE "FileDescription", "Blood Marker"
      VALUE "ProductName", "Blood Marker"
      VALUE "FileVersion", "$version"
      VALUE "ProductVersion", "$version"
      VALUE "LegalCopyright", "MIT License"
    }
  }
  BLOCK "VarFileInfo" { VALUE "Translation", 0x409, 1200 }
}
"@ | Set-Content "$PSScriptRoot\.blood\pen.rc" -Encoding ascii
& $rc.FullName /nologo /fo "$PSScriptRoot\.blood\pen.res" "$PSScriptRoot\.blood\pen.rc"
if ($LASTEXITCODE) { exit $LASTEXITCODE }

$env:PEN_RES = '.blood\pen.res'
& "$PSScriptRoot\dev.ps1" build pen.main -o blood-marker.exe --symbols
$env:PEN_RES = $null
if ($LASTEXITCODE) { exit $LASTEXITCODE }

# Blood 0.0.22 can't set the Windows subsystem, so mark the exe as a GUI app here (3 = console, 2 = GUI).
$exe = "$PSScriptRoot\blood-marker.exe"
$bytes = [IO.File]::ReadAllBytes($exe)
$field = [BitConverter]::ToInt32($bytes, 0x3C) + 0x5C
if ($bytes[$field] -notin 2, 3) { throw "Unexpected subsystem $($bytes[$field])" }
$bytes[$field] = 2
[IO.File]::WriteAllBytes($exe, $bytes)
