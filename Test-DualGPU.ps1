[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$Executable,
    [ValidateSet("Base","Split","Luma","Copy","P95","Adaptive","All")]
    [string[]]$Profile = @("Copy"),
    [ValidateSet("Control","Motion","Depth","Batch","Layout","Timing","Combined")]
    [string[]]$Producer,
    [ValidateSet("Control","Depth16","Motion24","Color","Overlap","PreDLSS","Combined")]
    [string[]]$Transport,
    [switch]$TripleNR,
    [switch]$TripleFG,
    [string]$GameArguments = "",
    [ValidateSet("On","Off")]
    [string]$ReuseGuides,
    [ValidateSet("Base","Hysteresis","Grace","NextReady","PreserveReal","DynamicGate","All")]
    [string[]]$PairPolicy,
    [ValidateSet("Base","Native","CopyColor","SplitColor","Early","Timing","All")]
    [string[]]$ColorPath,
    [ValidateSet("Base","Control","Aux","Receiver","Release","Fence","Decode","All")]
    [string[]]$PlanePath,
    [ValidateSet("A","B")][string]$NrModel,
    [ValidateRange(1,3)][int]$NrPasses,
    [ValidateSet("Legacy","Fifo","Async")][string]$Presenter="Fifo",
    [ValidateSet("On","Off")][string]$EditCache="Off",
    [ValidateSet("Base","Reuse","Copy")][string]$VitProfile="Base",
    [ValidateSet("Base","QueuePresent","FullGate","CollectReady","DisplayPriority","RealPreflight","All")]
    [string[]]$FgSync,
    [ValidateSet("Base","Depth","Watch","Split","Admission","Margin","All")]
    [string[]]$QueueLatency,
    [ValidateSet("Base","Persistent","TwoPairs","AsyncShow","Guard","Telemetry","All")]
    [string[]]$QueueStability,
    [ValidateSet("Base","Waitable","Credit","Expiry","Recovery","Diagnostics","All")]
    [string[]]$QueueDisplay,
    [ValidateSet("Base","History","Collect","Recycle","Depth","FastPace","All")]
    [string[]]$QueuePipeline,
    [ValidateSet("Native","Balanced","Custom")][string]$NrScale,
    [ValidateSet("PerPass","Axes","Async","Depth","Cache")][string[]]$NrOptions,
    [ValidateRange(25,100)][int]$Pass1=100,
    [ValidateRange(25,100)][int]$Pass2=90,
    [ValidateRange(25,100)][int]$Pass3=90,
    [ValidateRange(25,100)][int]$Pass2Y=100,
    [ValidateRange(25,100)][int]$Pass3Y=100,
    [ValidateSet("Base","Direct","Fused","Early","Chunks","Schedule","All")]
    [string[]]$PcieProfile,
    [ValidateSet("Base","Paired","Selective","Barriers","Adaptive","Slots","All")]
    [string[]]$InputProfile,
    [ValidateSet("Base","Ring","Group","Scratch","Timeline","States","All")]
    [string[]]$GitcProfile,
    [switch]$GpuDiagnostics,
    [switch]$Preview
)
$ErrorActionPreference = "Stop"
if ($GitcProfile) {
    if ($InputProfile -or $PcieProfile) { throw "Use GitcProfile alone." }
    if ($GitcProfile.Count -gt 1 -and ($GitcProfile -contains "Base" -or $GitcProfile -contains "All")) {
        throw "Use Base or All alone."
    }
    $InputProfile=@("Base")
}
if ($InputProfile) {
    if ($PcieProfile) { throw "Select InputProfile or PcieProfile separately." }
    if ($InputProfile.Count -gt 1 -and ($InputProfile -contains "Base" -or $InputProfile -contains "All")) {
        throw "Use Base or All alone."
    }
    $PcieProfile=@("Base")
}
if ($PcieProfile) {
    if ($PcieProfile.Count -gt 1 -and ($PcieProfile -contains "Base" -or $PcieProfile -contains "All")) {
        throw "Use Base or All alone."
    }
    $NrScale="Custom"
    $NrOptions=@("PerPass","Axes","Async","Depth","Cache")
    $Pass1=100
    $Pass2=$Pass3=$Pass2Y=$Pass3Y=70
}
if ($NrOptions -and !$NrScale) { $NrScale="Custom" }
if ($NrScale) {
    if ($QueuePipeline -and ($QueuePipeline.Count -ne 1 -or $QueuePipeline[0] -ne "Base")) { throw "Use QueuePipeline Base for NR tests." }
    $QueuePipeline=@("Base")
    if ($NrScale -ne "Custom" -and ($NrOptions -or ($PSBoundParameters.Keys -match '^Pass[123]Y?$'))) {
        throw "Use Custom to override the NR presets."
    }
    if ($NrScale -eq "Balanced") {
        $NrOptions=@("PerPass","Axes","Async","Depth","Cache")
        $Pass2Y=$Pass3Y=90
    }
    if ($NrScale -eq "Native") { $Pass2=$Pass3=100 }
    if ($NrScale -eq "Custom" -and !($NrOptions -contains "PerPass" -or $NrOptions -contains "Axes")) {
        throw "Scaled NR needs PerPass or Axes."
    }
}
if ($QueuePipeline) {
    if ($QueueDisplay -and ($QueueDisplay.Count -ne 1 -or $QueueDisplay[0] -ne "Base")) { throw "QueuePipeline requires QueueDisplay Base." }
    if ($QueuePipeline.Count -gt 1 -and ($QueuePipeline -contains "Base" -or $QueuePipeline -contains "All")) { throw "Use Base or All alone." }
    $QueueDisplay=@("Base")
}
if ($QueueDisplay) {
    if ($QueueStability -and ($QueueStability.Count -ne 1 -or $QueueStability[0] -ne "TwoPairs")) { throw "QueueDisplay requires TwoPairs alone." }
    if ($QueueDisplay.Count -gt 1 -and ($QueueDisplay -contains "Base" -or $QueueDisplay -contains "All")) { throw "Use Base or All alone." }
    $QueueStability=@("TwoPairs")
}
if ($QueueStability) {
    if ($QueueLatency -and ($QueueLatency.Count -ne 1 -or $QueueLatency[0] -ne "Split")) { throw "QueueStability requires Split alone." }
    if ($QueueStability.Count -gt 1 -and ($QueueStability -contains "Base" -or $QueueStability -contains "All")) { throw "Use Base or All alone." }
    $QueueLatency=@("Split")
}
if ($QueueLatency) {
    if ($FgSync -and ($FgSync.Count -ne 1 -or $FgSync[0] -ne "QueuePresent")) { throw "QueueLatency requires QueuePresent alone." }
    if ($QueueLatency.Count -gt 1 -and ($QueueLatency -contains "Base" -or $QueueLatency -contains "All")) { throw "Use Base or All alone." }
    $FgSync=@("QueuePresent")
}
if ($FgSync) {
    if ($FgSync.Count -gt 1 -and ($FgSync -contains "Base" -or $FgSync -contains "All")) { throw "Use Base or All alone." }
    if ($Profile -notcontains "Copy" -or $Producer -or $Transport -or $ColorPath -or $PairPolicy -or $ReuseGuides -or $PSBoundParameters.ContainsKey("Profile")) {
        throw "FgSync selects the entire receiver profile."
    }
    if (($PlanePath -and ($PlanePath.Count -ne 1 -or $PlanePath[0] -ne "Receiver")) -or
        ($PSBoundParameters.ContainsKey("VitProfile") -and $VitProfile -ne "Reuse") -or
        ($NrModel -and $NrModel -ne "A") -or ($NrPasses -and $NrPasses -ne 3) -or $Presenter -ne "Fifo") {
        throw "FgSync requires Receiver, Reuse, model A, three passes and FIFO."
    }
    $PlanePath=@("Receiver")
    $VitProfile="Reuse"
    $NrModel="A"
    $NrPasses=3
}
if ($VitProfile -ne "Base" -and $EditCache -eq "On") { throw "ViT requires EditCache Off." }
if (!$PlanePath -and !$Producer -and !$Transport -and !$ColorPath -and !$PairPolicy -and !$PSBoundParameters.ContainsKey("Profile") -and !$ReuseGuides) {
    $PlanePath=@("Receiver")
    if (!$NrModel) { $NrModel="A" }
    if (!$NrPasses) { $NrPasses=3 }
}
$file = Get-Item -LiteralPath $Executable
if ($file.Extension -ne ".exe") { throw "Specify the game executable." }
if ($Profile.Count -gt 1 -and ($Profile -contains "Base" -or $Profile -contains "All")) {
    throw "Use Base or All alone."
}
if (($TripleNR -or $TripleFG) -and $Profile -notcontains "All" -and $Profile -notcontains "Copy") {
    throw "Use Copy or All for the triple buffering profiles."
}
if ($PlanePath) {
    if ($ColorPath -or $PairPolicy) { throw "PlanePath selects its own baseline. Omit ColorPath and PairPolicy." }
    if ($PlanePath.Count -gt 1 -and ($PlanePath -contains "Base" -or $PlanePath -contains "Control" -or $PlanePath -contains "All")) {
        throw "Use Base, Control or All alone."
    }
    $PairPolicy = @("Hysteresis")
}
if ($ColorPath) {
    if ($PairPolicy) { throw "ColorPath uses Hysteresis. Omit PairPolicy." }
    if ($ColorPath.Count -gt 1 -and ($ColorPath -contains "Base" -or $ColorPath -contains "All")) {
        throw "Use Base or All alone."
    }
    $PairPolicy = @("Hysteresis")
}
if ($PairPolicy) {
    if ($Producer -or $Transport -or $ReuseGuides -or $PSBoundParameters.ContainsKey('Profile')) {
        throw "PairPolicy selects the entire test profile. Omit Profile, Producer, Transport and ReuseGuides."
    }
    if ($PairPolicy.Count -gt 1 -and ($PairPolicy -contains "Base" -or $PairPolicy -contains "All")) {
        throw "Use Base or All alone."
    }
    $Profile = @("Copy","Luma","P95")
    $TripleNR = $true
    $TripleFG = $true
}
if ($ReuseGuides) {
    if ($Transport) { throw "ReuseGuides selects Depth16 automatically. Omit Transport." }
    $Transport = @("Depth16")
}
if ($Transport) {
    if ($Producer -or $Profile.Count -ne 1 -or $Profile[0] -ne "Copy" -or $TripleNR) {
        throw "Transport requires Copy, double NR and no Producer preset."
    }
    if ($Transport.Count -gt 1 -and ($Transport -contains "Control" -or $Transport -contains "Combined")) {
        throw "Use Control or Combined alone."
    }
    $TripleFG = $true
}
if ($Producer) {
    if ($Profile.Count -ne 1 -or $Profile[0] -ne "Copy" -or $TripleNR) { throw "Producer requires Copy and double NR." }
    if ($Producer.Count -gt 1 -and ($Producer -contains "Control" -or $Producer -contains "Combined")) {
        throw "Use Control or Combined alone."
    }
    $TripleFG = $true
}
$start = New-Object System.Diagnostics.ProcessStartInfo
$start.FileName = $file.FullName
$start.WorkingDirectory = $file.DirectoryName
$start.Arguments = $GameArguments
$start.UseShellExecute = $false
if ($ReuseGuides) {
    $start.EnvironmentVariables["NODIX_REUSE_GUIDES"] = if ($ReuseGuides -eq "On") { "1" } else { "0" }
    Write-Host "Depth16 + COPY + triple FG, guide reuse: $ReuseGuides"
}
$fixed = @{ NODIX_ALLOCATOR_RING=8; NODIX_BATCH_LUMA=1; NODIX_ASYNC_LUMA=1
    NODIX_TRIPLE_NR=[int]$TripleNR.IsPresent; NODIX_TRIPLE_FG=[int]$TripleFG.IsPresent
    NODIX_ASYNC_NR=1; NODIX_ASYNC_FG=1; SM_SERIAL=0; SM_PRESENT_CLEAR=0; LF_PHASE=1
    SM_DIAG=[int]$GpuDiagnostics.IsPresent }
