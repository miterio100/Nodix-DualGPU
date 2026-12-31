# DualGPU 4090 + 5080 (experimental D3D12 fork)

## GITC Photorealistic (live, off by default)

In Dual GPU, select Composition > GITC Photorealistic. The receiver applies
the pass strengths and effects from one snapshot per frame. Use Reset next to
a slider or reset all photographic controls at once. For a direct comparison,
choose Preview > Original | Processed and move Divider. The left side uses
the original HDR10 frame from the 4090, bypassing receiver edits and sharpening.
Both sides still use the same frame generation path. Preview is temporary.

My profiles saves four named slots to OptiScaler.ini. Load slot applies the
saved receiver settings immediately. Save Settings makes the current selection
persistent. Model A, adapter selection, Async HDR and temporary monitoring
controls are independent of slots. Changing resolution or precision can still
recreate model resources. Editing intensity or lens effects does not.

For manual configuration, set Photorealistic=true under [GITC] in OptiScaler.ini before launching. Keep
model A, native HDR10, UseMenu=true, Fp16=true, Curve=1, Look=2 and Edit Cache off.
The preset uses the existing receiver path. It leaves resolution, pass count,
SR, FG and adapter selection alone. Check [GITC-photo] active=1 and [NR-FP16]
accepted counts together. Changing the look or losing FP16 bypasses the preset.

Intensity1 through Intensity6 set NGX intensity per evaluation (0-100).
Zero strength still schedules that pass. The preset overrides the base GITC
tone, colour, detail and tonal band sliders while active. Exposure, split
preview and post-NR sharpness remain separate.

FaceProtection uses NR auto masking, skin structure and an approximate warm
skin chroma guard. It can also soften similarly coloured objects. It does not
perform the extra face-mask inference from Uplift. LocalContrast uses two
edge-weighted radii. HighlightRollOff compresses light above diffuse white.
Bloom, Vignette and Grain are original receiver effects, not ReShade FX files.
These six controls accept percentages. Grain is fixed in screen space.
The package defaults to three 67% passes with local SR and residual.

## Model A and receiver diagnostics

Use Play.NODIX_NR_MODEL=A under [NodixStartup] for Quality. The receiver
requests NGX preset 1 for the main and additional features. This is a model
hint. Fp16=true under [NodixDual] selects the intermediate texture format.
Neither setting forces the precision of every operation in NVIDIA's runtime.

With Play.NODIX_VIT_MODE=1, [NR-kernels] samples successful NVAPI chain
submissions in each receiver evaluation after reuse filtering. Counts cover
recognized FP8 names in ViT, Swin and decoder input. Other includes unknown
functions. Zero can also mean reuse or a different dispatch path. Check
[NR-controls] for requested tone and gain, [NR-FP16] for accepted passes
and [NR-delta] for actual input/output differences in model space. The latter
samples every 300 frames in FP16 or every 30 with frequent measurement on.
These samples do not measure final display luminance.

For a controlled comparison use the same scene, disable Photorealistic,
set [DlssNr] Intensity=1.0, and compare one and three passes at the same
resolution. Later passes inherit LocalTone unless overridden. To reproduce
the previous later tone set Later pass tone to zero in the live controls.
Intensity above 1 boosts the edit in RenoDX and GITC Normal FP16 composition
after optional receiver SR. Photorealistic has separate pass weights.
Original | Processed also includes receiver SR and sharpening.

## Optional FP16 multipass on the receiver

Under Dual GPU, enable menu control and FP16 multipass on RTX 5080. Select NR input curve and save settings.
In [NodixDual], Fp16=true enables the path and Curve selects 1 GITC luminance Neutwo,
2 Janblade reversible peak, 3 balanced, 4 soft knee, 5 HLG, 6 PQ (203 nits), or 7 linear clipped at white.
These are adaptations of the curve families. The composition look remains independent.

Native HDR10 stays on the existing transfer path. The receiver encodes a bounded model input
directly from PQ, keeps NR color targets in RGBA16_FLOAT and reconstructs edits on the original HDR scene.
This does not imply linear HDR support inside the neural network. The FG motion check retains its proxy.
Pre-SR mode, Edit Cache and non-native inputs use the standard path. Check NR input and [NR-FP16]
in the log for the effective path. On rejection, change the profile to retry. The packaged INI enables GITC FP16. PostSharpness defaults to 25 percent on the receiver in the linear HDR path after NR and local SR, before FG. Set it to 0 to disable.

## Async HDR transfer and composition profiles

Keep Play.NODIX_HDR_ASYNC=1 and the same GPU assignments. In [NodixStartup]
restart after changing these Play keys. Compare all zero, each alone, and all one.

| Play key | Work affected |
| --- | --- |
| Play.NODIX_NR_DIRECT_INPUT | Read the captured proxy directly instead of saving a repaint copy. |
| Play.NODIX_NR_DIRECT_OUTPUT | Feed the receiver result to HDR and FG without copying back to the proxy. |
| Play.NODIX_HDR_FUSED_RESIDUAL | Resolve local SR residual in the PQ pass. Includes the direct output path when eligible. |
| Play.NODIX_EARLY_AUX_DMA | Stage matched depth and velocity before Present, with separate transfer and decode. |
| Play.NODIX_DEFER_COLOR_WAIT | Record NR motion conversion on the guide list before waiting for color. |

Use native HDR10, LocalSr=2, Look=0, reduced NR, FG on and Edit Cache off.
Denoise and finishing require a separate resolve. Check [HDR-path] for effective
paths, prePresentHits for guide matches and motion before color wait for early
motion with Receiver COPY and Transfer Overlap. All five switches default off.

## Native HDR10 experiments

The default play profile enables only Play.NODIX_HDR_ASYNC among these five options.

Set the following Play keys under [NodixStartup] in OptiScaler.ini and restart Darner.
No CMD is required. Use zero for every key for the baseline, one key at a time
for the five individual runs, then all ones for the combined run.

| Key | Effect of 1 |
| --- | --- |
| Play.NODIX_HDR_ASYNC | Submit separate HDR work without a CPU fence wait. |
| Play.NODIX_HDR_RING | Rotate three intermediate HDR targets on the receiver queue. |
| Play.NODIX_HDR_DESCRIPTOR_RING | Assign a cached descriptor page to each retired command allocator. |
| Play.NODIX_HDR_BATCH_FG | Record HDR at the start of the FG list and use its submission. |
| Play.NODIX_HDR_DIRECT_RESOLVE | Write into an available compatible DLSS-G real frame in place of copying. |

Batch takes precedence over a separate HDR submit. Direct bypasses intermediate
targets on eligible frames. The normal targets remain available for fallback.
Without descriptor rotation, changing a live binding can still require a fence wait.
Keep the same scene, NR settings and GPU assignment. Compare ten seconds after warmup.
Check [HDR-sync] in engine.log for the flags and each 120-frame sample.
cpuWaitMs and descriptorWaitMs are CPU milliseconds per composition, including
earlier queued work. They do not measure shader execution. batched and direct
count recorded paths. Use [Play] for source-to-present latency and real/output FPS.

Base: NODIX OptiScaler 597ed2d. Use the included OptiScaler.ini with this build.
No ReShade, NeuralBridge or separate worker process is required. The game must use
the 4090. This profile expects one RTX 5080, preferably driving the monitor.

## Setup

