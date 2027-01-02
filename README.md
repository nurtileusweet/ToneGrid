<p align="center">
  <img src="assets/icon/tonegrid_logo.png" alt="ToneGrid Studio Logo" width="96" />
</p>

<h1 align="center">ToneGrid Studio</h1>

<p align="center">
  Real-time C++20 Guitar Pedal &amp; Vacuum Tube SPICE Circuit Simulator, Interactive Schematic Editor, 4-Slot Pedalboard Chain, NAM/IR Rig, and 1590B/1590BB Stripboard &amp; Breadboard Constructor.
</p>

<p align="center">
  <a href="https://github.com/nurtileusweet/ToneGrid/releases"><strong>Download Latest Windows Release (.zip / .exe)</strong></a>
</p>

---

## Features

- **Real-Time Nonlinear SPICE Solver (`core_dsp`)**
  - Modified Nodal Analysis (MNA) with L-stable BDF2 integration, Shockley diodes (`1N4148`, `1N34A`, `LED`, `1N4001`), Ebers-Moll BJTs, Shichman-Hodges JFETs, Op-Amp macromodels (`TL072`, `JRC4558`, `NE5532`, `LM741`, `LM308`), and `LM386` power amp.
  - **Physical Vacuum Tube Triode Emulation** — Norman Koren model (`12AX7`, `12AU7`, `12AT7`, `6N2P`) with authentic grid-conduction compression, supporting both `250V B+` tube amp preamps and `12V` starved-plate boosters.
  - Exact Schur-Complement reduction (`A_LL^-1` precompute + stack-resident small-matrix solver + diagonal-scaled KCL residual early-exit) and scoped `FTZ/DAZ` denormal protection.
  - Automatic 2× Polyphase IIR Half-Band oversampling for alias-free high-gain distortion.
  - Enforced zero heap allocations (`EIGEN_RUNTIME_NO_MALLOC` + `operator new` trap) and zero mutex locks in the real-time audio callback.
- **Interactive Schematic Editor (`Design` Tab)**
  - Opens directly into a readable IEEE schematic with **Graph Paper** and **Dark Blueprint** modes and automatic left-to-right signal-flow arrangement (`IN → stages → OUT`).
  - Full CAD controls: click, `Shift+Click`, marquee box-selection, `Ctrl+A`, multi-component drag, `R` rotate, `Del` delete, `Ctrl+C`/`Ctrl+V`/`Ctrl+D` copy/paste/duplicate, orthogonal `Wire` tool, and **64-step global `Ctrl+Z` / `Ctrl+Y` Undo/Redo**.
  - Context menus on **Right-Click**: quick **Change Value / Model**, in-place **Replace with Template** (splices a new block while preserving `IN`/`OUT` wiring), **Insert Template / Add Part Here**, and pin quick-tie to `GND / VCC / IN / OUT`.
- **11 Reusable Circuit Building-Block Templates**
  - Drag-and-drop or 1-click `+ Add to Sheet` from the `Templates` tab:
    - `Input & Anti-Pop`, `Low-Cut (Tight HPF)`, `High-Cut (LPF)`
    - `Marshall 3-Band Tone (FMV)`, `Big Muff Tilt Tone`
    - `TS Soft Clipper`, `Hard Diode Clipper`, `Phase Inverter (180°)`
    - `Fuse & Polarity Guard`, `9V→18V / 5V Rail`, `12AX7 Tube Stage`
- **Realistic Breadboard & Enclosure-Ready Stripboard (`core_layout` + `app_ui`)**
  - **Breadboard:** authentic physical DIP-8 IC footprints straddling the center trench (pins `1–4` / `8–5`) and `1–2–3` straight-row footprints for potentiometers, BJTs, JFETs, and tubes.
  - **Stripboard (1590B / 1590BB):** real 4×4 DIP-8 IC sockets with track cuts right underneath, single-chip dual op-amp pinouts (`TL072` pins `1–8`), and 2D vertical column-stacking auto-router with live millimeter dimensions (`Fits 1590B` / `Fits 1590BB`).
  - Collision-avoided component labels (`IDs` / `Vals` toggle + auto-expand on zoom), high-contrast terminal pills, EIA 4-band resistor colors, DIP-8 pin tooltips, DRC validator, and grouped BOM CSV export.
