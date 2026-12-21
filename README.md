<p align="center">
  <img src="assets/icon/tonegrid_logo.png" alt="ToneGrid Studio Logo" width="96" />
</p>

<h1 align="center">ToneGrid Studio</h1>

<p align="center">
  Real-time C++20 Guitar Pedal SPICE Circuit Simulator, 4-Slot Pedalboard Chain, NAM/IR Rig, and Stripboard/Breadboard Constructor.
</p>

---

## Features

- **Real-Time Nonlinear SPICE Solver (`core_dsp`)**
  - Modified Nodal Analysis (MNA) with L-stable BDF2 integration, Shockley diodes, Ebers-Moll BJTs, Shichman-Hodges JFETs, Op-Amp macromodels (`TL072`, `JRC4558`, `NE5532`, `LM741`, `LM308`), and `LM386` power amp.
  - Exact Schur-Complement reduction for 5–8× faster real-time Newton-Raphson convergence.
  - Automatic 2× Polyphase IIR Half-Band oversampling for alias-free high-gain distortion.
  - Zero heap allocations and zero mutex locks in the real-time audio callback.
- **4-Slot Serial SPICE Pedalboard Chain + Studio Noise Gate**
  - Chain up to 4 SPICE circuits in series (`Slot 1 → Slot 2 → Slot 3 → Slot 4 → NAM → IR → Noise Gate`) with lock-free hot-swapping, per-slot smooth bypass, automatic inter-stage level staging, and an end-of-chain hysteresis Noise Gate.
- **Neural Amp Modeler (NAM) & Cabinet IR Stack**
  - Built-in `NeuralAmpModelerCore` with automatic `-18 dBFS` loudness calibration and partitioned FFT IR convolution (`FFTConvolver`) with L2 unity-energy normalization.
- **Visual Breadboard & Stripboard Constructor (`core_layout` + `app_ui`)**
  - 3-column dark studio UI (Dear ImGui + DirectX 11 + WASAPI).
  - Drag-and-drop component catalog, EIA 4-band resistor color coding, DIP-8 IC pin tooltips, wire & stripboard track-cut tools, physical Union-Find net extraction, auto-router, DRC validator, and grouped BOM CSV export.
  - `.psim` v2 unified project format (`meta`, `components`, `nets`, `layout`) with live component value editing and instant DSP hot-reload.
- **A/B FFT Analyzer & AI Assistants**
  - Real-time 5-band guitar spectrum comparison (Your Circuit vs. Reference) + optional Gemini/OpenAI circuit debugger & image-to-schematic importer.

## Built-in Circuit Presets

- `tube_screamer.json` — Ibanez TS808 Overdrive
- `proco_rat_lm308.json` — ProCo Rat Distortion (LM308)
- `jcm800_guvnor_lm386.json` — Marshall JCM800 (Guv'nor Preamp + LM386P Power Amp)
- `jcm800_preamp_only.json` — Marshall JCM800 Preamp (18V)
- `ruby_lm386_amp.json` — Ruby LM386 Mini Amp
- `lpb1_bjt_booster.json` / `jfet_booster.json` — BJT & JFET Boosters
- `clipper_silicon_1n4148.json` / `clipper_germanium_1n34a.json` / `clipper_led.json` — Diode Clippers
- `rc_tone_filter.json` / `rc_tone_stack.json` — Passive RC & Tone Stack

## Architecture

```text
ToneGrid/
├── core_dsp/      # Pure C++20 DSP & SPICE MNA engine (zero UI/OS dependencies, WASM-ready)
├── core_layout/   # Breadboard/Stripboard models, auto-router, DRC validator, .psim v2 I/O
├── app_ui/        # Windows desktop UI (Win32 + DirectX 11 + Dear ImGui + miniaudio WASAPI)
└── assets/        # Built-in SPICE circuits, DIP-8 IC database, icons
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