Back up existing proxy files and INI. Use a clean offline D3D12 installation.
Load OptiScaler.dll as a single proxy supported by the game, e.g. dxgi.dll.
Do not overwrite a ReShade proxy or stack two proxies with the same name.
Use your existing compatible NVIDIA runtime files. In particular, make
nvngx_dlssnr.dll visible beside the game or OptiScaler. DLSS-G also needs a
compatible NVIDIA runtime. The workflow does not redistribute these DLLs.

Keep game DLSS enabled and request RR in-game where supported. Disable the
game's own frame generation and separate NR integrations to avoid double work.
The supplied profile selects DLSS SR and DLSSD for RR requests, SuperMotion
Engine 4 (DLSS-G) at 2x and DLSS NR at full working resolution with two passes.
RR can replace SR in a given evaluation. The profile does not force a game
to submit RR inputs. Switch [DualGPU] Enabled=false and restart to return to
the original single-device paths. The remaining quality settings still apply.

## Validation

Check OptiScaler and SuperMotion diagnostic logs for [DualGPU]. The device
selection message is a request, not proof of successful execution. Compare
the local SR/RR LUID against the DLSS-NR and DLSS-G evaluate LUIDs and
check NGX return codes (1 = success). Check depth and motion flags. An
estimated motion fallback, failed NGX feature or alternate generator must
not count as a successful native-vector DLSS test. Verify actual displayed
frame counts separately from evaluations and compare identical scenes.

## Transport and limitations

Three reusable slots, a shared cross-adapter fence and local completion fences.
The game queue snapshots its virtual backbuffer and tagged resources into
a shared buffer. The 5080 waits on GPU, copies to local textures and runs
SuperMotion on its direct and display queues. Color includes game UI. NR can
consume resampled RG16F/RG32F non-jittered vectors at full output size.
Otherwise it uses its existing estimator. FG receives original motion, depth,
optional HUD-less and UI resources. Input is limited to single-sample 2D
textures. Depth must be converted to a readable texture by SuperMotion.
Device selection and cross-adapter initialization can fail. A failed relay
during Present requires restart. Early device creation depends on intercepting
D3D12 creation in time. NGX still shares one process. Driver platform errors,
HDR, resize, performance and application compatibility require hardware testing.
No game files, credentials or proprietary NVIDIA runtime DLLs are bundled.

## Experimental dual-GPU latency controls

Set these environment variables to 1 before process launch. Unset or 0 preserves
the original behavior. They are independent and do not change device selection.

- NODIX_DIRECT_COLOR writes the received color into bridge12 on the same direct
  queue when the layout matches. Check directColor=true in OptiScaler.log.
  This removes a local GPU copy, not the cross-adapter transfer.
- NODIX_ASYNC_LUMA defers CPU luminance analysis one frame during FG with native
  motion and depth. The first sample and resets remain synchronous. A fence
  protects the single readback buffer before reuse. Check fast camera turns,
  static areas, transitions and changes of resolution for artifacts.
- NODIX_PACE_P95 uses the 95th percentile for fixed 2x at Queue target 1 after
  32 pairs, outside Ultra Smooth. Two consecutive misses restore the original
  target for 96 samples. Check late pairs, dropped pairs and pacing.

Compare a baseline, each switch alone, then the combination on the same route.
Use LF_PHASE=1 consistently for diagnostics. Relay CPU submission includes slot
waits and is not a GPU copy duration. Compare source, real and generated counts
per elapsed second, real frame intervals, and sample-weighted display latency.
Exclude loading and report sample counts. Do not infer input latency from DXGI.

## Dual GPU allocator and luma experiments

Set these process environment variables before launch. Restart between profiles.
Keep NODIX_ASYNC_LUMA=1, SM_SERIAL=0, SM_PRESENT_CLEAR=0 and QueueTarget=0.

### Presentation backlog

The presenter has six pair slots and eight real-frame textures. For dual GPU
FG, NODIX_ADAPTIVE_PENDING defaults to 1. Set it to 0 before launch for a
six-slot control run. QueueTarget=0 uses median pacing regardless of P95.

Before transfer the producer targets three occupied slots, including pairs
being displayed. Every 30 eligible frames the target moves within 2–4.
Stale pairs or repeated losses lower the target. Sustained waiting with
fresh pairs and no losses raises it. The wait releases the slot mutex and
times out after one estimated source interval clamped to 4–22 ms. On timeout
the extra slots can absorb bursts. Existing fence and overload rules apply.

LF_PHASE=1 logs gateMs/frame (included in pre-capture time), peak occupancy,
timeouts, producer replacements, presenter expirations and allocation misses.
Compare real sequence gaps and relay-to-present time with identical settings.

- NODIX_ALLOCATOR_RING accepts 3 (default), 6 or 8. This controls the number
  of reusable direct command allocators on the neural device. It does not
  change the number of frames allowed in the presentation queue.
- NODIX_BATCH_LUMA=1 records color conversion and deferred luma together with
  one submission and fence. Default off. The first frame, resets and missing
  inputs retain the original path.
- LF_PHASE=1 prints CPU, nested waits and GPU samples every 120 completed
  NR+FG submissions on the Present thread. Compare each ring with batching
  off and on for 10 seconds after loading. Check batched count and lists/frame.
  The relay submission precedes capture. Its logged units are now ms (older
  builds inflated this value by 1000). Nested waits are included in CPU times.
  GPU timestamps are collected after retirement and may span adjacent windows.
  These durations do not measure end-to-end display latency.

## Double-buffered neural rendering

NODIX_ASYNC_NR=1 enables a second set of full-resolution color, raw and result
textures with its own NGX parameters. Default off. Keep the same allocator
ring and luma settings for an A/B comparison. The additional RGBA8 surfaces
use about 57 MiB at 3440x1440 before alignment and driver overhead.

The CPU can record the next NR evaluation while the previous one is pending.
Each pass keeps its own temporal feature in order on the 5080 direct queue.
The slot fence covers the final copy to the FG input. Warm-up, resets, missing
native motion/depth, scaled NR, unsupported pass counts and synchronous frames retain
the original wait. An unavailable spare falls back to single buffering.

With LF_PHASE=1 check NR double buffered, prior pending and slot waits every
120 frames. Compare prevNR, prevFG, allocator waits, capture-to-ready, real
cadence and presentation latency. A shorter prevNR wait alone may just move
the stall to FG or command allocator reuse.

### Pair policy comparison

Keep [SuperMotion] QueueTarget=0 and UltraSmooth=false in the active INI.
Run one profile per launch. For example, use the following from the package
directory with the existing game installation.

```powershell
.\Test-DualGPU.ps1 -Executable 'C:\Grand Theft Auto VI\game\darner.exe' -GameArguments 'run game_scarlett_master.exe' -PairPolicy Base
```

Replace Base with any name below or All. Multiple individual names can be
combined with commas. The script sets all five switches explicitly for the
child process. The DLL defaults each new switch to off. Base keeps the prior
adaptive limiter enabled. All profiles use two NR passes, three NR and FG
banks, triple luma, COPY, ping-pong, Depth16, Motion24 and direct color.

| Profile | Variable | Behavior when set to 1 |
|---|---|---|
| Hysteresis | NODIX_PENDING_HYSTERESIS | Start at two pairs. Require four stable windows and evidence of a drained queue before growing. |
| Grace | NODIX_EXPIRY_GRACE | Allow an extra 25% of the source period before expiration. |
| NextReady | NODIX_REQUIRE_NEXT_READY | Check the immediate successor's GPU fence before dropping an expired pair. |
| PreserveReal | NODIX_PRESERVE_REAL | Skip the synthetic phase for overdue real frames within the recovery window. |
| DynamicGate | NODIX_DYNAMIC_GATE | Budget from the next flip or estimated half period, capped at 8 ms. |

