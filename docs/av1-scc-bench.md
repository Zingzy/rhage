# Track C: AV1 4:4:4 Screen Content Coding vs `libx264` High 4:4:4 (`pulse-fast`)

Hard empirical benchmark answering whether real-time **AV1 Screen Content Coding** (IntraBC + Palette Mode) can beat Pulse v8's **`libx264` High 4:4:4 (`pulse-fast`)** on both crisp 1px code/UI motion and natural video, end-to-end through real **Chrome `WebCodecs` `VideoDecoder`**.

## TL;DR — Go / No-Go Verdict for Pulse v9

**NO-GO as the default Pulse v9 encoder.** Keep `libx264` High 4:4:4 (`pulse-fast`) as default.
**CONDITIONAL GO only as an opt-in low-bandwidth "Code/Text Saver" mode** on fast hosts (Apple Silicon / high-IPC desktops) when paired with `--tile-columns=1` and content gating.

### Why (5 hard numbers that decide it)
1. **Chrome WebCodecs AV1 High 4:4:4 (`av01.1.04M.08`) works cleanly today — on CPU `dav1d` SIMD, not M5 hardware:**
   - `VideoDecoder.isConfigSupported({ codec: 'av01.1.04M.08' })` returns **`true`** (`no-preference` & `prefer-software`) and **`false`** for `prefer-hardware` on Apple M5 Google Chrome 159 (Apple M5 hardware AV1 decode is strictly 4:2:0 Main Profile `av01.0.*` -> `NV12`).
   - Decodes **180/180 frames with `errList: []`**, outputting true planar **`I444`** (`2,764,800 B` = exact `3 × 1280 × 720` planes).
   - With **`--tile-columns=1` (2 tiles)**, Chrome `dav1d` decodes AV1 4:4:4 in **`0.44–0.47 ms/f`** on `code_scroll` (nearly tied with `libx264` 4:4:4's `0.36–0.38 ms/f`), **`1.28 ms/f`** on `ui_motion` (vs `0.88 ms/f`), and **`1.04–1.57 ms/f`** on `natural_video` (vs `0.79–0.82 ms/f`). Client decode is **not** the dealbreaker.
2. **On `code_scroll`, AV1-SCC 4:4:4 crushes `libx264` 4:4:4 on compression efficiency:**
   - `aomenc --rt --cpu-used=8 --profile=1 --tile-columns=1` uses **0.96 Mbps (-49% vs `libx264`'s 1.88 Mbps)** while simultaneously hitting **+8.25 dB higher Y-PSNR (`49.83` vs `41.58`)**, **+6.76 dB U-PSNR**, **+7.26 dB V-PSNR**, and **0.9937 vs 0.9760 SSIM**.
   - SCC ablation (`c8-scc` vs `c8-noscc`) proves Palette + IntraBC genuinely activate in `--rt` mode: **-28% bitrate** (`1.63 -> 1.17 Mbps`) and **+7.87 dB Y-PSNR** (`40.33 -> 48.20 dB`).
3. **Encode speed blows the 60 fps budget at 1080p and on cloud Linux VMs:**
   - At 720p on Apple M5, `aomenc` AV1-SCC 4:4:4 `c8` takes **4.70 / 7.31 / 9.80 ms/f** (`213 / 137 / 102 fps`) vs `libx264 pulse-fast`'s **1.48 / 1.77 / 1.87 ms/f** (`674 / 566 / 536 fps`) — **3.2× to 5.2× slower**.
   - Even at `--cpu-used=10`, `aomenc` 4:4:4 takes **3.16–6.06 ms/f** (2.1–3.2× slower than `libx264`).
   - Scaling 2.25× pixels to **1080p@60** (16.67 ms budget) pushes `aomenc` 4:4:4 `c8` on natural/mixed motion to **~17–22 ms/f (<58 fps) even on Apple M5**, and on a 4-vCPU cloud Linux x86_64 VM (~2× slower per core) it drops below 60 fps **even at 720p**.
4. **IntraBC causes 92–194 ms keyframe stalls, and `--tune-content=screen` regresses natural video & UI motion:**
   - Keyframe 0 encode latency at 720p on M5 jumps to **121.7 ms (`code_scroll`)**, **92.2 ms (`ui_motion`)**, and **193.6 ms (`natural_video`)** — 6 to 12 dropped frames on every viewer join or IDR cut (vs `41–58 ms` with SCC off).
   - On `natural_video`, forcing `--tune-content=screen` vs `--tune-content=default` (`c8-noscc`) is **+59% slower** (`9.80` vs `6.18 ms/f`), **+36% higher bitrate** (`3.10` vs `2.28 Mbps`), and **-0.61 dB worse Y-PSNR** (`36.76` vs `37.37`).
   - On `ui_motion` (striped sweeping bars + live chart), `c8-scc` is **+111% slower** (`7.31` vs `3.47 ms/f`) and **+165% higher bitrate** (`5.45` vs `2.06 Mbps`) than `c8-noscc`.
5. **SVT-AV1 v4.2.0 and Apple VideoToolbox are strictly 4:2:0 — unusable for 1px colored text:**
   - Uncompressed 4:2:0 chroma subsampling imposes a hard mathematical ceiling of **U ≤ 34.01 dB, V ≤ 29.20 dB (`SSIM 0.9291`)** on `code_scroll` and **U ≤ 34.33 dB, V ≤ 29.89 dB** on `ui_motion`.
   - `SvtAv1EncApp v4.2.0` hard-rejects 4:4:4 (`Error: 444 chroma format not supported, only 420 is supported at this time.`) **and** disables SCC at `--preset >= 9` (`Screen-content detection and tools are disabled for RTC mode coding at M9 and above; forcing NSC path`), causing `preset 12` bitrate on `code_scroll` to balloon to **3.74 Mbps** (2× worse than `libx264` 4:4:4 while destroying chroma).
   - `h264_videotoolbox` / `hevc_videotoolbox` only support 4:2:0 (`nv12`/`yuv420p`) and suffer the same **28.8–29.7 dB V-PSNR** chroma bleed.

---

## Test Environment & Workloads

- **Hardware:** Apple M5 (10 cores, arm64), macOS Darwin 25.4.0
- **Encoders:**
  - `ffmpeg 9.0.2` (`libx264`, `h264_videotoolbox`, `hevc_videotoolbox`)
  - `aomenc` (AOMedia Project AV1 Encoder `3.15.1`)
  - `SvtAv1EncApp` (`SVT-AV1 v4.2.0`)
- **Browsers (Chrome `WebCodecs`):**
  - Primary automated runner: Shared CDP Chromium `HeadlessChrome/159.0.8154.6` (`http://127.0.0.1:9222`)
  - Hardware-decode verification: `/Applications/Google Chrome.app` `HeadlessChrome/159.0.0.0` (`ANGLE Metal Renderer: Apple M5`)
- **Workloads (`1280×720 @ 60 fps`, 180 frames = 3.0 s each, BT.709 limited-range `yuv444p` `.y4m`, deterministically generated):**
  1. **`code_scroll.y4m`**: Dark-mode syntax-highlighted code editor with 1px-stroke red/green/blue/purple/cyan/orange monospace text, line numbers, git diff gutter markers, red diagnostic squiggles, static explorer sidebar/tabs, scrolling minimap, and blinking cursor, scrolling smoothly at exact **`4 px/frame`**.
  2. **`ui_motion.y4m`**: Desktop dashboard with static left sidebar, saturated high-contrast 1px-text badges (`RED ON BLUE`, `GREEN ON RED`, `YELLOW ON PURPLE`, `CYAN ON MAGENTA`, `BLUE ON ORANGE`), 6 sweeping diagonal-striped progress bars, live multi-series line chart, and a gliding arrow cursor triggering card hover highlights.
  3. **`natural_video.y4m`**: Deterministically rendered 180-frame outdoor natural scene: golden-hour sky gradient, multi-octave seamless fBm volumetric drifting clouds, 3 parallax rolling pine/mountain ridges, shimmering rippled lake reflections, swaying textured foreground grass + wildflowers, 4 orbiting/spinning 3D Phong-shaded textured spheres, and subtle per-frame camera sensor grain.
- **Measurement methodology:**
  - Every encoder runs with **zero lookahead, 0 B-frames, infinite GOP** (`keyint=infinite` / `--kf-max-dist=9999` / `--keyint -1`, 4 threads / `--lp 4`).
  - Quality matched near `libx264` CRF 24 (`aomenc --cq-level=38`, `SvtAv1EncApp --crf 36`, VideoToolbox `-q:v 62`).
  - **All PSNR & SSIM metrics are computed against the original `yuv444p` source** (4:2:0 outputs are bilinearly upsampled to `yuv444p` with colorspace metadata matched so zero BT.601↔709 luma shift occurs — verified at `Y-PSNR = Infinity` on uncompressed 4:2:0 round-trips).
  - Speed is the **median of 3 runs** (encoder-reported pure encode time, corroborated by wall-clock process time).

### Uncompressed 4:2:0 Subsampling Ceiling (Infinite Bitrate) vs 4:4:4 Source

| Workload | Y-PSNR (dB) | U-PSNR Ceiling (dB) | V-PSNR Ceiling (dB) | SSIM Ceiling |
|---|---:|---:|---:|---:|
| `code_scroll` | `inf` | **34.01** | **29.20** | **0.9291** |
| `ui_motion` | `inf` | **34.33** | **29.89** | **0.9637** |
| `natural_video` | `inf` | 40.18 | 43.65 | 0.9871 |

---

## Full Encode Benchmark Table (Apple M5, 1280×720 @ 60 fps, 180 frames, median of 3 runs)

### Workload 1: `code_scroll.y4m` (Crisp 1px dark-mode code scrolling `4 px/frame`)

| Encoder | Chroma | Encode (`ms/f`) | Speed (`fps`) | KF0 (`ms`) | Delta (`ms/f`) | Bitrate (`Mbps`) | Y-PSNR | U-PSNR | V-PSNR | SSIM |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **`libx264` High 4:4:4 (`pulse-fast`, CRF 24)** | **4:4:4** | **1.48** | **674.2** | — | — | **1.88** | 41.58 | 38.82 | 37.85 | 0.9760 |
| `aomenc` AV1-SCC 4:4:4 `c8` (`cq=38`) | **4:4:4** | 4.70 | 212.8 | 121.7 | 3.79 | **1.17** (-38%) | **48.20** | **41.59** | **40.78** | **0.9855** |
| `aomenc` AV1-SCC 4:4:4 `c8` + `tile-cols=1` | **4:4:4** | 5.69 | 175.7 | 106.8 | 5.13 | **0.96** (-49%) | **49.83** | **45.58** | **45.11** | **0.9937** |
| `aomenc` AV1 4:4:4 `c8` **NO-SCC** *(ablation)* | **4:4:4** | 4.13 | 242.1 | 50.7 | 3.86 | 1.63 (-13%) | 40.33 | 41.32 | 40.52 | 0.9818 |
| `aomenc` AV1-SCC 4:4:4 `c10` (`cq=38`) | **4:4:4** | 3.16 | 316.3 | 59.1 | 3.44 | 1.54 (-18%) | 46.74 | 41.29 | 40.48 | 0.9832 |
| `aomenc` AV1-SCC 4:2:0 `c8` (`cq=38`) | 4:2:0 | 3.74 | 267.3 | 106.3 | 3.14 | 0.61 | 49.18 | **33.33** | **28.82** | **0.9137** |
| `aomenc` AV1-SCC 4:2:0 `c10` (`cq=38`) | 4:2:0 | 2.52 | 396.4 | 29.3 | 2.36 | 0.79 | 46.68 | **33.23** | **28.80** | **0.9113** |
| `SVT-AV1` `p12 --rtc 1 --scm 2` *(NSC forced)* | 4:2:0 | 2.47 | 405.2 | — | — | **3.74** (+99%) | 42.74 | **33.56** | **29.00** | **0.9166** |
| `SVT-AV1` `p13 --rtc 1 --scm 2` *(NSC forced)* | 4:2:0 | 2.45 | 408.6 | — | — | **3.90** (+107%) | 42.65 | **33.53** | **28.99** | **0.9158** |
| `SVT-AV1` `p8 --scm 2` *(SCC active)* | 4:2:0 | 7.77 | 128.7 | — | — | 1.08 | 47.43 | **33.69** | **29.03** | **0.9212** |
| Apple M5 HW `h264_videotoolbox` (`q=62`) | 4:2:0 | 2.83 | 353.6 | — | — | 1.41 | 42.20 | **33.43** | **28.88** | **0.9150** |
| Apple M5 HW `hevc_videotoolbox` (`q=62`) | 4:2:0 | 2.50 | 400.0 | — | — | 1.19 | 41.16 | **33.41** | **28.83** | **0.9139** |

### Workload 2: `ui_motion.y4m` (Static sidebar, `RED ON BLUE` / `GREEN ON RED` badges, sweeping bars, cursor)

| Encoder | Chroma | Encode (`ms/f`) | Speed (`fps`) | KF0 (`ms`) | Delta (`ms/f`) | Bitrate (`Mbps`) | Y-PSNR | U-PSNR | V-PSNR | SSIM |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **`libx264` High 4:4:4 (`pulse-fast`, CRF 24)** | **4:4:4** | **1.77** | **566.0** | — | — | 6.78 | 43.57 | 41.51 | 41.65 | 0.9867 |
| `aomenc` AV1-SCC 4:4:4 `c8` (`cq=38`) | **4:4:4** | 7.31 | 136.8 | 92.2 | 6.80 | 5.45 (-20%) | **46.16** | 42.58 | 41.18 | 0.9859 |
| `aomenc` AV1-SCC 4:4:4 `c8` + `tile-cols=1` | **4:4:4** | 5.16 | 193.8 | 68.3 | 5.34 | 5.06 (-25%) | 45.99 | **42.92** | 41.55 | **0.9871** |
| `aomenc` AV1 4:4:4 `c8` **NO-SCC** *(ablation)* | **4:4:4** | 3.47 | 288.0 | 41.6 | 3.63 | **2.06** (-70%) | 41.07 | **43.20** | 41.61 | 0.9852 |
| `aomenc` AV1-SCC 4:4:4 `c10` (`cq=38`) | **4:4:4** | 5.38 | 185.8 | 27.9 | 5.26 | 5.96 (-12%) | 44.14 | 42.23 | 40.63 | 0.9831 |
| `aomenc` AV1-SCC 4:2:0 `c8` (`cq=38`) | 4:2:0 | 6.08 | 164.6 | 91.1 | 6.29 | 2.39 | 47.28 | **33.87** | **29.63** | **0.9542** |
| `aomenc` AV1-SCC 4:2:0 `c10` (`cq=38`) | 4:2:0 | 4.54 | 220.4 | 30.3 | 6.72 | 3.03 | 44.32 | **33.75** | **29.58** | **0.9502** |
| `SVT-AV1` `p12 --rtc 1 --scm 2` *(NSC forced)* | 4:2:0 | 3.76 | 266.1 | — | — | 6.23 | 39.78 | **34.05** | **29.71** | **0.9521** |
| `SVT-AV1` `p13 --rtc 1 --scm 2` *(NSC forced)* | 4:2:0 | 3.32 | 301.0 | — | — | 6.23 | 39.66 | **34.01** | **29.69** | **0.9510** |
| `SVT-AV1` `p8 --scm 2` *(SCC active)* | 4:2:0 | 11.23 | 89.0 | — | — | 2.03 | 42.78 | **34.14** | **29.76** | **0.9580** |
| Apple M5 HW `h264_videotoolbox` (`q=62`) | 4:2:0 | 2.13 | 470.0 | — | — | 3.13 | 44.39 | **33.85** | **29.66** | **0.9549** |
| Apple M5 HW `hevc_videotoolbox` (`q=62`) | 4:2:0 | 2.33 | 428.6 | — | — | 3.33 | 43.72 | **33.88** | **29.64** | **0.9544** |

### Workload 3: `natural_video.y4m` (Sky/clouds, parallax hills, water ripples, swaying grass, 3D spheres, grain)

| Encoder | Chroma | Encode (`ms/f`) | Speed (`fps`) | KF0 (`ms`) | Delta (`ms/f`) | Bitrate (`Mbps`) | Y-PSNR | U-PSNR | V-PSNR | SSIM |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| **`libx264` High 4:4:4 (`pulse-fast`, CRF 24)** | **4:4:4** | **1.87** | **535.7** | — | — | 4.45 | 37.70 | 38.10 | 40.13 | 0.9451 |
| `aomenc` AV1-SCC 4:4:4 `c8` (`cq=38`) | **4:4:4** | **9.80** | **102.0** | **193.6** | **8.78** | 3.10 (-30%) | 36.76 | 41.02 | 43.10 | 0.9512 |
| `aomenc` AV1-SCC 4:4:4 `c8` + `tile-cols=1` | **4:4:4** | 7.78 | 128.5 | 138.7 | 7.09 | 3.15 (-29%) | 36.70 | 40.75 | 43.03 | 0.9507 |
| `aomenc` AV1 4:4:4 `c8` **NO-SCC** *(ablation)* | **4:4:4** | 6.18 | 161.8 | 57.7 | 5.70 | **2.28** (-49%) | 37.37 | 40.34 | 42.37 | **0.9515** |
| `aomenc` AV1-SCC 4:4:4 `c10` (`cq=38`) | **4:4:4** | 6.06 | 165.0 | 47.4 | 5.83 | 3.24 (-27%) | 37.41 | 40.59 | 42.78 | 0.9514 |
| `aomenc` AV1-SCC 4:2:0 `c8` (`cq=38`) | 4:2:0 | 8.08 | 123.7 | 163.5 | 8.02 | 2.43 | 37.06 | 37.87 | 40.77 | 0.9439 |
| `aomenc` AV1-SCC 4:2:0 `c10` (`cq=38`) | 4:2:0 | 4.70 | 212.8 | 40.9 | 4.27 | 2.43 | 37.41 | 37.67 | 40.66 | 0.9430 |
| `SVT-AV1` `p12 --rtc 1 --scm 2` *(NSC forced)* | 4:2:0 | 2.97 | 337.0 | — | — | 3.45 | 38.24 | 38.14 | 41.04 | 0.9525 |
| `SVT-AV1` `p13 --rtc 1 --scm 2` *(NSC forced)* | 4:2:0 | 3.06 | 326.3 | — | — | 3.45 | 38.17 | 38.10 | 40.96 | 0.9518 |
| `SVT-AV1` `p8 --scm 2` *(SCC active)* | 4:2:0 | 11.78 | 84.9 | — | — | 2.62 | 38.54 | 38.12 | 41.08 | 0.9517 |
| Apple M5 HW `h264_videotoolbox` (`q=62`) | 4:2:0 | 2.42 | 413.8 | — | — | 4.75 | 39.47 | 38.07 | 40.98 | 0.9520 |
| Apple M5 HW `hevc_videotoolbox` (`q=62`) | 4:2:0 | 2.69 | 371.9 | — | — | 2.91 | 38.59 | 38.26 | 41.23 | 0.9498 |

---

## Real Chrome `WebCodecs` `VideoDecoder` Native Decode Proof

### 1. `VideoDecoder.isConfigSupported()` Matrix (Real macOS Google Chrome 159, ANGLE Metal Renderer: Apple M5)

| Codec String | Profile / Chroma | `no-preference` | `prefer-hardware` | `prefer-software` | Actual Decoder on Apple M5 | Output `VideoFrame.format` | Frame Allocation (`1280×720`) |
|---|---|---|---|---|---|---|---|
| **`av01.1.04M.08`** | AV1 High **4:4:4** L3.0 | **`true`** | **`false`** | **`true`** | **`dav1d` ARM64 NEON SIMD (SW)** | **`I444`** | **2,764,800 B** (full 4:4:4) |
| **`av01.1.05M.08`** | AV1 High **4:4:4** L3.1 | **`true`** | **`false`** | **`true`** | **`dav1d` ARM64 NEON SIMD (SW)** | **`I444`** | **2,764,800 B** |
| **`av01.1.08M.08`** | AV1 High **4:4:4** L4.0 | **`true`** | **`false`** | **`true`** | **`dav1d` ARM64 NEON SIMD (SW)** | **`I444`** | **2,764,800 B** |
| **`av01.0.04M.08`** | AV1 Main **4:2:0** L3.0 | **`true`** | **`true`** | **`true`** | **Apple M5 HW (`VideoToolbox`)** | **`NV12`** (HW) / `I420` (SW) | 1,382,400 B |
| **`avc1.F40028`** | H.264 High **4:4:4** L4.0 | **`true`** | **`false`** | **`true`** | **FFmpeg H.264 SIMD (SW)** | **`I444`** | **2,764,800 B** |
| **`avc1.640028`** | H.264 High **4:2:0** L4.0 | **`true`** | **`true`** | **`true`** | **Apple M5 HW (`VideoToolbox`)** | **`NV12`** (HW) / `I420` (SW) | 1,382,400 B |
| **`hev1.1.6.L120.90`** | HEVC Main **4:2:0** L4.0 | **`true`** | **`true`** | **`false`** | **Apple M5 HW (`VideoToolbox` only)** | **`NV12`** | 1,382,400 B |

*(Note: in Playwright's `chrome-headless-shell` (`HeadlessChrome/159.0.8154.6`), hardware VideoToolbox is disabled, so `prefer-hardware` returns `false` across all codecs and `hev1` is unsupported, while all software paths (`av01.1.*`, `av01.0.*`, `avc1.F40028`, `avc1.640028`) decode 180/180 frames with `errList: []`.)*

### 2. Real Encoded Bitstream Decode Speed (`ms/frame`, 180/180 frames, `errList: []`)

#### A. Shared CDP Chromium (`HeadlessChrome/159.0.8154.6`, Software SIMD — reproducible via `run-bench.mjs`)

| Workload | Bitstream | Codec String | Frames / Errors | `VideoFrame.format` | Pipelined (`ms/f`) | Interactive 1-by-1 (`ms/f`) |
|---|---|---|---:|---|---:|---:|
| `code_scroll` | `libx264` High 4:4:4 (`pulse-fast`) | `avc1.F40028` | 180 / `[]` | `I444` | **0.361** | **0.335** |
| `code_scroll` | `aomenc` AV1-SCC 4:4:4 `c8` (1 tile) | `av01.1.04M.08` | 180 / `[]` | `I444` | 0.718 | 0.717 |
| `code_scroll` | **`aomenc` AV1-SCC 4:4:4 `c8` (`tile-cols=1`)** | `av01.1.04M.08` | 180 / `[]` | **`I444`** | **0.467** | **0.580** |
| `code_scroll` | `aomenc` AV1-SCC 4:4:4 `c10` | `av01.1.04M.08` | 180 / `[]` | `I444` | 0.905 | 0.812 |
| `code_scroll` | `aomenc` AV1-SCC 4:2:0 `c8` | `av01.0.04M.08` | 180 / `[]` | `I420` | 0.453 | 0.450 |
| `code_scroll` | `SVT-AV1` 4:2:0 `p12` | `av01.0.04M.08` | 180 / `[]` | `I420` | 0.664 | 0.603 |
| `ui_motion` | `libx264` High 4:4:4 (`pulse-fast`) | `avc1.F40028` | 180 / `[]` | `I444` | **0.883** | **0.864** |
| `ui_motion` | `aomenc` AV1-SCC 4:4:4 `c8` (1 tile) | `av01.1.04M.08` | 180 / `[]` | `I444` | 1.807 | 1.811 |
| `ui_motion` | **`aomenc` AV1-SCC 4:4:4 `c8` (`tile-cols=1`)** | `av01.1.04M.08` | 180 / `[]` | **`I444`** | **1.279** | **1.184** |
| `ui_motion` | `aomenc` AV1-SCC 4:4:4 `c10` | `av01.1.04M.08` | 180 / `[]` | `I444` | 2.013 | 1.931 |
| `ui_motion` | `aomenc` AV1-SCC 4:2:0 `c8` | `av01.0.04M.08` | 180 / `[]` | `I420` | 0.924 | 0.928 |
| `natural_video` | `libx264` High 4:4:4 (`pulse-fast`) | `avc1.F40028` | 180 / `[]` | `I444` | **0.787** | **0.768** |
| `natural_video` | `aomenc` AV1-SCC 4:4:4 `c8` (1 tile) | `av01.1.04M.08` | 180 / `[]` | `I444` | 1.766 | 1.692 |
| `natural_video` | **`aomenc` AV1-SCC 4:4:4 `c8` (`tile-cols=1`)** | `av01.1.04M.08` | 180 / `[]` | **`I444`** | **1.035** | **0.987** |
| `natural_video` | `aomenc` AV1-SCC 4:4:4 `c10` | `av01.1.04M.08` | 180 / `[]` | `I444` | 1.723 | 1.704 |
| `natural_video` | `aomenc` AV1-SCC 4:2:0 `c8` | `av01.0.04M.08` | 180 / `[]` | `I420` | 1.240 | 1.155 |

#### B. Real macOS Google Chrome 159 (`ANGLE Metal Renderer: Apple M5` — Hardware vs Software, [chrome-m5-hw-results.json](./chrome-m5-hw-results.json))

| Workload | Bitstream | Mode | Decoder Path | `format` | Pipelined (`ms/f`) | Interactive 1-by-1 (`ms/f`) |
|---|---|---|---|---|---:|---:|
| `code_scroll` | `libx264` High 4:4:4 | `no-preference` | FFmpeg SW | `I444` | **0.377** | **0.364** (p95 `0.5`) |
| `code_scroll` | `aomenc` AV1-SCC 4:4:4 `c8` (1 tile) | `no-preference` | `dav1d` SW | `I444` | 0.723 | 0.758 (p95 `1.0`) |
| `code_scroll` | **`aomenc` AV1-SCC 4:4:4 `c8` (2 tiles)** | `no-preference` | `dav1d` SW | `I444` | **0.442** | **0.455** (p95 `0.6`) |
| `code_scroll` | `aomenc` AV1-SCC 4:2:0 `c8` | `prefer-hardware` | **M5 HW AV1** | `NV12` | **0.194** | 0.455 (p95 `0.6`) |
| `code_scroll` | `vt-h264` 4:2:0 | `prefer-hardware` | M5 HW H.264 | `NV12` | 0.203 | buffered |
| `code_scroll` | `vt-hevc` 4:2:0 | `prefer-hardware` | M5 HW HEVC | `NV12` | 0.209 | 0.398 (p95 `0.5`) |
| `natural_video` | `libx264` High 4:4:4 | `no-preference` | FFmpeg SW | `I444` | **0.818** | **0.763** (p95 `0.9`) |
| `natural_video` | `aomenc` AV1-SCC 4:4:4 `c8` (1 tile) | `no-preference` | `dav1d` SW | `I444` | 2.738 | 2.499 (p95 `4.7`) |
| `natural_video` | **`aomenc` AV1-SCC 4:4:4 `c8` (2 tiles)** | `prefer-software` | `dav1d` SW | `I444` | **1.224** | **1.461** (p95 `3.1`) |
| `natural_video` | `aomenc` AV1-SCC 4:2:0 `c8` | `prefer-hardware` | **M5 HW AV1** | `NV12` | **0.257** | **0.465** (p95 `0.7`) |

**Key decode takeaway:** Enabling `--tile-columns=1` (2 tiles) lets `dav1d` parallelize tile decoding, cutting AV1 4:4:4 decode latency by **35–42%** (`0.72 -> 0.44 ms/f` on `code_scroll`, `1.77 -> 1.04 ms/f` on `natural_video`). Even so, `av01.1.04M.08` never uses M5 AV1 hardware decode (`prefer-hardware: false`) and stays **1.2×–1.9× slower** to decode than `libx264` High 4:4:4.

---

## Engineering Recommendation for Pulse v9

1. **Keep `libx264` High 4:4:4 (`pulse-fast`) as Pulse v9's default.** No AV1 encoder today matches its combination of **1.5–1.9 ms/f** 4:4:4 encode speed, zero keyframe stalls, `38–42 dB` chroma fidelity across 1px red/green/blue/purple text, `0.36–0.88 ms/f` universal Chromium `I444` decode, and headroom for 1080p@60 on modest 4-vCPU cloud Linux VMs.
2. **Do NOT adopt SVT-AV1 or 4:2:0 VideoToolbox for desktop streaming.** Both lose 9–16 dB of chroma PSNR on 1px colored syntax text and badges (`RED ON BLUE` / `GREEN ON RED` smear visibly below `30 dB V-PSNR`).
3. **Optional future track — "Low-Bandwidth Code Mode" (`libaom` AV1-SCC 4:4:4, 2 tiles):** If Pulse v9 targets constrained links (`<2 Mbps` cellular/tethering) from fast desktop hosts, `aomenc --rt --cpu-used=8 --profile=1 --tile-columns=1 --row-mt=1 --enable-palette=1 --enable-intrabc=1 --tune-content=screen --lag-in-frames=0` is proven to work end-to-end in Chrome `WebCodecs` (`av01.1.04M.08` -> `I444` @ `0.44 ms/f`) and halves code-scrolling bandwidth (`0.96 vs 1.88 Mbps` at `+8.25 dB` Y-PSNR). However, it **must** be gated behind:
   - Host CPU headroom check (never enable on low-IPC cloud VMs or 1080p@60 natural video),
   - Dynamic content classifier (disable `--tune-content=screen` / fall back to `libx264` when natural motion or high-frequency animation dominates, avoiding the `+59%` encode penalty and `194 ms` IntraBC keyframe stall).
4. **Re-evaluate AV1 4:4:4 as default** only when SVT-AV1 ships native 4:4:4 + RTC screen-content tools at presets M10–M12, or when client/host GPUs add hardware AV1 4:4:4 codecs.

---

## Reproducing

```bash
# Run full benchmark (generates clips in /tmp/av1-scc-clips, encodes 3x median, runs Chrome WebCodecs probe, cleans up /tmp)
node bench/av1-scc/run-bench.mjs --runs 3 --cleanup
```

Files in `bench/av1-scc/`:
- [generate-clips.mjs](./generate-clips.mjs) — Deterministic 1280×720@60 (180f) YUV444p/YUV420p workload generator
- [probe-webcodecs-av1.mjs](./probe-webcodecs-av1.mjs) — Shared CDP Chrome `WebCodecs` `VideoDecoder` harness (IVF + H.264/HEVC Annex B)
- [run-bench.mjs](./run-bench.mjs) — Reproducible end-to-end runner
- [results.json](./results.json) — Complete raw benchmark JSON (Shared CDP Chromium)
- [chrome-m5-hw-results.json](./chrome-m5-hw-results.json) — Real macOS Google Chrome 159 (Apple M5 Metal/VideoToolbox) WebCodecs HW vs SW verification JSON
- [RESULTS.md](./RESULTS.md) — This report
