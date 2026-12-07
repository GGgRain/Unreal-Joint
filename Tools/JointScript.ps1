<#
.SYNOPSIS
    Runs the JointScript commandlet: export, apply, validate, status, catalog, link or unlink of the Joint text documents (JointScripts) without the editor UI.

.DESCRIPTION
    Wraps UnrealEditor-Cmd.exe -run=JointScript. The commandlet's JSON report decides the exit code:
    0 = success, 1 = validation failure or drift, 2 = apply/compile/save failure, 3 = environment error.

    apply (without -DryRun) is refused while an editor has the same project open, because both would write the same packages.
    Close the editor, or use the editor's Python (joint_scripting) instead.

.EXAMPLE
    .\JointScript.ps1 -EngineRoot C:\UnrealEngine -Op status -All
.EXAMPLE
    .\JointScript.ps1 -EngineRoot C:\UnrealEngine -Op apply -Path JointScripts/Game/Narrative -Create
.EXAMPLE
    .\JointScript.ps1 -Op export -Asset /Game/Narrative/JM_Greeting      # engine from $env:UE_ENGINE_ROOT
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateSet('export', 'apply', 'validate', 'status', 'catalog', 'link', 'unlink')]
    [string]$Op,

    # Engine root that contains Engine\Binaries. Default: $env:UE_ENGINE_ROOT.
    [string]$EngineRoot = $env:UE_ENGINE_ROOT,

    # The .uproject. Default: the first .uproject found from the current directory upward.
    [string]$Project,

    # Package paths, ex) /Game/Narrative/JM_Greeting
    [string[]]$Asset,

    # Document files or directories. Relative paths are relative to the project directory.
    [string[]]$Path,

    [switch]$All,

    # The Joint managers linked to a document.
    [switch]$Linked,
    [string[]]$Under,
    [switch]$DryRun,
    [switch]$Create,
    [switch]$Compile,
    [switch]$NoExport,
    [switch]$NoLayout,

    # link: never write the document from the asset.
    [switch]$ReadOnly,
    [string]$Out,
    [string]$Root,

    # Where to write the JSON report. Default: a file in Saved/JointScript.
    [string]$Report,

    # Print the whole commandlet log instead of the JointScript lines.
    [switch]$ShowLog
)

$ErrorActionPreference = 'Stop'
$ExitEnvironment = 3

function Fail([string]$Message) {
    Write-Host "JointScript: $Message" -ForegroundColor Red
    exit $ExitEnvironment
}

function Find-Project {
    $directory = Get-Location
    while ($directory) {
        $found = Get-ChildItem -LiteralPath $directory -Filter *.uproject -File -ErrorAction SilentlyContinue | Select-Object -First 1
        if ($found) { return $found.FullName }
        $directory = Split-Path -Parent $directory
    }
    return $null
}

function Normalize([string]$Value) {
    return $Value.Replace('\', '/').TrimEnd('/').ToLowerInvariant()
}

if (-not $Project) { $Project = Find-Project }
if (-not $Project -or -not (Test-Path -LiteralPath $Project)) { Fail "No .uproject found. Pass -Project." }
$Project = (Resolve-Path -LiteralPath $Project).Path
$ProjectDirectory = Split-Path -Parent $Project

if (-not $EngineRoot) { Fail "No engine. Pass -EngineRoot or set UE_ENGINE_ROOT." }
$EditorCmd = Join-Path $EngineRoot 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
if (-not (Test-Path -LiteralPath $EditorCmd)) { Fail "UnrealEditor-Cmd.exe not found under [$EngineRoot]." }

# apply, link and unlink save packages.
if (($Op -eq 'apply' -and -not $DryRun) -or $Op -eq 'link' -or $Op -eq 'unlink') {
    $projectKey = Normalize $Project
    $editors = Get-CimInstance Win32_Process -Filter "Name LIKE 'UnrealEditor%'" -ErrorAction SilentlyContinue |
        Where-Object { $_.CommandLine -and (Normalize $_.CommandLine).Contains($projectKey) }
    if ($editors) {
        $ids = ($editors | ForEach-Object { $_.ProcessId }) -join ', '
        Fail "An editor has [$Project] open (process $ids). $Op would save the same packages. Close it, or use the editor: linked documents are applied there when they change, and the editor's Python (joint_scripting) has the same operations."
    }
}

if (-not $Report) {
    $Report = Join-Path $ProjectDirectory ("Saved\JointScript\{0}-{1}.json" -f $Op, (Get-Date -Format 'yyyyMMdd-HHmmss'))
}
$Report = [System.IO.Path]::GetFullPath($(if ([System.IO.Path]::IsPathRooted($Report)) { $Report } else { Join-Path $ProjectDirectory $Report }))
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Report) | Out-Null
if (Test-Path -LiteralPath $Report) { Remove-Item -LiteralPath $Report -Force }

$LogFile = [System.IO.Path]::ChangeExtension($Report, '.log')

$arguments = @("`"$Project`"", '-run=JointScript', "-op=$Op", '-unattended', '-nop4', '-nosplash', '-NullRHI', "`"-abslog=$LogFile`"", "`"-report=$Report`"")
if ($Asset) { $arguments += "`"-asset=$($Asset -join ',')`"" }
if ($Path) { $arguments += "`"-path=$($Path -join ',')`"" }
if ($Under) { $arguments += "`"-under=$($Under -join ',')`"" }
if ($Out) { $arguments += "`"-out=$Out`"" }
if ($Root) { $arguments += "`"-root=$Root`"" }
if ($All) { $arguments += '-all' }
if ($Linked) { $arguments += '-linked' }
if ($DryRun) { $arguments += '-dryrun' }
if ($Create) { $arguments += '-create' }
if ($Compile) { $arguments += '-compile' }
if ($NoExport) { $arguments += '-noexport' }
if ($NoLayout) { $arguments += '-nolayout' }
if ($ReadOnly) { $arguments += '-readonly' }

# WaitForExit instead of -Wait: -Wait also waits for the helper processes the editor may leave running.
$process = Start-Process -FilePath $EditorCmd -ArgumentList $arguments -NoNewWindow -PassThru -RedirectStandardOutput "$LogFile.stdout"
$process.WaitForExit()
Remove-Item -LiteralPath "$LogFile.stdout" -Force -ErrorAction SilentlyContinue

if (Test-Path -LiteralPath $LogFile) {
    if ($ShowLog) { Get-Content -LiteralPath $LogFile }
    else { Get-Content -LiteralPath $LogFile | Where-Object { $_ -match 'LogJointEditor: .*(JointScript|    (error|warning):)' } | ForEach-Object { $_ -replace '^.*LogJointEditor: (Display: |Warning: )?', '' } }
}

if (-not (Test-Path -LiteralPath $Report)) {
    Fail "The commandlet wrote no report (process exit code $($process.ExitCode)). See [$LogFile]."
}

$reportData = Get-Content -LiteralPath $Report -Raw -Encoding UTF8 | ConvertFrom-Json
Write-Host "JointScript: report [$Report]"
exit [int]$reportData.exitCode
