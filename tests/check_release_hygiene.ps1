# Verifies that the shipping Release binary (build\release\editor.exe) is strictly lean:
# - exists, non-empty, no .pdb and no test executable in build\release\
# - raw binary bytes contain zero debug/dev/bench/capture/test strings
# - rejects --screenshot, --bench, --plugins, --theme, --palette with exit code 2 and clean user diagnostics
# - accepts --version and --help with exit code 0 and clean user output
param(
    [string]$Exe = ''
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (-not $Exe) { $Exe = Join-Path $root 'build\release\editor.exe' }
$Exe = [IO.Path]::GetFullPath($Exe)

if (-not (Test-Path -LiteralPath $Exe)) {
    throw "Release binary not found: $Exe"
}
$info = Get-Item -LiteralPath $Exe
if ($info.Length -le 0) {
    throw "Release binary is empty: $Exe"
}

$releaseDir = Split-Path -Parent $Exe
$pdbs = @(Get-ChildItem -LiteralPath $releaseDir -Filter '*.pdb' -File -ErrorAction SilentlyContinue)
if ($pdbs.Count -gt 0) {
    throw "Unexpected PDB file(s) in release directory: $($pdbs.Name -join ', ')"
}
$testExes = @(Get-ChildItem -LiteralPath $releaseDir -Filter '*test*.exe' -File -ErrorAction SilentlyContinue)
if ($testExes.Count -gt 0) {
    throw "Unexpected test executable(s) in release directory: $($testExes.Name -join ', ')"
}

$bytes = [IO.File]::ReadAllBytes($Exe)
$ascii = [Text.Encoding]::ASCII.GetString($bytes)
$utf16 = [Text.Encoding]::Unicode.GetString($bytes)
$forbidden = @(
    '--screenshot',
    '--bench',
    '--scenario',
    '--blocks',
    '--plugins',
    '--theme',
    '--palette',
    'IW_EDITOR_CAPTURE_ONLY_V1',
    'capture-only',
    'build\debug\',
    'get_by_test_id',
    'query_all_by_role',
    'test_editor_app'
)
foreach ($needle in $forbidden) {
    if ($ascii.Contains($needle) -or $utf16.Contains($needle)) {
        throw "Forbidden string found in Release binary: $needle"
    }
}

$work = Join-Path $root ('build\hygiene-' + [guid]::NewGuid())
$null = New-Item -ItemType Directory -Path $work
try {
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

    function Invoke-Release([string[]]$ArgList) {
        $psi = [Diagnostics.ProcessStartInfo]::new($Exe)
        $psi.Arguments = ($ArgList | ForEach-Object { Format-WinArg $_ }) -join ' '
        $psi.UseShellExecute = $false
        $psi.CreateNoWindow = $true
        $psi.WorkingDirectory = $work
        $psi.RedirectStandardOutput = $true
        $psi.RedirectStandardError = $true
        $p = [Diagnostics.Process]::Start($psi)
        try {
            $outTask = $p.StandardOutput.ReadToEndAsync()
            $errTask = $p.StandardError.ReadToEndAsync()
            if (-not $p.WaitForExit(30000)) {
                $p.Kill()
                $p.WaitForExit()
                throw "Release binary timed out for args: $($ArgList -join ' ')"
            }
            return [PSCustomObject]@{
                ExitCode = $p.ExitCode
                Stdout   = $outTask.Result
                Stderr   = $errTask.Result
            }
        } finally {
            $p.Dispose()
        }
    }

    # --screenshot must exit 2, create no file, and never mention debug or build\debug
    $shot = Join-Path $work 'out.png'
    $r = Invoke-Release @('--screenshot', '/', $shot)
    if ($r.ExitCode -ne 2) { throw "--screenshot returned $($r.ExitCode), expected 2 (stderr: $($r.Stderr))" }
    if (Test-Path -LiteralPath $shot) { throw "--screenshot unexpectedly created $shot" }
    if ($r.Stderr -match '(?i)debug' -or $r.Stderr -like '*build\debug*') {
        throw "--screenshot stderr leaked debug wording: $($r.Stderr)"
    }
    if ($r.Stderr -notmatch 'unknown option: --screenshot') {
        throw "--screenshot stderr missing clean unknown option message: $($r.Stderr)"
    }

    # --bench and --plugins must exit 2
    $r = Invoke-Release @('--bench')
    if ($r.ExitCode -ne 2) { throw "--bench returned $($r.ExitCode), expected 2" }
    if ($r.Stderr -notmatch 'unknown option: --bench') {
        throw "--bench stderr missing clean unknown option message: $($r.Stderr)"
    }

    $r = Invoke-Release @('--plugins', 'none')
    if ($r.ExitCode -ne 2) { throw "--plugins returned $($r.ExitCode), expected 2" }
    if ($r.Stderr -notmatch 'unknown option: --plugins') {
        throw "--plugins stderr missing clean unknown option message: $($r.Stderr)"
    }

    $r = Invoke-Release @('--theme', 'dark')
    if ($r.ExitCode -ne 2) { throw "--theme returned $($r.ExitCode), expected 2" }
    if ($r.Stderr -notmatch 'unknown option: --theme') {
        throw "--theme stderr missing clean unknown option message: $($r.Stderr)"
    }

    $r = Invoke-Release @('--palette', 'fathom-gold')
    if ($r.ExitCode -ne 2) { throw "--palette returned $($r.ExitCode), expected 2" }
    if ($r.Stderr -notmatch 'unknown option: --palette') {
        throw "--palette stderr missing clean unknown option message: $($r.Stderr)"
    }

    # --version must exit 0 and print version
    $r = Invoke-Release @('--version')
    if ($r.ExitCode -ne 0) { throw "--version returned $($r.ExitCode), expected 0 (stderr: $($r.Stderr))" }
    if ($r.Stdout -notmatch 'inkwell-editor\s+\S+') {
        throw "--version output did not contain version: $($r.Stdout)"
    }

    # --help must exit 0 and never mention --screenshot, --bench, --plugins, --theme, or --palette
    $r = Invoke-Release @('--help')
    if ($r.ExitCode -ne 0) { throw "--help returned $($r.ExitCode), expected 0 (stderr: $($r.Stderr))" }
    foreach ($bad in '--screenshot', '--bench', '--plugins', '--theme', '--palette', 'capture-only') {
        if ($r.Stdout -like "*$bad*") {
            throw "--help output leaked forbidden flag $bad"
        }
    }

    Write-Output ("Release hygiene passed: {0} ({1} bytes), 0 forbidden strings, clean CLI behavior." -f $Exe, $info.Length)
} finally {
    if (Test-Path -LiteralPath $work) {
        Remove-Item -LiteralPath $work -Recurse -Force
    }
}
