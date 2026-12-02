# Signal Bench release and maintenance

## Release contents

| Item | Location or version |
| --- | --- |
| Mac app | [Locally signed disk image](Signal%20Bench/Signal%20Bench.dmg) · [SHA-256 manifest](Signal%20Bench/SHA256SUMS.txt). Apple silicon, macOS 27.0 or later. |
| App source | [Signal Bench Xcode project](Signal%20Bench/Signal%20Bench.xcodeproj), scheme **Signal Bench**. The build uses the shared C estimator under Firmware. |
| Firmware | [Images, loading and checksums](../Firmware/README.md). Pico W USB 1.10, optional Pico W microSD 1.11, and Uno R4 Minima 1.6.5 for multiple standalone runs. Earlier compatible firmware still works for USB capture. |
| Data | Format 3 Projects in folders the operator selects. Preserve the entire folder, including project.json, runs, settings, analyses, and any Exports. Open the Project folder to continue work. |

To switch from an older build, stop and save any current run, quit Signal Bench, and open the app from the current disk image. Confirm **3.8.9 (50)** in **About Signal Bench**. Run the checksum from the Devboard E root.

```sh
(cd 'Software/Signal Bench' && shasum -a 256 -c SHA256SUMS.txt)
```

## Signal Bench 3.8.9 build 50

Slow raw USB streams now checkpoint on the same device time schedule as averaged recordings. When an interrupted run reopens, Signal Bench verifies any committed chunks beyond the last manifest checkpoint and reconciles the saved sample count and known gaps. Recovery leaves the original files intact until you explicitly save or continue the run.

## Signal Bench 3.8.8 build 49

Long saved waveform ranges ask for an overview when there is no saved index. Short ranges still show original readings. Saved overviews and resumable scan state now accept the minute and tile counts for supported card recordings up to 24 hours, subject to the existing 24 MiB overview file limit.

## Signal Bench 3.8.7 build 48

Dots at 100% density use every valid reading in views of up to five seconds. Metal draws one point per valid reading into the waveform image. Live exact dots refresh at one frame per second and stay separate from the recording rate.

## Signal Bench 3.8.6 build 47

New app sessions select UNO R4 Minima and prefer a matching USB port. Select Pico W from Device when using that board.

## Signal Bench 3.8.6 build 46

Saved waveform views use the acquisition board recorded in each run. The Uno overview previously used the Pico ADC range and could crash after saving or opening a run when all visible readings exceeded 4,095. The recording format is compatible with earlier Projects. The bundled image includes this fix.

## Signal Bench 3.8.5 build 45

Headless saves duration changes even when a background status request is pending. The app ignores late replies, checks the card identity before formatting, and reads status again after a timeout. Duration fields validate as you type. While formatting, the app shows the current operation in place of storage totals.

Debug and Release builds, the signed app and helper, hosted views, simulated serial requests, and the app regression suites passed. The mounted arm64 disk image and its bundled helper passed strict signature verification. Live USB acquisition and physical standalone card recording still need bench checks on this build.

## Signal Bench 3.8.4 build 44

Batch card import continues when an individual run fails. Verified raw samples remain importable when an Uno journal is unreadable. A torn journal retains the events that pass checksum verification. Headless reports unavailable space explicitly and dismisses the format confirmation if the card or connection changes. Uno firmware 1.5.1 adds an About page and makes the recording countdown cancellable while keeping earlier runs.

Release validation covered the signed arm64 app and helper, hosted Headless and import views, the app regression suites, and Uno builds, SPI simulation and virtual FAT32 recording and import. Physical standalone recording remains unverified for this release.

## Signal Bench 3.8.3 build 43

The importer lists multiple Uno 1.5 runs on a card and verifies selected recordings as it imports them. It retains known UTC start times, flags and the run journal. Headless adds clock sync and keeps card formatting available. USB streaming and legacy Uno and Pico imports keep their existing protocols.

## Signal Bench 3.8.2 build 42

Build 42 added **Headless** for Uno 1.4 card status, duration and formatting, and **Import Run from MicroSD Card** in Run Library for Uno and Pico recordings. Main, Manual, and existing Projects retain their formats and workflows.

