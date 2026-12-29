[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Executable,
    [ValidateSet("Base","Split","Luma","Copy","P95","Adaptive","All")]
    [string[]]$Profile = @("Base"),
    [string]$GameArguments = ""
)
$ErrorActionPreference = "Stop"
$file = Get-Item -LiteralPath $Executable
if ($file.Extension -ne ".exe") { throw "Specify the game executable." }
if ($Profile.Count -gt 1 -and ($Profile -contains "Base" -or $Profile -contains "All")) {
    throw "Use Base or All alone."
}
$start = New-Object System.Diagnostics.ProcessStartInfo
$start.FileName = $file.FullName
$start.WorkingDirectory = $file.DirectoryName
$start.Arguments = $GameArguments
$start.UseShellExecute = $false
$fixed = @{ NODIX_ALLOCATOR_RING=8; NODIX_BATCH_LUMA=1; NODIX_ASYNC_LUMA=1
    NODIX_ASYNC_NR=1; NODIX_ASYNC_FG=1; SM_SERIAL=0; SM_PRESENT_CLEAR=0; LF_PHASE=1; SM_DIAG=1 }
$flags = @{ Split="NODIX_SPLIT_FENCES"; Luma="NODIX_TRIPLE_LUMA"; Copy="NODIX_COPY_QUEUE"
    P95="NODIX_PACE_P95"; Adaptive="NODIX_ADAPTIVE_PRESENT" }
foreach ($key in $fixed.Keys) { $start.EnvironmentVariables[$key] = [string]$fixed[$key] }
foreach ($key in $flags.Keys) {
    $active = $Profile -contains "All" -or $Profile -contains $key
    $start.EnvironmentVariables[$flags[$key]] = if ($active) { "1" } else { "0" }
    Write-Host "$($flags[$key])=$($start.EnvironmentVariables[$flags[$key]])"
}
[System.Diagnostics.Process]::Start($start)