Hysteresis defaults to NODIX_PENDING_MIN=2, NODIX_PENDING_MAX=3 and
NODIX_PENDING_COOLDOWN=120 eligible frames after pressure. Grace uses
NODIX_EXPIRY_GRACE_PERCENT=25 (0–50). The presenter switches apply only
to asynchronous fixed 2x NGX pairs. The gate switches need the adaptive
limiter. LF_PHASE logs policy counters alongside each 30-frame report.
Check the real sequence gaps, generated frames, gate waits and total
relay-to-present time. A real-only presentation omits an interpolated frame.

### Full-resolution NR pass comparison

Set these in the launch environment before starting the existing dual GPU
profile. Keep WorkingScale=1.0, COPY, triple FG and the wire settings fixed.

```bat
set NODIX_ASYNC_NR=1
set NODIX_ASYNC_MULTIPASS=1
set NODIX_NR_PINGPONG=1
set NODIX_NR_BANKS=2
set NODIX_NR_PASSES=2
set NODIX_NR_PASS_TIMING=1
```

NR_PASSES accepts 1..4 and overrides [DlssNr] Passes for this process.
Unset it for menu control. NR_BANKS accepts 1 (serialize), 2 or 3 and
overrides the legacy triple NR selection. With asynchronous NR enabled,
ASYNC_MULTIPASS allows rotation for 2..6 eligible passes. PINGPONG independently
removes intermediate copies by alternating two UAVs within a frame.
Both switches and timing default off. Each extra multipass bank includes
one additional scratch surface beyond the single-pass bank's textures.
Five and six passes retain the synchronous copy path.

NR_PASS_TIMING reports mean GPU milliseconds per successful NGX evaluation
every 60 samples, excluding inter-pass copies and frame queue waits.
Compare against LF_PHASE and real frame cadence. More banks can increase
latency. Passes within one frame remain sequential.

## Asynchronous DLSS-G retirement

Set NODIX_ASYNC_FG=1 before launch to opt in. Default off. The native dual
GPU path requires SM_SERIAL=0, DLSS-G 2x at full picture size, game motion
and depth, and HUD AI off. Resets, missing inputs and unsupported modes
drain pending work and use the original single-bank path.

Two sets of NGX parameters, still-tile descriptor tables, counter readbacks
and GPU queries retire on the same direct queue. Each output slot owns its
DLSS-G disable-interpolation readback. The presenter checks it after the
pair fence and skips the synthetic image on a failed decision read.

Compare with identical allocator count, luma batching and NODIX_ASYNC_NR.
LF_PHASE=1 reports FG double buffered, prior pending and reuse waits over
120 samples. Check prevFG, allocator waits, presenter decision waits,
real cadence, generated cadence and capture-to-Present latency together.
The 9.48 ms reference used 8 allocators with NR and luma batching enabled.

## Present and transfer experiments

Run from PowerShell after installing the DLL. The optional helper changes only
the child process environment. Close the previous session before launching again.

    .\Test-DualGPU.ps1 -Executable 'C:\path\game.exe' -Profile Base
    .\Test-DualGPU.ps1 -Executable 'C:\path\game.exe' -Profile Copy,Luma
    .\Test-DualGPU.ps1 -Executable 'C:\path\game.exe' -Profile All

Use Base, Split, Luma, Copy, P95, Adaptive, All for the seven comparisons.
The helper pins 8 allocators, async NR/FG, batched async luma and diagnostics.
Keep native motion/depth, Low Latency on, fixed FG x2, QueueTarget 1 and
Ultra Smooth off. COPY defaults on for dual GPU. The helper explicitly sets each flag at startup.

| Profile | Environment variable set to 1 | Effect |
|---|---|---|
| Split | NODIX_SPLIT_FENCES | Diagnostic render fence before packing and DIRECT timestamps around the send list. The existing cross-adapter fence still guards the receiver. |
| Luma | NODIX_TRIPLE_LUMA | Enables deferred native luma with three descriptor/readback slots. Uses the newest completed sample and waits on saturation or reset. |
| Copy | NODIX_COPY_QUEUE | Pack locally on DIRECT, then export on the game GPU COPY queue. Costs one extra buffer per slot. Falls back to DIRECT if the queue cannot be created. |
| P95 | NODIX_PACE_P95 | Existing fixed 2x pacing control, subject to warmup and recovery above. |
| Adaptive | NODIX_ADAPTIVE_PRESENT | Overlaps submission with the previous frame when just one prior game mark is pending. Keeps the game fence gate before return. |

Check startup flags, deferred gate counts, game hold, pre-capture duration,
sendOnly frequency, luma waits, missing frames and output cadence. DIRECT
timestamps exclude the separate COPY queue. The gate can move across the
capture stamp, so include pre-capture time when comparing latency. Do not
add gate time twice. Measure identical 10 second windows after warmup.

## Independent NR and FG ring depth

For a four-way comparison, keep COPY on, eight allocators, async NR/FG,
batched deferred luma and the same fixed 2x settings. Run one at a time:

    .\Test-DualGPU.ps1 -Executable $game -Profile Copy
    .\Test-DualGPU.ps1 -Executable $game -Profile Copy -TripleNR
    .\Test-DualGPU.ps1 -Executable $game -Profile Copy -TripleFG
    .\Test-DualGPU.ps1 -Executable $game -Profile Copy -TripleNR -TripleFG

Set $game to the game executable path and supply -GameArguments if needed.
Use All instead of Copy across all four runs to reproduce the five-switch
stress case. All keeps the previous five options, with NR and FG depth
controlled independently. Base still explicitly turns COPY off.

NODIX_TRIPLE_NR=1 or NODIX_TRIPLE_FG=1 implies async for that feature.
Both default to 0. NODIX_COPY_QUEUE=0 restores DIRECT transfers.
A third bank changes resource reuse, not the frame generation multiplier.
Check the active bank count, triple buffered frames per 120, slot waits,
prevNR/prevFG and pre-capture latency. The historical double buffered
counters include all async frames. The new counters count the triple subset.
Resets or unsupported paths drain pending work. A failed third allocation
falls back to double buffering. Confirm COPY actually initialized in the log.

## RTX 4090 producer profiles

Use Test-DualGPU.ps1 -Executable $game -Producer Control (or Motion, Depth,
Batch, Layout, Timing, Combined). Supply -GameArguments as needed. Producer
holds COPY on, triple FG, double NR, eight allocators and batched async luma.
Use a comma-separated subset such as Motion,Depth,Timing to mix switches.
Combined enables all five. Control disables all five. No permanent changes.

- NODIX_DIRECT_MV avoids the early motion copy and preserves receiver history.
- NODIX_PACK_DEPTH writes FP32 directly at the row pitch and offset in the
  local export buffer. The COPY queue only reads that private snapshot.
- NODIX_BATCH_CAPTURE groups native capture and packing in one DIRECT list.
  Without the direct flags it retains intermediate textures for comparison.
- NODIX_LAYOUT_CACHE reuses verified footprints across frames on both devices.
- NODIX_4090_TIMING reports timestamps in OptiScaler.log. The interval between
  send lists includes game rendering, RR, any earlier capture and queue idle
  time. It is not pure render time. RR uses existing upscaler queries when
  available. Depth runs either before or inside send. COPY uses its own clock
  where supported. Do not add overlapping intervals.