The mounted disk image passed architecture, version, checksum and strict signature checks for the app and its MCP helper. The app uses a local ad hoc signature and hardened runtime. The importer passed checks with virtual Uno card files, interrupted data and a sparse 24 hour timeline. These checks establish file compatibility. A physical standalone recording through the OLED, button, SD reader and external supply still needs bench validation.

The connected Uno reported firmware 1.4 and returned valid Headless status over USB. Three short A0 USB runs used the production recorder. Main saved 1,005,568 readings at 100,000 samples/s and 2,501,632 at 250,000. Manual saved 2,502,656 at 250,000 with GPIO status. All three stopped cleanly with zero known loss. These runs verified USB transport and Project readback.

## Signal Bench 3.8.1 source and local build

Build 41 counts saved samples from frame indexes when a selected range crosses a gap. Jobs and grants reject ranges that contain no saved samples. Existing valid job receipts still open. Background noise and pulse analyses reuse results only for matching inputs and approved exclusions. Earlier noise reviews remain readable, with a refresh action for current results.

Continuing an interrupted run releases any cleaning job lease on that run or its control first. Other background jobs pause for recording, and cleaning jobs honor pause and cancellation during their spectrum pass. Project, raw run, recording, and firmware formats retain their existing versions.

Run `sh Tools/test-app.sh studio <output-directory>` to check range review. Pass the historical electronics session as the third argument to verify and replay its original windows. Run `sh Tools/test-app.sh cleaning <output-directory>` to check cleaning, gapped input receipts, noise review history, and MCP scope. Build 41 was delivered as an arm64 ZIP.

## Signal Bench 3.8.0 source and local build

Build 40 adds Clean Project, saved cleaning revisions, processed waveform CSV, a scoped local MCP helper, and multiple waveform images in verified Local AI reviews. The Uno spectrum reader now uses the recorded board when checking FFT inputs. Project and raw run formats retain their existing versions. Build 40 was delivered in the Agents staging area.

