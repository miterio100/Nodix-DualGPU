$ErrorActionPreference="Stop"
$map=@{QueuePresent="QUEUE_PRESENT";FullGate="FULL_GATE";CollectReady="COLLECT_READY";DisplayPriority="DISPLAY_PRIORITY";RealPreflight="REAL_PREFLIGHT"}
foreach($case in @("Base","All") + @($map.Keys)) {
    $flags=@{}
    & "$PSScriptRoot/../Test-DualGPU.ps1" -Executable "$PSHOME/pwsh.exe" -FgSync $case -Preview | ForEach-Object { $flags[$_.Name]=$_.Value }
    $expected=@{NODIX_NR_MODEL="A";NODIX_NR_PASSES="3";NODIX_VIT_MODE="1";NODIX_RECEIVER_COPY_QUEUE="1";NODIX_REAL_FIFO="1";NODIX_NR_EDIT_CACHE="0";NODIX_TRIPLE_FG="1"}
    foreach($key in $map.Keys){$expected["NODIX_FG_$($map[$key])"]=[string][int]($case -eq "All" -or $case -eq $key)}
    foreach($key in $expected.Keys){if($flags[$key] -ne $expected[$key]){throw "$case mismatch $key"}}
    Write-Host "$case OK"
}

$expected["NODIX_NR_FULL_SCALE"]="1"
$names="Depth","Watch","Split","Admission","Margin"
foreach ($case in @("Base","All","Watch,Split") + $names) {
    $selection=$case.Split(',')
    $flags=@{}
    & "$PSScriptRoot/../Test-DualGPU.ps1" -Executable "$PSHOME/pwsh.exe" -QueueLatency $selection -Preview | ForEach-Object { $flags[$_.Name]=$_.Value }
    foreach($key in $map.Keys){$expected["NODIX_FG_$($map[$key])"]=[string][int]($key -eq "QueuePresent")}
    foreach($key in $names){$expected["NODIX_QP_$($key.ToUpperInvariant())"]=[string][int]($case -eq "All" -or $selection -contains $key)}
    foreach($key in $expected.Keys){if($flags[$key] -ne $expected[$key]){throw "$case mismatch $key"}}
    Write-Host "QueueLatency $case OK"
}

$stability=@{Persistent="PERSISTENT";TwoPairs="TWO_PAIRS";AsyncShow="ASYNC_SHOW";Guard="GUARD";Telemetry="TELEMETRY"}
foreach($key in $names){$expected["NODIX_QP_$($key.ToUpperInvariant())"]=[string][int]($key -eq "Split")}
foreach ($case in @("Base","All","Persistent,Guard") + @($stability.Keys)) {
    $selection=$case.Split(',')
    $flags=@{}
    & "$PSScriptRoot/../Test-DualGPU.ps1" -Executable "$PSHOME/pwsh.exe" -QueueStability $selection -Preview | ForEach-Object { $flags[$_.Name]=$_.Value }
    foreach($key in $stability.Keys){$expected["NODIX_QP_$($stability[$key])"]=[string][int]($case -eq "All" -or $selection -contains $key)}
    foreach($key in $expected.Keys){if($flags[$key] -ne $expected[$key]){throw "$case mismatch $key"}}
    Write-Host "QueueStability $case OK"
}

$display=@{Waitable="WAITABLE";Credit="CREDIT";Expiry="ADAPTIVE_EXPIRY";Recovery="RECOVERY";Diagnostics="DIAGNOSTICS"}
foreach($key in $stability.Keys){$expected["NODIX_QP_$($stability[$key])"]=[string][int]($key -eq "TwoPairs")}
foreach ($case in @("Base","All","Credit,Recovery") + @($display.Keys)) {
    $selection=$case.Split(',')
    $flags=@{}
    & "$PSScriptRoot/../Test-DualGPU.ps1" -Executable "$PSHOME/pwsh.exe" -QueueDisplay $selection -Preview | ForEach-Object { $flags[$_.Name]=$_.Value }
    foreach($key in $display.Keys){$expected["NODIX_QP_$($display[$key])"]=[string][int]($case -eq "All" -or $selection -contains $key)}
    foreach($key in $expected.Keys){if($flags[$key] -ne $expected[$key]){throw "$case mismatch $key"}}
    Write-Host "QueueDisplay $case OK"
}

$pipeline=@{History="ASYNC_HISTORY";Collect="SELECTIVE_COLLECT";Recycle="RECYCLE";Depth="ADAPTIVE_DEPTH";FastPace="FAST_PACE"}
foreach($key in $display.Keys){$expected["NODIX_QP_$($display[$key])"]="0"}
$expected["NODIX_NR_FULL_SCALE"]="1"
foreach ($case in @("Base","All","History,FastPace") + @($pipeline.Keys)) {
    $selection=$case.Split(',')
    $flags=@{}
    & "$PSScriptRoot/../Test-DualGPU.ps1" -Executable "$PSHOME/pwsh.exe" -QueuePipeline $selection -Preview | ForEach-Object { $flags[$_.Name]=$_.Value }
    foreach($key in $pipeline.Keys){$expected["NODIX_QP_$($pipeline[$key])"]=[string][int]($case -eq "All" -or $selection -contains $key)}
    foreach($key in $expected.Keys){if($flags[$key] -ne $expected[$key]){throw "QueuePipeline $case mismatch $key"}}
    Write-Host "QueuePipeline $case OK"
}
