# Captures deterministic 1366x768 README showcase screenshots using the Debug editor binary.
param(
    [string]$OutDir = 'build\screenshots',
    [string]$Exe = 'build\debug\editor.exe'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

if (-not [IO.Path]::IsPathRooted($Exe)) { $Exe = Join-Path $root $Exe }
if (-not [IO.Path]::IsPathRooted($OutDir)) { $OutDir = Join-Path $root $OutDir }
$Exe = [IO.Path]::GetFullPath($Exe)
$OutDir = [IO.Path]::GetFullPath($OutDir)

if (-not (Test-Path -LiteralPath $Exe)) {
    throw "Debug editor executable not found: $Exe (run build.bat debug first)"
}
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null

$shots = @(
    @{ File = 'editor-light.png';  Route = '/';        Theme = 'light' }
    @{ File = 'editor-dark.png';   Route = '/';        Theme = 'dark'  }
    @{ File = 'mention-dark.png';  Route = '/mention'; Theme = 'dark'  }
    @{ File = 'slash-light.png';   Route = '/slash';   Theme = 'light' }
    @{ File = 'find-dark.png';     Route = '/find';    Theme = 'dark'  }
    @{ File = 'outline-light.png'; Route = '/outline'; Theme = 'light' }
)

$pngMagic = [byte[]]@(0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A)

function Format-WinArg([string]$Arg) {
    if ($Arg.Length -gt 0 -and $Arg -notmatch '[\s"]') { return $Arg }
    $sb = [Text.StringBuilder]::new('"')
    $slashes = 0
    foreach ($ch in $Arg.ToCharArray()) {
        if ($ch -eq '\') {
            $slashes++
        } elseif ($ch -eq '"') {
            $null = $sb.Append('\', $slashes * 2 + 1).Append('"')
            $slashes = 0
        } else {
            if ($slashes -gt 0) { $null = $sb.Append('\', $slashes); $slashes = 0 }
            $null = $sb.Append($ch)
        }
    }
    if ($slashes -gt 0) { $null = $sb.Append('\', $slashes * 2) }
    return $sb.Append('"').ToString()
}

foreach ($shot in $shots) {
    $outPath = Join-Path $OutDir $shot.File
    $psi = [Diagnostics.ProcessStartInfo]::new($Exe)
    $argList = @('--screenshot', $shot.Route, $outPath, '--size', '1366x768', '--theme', $shot.Theme, '--palette', 'fathom-gold')
    $psi.Arguments = ($argList | ForEach-Object { Format-WinArg $_ }) -join ' '
    $psi.UseShellExecute = $false
    $psi.CreateNoWindow = $true
    $psi.WorkingDirectory = $root
    $psi.EnvironmentVariables['IW_EDITOR_CAPTURE_ONLY_V1'] = '1'
    $psi.RedirectStandardError = $true
    $p = [Diagnostics.Process]::Start($psi)
    try {
        $stderr = $p.StandardError.ReadToEndAsync()
        if (-not $p.WaitForExit(120000)) {
            $p.Kill()
            $p.WaitForExit()
            throw "Screenshot capture timed out for $($shot.File)"
        }
        if ($p.ExitCode -ne 0) {
            throw "Screenshot capture failed for $($shot.File) (exit $($p.ExitCode)): $($stderr.Result)"
        }
    } finally {
        $p.Dispose()
    }

    if (-not (Test-Path -LiteralPath $outPath)) {
        throw "Screenshot was not created: $outPath"
    }
    $bytes = [IO.File]::ReadAllBytes($outPath)
    if ($bytes.Length -le 5120) {
        throw "Screenshot $($shot.File) is unexpectedly small ($($bytes.Length) bytes)"
    }
    for ($i = 0; $i -lt $pngMagic.Length; $i++) {
        if ($bytes[$i] -ne $pngMagic[$i]) {
            throw "Screenshot $($shot.File) does not start with valid PNG magic bytes"
        }
    }
    Write-Output ("Captured {0,-18} ({1,7} bytes)  route={2} theme={3}" -f $shot.File, $bytes.Length, $shot.Route, $shot.Theme)
}