Check producer frame logs for actual paths. Direct capture requires the same
game queue, supported single-sample textures, no HUDless/UI lanes and no
outstanding UI or SC submission. Packed depth targets Darner format 19.
Other layouts retain the original capture path. Verify motion, resets,
depth, image quality, and timing with identical scenes before adopting.

## Transfer experiments (4090 to 5080)

    .\Test-DualGPU.ps1 -Executable $game -Transport Control
    .\Test-DualGPU.ps1 -Executable $game -Transport Motion24,Depth16
    .\Test-DualGPU.ps1 -Executable $game -Transport Combined

Use the same -GameArguments as before. Seven runs: Control, Depth16,
Motion24, Color, Overlap, PreDLSS, Combined. All pin COPY, triple FG,
double NR, batched async luminance and eight allocators. The new switches
default off. Combined includes the two probes and their overhead.

* NODIX_WIRE_Z16: binary16 transfer, reconstructed as R32_FLOAT. Check distant
  geometry, thin objects and disocclusions for precision loss.
* NODIX_WIRE_MV24: each binary16 component retains sign, exponent and six
  fraction bits. Check fast turns, hair and reflections. This is lossy.
* NODIX_WIRE_COLOR: integer byte-plane packing. Keep the high byte once for
  a uniform frame, otherwise send the whole high-byte plane via predicated
  DIRECT copy. The prefix always travels on COPY. COPY timestamps exclude
  the optional DIRECT tail. Sampled wire size includes both.
* NODIX_QUEUE_OVERLAP: calibrate DIRECT and COPY clocks against QPC. Report
  the overlap with the next between-send interval and the COPY tail beyond
  it. Intervals include idle time and cannot prove simultaneous execution.
* NODIX_PRE_DLSS: match the first observed DIRECT DLSS/RR GPU start in each
  between-send interval. Includes queue idle time and any work since the
  previous send. Check sample counts. Missing matches report -1.

Check wire active in OptiScaler.log. The codec needs supported 32-bit color,
RG16F motion and R32F depth, widths divisible by four and no extra HUD/UI
lanes. Other layouts and unsupported pipelines use the original path.
Keep timings and visual checks separate. Extra compute passes and local
buffers can outweigh traffic savings. Revert with -Transport Control.

## RTX 4090 color transport experiment

Use Test-DualGPU.ps1 -Executable <path> -ColorPath Base -Preview to inspect the child environment.
Remove -Preview to launch. Run Base, Native, CopyColor, SplitColor, Early, Timing and All separately.
A list such as Native,Timing enables only those switches. The INI must have [DlssNr]
Preset=1, Passes=2, WorkingScale=1.0 and [SuperMotion] QueueTarget=0. The runner keeps
hysteresis, COPY, triple NR/FG/luma, Z16, MV24, direct color and disables guide reuse.

| Profile | Process flag (1 enables) | Effect |
| --- | --- | --- |
| Native | NODIX_NATIVE_COLOR | Copy native padded rows into the wire buffer without color shader dispatches. |
| CopyColor | NODIX_COLOR_COPY | Export the snapshot via COPY and import straight from shared memory. |
| SplitColor | NODIX_SPLIT_COLOR | Separate shared allocation and fence so the receiver can import color before guides finish. |
| Early | NODIX_EARLY_COLOR | Submit a private color snapshot before packing the guides. |
| Timing | NODIX_PROFILE_COPY | Timestamp color, guides and their gap. Compare calibrated COPY intervals with SR/RR. |

Each transport option includes the native-row layout it needs. All combines them without duplicate copies.
The original path remains for RGB compression, unsupported formats, missing guides or COPY disabled.
Timing alone splits the original COPY command at the color boundary for measurement. It can add overhead.
Check the active byte counts in the log. Matched windows measure concurrency, not time saved.

## Guide transfer profiles

Run the packaged Test-DualGPU.ps1 with -Executable pointing at your launcher,
-GameArguments as needed, -PlanePath All -NrModel B -NrPasses 3 -Preview.
Remove -Preview to launch one session. Use the same INI with WorkingScale=1.0
and QueueTarget=0 across runs. NrModel A/B and NrPasses 1/2/3 override only
this child process. Omitting NrModel follows the INI. PlanePath defaults to two
passes and uses the hysteresis profile with triple NR, luma, FG and ping-pong.

| PlanePath | Variable | Behavior |
| --- | --- | --- |
| Base | none | Previous transport |
| Control | NODIX_PLANE_CONTROL | Separate compressed guide packet without any scheduling flags |
| Aux | NODIX_EARLY_AUX_DMA | Stage a matched pair of owned snapshots on its DIRECT submission before Present |
| Receiver | NODIX_RECEIVER_COPY_QUEUE | Use a COPY queue on the receiving adapter for the two downloads |
| Release | NODIX_EARLY_SLOT_RELEASE | Reuse guide exports when downloaded, keeping local resources until consumed |
| Fence | NODIX_SPLIT_PLANE_FENCE | Wait on the guide upload independently of color |
| Decode | NODIX_EARLY_GUIDE_DECODE | Decode in a separate list ahead of color import |
| All | five flags | Combine all stages |

Individual profiles share Control's packet layout. Use Fence,Decode to allow
decode before color arrives. A single list must contain both owned snapshots
for pre-Present submission. Check plane frames and prePresentHits. A zero hit
count means the upload stayed at Present. Unsupported guides use legacy capture.
ColorPath experiments are mutually exclusive with PlanePath. For each run
compare real frame sequences, presentation delay, drops and GPU ms/pass.
For three passes expect 360 NGX evaluations accepted per 120 frames and
three timing intervals per completed frame. Acceptance alone cannot verify
image quality or presentation. Measure real FPS separately from generated FPS.

## Real-frame recovery in the dual NGX 2x presenter

### Receiver ViT profiles

Restart between profiles. In Test-DualGPU.ps1 use -VitProfile Base, Reuse or Copy
with -EditCache Off (default), -NrModel A -NrPasses 3 and the default FIFO
and Receiver COPY profile. Keep dlss5_scale=100. For an existing launcher,
set NODIX_VIT_MODE to 0, 1 or 2 respectively before starting Darner.

0 is the default full evaluation. 1 enables direct alternate-frame ViT reuse
on recognised FP8 launches only. 2 requests private snapshots for FP8 or
plain FP16. Both experiments turn off the picture edit cache. All three
NGX evaluations run on each source frame. Each feature has independent
history with the same real-frame parity. Cuts and gaps force fresh work.
The scope is limited to the receiver NR evaluation thread and command list.
These experimental driver entrypoints may change with the driver or DLL.

Inspect [ViT] in engine.log. Confirm accepted=3 and rising reused counts
for Reuse, or rising saves and restores for Copy. Zero counts, an unknown
kernel set or a disabled filter do not demonstrate acceleration. A failed
restore fails that evaluation rather than using an unverified output.
Measure per-pass time, real FPS, latency and camera-motion flicker separately.

### Receiver NR edit cache

NODIX_NR_EDIT_CACHE=1 or Test-DualGPU.ps1 -EditCache On enables
interval two for model A, three passes with full-size native motion and
readable depth at 100% resolution. Use -EditCache Off or NODIX_NR_EDIT_CACHE=0
for the control. Restart between runs. The standalone game launcher sets
the model and passes. Keep dlss5_scale=100 in the engine.

