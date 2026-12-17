# SortCodes

Sort programs for the 70Ge NRF experiment. They are built on [CALib](../CALib), which handles reading
the data, calibration, multithreading and writing the histograms. Each program in `src/` defines the
histograms it wants and the per-event tasks that fill them.

| Path | Contents |
|---|---|
| `src/CALibSort.cpp` | Main sort: calibrated singles, clover sum and add-back spectra for every module |
| `config/70Ge.toml` | Experiment description: DAQ modules, detectors, calibration files |
| `Makefile` | Builds every `src/*.cpp` into `bin/` |
| `include/` | Shared headers for the sort codes (currently empty) |

## Building

The programs need ROOT (`root-config` on the `PATH`), Boost.Program_options and CALib.

```bash
cd SortCodes
make                  # builds bin/CALibSort (and any other program in src/)
make debug            # clean rebuild with -g -O0, for gdb
make clean
```

The Makefile builds against `../CALib`. If `libCALib.so` is missing it builds CALib first. It does
**not** rebuild CALib when the CALib sources change: run `make` in `CALib/` yourself, then run `make`
here (the programs relink automatically when `libCALib.so` is newer).

> **Which library is used at run time:** the executable records the path of `../CALib/lib`, but
> `LD_LIBRARY_PATH` takes precedence over it. If `~/.local/lib` is listed there, the installed
> copy (from `make install` in CALib) is the one that runs. After changing CALib, either run
> `make install` in CALib or remove `~/.local/lib/libCALib.so`, so the two copies do not differ.

## Running CALibSort

Run it from the experiment directory (`70Ge_Kowalewski/`), because the paths in the config
(`data/energy_calibration`, ...) are relative to the directory you run it from.

```bash
SortCodes/bin/CALibSort -c SortCodes/config/70Ge.toml -o out.root data/trees/70Ge_run001.CALib.tree.root
```

| Option | Meaning |
|---|---|
| `-c <file>` | Experiment config (TOML), required |
| `-o <file>` | Output ROOT file with the histograms |
| `<inputs...>` / `-i` | Run files (`*.CALib.tree.root`, mvme `*.tree.root`) or listfiles (`*.mvmelst.zip`). Several inputs are summed into one output |
| `-g <file>` | Gain match file (`.cags`), overrides the config |
| `-x <file>` | Crosstalk matrix (`.caxt`), overrides the config. `data/crosstalk_correction/Null_xtk.caxt` effectively turns the correction off |
| `--caldir <dir>` | Energy calibration directory, overrides the config |
| `-t <N>` | Worker threads (default 15) |
| `-n <N>` | Only sort the first N entries (quick tests) |
| `--tree-dir`, `--reconvert`, `--convert-only` | Listfile conversion: where run files go, convert again, or only convert |

`bin/CALibSort -h` prints the full list.

## What CALibSort does

For every event, CALib runs the tasks stage by stage; within a stage, tasks run in the order they
were added:

| Stage | Task | What it does |
|---|---|---|
| kBuild | `BuildChannelHits` (CALib) | Raw data → channel hits with gain-matched, calibrated energy and time |
| kBuild | `FillSinglesSpectra` | Fills `channelADC`, `channelT`, `channelE` and the clover `sumE` |
| kCorrect | `ApplyCrosstalkCorrection` (CALib) | Corrects the crystal energies for crosstalk. Only enabled if a crosstalk matrix is loaded |
| kCompute | `CalcAddbackEnergies` (CALib) | Adds up the crystals of each clover into one add-back hit per clover |
| kFill | `FillAddBack` | Fills `addbackE` |

Because the singles are filled **before** the crosstalk correction, `channelE` and `sumE` are
uncorrected; only `addbackE` sees the correction. This is the same as TylerSort's `cal` mode.

After the sort, `LabelYAxes()` reopens the output file and writes the y-axis bin labels (see below).
This has to happen after the per-thread histograms are merged: ROOT merges labelled axes by label,
not by bin number.

## Output file

There is one directory per module (`clover_cross`, `clover_back`, `cebr_all`, `pos_sig`), each with
the same five TH2D histograms:

| Histogram | x-axis | y-axis |
|---|---|---|
| `channelADC` | Raw ADC value, 0–65536, 1 per bin | Channel on the module (0–15) |
| `channelT` | Hit time, 0–1000 ns, 1 ns bins | Channel on the module (0–15) |
| `channelE` | Calibrated energy, 0–10 MeV, 0.5 keV bins | Channel on the module (0–15) |
| `sumE` | Energy of every crystal hit, no add-back | Clover on the module (0–3) |
| `addbackE` | Add-back energy | Clover on the module (0–3) |

The y-axis bins are labelled `<index>: <name>`, using the names in the config:

- Clover crystals: `4: C3E1` is channel 4, crystal 1 of C3. The crystal number is the position in
  the detector's `channels` list, matching the calibration file names (`C3E1.cal_params.txt`).
- Single-channel detectors: `11: LaBr`, `0: 0D`.
- Clovers (in `sumE` and `addbackE`): `1: C3`. The clover position is its first channel / 4, so
  clovers on channels 0–3, 4–7, 8–11 and 12–15 are positions 0, 1, 2 and 3.
- Bins with no detector keep just their number.

The CeBr detectors and the coaxial 0D detector (`pos_sig` channel 0) are single crystals, so the
`sumE` and `addbackE` histograms of `cebr_all` and `pos_sig` are always empty; their spectra are in
`channelE`. The clover B4 (`pos_sig` channels 4–7) was a bad detector and is left out of the config.
Neither 0D nor the CeBrs has an energy calibration file yet. For a channel without one, CALib uses the
gain-matched ADC value as the "energy", so their `channelE` spectra are not in keV.

The macros in [`../macros/CAAnalysisMacros.cpp`](../macros/CAAnalysisMacros.cpp) read this layout
and look up detectors by these label names. For example:

```cpp
root -l out.root
.L macros/CAAnalysisMacros.cpp
DrawXtkComp("clover_cross", "C3", 1332.5);   // add-back vs. sum vs. crystals of C3
```

## Changing the setup

- **Moving or renaming a detector:** edit `config/70Ge.toml`. The histograms and labels follow the
  config automatically.
- **Adding or renaming a multi-channel detector (a clover):** check the crosstalk mapping first. The
  crosstalk file uses old-style `# Detector N` sections, and CALib assigns section N to the N-th
  multi-channel detector **sorted by name** (B1, B2, B3, B5, C1, C3, C5, C7). A new clover can
  shift every matrix after it: adding B4, for example, would give it section 3 and move B5–C7 one
  section along. CALibSort prints the mapping (`Detector 3 -> B5`) at startup; compare it before
  and after the change.
- **Adding a DAQ module:** add it to the config; CALibSort books a histogram set for every module
  in the config automatically (sized to the module's channel count). Optionally give it a nicer
  histogram title in `kTitles` in `CALibSort.cpp`; otherwise its config name is used.
- **Changing binning:** the constants at the top of `CALibSort.cpp` (`kMaxEnergy`,
  `kEnergyPerBin`, `kMaxTime`, ...).
- **Adding a per-module histogram:** add a handle to `ModuleHistograms`, `Add<TH2D>(...)` it in
  the booking loop in `main()`, and fill it from a task with `event->Fill(gHists[moduleID].handle, x, y)`.
  If its y-axis is per channel or per clover, add its name to the matching list in `LabelYAxes()`.
- **Writing a new sort program:** put a new `.cpp` in `src/`; `make` builds it as `bin/<name>`
  without any change to the Makefile.
