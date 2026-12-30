# Builds the pen and packs the download: .blood\blood-marker-<version>-windows-x64.zip, with the licenses of what's in the exe.
$ErrorActionPreference = 'Stop'
& "$PSScriptRoot\build.ps1"
if ($LASTEXITCODE) { exit $LASTEXITCODE }
$exe = "$PSScriptRoot\blood-marker.exe"
$text = [Text.Encoding]::ASCII.GetString([IO.File]::ReadAllBytes($exe))
if ($text -match 'VCRUNTIME140') { throw 'The exe needs a file from Microsoft that not every PC has.' }
if ($text.Contains($env:USERNAME)) { throw 'The exe has your user name in it.' }

$version = (Get-Item $exe).VersionInfo.ProductVersion
$dir = "$PSScriptRoot\.blood\pack"
$zip = "$PSScriptRoot\.blood\blood-marker-$version-windows-x64.zip"
Remove-Item $dir, $zip -Recurse -ErrorAction SilentlyContinue
New-Item -ItemType Directory "$dir\licenses" | Out-Null
Copy-Item $exe $dir
Copy-Item "$PSScriptRoot\LICENSE" "$dir\licenses\Blood Marker.txt"
Copy-Item "$PSScriptRoot\sound\LICENSE" "$dir\licenses\Hex sounds.txt"
Copy-Item "$PSScriptRoot\letters-license.txt" "$dir\licenses\Noto Serif Display.txt"
$blood = "$env:LOCALAPPDATA\Programs\Blood"
Copy-Item "$blood\LICENSE" "$dir\licenses\Blood.txt"
Copy-Item "$blood\THIRD-PARTY-NOTICES.md" "$dir\licenses\Blood third-party notices.md"
Copy-Item "$blood\UNICODE-LICENSE.txt" "$dir\licenses\UNICODE-LICENSE.txt"
Compress-Archive "$dir\*" $zip
"$zip"
"SHA-256: $((Get-FileHash $zip).Hash.ToLower())"