Inspired by https://github.com/janblade/OptiScaler-F5-DLSSNR-Multipass
revision 05f8611, this implementation is limited to one carried frame.
The receiver records a log-ratio edit using an SDR gamma approximation.
On alternate frames the current picture receives that edit with motion,
depth and brightness rejection. Rejected pixels retain current base colour.
On refresh, only NR gets two-frame motion. FG keeps single-frame motion.
The new edit blends with the reprojected one where trusted. Five history
textures use 36 bytes/pixel. A cut, reset, gap or missing guide breaks history.
Look for [EditCache] refresh/reuse counts every 120 eligible frames.
NR pass timestamps only measure evaluations. Include the cached frame and
presentation costs when comparing throughput. Inspect hair, UI, silhouettes
and fast turns for ghosting or flicker before adopting a performance result.

### Presentation profiles

Receiver COPY, A, three full-resolution passes. Keep the same engine scale in all comparisons.
Use Test-DualGPU.ps1 with -TripleNR -TripleFG -Presenter Legacy, Fifo or Async
(one value per launch). Leave -GpuDiagnostics off for performance runs. It forces
a blocking timestamp readback on every presenter draw, including the control.
The production defaults are NODIX_REAL_FIFO=1 and NODIX_ASYNC_RESCUE=0 (Fifo).
Legacy disables both. Fifo enables the first only. Async enables both.

The deadline applies to the synthetic image. Select the oldest real image, drain
without interpolation when five or more pairs wait, and recheck the synthetic
deadline after drawing and NGX validation. The async path uses show-queue ordering
and holds the pair until its show fence retires. Two outstanding recoveries at
most, then normal waits resume. Dump/readback paths retain their synchronization.
A saturated producer can still run out of real surfaces or replace a queued pair.
Compare source, real, generated, expired, replaced, noReal, noSlot, realOnly,
sequence gaps, shown IDs and source-to-Present tails separately. Record 3 x 10 s
per mode in alternating order. Do not infer scanout or input latency from Present.

### Source review (not benchmark results)

* janblade 05f8611, OptiScaler/shaders/dlssnr/DlssNr_Dx12.cpp, lines 6772–7300:
  one encode, serial ping-pong, final resolve. Reuse and edit cache can bypass
  evaluations. Keep the full three evaluations here. Compare time outside the
  model before attempting to merge conversion passes.
* Blinue/Magpie 455885e, AdaptivePresenter.cpp: waitable DXGI chain and a separate
  GPU wait for selected cases. Keep the existing output throttle. A second wait
  on the same object could consume another presentation opportunity.
* yangfernando a4fd3ef, xproc_worker.cpp: pacing by output rate and multiplier,
  FIFO occupancy separate from DMA completion. Do not apply a fixed producer cap
  without measuring sustained output. This revision clamps NRPasses to two.
* numsu 60f0e60, docs/portable-architecture.md: preserve per-viewport history
  ordering. More slots cannot parallelize dependent passes of a single frame.
* davidm71 29fee3c, fg_first.hpp and gamepresent.cpp: account for wake jitter and
  bound producer lead. Measure wake error separately before adding a timing offset.
* maohgad-web c886fe5, fg_pace.hpp and present_wait.hpp: absolute clock and
  monotonic selection. Restrict skipping to synthetic phases on this path.
* n-alex-1 dual/dual-gpu b5f5524, host/dual.rs: queue-side waits and retirement
  before slot reuse. Use NODIX held_pairs for deferred show-fence retirement.

### Receiver synchronization experiments

Restart between profiles. Example for Darner (set the NR scale to 100% in the engine):

    ./Test-DualGPU.ps1 -Executable 'C:\Grand Theft Auto VI\game\darner.exe' -GameArguments 'run game_scarlett_master.exe' -FgSync QueuePresent

Use Base, one or more of the following names, or All. Add -Preview to inspect
the child environment without launching. Profiles use FIFO, Receiver COPY,
ViT Reuse, A x3, Edit Cache off. The five switches default to off.

| -FgSync | Set to 1 | Behavior |
|---|---|---|
| QueuePresent | NODIX_FG_QUEUE_PRESENT | Queue eligible FIFO 2x draws behind the compute fence and retain the pair until the display fence completes. |
| FullGate | NODIX_FG_FULL_GATE | When all six slots are occupied, allow up to 24 ms extra for a release. |
| CollectReady | NODIX_FG_COLLECT_READY | Retire the next reusable completed asynchronous bank before transfer. Keep the mandatory drain for resets and busy banks. |
| DisplayPriority | NODIX_FG_DISPLAY_PRIORITY | Request normal work and high display priority on the secondary device. Check actual priorities in the log. |
| RealPreflight | NODIX_FG_REAL_PREFLIGHT | Check for a free real texture before transfer. Wait up to a shared 32 ms deadline including the pair gate, then resume normal handling. |

Compare presented real and generated counts separately. Include stalls,
noReal, noSlot, gate wait, preflight timeouts and the actual queue priorities.

## QueuePresent latency experiments (fixed DLSS-G 2x)

Use Test-DualGPU.ps1 -Executable <path> -QueueLatency Base -Preview to
inspect settings. Remove -Preview to launch. Repeat with Depth, Watch,
Split, Admission, Margin and All. A PowerShell array such as Watch,Split
selects a subset. Each run sets all five switches explicitly and keeps
QueuePresent, receiver COPY, FIFO, ViT Reuse, model A, three passes and
100% working scale (NODIX_NR_FULL_SCALE=1), with Edit Cache off.

| Switch (NODIX_QP_ prefix) | Experiment |
| --- | --- |
| DEPTH | Pace unfinished pairs by age and fence completion. Keep the occupancy gate at saturation. |
| WATCH | Read the decision on the completion thread with a presenter fallback. |
| SPLIT | Submit NGX and decision copy before the final image work. Extra allocator submission may cost time. |
| ADMISSION | Defer game credit through the gate or briefly throttle a saturated non-waitable producer. |
| MARGIN | Advance both output deadlines by up to 2.5 ms depending on jitter. |

Compare equal steady-state windows. Check [QP] cachedAtEntry, watcher,
imagePending and decisionMs per 120 accepted interpolations against
real/generated counts, denials, overruns, gate and return waits, and
source-to-present latency. A shorter decision wait alone can hide a
longer producer stall. The image fence still guards the presentation draw.

## QueuePresent stability profiles

Use Test-DualGPU.ps1 -Executable <path> -QueueStability Base -Preview.
Remove -Preview to launch. QueueStability pins QueueLatency Split with
QueuePresent, FIFO, ViT Reuse, Receiver COPY and model A at 3 passes/100%.
The default DLL behavior still leaves the experiments off. Run Base,
Persistent, TwoPairs, AsyncShow, Guard, Telemetry and All separately.
PowerShell arrays such as Persistent,TwoPairs also work.

| Profile | Environment variable | Behavior |
| --- | --- | --- |
| Persistent | NODIX_QP_PERSISTENT | At the pending limit retire the oldest show fence before selecting the next pair, keeping eligible 2x work queued. |
| TwoPairs | NODIX_QP_TWO_PAIRS | Permit a second outstanding pair on the same DXGI queue. Hold both slots through their individual show marks. |
| AsyncShow | NODIX_QP_ASYNC_SHOW | Queue the final real draw on eligible fallback pairs, retain the inputs and recheck outstanding work during idle waits. |
| Guard | NODIX_QP_GUARD | Before transfer, wait when only one real or slot remains. Share a 32 ms deadline with the normal producer gate. |
| Telemetry | NODIX_QP_TELEMETRY | Trace pair selection, slow decisions, allocator reuse, draw and retirement waits. Sample both timelines after 32 ms of show wait. |