- **v2.0.0 Analog Lab, DIY Build Suite & WebAssembly Preview**
  - **Virtual Probe (`Lab` Tab):** real-time lock-free DC bias voltmeter, Vpp & clipping indicator, live 256-sample node oscilloscope, and voltage heatmap toggle.
  - **Continuity Probe & 7-Step DIY Build Guide:** click any stripboard/breadboard hole to trace its entire electrical net with a synthesized multimeter continuity beep, plus 7 structured soldering stages (`Track Cuts → Jumpers → IC Sockets → Resistors → Capacitors → Diodes/Transistors → Pots & Off-Board`).
  - **Live Mod Lab + Mod A/B Snapshots:** step R/C values along real E12/E24 series or swap clipping diodes (`1N4148`, `1N914`, `1N34A Ge`, `BAT41`, `Red/Green LED`) live, with 1-click Mod A/B switching and automatic **Solder Diff** list.
  - **Live Circuit Analyzer:** background SPICE sweep for **Bode Plot (Magnitude + Phase)**, **Transfer Curve (`V_in → V_out`)**, and **Harmonic Spectrum (H1–H5, THD%, Even/Odd ratio)**.
  - **AI Tone Matcher:** background discrete coordinate-descent optimizer over real E12/E24 parts & diodes to match a target reference tone.
  - **Dying Battery (Voltage Sag) & Monte Carlo Tolerances:** real-time `4.0V–18.0V` supply & `0–250 Ω` internal battery sag + seeded `±1/5/10/20%` component tolerance simulation.
  - **Pre-Chain Dry DI Mini-Looper:** 16-second lock-free dry guitar looper before the SPICE chain for hands-free knob & mod tweaking.
  - **1:1 Print Suite + Embedded QR Codes + Smart BOM + Enclosure Designer:** IEEE vector schematic SVG, Stripboard Top & Mirrored Copper Cut-Guide SVGs, `1590B / 1590BB / 125B` Enclosure Designer with mechanical clearance check & 1:1 Decal SVG, scannable Version-2 QR codes, and Smart BOM with E12 substitutions & Tayda / Mouser / DigiKey / Chip & Dip CSV export.
  - **Windows Installer (`packaging/ToneGrid.iss`) & WebAssembly Preview (`web_demo/`):** Inno Setup 6 installer with `.psim` file association + Emscripten / WebAudio browser demo.
