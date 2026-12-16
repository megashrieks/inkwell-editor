# Exercises the Debug editor executable's --screenshot CLI entry point on Windows:
# - verifies the capture-only guard (IW_EDITOR_CAPTURE_ONLY_V1) refuses interactive startup (exit 3)
# - verifies deterministic PNG output across 4 scaled routes (/, /mention, /close, /outline)
# - verifies invalid route, misplaced flag, unwritable path, and > MAX_PATH output handling
# Release binary hygiene is checked separately by tests\check_release_hygiene.ps1.
param(
    [string]$Exe = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $root 'build\debug\editor.exe' }
$Exe = [IO.Path]::GetFullPath($Exe)

if (-not (Test-Path -LiteralPath $Exe)) {
    throw "Debug editor executable not found: $Exe (run build.bat debug first)"
}

$guard = 'IW_EDITOR_CAPTURE_ONLY_V1'
$sha = [Security.Cryptography.SHA256]::Create()
$lock = [IO.File]::Open($Exe, 'Open', 'Read', 'Read')
$case = Join-Path $root ('build\editor-cli-' + [guid]::NewGuid())
$null = New-Item -ItemType Directory -Path $case
try {
    $reader = [IO.BinaryReader]::new($lock, [Text.Encoding]::ASCII, $true)
    try { $exeBytes = $reader.ReadBytes([int]$lock.Length) } finally { $reader.Dispose() }
    if (-not [Text.Encoding]::ASCII.GetString($exeBytes).Contains($guard + [char]0)) {
        throw "Refusing ${Exe}: missing $guard capture-only guard (must be a Debug build)"
    }

    function Invoke-Editor([string]$arguments, [int]$expected) {
        $info = [Diagnostics.ProcessStartInfo]::new($lock.Name, $arguments)
        $info.UseShellExecute = $false
        $info.CreateNoWindow = $true
        $info.WorkingDirectory = $case
        $info.EnvironmentVariables[$guard] = '1'
        $profilePath = Join-Path $case 'unused-profile'
        foreach ($key in 'USERPROFILE', 'HOME', 'APPDATA', 'LOCALAPPDATA') {
            $info.EnvironmentVariables[$key] = $profilePath
        }
        $info.RedirectStandardError = $true
        $p = [Diagnostics.Process]::Start($info)
        try {
            $stderr = $p.StandardError.ReadToEndAsync()
            if (-not $p.WaitForExit(120000)) {
                $p.Kill()
                $p.WaitForExit()
                throw "editor did not exit: $arguments"
            }
            if ($p.ExitCode -ne $expected) {
                throw "editor returned $($p.ExitCode), expected ${expected}: $($stderr.Result)"
            }
            if (Test-Path -LiteralPath $profilePath) {
                throw "editor created a profile or settings directory: $arguments"
            }
            return $stderr.Result
        } finally {
            $p.Dispose()
        }
    }

    # Capture-only guard refuses any non-screenshot invocation with exit 3.
    $errorText = Invoke-Editor '--misspelled-screenshot' 3
    if ($errorText -notmatch 'capture-only mode refused interactive startup') {
        throw "Missing capture-only guard diagnostic: $errorText"
    }

    Add-Type -AssemblyName System.Drawing
    $name = -join [char[]](0x627, 0x644, 0x627, 0x633, 0x645)
    $hashes = foreach ($route in '/', '/mention', '/close', '/outline') {
        $file = if ($route -eq '/') { 'sample' } else { $route.Substring(1) }
        $pair = foreach ($i in 1, 2) {
            $png = Join-Path $case "$file $name $i.png"
            $null = Invoke-Editor "--screenshot $route `"$png`" --size 900x600 --scale 1.25" 0
            $image = [Drawing.Bitmap]::new($png)
            try {
                if ($image.Width -ne 1125 -or $image.Height -ne 750) {
                    throw "Wrong capture dimensions for ${route}: $($image.Width)x$($image.Height)"
                }
                $null = $image.GetPixel(0, 0)
            } finally {
                $image.Dispose()
            }
            [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($png)))
        }
        if ($pair[0] -ne $pair[1]) {
            throw "Non-repeatable editor $route capture: $pair"
        }
        $pair[0]
    }
    if (@($hashes | Select-Object -Unique).Count -ne 4) {
        throw 'Editor routes rendered identical images'
    }

    # Debug --palette flag overrides the theme palette for captures and rejects unknown slugs.
    $goldPng = Join-Path $case 'sample-fathom-gold.png'
    $null = Invoke-Editor "--screenshot / `"$goldPng`" --size 900x600 --scale 1.25 --palette fathom-gold" 0
    $goldHash = [BitConverter]::ToString($sha.ComputeHash([IO.File]::ReadAllBytes($goldPng)))
    if ($goldHash -eq $hashes[0]) {
        throw '--palette fathom-gold rendered identically to the default palette'
    }

    $bad = Join-Path $case 'invalid.png'
    $errorText = Invoke-Editor "--screenshot / `"$bad`" --palette nope" 2
    if ($errorText -notmatch 'unknown theme palette' -or (Test-Path -LiteralPath $bad)) {
        throw "Invalid palette check failed: $errorText"
    }

    $errorText = Invoke-Editor "--screenshot `"$case`" `"$bad`"" 2
    if ($errorText -notmatch 'choose /, /dirty, /mention' -or (Test-Path -LiteralPath $bad)) {
        throw "Invalid route check failed: $errorText"
    }

    $errorText = Invoke-Editor "--theme dark --screenshot / `"$bad`"" 2
    if ($errorText -notmatch '--screenshot must come first' -or (Test-Path -LiteralPath $bad)) {
        throw "Misplaced flag check failed: $errorText"
    }

    $missing = Join-Path $case 'missing\out.png'
    $errorText = Invoke-Editor "--screenshot / `"$missing`"" 1
    if ($errorText -notmatch 'cannot write' -or (Test-Path -LiteralPath $missing)) {
        throw "Write failure check failed: $errorText"
    }

    # Absolute output path beyond MAX_PATH (> 260 chars), verified and deleted through \\?\.
    $long = Join-Path $case (('a' * 230) + '.png')
    if ($long.Length -le 260) { throw 'Long output path is too short to test MAX_PATH' }
    $null = Invoke-Editor "--screenshot / `"$long`" --size 320x200" 0
    $bytes = [IO.File]::ReadAllBytes('\\?\' + $long)
    if ($bytes.Length -lt 8 -or $bytes[0] -ne 0x89 -or $bytes[1] -ne 0x50 -or $bytes[2] -ne 0x4E -or $bytes[3] -ne 0x47) {
        throw 'Long output path did not produce a valid PNG'
    }
    [IO.File]::Delete('\\?\' + $long)

    Write-Output 'Debug CLI checks passed: capture guard exits 3; 4 scaled routes repeat deterministically and differ; --palette fathom-gold differs and invalid palette exits 2; invalid route, misplaced flag, unwritable target, and > MAX_PATH work.'
} finally {
    $lock.Dispose()
    $sha.Dispose()
    if (Test-Path -LiteralPath $case) {
        Remove-Item -LiteralPath $case -Recurse -Force
    }
}