For [QP-fence] rows compare computeDone with compute and showDone with show.
A delayed CPU event with both marks complete differs from incomplete GPU work.
Measure stalls across the entire run including warmup, and compare 10-second
windows with the same scene. Keep output and real counts, latency, gate time,
replaced, expired and noReal separate. Persistent may move a wait to retirement;
Guard can move it to the producer. Telemetry itself has CPU cost.

## DXGI and cadence experiments

Use Test-DualGPU.ps1 -Executable <path> -QueueDisplay Base -Preview.
Remove -Preview to launch. Every QueueDisplay profile selects Split, TwoPairs,
QueuePresent, FIFO, ViT Reuse, Receiver COPY, model A and 3 passes at 100%.
Run Base, Waitable, Credit, Expiry, Recovery, Diagnostics and All separately.
Use an array such as Credit,Recovery to isolate a subset.

| Profile | NODIX_QP_ suffix | Behavior |
| --- | --- | --- |
| Waitable | WAITABLE | Request a waitable DXGI surface, set latency 1 and check credit at presentation. |
| Credit | CREDIT | Request the same surface and check before writing the backbuffer. Alone uses latency 2. With Waitable uses latency 1. |
| Expiry | ADAPTIVE_EXPIRY | Allow up to 4 ms extra for a slightly late synthetic with one ready successor and queue space. |
| Recovery | RECOVERY | Recover from a delayed output by shortening the next gaps gradually. Reset across long gaps. |
| Diagnostics | DIAGNOSTICS | Add queue markers, timed buffer acquisition and Present, and log synthetic expiration. |

Check [QP-display] for the actual latency HRESULT and handle=1. A creation
failure retries the ordinary swapchain. A skipped synthetic keeps its credit
until Present. On a long wait compare probeDone with prior and dependency.
Below prior, earlier work is outstanding. Between the marks the producer
dependency has not retired. At or above dependency, check the draw completion
and Present calls. Diagnostic signals add work, so measure separately.

### QueuePipeline reset experiments

Use Test-DualGPU.ps1 -Executable <path-to-exe> -QueuePipeline Base -Preview
to inspect the environment. Remove -Preview to launch. Run each profile in
a fresh process. All use QueuePresent, Split, TwoPairs, FIFO, Receiver COPY,
ViT Reuse, interval 1 and model A with three full-resolution passes.
Base disables all five experiments. All enables all five. For a subset
supply an array such as -QueuePipeline History,Collect in PowerShell.

| Profile | Environment switch | Behavior |
| --- | --- | --- |
| History | NODIX_QP_ASYNC_HISTORY | Rotate established native NR banks on a cut while still resetting NGX history. |
| Collect | NODIX_QP_SELECTIVE_COLLECT | Retire just the current FG bank on eligible native 2x resets. Keep the boundary real-only. |
| Recycle | NODIX_QP_RECYCLE | Search completed allocators including two overflow slots before waiting on the oldest mark. |
| Depth | NODIX_QP_ADAPTIVE_DEPTH | Try one pending pair after 30 steady GPU-busy samples. Back off on starvation or losses. |
| FastPace | NODIX_QP_FAST_PACE | Keep the learned delay through a cut and avoid learning the hitch for six queued pairs. Advance scheduled output by up to 2 ms toward an internal 87 ms target. |

All switches default off. Compare the same cut and steady scene separately.
Look for [QP] reset, recycle, depth and recovery messages. A profile that
never hits its eligibility conditions cannot establish a performance gain.
Report real and interpolated counts separately, excluding startup and exit.
The internal delay excludes screen scanout and input sampling.

### NR resolution comparison (receiver only)

Launch each profile in a new process with Test-DualGPU.ps1 and the same
-Executable argument. Use -Preview to inspect the configuration without launching.

* -NrScale Native uses 100/100/100, with the new path off.
* -NrScale Balanced uses 100/90/90 with all five switches. X and Y are
  both 90 for the refinements so the comparison keeps the aspect ratio.
* -NrScale Custom -NrOptions PerPass,Async,Depth,Cache -Pass2 90 -Pass3 90
  uses uniform scaling without separate axis overrides.
* -NrScale Custom -NrOptions PerPass,Axes,Async -Pass2 95 -Pass3 90 -Pass2Y 100 -Pass3Y 100
  preserves vertical resolution and exercises two different refinement sizes.

The profiles select QueuePipeline Base (Split + TwoPairs, QueuePresent,
Receiver COPY, FIFO, model A x3, ViT Reuse, no skipped edits). The first
pass stays full size. Output resolution and FG working size are unchanged.

| Option | NODIX_NR_ suffix | Effect |
| --- | --- | --- |
| PerPass | PER_PASS | Independent PASS2 and PASS3 percentages (25-100). |
| Axes | ASYMMETRIC | Use PASS2_Y and PASS3_Y vertically. Without PerPass, PASS2 controls both horizontal scales. |
| Async | SCALED_ASYNC | Retain asynchronous bank rotation for reduced passes and chain equal sizes before a single resolve. |
| Depth | DEPTH_RESOLVE | Attenuate residuals near discontinuities on compatible R16/R32 float guides. |
| Cache | PROFILE_CACHE | Retain two refinement profiles instead of one across resolution changes. Retire after the receiver fence. |

Select PerPass or Axes to exercise the reduced path. Change one other flag at
a time relative to that control. Cache hits require a return to an earlier
resolution in the same process. Additional NGX handles and textures cost VRAM.
The three native handles remain available for fallback. Check [NR-scale] for
actual dimensions, fused mode, depth guard, and counts of accepted scaled,
native and partial frames. Verify [ViT] and timing logs too. Per-pass stamps
cover NGX evaluations only. Compare end-to-end latency and full GPU times
including downsampling and resolve. Measure the same scene after warm-up.
Custom also supports -Pass1 90 -Pass2 80 -Pass3 80 with -NrOptions PerPass,Async,Depth,Cache. NODIX_NR_PASS1 defaults to 100. Reduced first passes resolve back onto the full-size anchor before the two refinements.

## Dual GPU presentation experiments

Open **Super Motion (NODIX MFG) Settings** and expand **NODIX Dual GPU - NR & presentation**.
Leave DLSS 5 enabled. Set passes here overrides the launcher for count and
scale. Changes take effect automatically at a frame boundary. Save Settings persists the
selection. Advanced experiments still require a restart. At 3440x1440 the
100/70/70 preset uses 3440x1440 then 2408x1008 twice. See Gameplay below.

Keep SR/RR and rendering on the 4090, NR/FG and presentation on the 5080.
Use Receiver COPY, FIFO, Split, TwoPairs and fixed 2x. Run a baseline with all
five boxes cleared, then one per run, then all together. Keep the same scene.
The [NodixDual] startup log reports the selected switches. The reported menu
scales apply only when menu=true. Set a corresponding environment variable
to 0 or 1 to override that box for one run.

