<#
.SYNOPSIS
    Runs the JointScript commandlet: create, compile, export, apply, validate, status, catalog, link or unlink of Joint managers and their files without the editor UI,
    or any function of the Joint scripting libraries by name (-Call, -Batch, -List).

.DESCRIPTION
    Wraps UnrealEditor-Cmd.exe -run=JointScript. The commandlet's JSON report decides the exit code:
    0 = success, 1 = invalid input, drift or format change, 2 = apply/compile/save failure, 3 = environment error (a missing file root too).

    apply (without -DryRun) is refused while an editor has the same project open, because both would write the same packages.
    Close the editor, or use the editor's Python (joint_scripting) instead.

.EXAMPLE
    .\JointScript.ps1 -EngineRoot C:\UnrealEngine -Op status -All
.EXAMPLE
    .\JointScript.ps1 -Op validate -Path JointScripts/Game/Narrative/JM_Greeting.joint.json     # check and compile only; changes nothing
.EXAMPLE
    .\JointScript.ps1 -EngineRoot C:\UnrealEngine -Op apply -Path JointScripts/Game/Narrative -Create
.EXAMPLE
    .\JointScript.ps1 -Op export -Asset /Game/Narrative/JM_Greeting      # engine from $env:UE_ENGINE_ROOT
.EXAMPLE
    .\JointScript.ps1 -List -Filter FileRoot                              # the functions -Call reaches, with their parameters
.EXAMPLE
    .\JointScript.ps1 -Call AddBaseNode -Arguments @{ TargetJointManager = '/Game/Narrative/JM_Greeting'; NodeClass = 'JN_Foundation'; NodePosition = @{ X = 300; Y = 0 } }
.EXAMPLE
    .\JointScript.ps1 -Batch Saved/steps.json                             # [{"call": ..., "args": {...}, "as": "name"}, ...]; {"$ref": "name"} is an earlier output
#>
[CmdletBinding()]
param(
    [ValidateSet('create', 'compile', 'export', 'apply', 'validate', 'status', 'catalog', 'link', 'unlink')]
    [string]$Op,

    # Call a function of the scripting libraries by name (-List shows them), with -Arguments (a hashtable) or -ArgumentsFile (a JSON object).
    # The Joint managers the call changes are saved, unless -NoSave.
    [string]$Call,
    [hashtable]$Arguments,
    [string]$ArgumentsFile,

    # Run the calls of a JSON file: [{"call": <function>, "args": {...}, "as": <name>}, ...]. {"$ref": "<name>"} in "args" is the return value of an earlier
    # step, {"$ref": "<name>.<output>"} one of its outputs. Stops at the first failure, unless -Continue.
    [string]$Batch,
    [switch]$Continue,
    [switch]$NoSave,

    # List the functions -Call reaches. Text after -List keeps those whose Library.Function contains it.
    [switch]$List,
    [string]$Filter,

    # Engine root that contains Engine\Binaries. Default: $env:UE_ENGINE_ROOT.
    [string]$EngineRoot = $env:UE_ENGINE_ROOT,

    # The .uproject. Default: the first .uproject found from the current directory upward.
    [string]$Project,

    # Package paths, ex) /Game/Narrative/JM_Greeting
    [string[]]$Asset,

    # Files or directories (apply, validate, status), the file of a single asset (export, link) or the catalog directory. Relative paths are relative to the project directory.
    [string[]]$Path,

    [switch]$All,

    # The Joint managers linked to a file.
    [switch]$Linked,
    [string[]]$Under,
    [switch]$DryRun,
    [switch]$Create,
    [switch]$AllowMismatch,

    # apply: read a linked file whose format version changed, and record the new version.
    [switch]$AcceptFormat,
    [switch]$NoExport,
    [switch]$NoLayout,

    # link, export: the format class path. Default: joint-text for .json (export), else the only format whose extensions match the file.
    # A linked file is always exported by the format of its link.
    [string]$Format,

    # export: write over a file that has changes the asset doesn't have, or that is not a document of the asset.
    [switch]$Force,

    # link: never write the file from the asset.
    [switch]$ReadOnly,
    [string]$Root,

    # Folders of file roots for this run: Name=Folder, ex) -JointRoot Dialogue=D:\Dialogue. Overrides JOINT_ROOT_<NAME> and the editor preferences.
    [string[]]$JointRoot,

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

$Mode = @($Op, $Call, $Batch, $(if ($List) { 'list' })) | Where-Object { $_ }
if ($Mode.Count -ne 1) { Fail "Pass one of -Op, -Call, -Batch or -List." }
$Name = if ($Op) { $Op } elseif ($Call) { 'call' } elseif ($Batch) { 'batch' } else { 'list' }

if (-not $Project) { $Project = Find-Project }
if (-not $Project -or -not (Test-Path -LiteralPath $Project)) { Fail "No .uproject found. Pass -Project." }
$Project = (Resolve-Path -LiteralPath $Project).Path
$ProjectDirectory = Split-Path -Parent $Project

if (-not $EngineRoot) { Fail "No engine. Pass -EngineRoot or set UE_ENGINE_ROOT." }
$EditorCmd = Join-Path $EngineRoot 'Engine\Binaries\Win64\UnrealEditor-Cmd.exe'
if (-not (Test-Path -LiteralPath $EditorCmd)) { Fail "UnrealEditor-Cmd.exe not found under [$EngineRoot]." }

# create, apply, link and unlink save packages; so do calls, unless -NoSave.
if (($Op -eq 'apply' -and -not $DryRun) -or $Op -eq 'create' -or $Op -eq 'link' -or $Op -eq 'unlink' -or (($Call -or $Batch) -and -not $NoSave)) {
    $projectKey = Normalize $Project
    $editors = Get-CimInstance Win32_Process -Filter "Name LIKE 'UnrealEditor%'" -ErrorAction SilentlyContinue |
        Where-Object { $_.CommandLine -and (Normalize $_.CommandLine).Contains($projectKey) }
    if ($editors) {
        $ids = ($editors | ForEach-Object { $_.ProcessId }) -join ', '
        Fail "An editor has [$Project] open (process $ids). $Name would save the same packages. Close it, or use the editor: linked files are applied there when they change, and the editor's Python (joint_scripting) has the same operations."
    }
}

if (-not $Report) {
    $Report = Join-Path $ProjectDirectory ("Saved\JointScript\{0}-{1}.json" -f $Name, (Get-Date -Format 'yyyyMMdd-HHmmss'))
}
$Report = [System.IO.Path]::GetFullPath($(if ([System.IO.Path]::IsPathRooted($Report)) { $Report } else { Join-Path $ProjectDirectory $Report }))
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $Report) | Out-Null
if (Test-Path -LiteralPath $Report) { Remove-Item -LiteralPath $Report -Force }