$flags = @{ Split="NODIX_SPLIT_FENCES"; Luma="NODIX_TRIPLE_LUMA"; Copy="NODIX_COPY_QUEUE"
    P95="NODIX_PACE_P95"; Adaptive="NODIX_ADAPTIVE_PRESENT" }
$producerFlags = @{ Motion="NODIX_DIRECT_MV"; Depth="NODIX_PACK_DEPTH"; Batch="NODIX_BATCH_CAPTURE"
    Layout="NODIX_LAYOUT_CACHE"; Timing="NODIX_4090_TIMING" }
foreach ($key in $producerFlags.Keys) {
    $active = $Producer -contains "Combined" -or $Producer -contains $key
    $start.EnvironmentVariables[$producerFlags[$key]] = if ($active) { "1" } else { "0" }
}
$transportFlags = @{ Depth16="NODIX_WIRE_Z16"; Motion24="NODIX_WIRE_MV24"; Color="NODIX_WIRE_COLOR"
    Overlap="NODIX_QUEUE_OVERLAP"; PreDLSS="NODIX_PRE_DLSS" }
foreach ($key in $transportFlags.Keys) {
    $active = $Transport -contains "Combined" -or $Transport -contains $key
    $start.EnvironmentVariables[$transportFlags[$key]] = if ($active) { "1" } else { "0" }
}
foreach ($key in $fixed.Keys) { $start.EnvironmentVariables[$key] = [string]$fixed[$key] }
foreach ($key in $flags.Keys) {
    $active = $Profile -contains "All" -or $Profile -contains $key
    $start.EnvironmentVariables[$flags[$key]] = if ($active) { "1" } else { "0" }
    Write-Host "$($flags[$key])=$($start.EnvironmentVariables[$flags[$key]])"
}
if ($PairPolicy) {
    $options = @{ Hysteresis="NODIX_PENDING_HYSTERESIS"; Grace="NODIX_EXPIRY_GRACE"
        NextReady="NODIX_REQUIRE_NEXT_READY"; PreserveReal="NODIX_PRESERVE_REAL"
        DynamicGate="NODIX_DYNAMIC_GATE" }
    foreach ($key in $options.Keys) {
        $active = $PairPolicy -contains "All" -or $PairPolicy -contains $key
        $start.EnvironmentVariables[$options[$key]] = if ($active) { "1" } else { "0" }
        Write-Host "$($options[$key])=$($start.EnvironmentVariables[$options[$key]])"
    }
    $common = @{ NODIX_NR_PASSES=2; NODIX_NR_BANKS=3; NODIX_ASYNC_MULTIPASS=1
        NODIX_NR_PINGPONG=1; NODIX_NR_PASS_TIMING=1; NODIX_ADAPTIVE_PENDING=1
        NODIX_WIRE_Z16=1; NODIX_WIRE_MV24=1; NODIX_DIRECT_COLOR=1; NODIX_REUSE_GUIDES=0
        NODIX_PENDING_MIN=2; NODIX_PENDING_MAX=3; NODIX_PENDING_COOLDOWN=120
        NODIX_EXPIRY_GRACE_PERCENT=25 }
    foreach ($key in $common.Keys) { $start.EnvironmentVariables[$key] = [string]$common[$key] }
}
Write-Host "Triple NR=$($TripleNR.IsPresent) FG=$($TripleFG.IsPresent)"
if ($ColorPath) {
    $paths = @{ Native="NODIX_NATIVE_COLOR"; CopyColor="NODIX_COLOR_COPY"
        SplitColor="NODIX_SPLIT_COLOR"; Early="NODIX_EARLY_COLOR"; Timing="NODIX_PROFILE_COPY" }
    foreach ($key in $paths.Keys) {
        $active = $ColorPath -contains "All" -or $ColorPath -contains $key
        $start.EnvironmentVariables[$paths[$key]] = if ($active) { "1" } else { "0" }
    }
}
if ($PlanePath) {
    foreach ($name in "NATIVE_COLOR","COLOR_COPY","SPLIT_COLOR","EARLY_COLOR","PROFILE_COPY") {
        $start.EnvironmentVariables["NODIX_$name"]="0"
    }
    $start.EnvironmentVariables["NODIX_PLANE_CONTROL"] = if ($PlanePath -contains "Control") { "1" } else { "0" }
    $planes = @{ Aux="NODIX_EARLY_AUX_DMA"; Receiver="NODIX_RECEIVER_COPY_QUEUE"
        Release="NODIX_EARLY_SLOT_RELEASE"; Fence="NODIX_SPLIT_PLANE_FENCE"; Decode="NODIX_EARLY_GUIDE_DECODE" }
    foreach ($key in $planes.Keys) {
        $start.EnvironmentVariables[$planes[$key]]=if ($PlanePath -contains "All" -or $PlanePath -contains $key) { "1" } else { "0" }
    }
}
$start.EnvironmentVariables["NODIX_VIT_MODE"] = (@{Base="0";Reuse="1";Copy="2"})[$VitProfile]
$start.EnvironmentVariables["NODIX_NR_EDIT_CACHE"] = if ($EditCache -eq "On") { "1" } else { "0" }
$start.EnvironmentVariables["NODIX_REAL_FIFO"] = if ($Presenter -eq "Legacy") { "0" } else { "1" }
$start.EnvironmentVariables["NODIX_ASYNC_RESCUE"] = if ($Presenter -eq "Async") { "1" } else { "0" }
if ($NrModel) { $start.EnvironmentVariables["NODIX_NR_MODEL"]=$NrModel.ToUpperInvariant() }
if ($NrPasses) { $start.EnvironmentVariables["NODIX_NR_PASSES"]=[string]$NrPasses }
if ($FgSync) {
    $syncFlags = @{ QueuePresent="QUEUE_PRESENT"; FullGate="FULL_GATE"; CollectReady="COLLECT_READY"
        DisplayPriority="DISPLAY_PRIORITY"; RealPreflight="REAL_PREFLIGHT" }
    foreach ($key in $syncFlags.Keys) {
        $start.EnvironmentVariables["NODIX_FG_$($syncFlags[$key])"] = if ($FgSync -contains "All" -or $FgSync -contains $key) { "1" } else { "0" }
    }
}
if ($QueueLatency) {
    $start.EnvironmentVariables["NODIX_NR_FULL_SCALE"]="1"
    foreach ($key in "Depth","Watch","Split","Admission","Margin") {
        $start.EnvironmentVariables["NODIX_QP_$($key.ToUpperInvariant())"] = if ($QueueLatency -contains "All" -or $QueueLatency -contains $key) { "1" } else { "0" }
    }
}
if ($QueueStability) {
    $stabilityFlags=@{Persistent="PERSISTENT";TwoPairs="TWO_PAIRS";AsyncShow="ASYNC_SHOW";Guard="GUARD";Telemetry="TELEMETRY"}
    foreach ($key in $stabilityFlags.Keys) {
        $start.EnvironmentVariables["NODIX_QP_$($stabilityFlags[$key])"] = if ($QueueStability -contains "All" -or $QueueStability -contains $key) { "1" } else { "0" }
    }
}
if ($QueueDisplay) {
    $displayFlags=@{Waitable="WAITABLE";Credit="CREDIT";Expiry="ADAPTIVE_EXPIRY";Recovery="RECOVERY";Diagnostics="DIAGNOSTICS"}
    foreach ($key in $displayFlags.Keys) {
        $start.EnvironmentVariables["NODIX_QP_$($displayFlags[$key])"] = if ($QueueDisplay -contains "All" -or $QueueDisplay -contains $key) { "1" } else { "0" }
    }
}
$pipeFlags=@{History="ASYNC_HISTORY";Collect="SELECTIVE_COLLECT";Recycle="RECYCLE";Depth="ADAPTIVE_DEPTH";FastPace="FAST_PACE"}
foreach($key in $pipeFlags.Keys) {
    $start.EnvironmentVariables["NODIX_QP_$($pipeFlags[$key])"] = if ($QueuePipeline -contains "All" -or $QueuePipeline -contains $key) { "1" } else { "0" }
}
if ($NrScale) {
    $nrFlags=@{PerPass="PER_PASS";Axes="ASYMMETRIC";Async="SCALED_ASYNC";Depth="DEPTH_RESOLVE";Cache="PROFILE_CACHE"}
    foreach($key in $nrFlags.Keys) {
        $start.EnvironmentVariables["NODIX_NR_$($nrFlags[$key])"]=[string][int]($NrOptions -contains $key)
    }
    $start.EnvironmentVariables["NODIX_NR_PASS1"]=[string]$Pass1
    $start.EnvironmentVariables["NODIX_NR_PASS2"]=[string]$Pass2
    $start.EnvironmentVariables["NODIX_NR_PASS3"]=[string]$Pass3
    $start.EnvironmentVariables["NODIX_NR_PASS2_Y"]=[string]$Pass2Y
    $start.EnvironmentVariables["NODIX_NR_PASS3_Y"]=[string]$Pass3Y
    $start.EnvironmentVariables["SM_DLSS5_FG_MAX_H"]="0"
}
if ($PcieProfile) {
    $switches=@{Direct="DIRECT_GUIDE_CAPTURE"; Fused="FUSED_GUIDE_PACK"; Early="EARLY_GUIDE_EXPORT"; Chunks="CHUNKED_COLOR"; Schedule="PCIE_SCHEDULING"}
    foreach ($key in $switches.Keys) {
        $start.EnvironmentVariables["NODIX_$($switches[$key])"]=[string][int]($PcieProfile -contains "All" -or $PcieProfile -contains $key)
    }
    foreach($flag in "ADAPTIVE_GATE","DEFERRED_PRESENT","EARLY_RETIREMENT","ASYNC_DECISION") {
        $start.EnvironmentVariables["NODIX_$flag"]="0"
    }
    $inputs=@{Paired="PAIRED_CAPTURE"; Selective="SELECTIVE_COPY"; Barriers="BATCH_BARRIERS"; Adaptive="ADAPTIVE_PCIE"; Slots="INDEPENDENT_SLOTS"}
    foreach ($key in $inputs.Keys) {
        $start.EnvironmentVariables["NODIX_$($inputs[$key])"]=[string][int]($InputProfile -contains "All" -or $InputProfile -contains $key)
    }
    $gitc=@{Ring="MOTION_RING"; Group="GROUP_PASSES"; Scratch="REUSE_SCRATCH"; Timeline="LAST_READER"; States="STATE_BATCH"}
    foreach ($key in $gitc.Keys) {
        $start.EnvironmentVariables["NODIX_GITC_$($gitc[$key])"]=[string][int]($GitcProfile -contains "All" -or $GitcProfile -contains $key)
    }
    $start.EnvironmentVariables["NODIX_TRANSFER_OVERLAP"]="1"
    $start.EnvironmentVariables["NODIX_PROFILE_COPY"]="1"
    $start.EnvironmentVariables["NODIX_NR_PASS_TIMING"]="1"
}
if ($Preview) {
    $start.EnvironmentVariables.GetEnumerator() | Where-Object Key -Match '^(NODIX_|SM_|LF_PHASE$)' |
        Sort-Object Key | ForEach-Object { [pscustomobject]@{ Name=$_.Key; Value=$_.Value } }
    return
}
[System.Diagnostics.Process]::Start($start)