| Switch | Environment variable | Behaviour |
| --- | --- | --- |
| Adaptive Gate | NODIX_ADAPTIVE_GATE | Shorten repeated admission timeouts at nominal depth, restoring the normal budget on backlog. |
| Deferred Present | NODIX_DEFERRED_PRESENT | Reuse the deferred game fence path with Low Latency enabled. Measure how often submission hides the wait. |
| Early Retirement | NODIX_EARLY_RETIREMENT | Recheck completed show fences between phases and when idle. |
| Async FG Decision | NODIX_ASYNC_DECISION | Let the event watcher read the split decision, falling back to the original fence check. |
| Transfer Overlap | NODIX_TRANSFER_OVERLAP | Queue guide download and decode ahead of colour submission on the Receiver COPY path. |

Leave legacy NODIX_ADAPTIVE_PRESENT and NODIX_QP_WATCH off for baseline comparisons.

## Dual GPU capture and PCIe experiments

Keep the installed INI and the 100/70/70 launcher. In the Super Motion settings
open NODIX Dual GPU, then 4090 capture and PCIe. Save and restart. Leave
Transfer Overlap enabled. The five new switches default to off.

| Test | Menu / environment variable | Scope |
|---|---|---|
| Direct | Direct Guide Capture / NODIX_DIRECT_GUIDE_CAPTURE | Read the owned R16G16 motion snapshot directly in the encoder. Keep ValidNow copies. A denied SRV falls back to the original encoder. |
| Fused | Fused Guide Pack / NODIX_FUSED_GUIDE_PACK | Write Z16 and MV24 to non-overlapping ranges in one dispatch. Works with staged or direct motion. |
| Early | Early Guide Export / NODIX_EARLY_GUIDE_EXPORT | Enable the existing queue submission tap. Match ticket and both owned resources. Fall back at Present on a miss. |
| Chunks | Chunked Color Transfer / NODIX_CHUNKED_COLOR | Two independent shared buffers. Receiver COPY can fetch the head while sender COPY exports the tail. |
| Schedule | PCIe Scheduling / NODIX_PCIE_SCHEDULING | A GPU credit holds the next guide upload only if the previous colour has not reached receiver memory. No wait on the current pair. |

Use Test-DualGPU.ps1 -Executable <path> -PcieProfile Base -Preview to inspect
the baseline. Replace Base with Direct, Fused, Early, Chunks, Schedule or All.
Remove -Preview and supply the game arguments to run. Leave Set passes here
off for the scripted runs. All seven use Receiver COPY, Transfer Overlap, FIFO,
Split, TwoPairs, ViT Reuse and model A at 100/70/70.

NODIX_PROFILE_COPY=1 enables diagnostic timing in those runs. Match the
[NodixDual] plane counters to confirm actual hits. Zero creditWaits means no
backpressure was necessary. During plane transport, timeline COPY measures
colour export only, including both stripes. The separate plane ms report measures
guide packing, guide export, colour export, both fetches and decode. An unavailable
timestamp reads -1. PreDLSS is elapsed time from the end of the prior producer
submission to the next matched DLSS start, including idle time. Do not add
overlapping spans or treat them as guaranteed savings.

## Pre-DLSS experiments

Use Test-DualGPU.ps1 -Executable <path> -InputProfile Base -Preview. Replace
Base with Paired, Selective, Barriers, Adaptive, Slots or All. The script keeps
Transfer Overlap, Receiver COPY and 100/70/70 and clears the previous five PCIe
experiments. Keep menu scale overrides disabled when using the scripted profiles.
The five new options are off by default. Save and restart for INI/menu changes.

| [NodixDual] key | One-run override | Effect |
|---|---|---|
| PairedCapture | NODIX_PAIRED_CAPTURE | One compute dispatch during ValidNow for matching full-size R16G16 motion and R32G8X24 depth. Writes private R16G16 and R16_FLOAT snapshots. Check paired captures. |
| SelectiveCopy | NODIX_SELECTIVE_COPY | Copy depth plane 0 only on the ordinary depth path. Paired capture already skips stencil, so this applies to fallback frames in All. |
| BatchBarriers | NODIX_BATCH_BARRIERS | Combine independent transitions around receiver decode and optional paired capture. |
| AdaptivePcie | NODIX_ADAPTIVE_PCIE | Retired colour COPY timestamps drive stripe selection every 12 samples with 1.35/1.05 ms hysteresis. Missing timestamps leave unsplit copy. |
| IndependentSlots | NODIX_INDEPENDENT_SLOTS | Add a fourth guide export on demand. Retire after sender and receiver copies, preserving the consumer's private history. |

NODIX_PROFILE_COPY=1 enables queue instrumentation. DIRECT intervals require a
single complete evaluation between neighbouring export markers. Read only
fence-completed data. beforeInputsInclIdle and afterEvalInclIdle include gaps
in GPU work. capture covers FG input setup. preparation ends at the upscaler
timer. eval includes its timer commands. These intervals are elapsed GPU
timestamps, not shader occupancy or input-to-display latency. Missing or
ambiguous samples are counted separately. lastTrackedPSO is a process-local
identifier when the extended state hook is active, zero otherwise. It does
not label individual draws. Compare all profiles with the same tracing settings.

## Guide history and NR pass experiments

These are NODIX implementations inspired by the motion ring, chain and lifetime
policies in https://github.com/ghostinthecamera/GITC-Uplift . They require
neither ReShade nor Uplift. No older motion vector is substituted for a missing
one. The render adapter keeps SR/RR and the receiver keeps NR/FG.

Use Test-DualGPU.ps1 -Executable <path> -GitcProfile Base -Preview and select
Base, Ring, Group, Scratch, Timeline, States or All. Remove -Preview to launch.
Use the same INI, scene and warmup for each profile. The script disables the
two previous experiment groups and retains Transfer Overlap, Receiver COPY,
model A and three 100/70/70 passes. Keep UseMenu=false for scripted runs.
For manual runs use the five checkboxes under Guide ring and NR passes or
the following [NodixDual] keys. Restart after changing them.

| Profile | INI key | Environment override | What to verify |
|---|---|---|---|
| Ring | GitcMotionRing | NODIX_GITC_MOTION_RING | Guide exports and relay history start at 4 each. Each grows separately to 8 on pressure. GPU allocations are lazy. Check guideSlots, historySlots and slotStalls. No change to the presenter target. |
| Group | GitcGroupPasses | NODIX_GITC_GROUP_PASSES | Equal-size refinements share one resize and resolve, even without async scaling. Where already fused, save eight shared NGX setters. Both feature calls still run. Check grouped and partialFrames. |
| Scratch | GitcReuseScratch | NODIX_GITC_REUSE_SCRATCH | Share the private full-size ping-pong scratch on the ordered NR queue. Parameters, timers and outputs remain banked. savedBytes excludes alignment. |
| Timeline | GitcLastReader | NODIX_GITC_LAST_READER | Drop source references after pack completion and ticket matching. Reuse the export only after upload and receiver download. Check inputReleases and reusedBeforeConsume. |
| States | GitcStateBatch | NODIX_GITC_STATE_BATCH | Group independent SRV-to-UAV restores after resolve or a failed refinement. Check barrierCallsSaved. No assumption about state surviving NGX. |

Zero activations can mean a path was already fast enough or ineligible. Compare
real intervals, presentation latency, peak memory and output quality as well as
the stage counters. A larger history may increase memory and in-flight work.

## Direct Darner launch

Launch Darner normally with the DLL and OptiScaler.ini in native. DualGPU
Enabled=true reads NodixStartup Play.* once at startup. NodixDiagnostics
Enabled=true selects Debug.* overrides for that launch and remains enabled
until changed back. Explicit environment overrides take precedence for tests.
Check [StartupINI] in engine.log. Restart to apply startup changes.
The optional CMD launchers remain compatible with the older DLL.