Build with `sh Tools/build-app.sh <output-directory>`. The script builds and signs the bundled MCP helper before signing the app. Run `sh Tools/test-app.sh cleaning <output-directory>` for the synthetic cleaning and MCP scope checks. See the [app guide](README.md#clean-selected-runs) for the batch workflow.

## Signal Bench 3.7.11 packaged release

**Maintenance release · November 19, 2026.** Signal Bench 3.7.11, build 39 updates the Xcode 27.2 project settings and moves Run Library selection and rename updates out of SwiftUI view reconciliation. The [app guide](README.md) is the current operator reference. The assembly PDF and [Signal Bench 1.x guide](../Docs/Signal%20Bench%201.x%20Guide.pdf) document the earlier finite capture workflow.

## Prior hardware and release evidence

| Check | Observed result and limits |
| --- | --- |
| Mac release | The prior 3.7.6 canonical source built as arm64 Release. The compressed disk image, extracted app signature, build number, and delivered checksum verified. Native offline regressions and Local AI settings snapshots passed. |
| Uno USB transport | Firmware 1.3 at A0, 100,000 samples/s and 1× saved 6,000,640 samples in each of two approximately 60 second runs, with Device Candidates off and on. Both reconciled cleanly at Stop with zero raw drops and zero ADC errors. The enabled run lacked the last 1,024-reading candidate report. The raw block was intact. |
| Pico USB transport | A short GP26 check on 1.11 saved 202,752 contiguous samples at nominal 100,000 samples/s. Earlier 1.8.3 tests reached 500,000 samples/s for six minutes without raw drops, with significant analog clipping. Those tests establish transport for their respective setups and durations. |
| Pico card import | The importer replayed a synthetic 30 minute file and verified all 180 million ADC words and their timing. The physical card preflight returned an error during the 1.11 check. A physical card write and import remain unverified. |
| Startup delay and refresh | With Uno 1.3, a 30 second test at 100,000 samples/s and 1× ended after 35.075 seconds including the five second delay. It saved 3,006,176 readings with zero drops. The frozen waveform test advanced only on refresh. |
| Local AI | The real local model **qwen/qwen3.5-9b**, with **Reasoning Off**, completed waveform image, Device Candidates and averaging replay requests on a synthetic Uno Project. The model recognized the waveform dip and misread its pulse duration and amplitude. Use the original sample positions and Swift computed results for exact values. |

The supporting release, USB, and model logs are indexed in the ISS workspace under **Agents → Reviews → Signal Bench Startup and Live Refresh** and **Signal Bench Local AI Waveform Evidence**. They identify the exact test fixtures, software versions and earlier hardware evidence.

## Version 3.7.7 verification

The software validation and Uno Nothing replay are recorded under **Agents → Reviews → Signal Bench Live Run Controls**. The release uses the existing firmware.

## Versions 3.7.8 through 3.7.10 verification

The app archive was mounted and its arm64 signature, build number, and checksum verified. Offline tests exercised continuous waveform navigation, real Metal drawing on the test Mac, and flag edits. The Uno writer regression reproduced a 63 ms stall at 250,000 samples/s and verified zero loss with the expanded queue. An 800 ms stall still forced a bounded Stop and preserved the verified prefix. The Uno connected over USB was flashed with the released 1.3 image and reported the correct target and version afterward. These checks establish the specified software and USB behaviors. Physical measurement accuracy remains a separate validation step.

## Version 3.7.11 verification

The Xcode 27.2 Debug and Release builds passed. Hosted SwiftUI checks at 760 and 1,160 points verified recording page transitions, run selection, and the deferred rename request. The playback regression verified seek, pause, speed and gaps with unchanged sample hashes. The mounted disk image passed signature and version checks with hardened runtime and the existing entitlements. The screenshot did not include a runtime backtrace, so the exact original trigger was unconfirmed.

## Maintenance check, November 19, 2026

Signal Bench 3.7.11 build 39 rebuilt for arm64 and passed all eight app regression suites. The checks covered Uno USB frame decoding, prerun analysis, waveform curves, playback, Project and run ZIP archives, the 60 Hz workflow, and synthetic Pico card import. The Pico W USB, Pico W microSD, and Uno R4 Minima targets compiled. The rebuilt Uno 1.3 image matched the released binary byte for byte. Firmware checks also passed on the Mac using native and simulated tests.

The release verifier now works with Python 3.9. The local Uno Project passed all 12,246 file checksums. Use an output directory outside iCloud for a build you plan to reverify later. Finder metadata appeared on the iCloud build copy after signing. Clearing those attributes on the generated app restored strict signature verification. The released disk image passed its recorded checksum. No new flash, live acquisition, or physical card test was part of this pass.

## Operating limits

Start at **100,000 samples/s and 1×** with a known input. Raw data can record while detector calibration is unavailable. A completed run can still contain clipping, ADC errors or loss. Read the coverage and quality indicators before using the waveform. For weak pulses, keep original readings for later analysis. Averaging can attenuate narrow pulses, and a modeled curve cannot restore discarded originals.

**Pulse Matches** and **Device Candidates** are diagnostic. Count rate reporting is disabled and rate_exposure_valid remains zero. A quiet baseline, complete transport, or a fixture match does not establish detector response, calibrated energy or dose. Before relying on unattended or calibrated measurements, validate the intended duration, board, input, rate and averaging using controlled empty-board, dark detector and independently timed fixture runs. For standalone recording, also verify a complete physical card and power bank session followed by import.

## Maintenance

- Back up complete Project folders and retain original ADC records before analysis or space saving. Keep exports with their manifests. Reopen interrupted runs at their verified saved prefix. Continuing writes a new timing segment.
- Run the build and test scripts from the Devboard E root with an explicit output directory. The maintenance pass used Xcode 27.2. Run `python3 Tools/verify-package.py` with Python 3.9 or newer to check release hashes, fabrication contents, the parts basket, PCB models, app assets, and local Markdown links.
- Keep firmware packages and app releases separately versioned. Before promoting a future build, rerun the affected native tests, check the signed artifact and checksum, and document any additional real USB, model or bench evidence.

```sh
sh Tools/build-app.sh "/path/to/build-output"
sh Tools/test-app.sh uno "/path/to/test-output"
sh Tools/test-app.sh prerun "/path/to/test-output"
sh Tools/test-app.sh run-zip "/path/to/test-output"
sh Tools/test-firmware.sh "/path/to/firmware-test-output"
```
