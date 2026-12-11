# EPR Spectrum Analyzer

A lightweight, dependency-free Windows desktop application for processing continuous-wave EPR (ESR) spectra. It loads a `.dat` file, finds the resonance line and reports its linewidth, amplitude, resonance field and g-factor. Markers can be dragged by mouse when automatic detection struggles with noisy data.

Written in C++ with the native Win32 API and GDI. No Qt, no Python, no extra DLLs.

## Features

- Loads two-column `.dat` files (field, signal); header and text lines are skipped automatically
- Field units: G, mT or T
- Spike removal (median/MAD filter), linear baseline correction, optional moving-average smoothing
- Automatic detection of the line centre and extrema of the first-derivative spectrum
- Results: resonance field H0, peak-to-peak linewidth dHpp, amplitude Ipp, double integral
- g-factor from the microwave frequency: g = 71.44773 * nu[GHz] / B[mT]
- Relative spin-count estimate against a reference sample (optional)
- H0 either from the zero crossing or as the midpoint between the two markers
- Interactive plot: drag markers, mouse-wheel zoom, panning, zoom reset

## Controls

| Action | Result |
|---|---|
| Left button drag on a red marker | Move the extremum point, results update instantly |
| Mouse wheel | Zoom X and Y around the cursor |
| Shift + wheel / Ctrl + wheel | Zoom Y only / X only |
| Right button drag | Pan |
| Double click | Reset zoom |

## Input format

Plain text, field in the first column and signal in the second, separated by spaces, tabs or semicolons. Decimal commas are accepted. Lines that are not numeric are ignored.

## Build

Requirements: Visual Studio 2022 or newer with the "Desktop development with C++" workload.

1. Create a new *Windows Desktop Application* project and replace the source file with `EPR(1.0).cpp`.
2. Set the configuration to **Release | x64**.
3. In project properties set *C/C++ -> Code Generation -> Runtime Library* to **Multi-threaded (/MT)** for a fully standalone executable.
4. Build the solution. The executable appears in `x64\Release`.

Command line alternative (x64 Native Tools Command Prompt):

## How it works

1. Single-point outliers are replaced by the local median when they exceed 6 robust sigma (MAD).
2. A linear baseline is fitted to the first and last 10% of the points and subtracted.
3. A heavily smoothed copy is used only to locate the line: the steepest slope gives the centre, and the extrema on either side give the initial marker positions.
4. dHpp is the field distance between the markers, Ipp the signal difference, H0 the zero crossing between them.
5. The double integral is computed by cumulative trapezoidal integration of the spectrum.

## Limitations

- Designed for a single first-derivative line; for multi-line spectra restrict the field range.
- Smoothing uses a moving average, not a Savitzky-Golay filter.
- Line-shape fitting (Lorentzian / Dysonian) is not implemented yet.

## Roadmap

- Lorentzian and Dysonian line-shape fitting
- Export of results to CSV
- Batch processing of several files

## Author

Maryia, physics student (semiconductor physics).
Contact via LinkedIn or GitHub issues.
