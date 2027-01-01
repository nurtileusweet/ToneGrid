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
  - Exact Schur-Complement reduction for 5–8× faster real-time Newton-Raphson convergence.
  - Automatic 2× Polyphase IIR Half-Band oversampling for alias-free high-gain distortion.
  - Zero heap allocations and zero mutex locks in the real-time audio callback.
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
- **Preset Studio & Sharing**
  - **New Blank Preset** (with `9V`, `12V`, `18V`, `250V Tube B+` rail selection), **Save Current Preset to Library** (`assets/circuits/user/`), **Import / Export** (`.psim` v2 & `.json`), and **Copy / Paste Preset JSON** via clipboard.
- **4-Slot Serial SPICE Pedalboard Chain + Studio Noise Gate**
  - Chain up to 4 SPICE circuits in series (`Slot 1 → Slot 2 → Slot 3 → Slot 4 → NAM → IR → Noise Gate`) with lock-free hot-swapping, per-slot smooth bypass, automatic inter-stage level attenuation, and an end-of-chain hysteresis Noise Gate.
- **Neural Amp Modeler (NAM), Cabinet IR, A/B FFT & AI Tools**
  - Built-in `NeuralAmpModelerCore` with `-18 dBFS` loudness calibration, partitioned FFT IR convolution (`FFTConvolver`) with L2 normalization, 5-band real-time FFT A/B comparison, and optional Gemini/OpenAI circuit debugger & image-to-schematic importer.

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
└── assets/        # 26 built-in SPICE circuits, DIP-8 IC database, icons
```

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

MIT License — see [LICENSE](LICENSE).
