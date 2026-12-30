# Tries the pen on a page of its own: .\try.ps1 marks. The README lists what else there is.
# It runs on a desktop that you don't see, unless you add -show.
param([string]$what = '', [string]$dir = "$env:TEMP\blood-marker-try", [switch]$show)
$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force "$dir\data\marks" | Out-Null
$dir = (Resolve-Path $dir).Path
& "$PSScriptRoot\dev.ps1" build pen.lab.main -o try.exe
if ($LASTEXITCODE) { exit $LASTEXITCODE }

# Has Windows say what's said in the tests, as 16 kHz, 16 bits, one channel.
$words = @{
    loud  = 'Why is this one so slow? Just guess, in one short sentence.'
    slow  = 'Run a command that waits for six seconds. Then say done.'
    brief = 'And how about this one?'
}
foreach ($name in $words.Keys) {
    if (Test-Path "$dir\$name.wav") { continue }
    $file = New-Object -ComObject SAPI.SpFileStream
    $file.Format.Type = 18
    $file.Open("$dir\$name.wav", 3, $false)
    $voice = New-Object -ComObject SAPI.SpVoice
    $voice.AudioOutputStream = $file
    [void]$voice.Speak($words[$name], 0)
    $file.Close()
}
# And two seconds of silence.
$head = [Text.Encoding]::ASCII.GetBytes('RIFF    WAVEfmt ') + (16, 0x10001, 16000, 32000, 0x100002 | ForEach-Object { [BitConverter]::GetBytes($_) }) + [Text.Encoding]::ASCII.GetBytes('data') + [BitConverter]::GetBytes(64000)
[BitConverter]::GetBytes(64036).CopyTo($head, 4)
[IO.File]::WriteAllBytes("$dir\quiet.wav", $head + [byte[]]::new(64000))
# The tests' own OpenCode gets a password of its own, which both sides find here.
if (-not $env:OPENCODE_PASSWORD) { $env:OPENCODE_PASSWORD = [guid]::NewGuid().ToString('N') }
& "$PSScriptRoot\try.exe" $what $dir $(if ($show) { 'show' })
$code = $LASTEXITCODE
Add-Type -AssemblyName System.Drawing
foreach ($name in 'ink', 'card', 'badges', 'blood-marker') {
    if (-not (Test-Path "$dir\$name.bmp")) { continue }
    $from = [Drawing.Bitmap]::new("$dir\$name.bmp")
    $to = $from.Clone([Drawing.Rectangle]::new(0, 0, $from.Width, $from.Height), [Drawing.Imaging.PixelFormat]::Format24bppRgb)
    $to.Save("$dir\$name.png", [Drawing.Imaging.ImageFormat]::Png)
    $from.Dispose(); $to.Dispose()
    Remove-Item "$dir\$name.bmp"
    "The picture is $dir\$name.png"
}
exit $code