## Play profile

Place both CMDs beside darner.exe. Jugar-NODIX.cmd runs model A, receiver COPY,
Transfer Overlap and States. The INI selects 3 passes and LocalSr=2. The
ordinary launcher disables frame CSV, phase probes and extra GPU timing.
Diagnostico-NODIX.cmd enables extra GPU, NGX and queue diagnostics for one run.

Read %LOCALAPPDATA%\MFG SUPER MOTION\Engine\engine.log. [Play] summarizes
successful presents every 5 seconds, including real and generated counts,
source-to-Present timing (not input-to-screen), integer millisecond P95
buckets capped at 256, real frame gaps over 40 ms and sequence jumps.
[Opti] includes events since the engine opened. Earlier loader messages
remain in native\OptiScaler.log. Session output rolls at about 16 MiB,
keeping one previous segment. A bounded queue skips messages when busy
and reports droppedLines. A crash can lose the last buffered messages.
No log can diagnose every failure. Extra probes have a measurable cost.

## Experimental pre-SR colour on the receiver

In the 5080 after NR selector choose Pre-SR input + local SR (experimental)
and wait for the live readout. Save Settings persists LocalSr=3. LocalSr=2 remains the
67% residual control. The passes slider still applies. Test with three passes,
model A, Upscaler FG input, Receiver COPY and guide planes enabled.

The producer copies the active colour subrectangle at UpscaleStart before
DLSS evaluates. It runs the game's original RR/SR unchanged. The extra
footprint travels alongside the final image on the same copy fence. The
receiver uses the input dimensions, the same frame's guide planes and
jitter for local SR. Floating HDR colour is mapped to SDR for NR. The
receiver adds a bounded, depth-guarded neural difference to the final
RR frame before FG. This is approximate, especially around UI, highlights,
occlusions and fine detail. It increases PCIe bytes per frame.

Check [PreSR] producer, relay and matched=1, then [LocalSR] mode=3.
Missing or mismatched input uses the existing 67% mode 2 when possible.
Without usable guides or NGX the normal NR fallback applies. No stale
pre-SR frame should be reused. Compare real FPS and presentation latency
against mode 2 in the same scene.

## Experimental receiver DLSS SR

In Super Motion > NODIX Dual GPU - NR & presentation, enable DLSS 5,
choose **3 passes at 67% + local SR**, select the receiver mode and check the live readout. Save Settings persists the choice. The existing 100/70/70
and All 100% buttons turn off receiver SR. Manual sizes are retained while
the receiver override is active.

With UseMenu=true, LocalSr=0 uses the original resolve. LocalSr=1 runs a
separate SuperSampling handle on the receiver after all NR passes.
LocalSr=2 adds a depth-guarded residual from the original full-size image,
bounded to 0.06 per SDR channel. Both override per-pass sizing and the FG
height cap with 67% on both axes, rounded to even dimensions. The game
still runs SR/RR on the producer. The receiver reconstructs before FG.
The original depth and motion resources remain available for FG.

Look for [LocalSR] create and evaluated lines with the receiver LUID and
dimensions. Missing guides or an NGX refusal use the normal reduced NR
resolve. Use Refresh / retry to retry after a refusal. A second temporal upscale
of reconstructed pixels can soften motion or cause ghosting. This mode
uses the serialized small NR path, so measure latency as well as FPS.

## Gameplay NR controls

Open Dual GPU and enable Control NR passes here. Choose one to six passes.
The renderer receives the whole profile automatically. Slider edits are
coalesced for 150 ms during a drag and published on release. The live panel
reports the last NR evaluation, including accepted pass count, dimensions
and percentage of output width and height. Save Settings persists the profile.
Resource changes wait for the receiver fence. FG remains configured. A change
that creates new NGX handles can hitch. The Live numbers show actual working
sizes for accepted evaluations, including a fallback. Save Settings writes
the profile to [NodixDual]. UseMenu=false preserves launcher pass controls.

- Resolution=0 uses Pass1 through Pass6 (25 to 100 percent of each axis).
- Resolution=1 keeps the manual first pass and matches later passes to the
  render dimensions observed at a successful DLSS SR or DLSSD evaluation.
- Resolution=2 matches all passes to those dimensions. The single pass uses
  the regular NR scaler. With multiple passes, independent sizing needs model
  A, native depth and motion and Edit Cache disabled. Without these the
  regular NR path remains available. Pass timing covers at most four passes.
- SR matching latches an even working size for the output. Use Refresh / retry to
  resample dynamic resolution. Only dimensions are shared. The receiver
  still gets the reconstructed colour image. No extra DLSS SR evaluation
  or pre-SR colour transfer is performed.
- Look=0 bypasses the extra shader. Look=1 adapts the RenoDX luminance
  ratio, hue and colour controls for SDR. Look=2 uses GITC change fields
  and an edge-aware neighbourhood. Both compose before interpolation.
  Exposure, the native NR split view and fine adjustments are session-only.
  For native HDR10 input, both reconstruct edits on the PQ-decoded scene
  in linear BT.709 with FP16 storage before encoding BT.2020 PQ for FG.
  The neural model still uses an SDR proxy. The live panel reports the
  active path. If dimensions differ or FP16 allocation fails, it retains
  proxy composition. No ReShade is required.
- In Dual GPU select GITC or RenoDX to access the comparison controls.
  Raw NR on left takes one optional copy before local SR and grading.
  Measure input vs output samples 4096 matched texels per accepted pass
  every 30 frames in frequent mode. The readback waits for a completed fence without blocking.
  Mean absolute RGB and maximum absolute channel differences are percentages
  of the model code range, not HDR luminance or a quality score. See [NR-delta].
  Select Off and uncheck measurement after debugging. Both default off.
- NR parameter overrides, GITC band controls and HDR protections are live,
  session-only settings. Reset live controls restores the neutral adjustments.
- GitcStateBatch=true batches transitions. TransferOverlap=true preserves
  overlap. The other four GITC experiments default to off. Explicit launcher
  overrides still win for experiment switches.

### Dual GPU / receiver Look

Use Mine for saved settings. Built-in NR defaults temporarily bypasses the custom pass controls, photographic finish, exposure and custom shaping. It keeps resolution, model, SR, sharpness and presentation unchanged. Use Original | Processed in native HDR to compare against the original 4090 frame.

Custom pass settings require menu control. Follow Pass 1 inherits network controls and photographic intensity, independently of size. Photorealistic uses its own intensity rows. Skin follows structure copies the structure slider. Style A/B/C does not change the network model. The skin-tone protection and lighting controls are a local colour approximation, without the extra character evaluation from Uplift.

Custom result shaping takes precedence over photographic defaults. Edit strength is a multiplier on the change, independent of NGX intensity. Setting it to zero does not disable local SR, lens effects or sharpening. Preview raw passes separately. The status reports sent controls and accepted pass count, not proof of a visual change or full FP8 execution.

Save Settings persists [GITC] ReceiverLook. Slots v2 include this data. Loading v1 restores legacy controls and resets custom shaping. Preview states are session only.

For runtime validation keep a fixed scene, compare Mine and Built-in, toggle Follow on pass 2, vary one intensity at a time, compare raw passes against the 4090 original, then check the signed edits and guards on shadow and highlight detail. Repeat at native and reduced resolution. Save, reload a slot and restart to confirm persistence. Check [NR-pass] and the sampled differences separately.