$LogFile = [System.IO.Path]::ChangeExtension($Report, '.log')

$commandLine = @("`"$Project`"", '-run=JointScript', '-unattended', '-nop4', '-nosplash', '-NullRHI', "`"-abslog=$LogFile`"", "`"-report=$Report`"")
if ($Op) { $commandLine += "-op=$Op" }
if ($Call) {
    $commandLine += "-call=$Call"
    # The command line drops the quotes of JSON: the arguments go in a file.
    if ($Arguments) {
        $ArgumentsFile = [System.IO.Path]::ChangeExtension($Report, '.args.json')
        $Arguments | ConvertTo-Json -Depth 20 | Set-Content -LiteralPath $ArgumentsFile -Encoding UTF8
    }
    if ($ArgumentsFile) { $commandLine += "`"-argsfile=$ArgumentsFile`"" }
}
if ($Batch) { $commandLine += "`"-batch=$Batch`"" }
if ($List) { $commandLine += $(if ($Filter) { "-list=$Filter" } else { '-list' }) }
if ($Continue) { $commandLine += '-continue' }
if ($NoSave) { $commandLine += '-nosave' }
if ($Asset) { $commandLine += "`"-asset=$($Asset -join ',')`"" }
if ($Path) { $commandLine += "`"-path=$($Path -join ',')`"" }
if ($Under) { $commandLine += "`"-under=$($Under -join ',')`"" }
if ($Format) { $commandLine += "`"-format=$Format`"" }
if ($Root) { $commandLine += "`"-root=$Root`"" }
if ($All) { $commandLine += '-all' }
if ($Linked) { $commandLine += '-linked' }
if ($DryRun) { $commandLine += '-dryrun' }
if ($Create) { $commandLine += '-create' }
if ($AllowMismatch) { $commandLine += '-allowmismatch' }
if ($AcceptFormat) { $commandLine += '-acceptformat' }
if ($NoExport) { $commandLine += '-noexport' }
if ($NoLayout) { $commandLine += '-nolayout' }
if ($ReadOnly) { $commandLine += '-readonly' }
if ($Force) { $commandLine += '-force' }
foreach ($Entry in $JointRoot) { $commandLine += "`"-JointRoot=$Entry`"" }

# WaitForExit instead of -Wait: -Wait also waits for the helper processes the editor may leave running.
$process = Start-Process -FilePath $EditorCmd -ArgumentList $commandLine -NoNewWindow -PassThru -RedirectStandardOutput "$LogFile.stdout"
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
