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

foreach($key in $pipeline.Keys){$expected["NODIX_QP_$($pipeline[$key])"]="0"}
$opts=@{PerPass="PER_PASS";Axes="ASYMMETRIC";Async="SCALED_ASYNC";Depth="DEPTH_RESOLVE";Cache="PROFILE_CACHE"}
foreach ($case in "Native","Balanced","PerPass","Axes","PerPass,Depth","PerPass,Cache","PerPass,Async","PerPass,Axes,Async,Depth,Cache") {
    $params=@{NrScale=$case}
    $selection=@()
    if ($case -eq "Balanced") {$selection=@($opts.Keys)}
    elseif ($case -ne "Native") {
        $selection=$case.Split(",")
        $params=@{NrScale="Custom";NrOptions=$selection;Pass2=95;Pass3=85;Pass2Y=90;Pass3Y=80}
    }
    $flags=@{}
    & "$PSScriptRoot/../Test-DualGPU.ps1" -Executable "$PSHOME/pwsh.exe" @params -Preview | ForEach-Object { $flags[$_.Name]=$_.Value }
    foreach($key in $opts.Keys){$expected["NODIX_NR_$($opts[$key])"]=[string][int]($selection -contains $key)}
    foreach($key in $expected.Keys){if($flags[$key] -ne $expected[$key]){throw "NR $case mismatch $key"}}
    $sizes=($flags.NODIX_NR_PASS2,$flags.NODIX_NR_PASS3,$flags.NODIX_NR_PASS2_Y,$flags.NODIX_NR_PASS3_Y) -join ','
    $want=if ($case -eq "Native") {"100,100,100,100"} elseif ($case -eq "Balanced") {"90,90,90,90"} else {"95,85,90,80"}
    if ($sizes -ne $want) {throw "NR $case sizes $sizes"}
    Write-Host "NR $case OK"
}

$probe=& "$PSScriptRoot/../Test-DualGPU.ps1" -Executable "$PSHOME/pwsh.exe" -NrScale Custom -NrOptions PerPass,Async,Depth,Cache -Pass1 90 -Pass2 80 -Pass3 80 -Preview
foreach ($i in 1..3) {
    if (($probe | Where-Object Name -eq "NODIX_NR_PASS$i").Value -ne @("90","80","80")[$i-1]) { throw "Bad NR scale for pass $i" }
}

$pcs=@{Direct="DIRECT_GUIDE_CAPTURE"; Fused="FUSED_GUIDE_PACK"; Early="EARLY_GUIDE_EXPORT"; Chunks="CHUNKED_COLOR"; Schedule="PCIE_SCHEDULING"}
foreach($case in @('Base','All')+@($pcs.Keys)) {
    $got=@{}
    & "$PSScriptRoot/../Test-DualGPU.ps1" -Executable "$PSHOME/pwsh.exe" -PcieProfile $case -Preview |
        ForEach-Object { $got[$_.Name]=$_.Value }
    $baseline=@{NR_PASS1=100; NR_PASS2=70; NR_PASS2_Y=70; NR_PASS3=70; NR_PASS3_Y=70; NR_PASSES=3;
        RECEIVER_COPY_QUEUE=1; TRANSFER_OVERLAP=1; PROFILE_COPY=1; NR_MODEL="A"; QP_SPLIT=1; QP_TWO_PAIRS=1}
    foreach($key in $pcs.Keys){ $baseline[$pcs[$key]]=[int]($case -eq 'All' -or $case -eq $key) }
    foreach($key in $baseline.Keys){if($got["NODIX_$key"] -ne [string]$baseline[$key]){throw "PCIe $case mismatch $key"}}
    Write-Host "PCIe $case OK"
}