- **Preset Studio & Sharing**
  - **New Blank Preset** (with `9V`, `12V`, `18V`, `250V Tube B+` rail selection), **Save Current Preset to Library** (`%APPDATA%\ToneGrid\presets\`), **Import / Export** (`.psim` v2 & `.json`), and **Copy / Paste Preset JSON** via clipboard.
- **4-Slot Serial SPICE Pedalboard Chain + Studio Noise Gate**
  - Chain up to 4 SPICE circuits in series (`Slot 1 → Slot 2 → Slot 3 → Slot 4 → NAM → IR → Noise Gate`) with lock-free hot-swapping, per-slot smooth bypass, automatic inter-stage level attenuation, and an end-of-chain hysteresis Noise Gate.
- **Neural Amp Modeler (NAM), Built-in Cabinet IRs, Tuner, WAV Recorder & A/B Tools (`v1.4.0`)**
  - Built-in `NeuralAmpModelerCore` with `-18 dBFS` loudness calibration, 64-tap Blackman-Harris Windowed-Sinc IR resampling + **4 built-in royalty-free Cabinet IRs** (`4x12 British V30`, `2x12 American Open-Back`, `1x12 Studio Combo`, `4x10 Bass Punch`) with sample-rate-invariant L2 normalization.
  - **Built-in Chromatic Guitar Tuner** (lock-free YIN pitch detector with cent-needle meter), **24-bit WAV Rig Recorder & Exporter**, **A/B Auto-Level Matching (±12 dB)**, live callback **CPU % / Peak % / XRUN & RT latency** telemetry, and **USB Audio Hot-Plug (`WM_DEVICECHANGE`)** + automatic WASAPI Shared/DirectSound/WinMM fallback.
  - Zero-malloc 5-band real-time FFT A/B comparison, and cancellable Gemini (`x-goog-api-key`) / OpenAI circuit debugger & image-to-schematic importer.
- **1:1 Printable DIY Exports & Desktop Polish (`v1.3.0`–`v1.4.0`)**
  - **1:1 Physical Millimeter SVG Print Exports:** Stripboard Component Side, **Mirrored Copper Side Track-Cut Guide** (exact `2.54 mm` pitch), **`1590B` / `1590BB` Enclosure Drill Templates** (with pot/footswitch/jack hole diameters and `50 mm` calibration ruler), and Vector Schematic SVG.
  - Standalone static MSVC CRT (`/MT`) binary — runs on clean Windows 10/11 without VC++ Redistributable DLLs.
  - Per-Monitor v2 HiDPI (`WM_DPICHANGED`) dynamic font & UI scaling, OS Drag & Drop (`.psim`, `.json`, `.nam`, `.wav`, schematic images), `%APPDATA%\ToneGrid` user presets & persistent settings (with Windows DPAPI encrypted API keys), unsaved-changes exit guard + crash autosave recovery, and rotating logs + crash minidumps in `%LOCALAPPDATA%\ToneGrid\logs`.

## Built-in Circuit Presets (26)

**Vacuum Tube Circuits**
- `tube_12ax7_jcm800_preamp.json` — Marshall JCM800 12AX7 Dual-Triode Preamp (250V B+)
- `tube_12au7_valvecaster_12v.json` — 12AU7 Valvecaster Low-Voltage Tube Boost (12V)

**General Guitar Gadgets Classics**
- `ggg_mxr_distortion_plus.json` — MXR Distortion+ (`LM741` + 1N34A Ge)
- `ggg_dod_250_overdrive.json` — DOD Overdrive Preamp 250 (`LM741` + 1N4148)
- `ggg_mxr_micro_amp.json` — MXR Micro Amp Clean Boost (`TL072`)
- `ggg_fuzz_face_si.json` — Dallas Arbiter Fuzz Face (Silicon NPN)
- `ggg_big_muff_pi.json` — Electro-Harmonix Big Muff Pi (4-BJT + Scoop Tone)
- `ggg_rangemaster_treble_booster.json` — Dallas Rangemaster Treble Booster
- `ggg_klon_centaur_od.json` — Klon Centaur Overdrive (`TL072` + 1N34A Ge)
- `ggg_boss_ds1_distortion.json` — Boss DS-1 Distortion
- `ggg_electra_distortion.json` — Electra Distortion (Asymmetric Si/LED)
- `ggg_bazz_fuss.json` — Bazz Fuss Minimalist Fuzz

**Classic Pedals, Amps & Test Circuits**
- `tube_screamer.json` — Ibanez TS808 Overdrive
- `proco_rat_lm308.json` — ProCo Rat Distortion (`LM308`)
- `jcm800_guvnor_lm386.json` — Marshall JCM800 All-in-One (1× `TL072` Guv'nor Preamp + 1× `LM386P` Power Amp)
- `jcm800_preamp_only.json` — Marshall JCM800 Preamp Board 1 (1× `TL072`, 18V)
- `jcm800_lm386_power_amp.json` — Marshall JCM800 Power Amp Board 2 (1× `LM386P`, 12V)
- `ruby_lm386_amp.json` — Ruby LM386 Mini Amp
- `lpb1_bjt_booster.json` / `jfet_booster.json` — BJT & JFET Boosters
- `clipper_silicon_1n4148.json` / `clipper_germanium_1n34a.json` / `clipper_led.json` / `rc_clipper.json` — Diode Clippers
- `rc_tone_filter.json` / `rc_tone_stack.json` — Passive RC & Tone Stack

## Architecture

```text
ToneGrid/
├── core_dsp/      # Pure C++20 DSP & SPICE MNA engine (zero UI/OS dependencies, WASM-ready)
├── core_layout/   # Breadboard/Stripboard models, 2D auto-router, DRC validator, .psim v2 I/O
├── app_ui/        # Windows desktop UI (Win32 + DirectX 11 + Dear ImGui + miniaudio WASAPI)
├── assets/        # 26 built-in SPICE circuits, DIP-8 IC database, icons
└── examples/      # Sample .psim v2 full project files (schematic + layout)
```

## System Requirements

- **OS:** Windows 10 (version 1809+) or Windows 11 (x64) — zero external runtime DLLs required (`/MT` static build)
- **GPU:** Any DirectX 11 compatible GPU (with automatic WARP software fallback)
- **Audio:** Any WASAPI compatible audio interface or onboard soundcard (44.1 / 48 / 88.2 / 96 kHz)

## `.psim` v2 Project Format

ToneGrid `.psim` files are human-readable UTF-8 JSON documents combining:
- `meta`: circuit name, author, date, `supply_voltage` (`9.0`, `12.0`, `18.0`, `250.0`), `input_net` (`"in"`), `output_net` (`"out"`).
- `components`: parts (`R`, `C`, `Pot`, `Diode`, `OpAmp`, `BJT`, `JFET`, `Triode`) with engineering values (`"4.7k"`, `"47nF"`, `"100uF"`), device models (`TL072`, `LM308`, `LM386`, `1N4148`, `1N34A`, `LED`, `2N5088`, `J201`, `12AX7`), and pin-to-net bindings (`"0"` = ground, `"vcc"` = DC supply).
- `layout`: optional saved Breadboard or Stripboard (`1590B`/`1590BB`) coordinates, track cuts, and jumpers.

## Building on Windows (MSVC + CMake)

### Prerequisites
- Windows 10/11
- Visual Studio 2022 (C++20 / Desktop development with C++)
- CMake 3.25+ and Ninja

> Dependencies (`Eigen`, `NeuralAmpModelerCore`, `FFTConvolver`, `Dear ImGui`, `miniaudio`) are fetched automatically via CMake `FetchContent` if not present in `third_party/`.

### Build & Run Tests

```powershell
# From "x64 Native Tools Command Prompt for VS 2022"
cmake --preset windows-release
cmake --build --preset windows-release
ctest --test-dir build/release --output-on-failure
```

The compiled binary will be at `build/release/app_ui/ToneGrid.exe`.

## License

MIT License — see [LICENSE](LICENSE). Third-party open-source attributions are documented in [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
