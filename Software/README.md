# Signal Bench

Signal Bench requires Apple silicon and macOS 27.0 or later. The [Xcode project](Signal%20Bench/Signal%20Bench.xcodeproj) builds 3.8.9 (50) with the Signal Bench scheme. The bundled [disk image](Signal%20Bench/Signal%20Bench.dmg) contains the same build. `sh Tools/build-app.sh` builds and locally signs the app and its MCP helper. See [Release and Maintenance](Release%20and%20Maintenance.md) for verification and limits.

1. Create or open a named format 3 Project. Select the connected host in **Device**, then **Connect**. Check the [Pico W wiring](../Pico%20W%20to%20Devboard%20E.1%20Wiring.png) or the USB capture section of the [Uno R4 Minima wiring diagram](../Arduino%20UNO%20R4%20Minima%20Devboard%20and%20microSD%20Wiring.png).
2. For a raw run select **Main**, set the rate and duration, review the storage estimate and start. Use 100,000 samples/s and 1× for the first run. An open ADC input may float and pick up nearby signals.
3. Use **Run Library** to inspect waveform, settings, coverage, exclusions and flags. Live Details shows low and high rails and ADC errors separately. A run can retain valid samples alongside clipping and known gaps. Interrupted recordings reopen to the verified saved prefix and resume into a new segment.
4. **Export** defaults to Full Run ZIP. `Main.md` describes the contents. **Original Binary ZIP** saves the received binary without CSV conversion. Linked dark preruns appear under `calibration/` with their complete samples, timing and frozen settings. Use **Jobs** for progress, cancellation and retry.

**Manual** records live data and allows stopping and output release. **Diagnosis** records one declared probe at a time. Remove power before moving probes. **Calibrated Run** uses a matching profile and a passing 1, 5 or 15 minute dark prerun followed by a separate 5, 15, 30, 60 or 120 minute measurement. The Uno requires local timed fixture validation. If the check fails, inspect its report or select **Record Raw Anyway**. Waveform analysis retains the raw readings and reports Pulse Matches. Count rate reporting is disabled.

## Recording recovery

During USB recording, raw chunks checkpoint about once a second of device time or when the chunk fills, whichever comes first. After an unexpected exit, reopen the Project to see the interrupted run. Signal Bench also checks for chunks that were committed just before the last run manifest update and verifies their original bytes and timing before adding them to the recovered count. Time after the last committed sample is unknown.

## Startup Delay and paused viewing

Set **Startup Delay** in **Project Settings**. New ordinary recordings default to 5 seconds. Set it to 0 to save from the start, or choose up to 30 seconds. During **Settling**, the board samples while Signal Bench skips the ADC readings. The requested recording duration starts after settling. The first saved part of a new run starts at 0 on the waveform. The Startup entry in **Sample timing and coverage** and the ZIP timing table identify the skipped interval.

Calibration checks, bench runs, the guided 60 Hz test, and standalone card capture keep their own timing. The optional Uno Device Candidates feature keeps its device-side quiet reference timing. The delay does not change the hardware or its noise.

Choose **Pause View** to hold the live waveform while the run continues. **Refresh Once** shows the latest samples in the current zoom and live window and keeps the view paused. **Follow Live** resumes automatic updates.

## Change a live duration and manage flags

The recording header shows elapsed, remaining, and target time. Use **+1 min**, **+5 min**, or **Edit Duration…** to change an ordinary USB recording or the measurement after a calibrated prerun. The target is the total logging time, excluding startup settling. Extensions check available Project space and stay within two hours. A target already reached asks you to confirm finishing the recording. Recording Details and the ZIP guide show the original and final targets and when the changes were made.

Choose **Add Flag…** to freeze the latest waveform in a separate editor while recording continues. Click a sample or enter the elapsed time in seconds and choose **Use Time**. **Save** keeps the same view ready for a new flag. **Save and Close Flag** returns to the recording. A flag can be saved with its sample still pending. If the sample never reaches disk, the label and note remain available. Use **Flag Manager…** during a recording or in Run Library to jump to, edit, move, or remove flags. The live chart groups nearby markers at wide zoom.

## Background Quality Summary

Open **Jobs** to see which run is being scanned, the readings checked, and the current stage. Signal Bench saves checkpoints in the selected Project and continues an interrupted scan when you reopen it. An explicit **Pause** stays paused until you choose **Resume**. If the recorded inputs changed, Signal Bench starts the scan again. Starting a recording takes priority over the scan.

Saved noise reviews use the exclusions that were approved when they ran. After an exclusion edit, a Project configured for background noise review prepares a current revision. You can still inspect a previous result for the same saved readings. Choose **Refresh Noise Review** there to recompute its spectrum and proposals before applying them.

## Live waveform and flags

Live View keeps advancing when you pan or zoom. **Jump to Live** clears the offset and **Pause View** freezes the displayed range. In **Display**, choose **Original Dots** to inspect individual readings or use averaged overview dots for wide views. The FPS goal, actual display updates, and skipped preview updates quantify the viewer separately from recording. The sidebar shows Signal Bench CPU, RAM, and Metal waveform time. Flag Manager supports **Previous Flag**, **Next Flag**, and undo for a move or removal. In the live flag editor use **⌘S** to save or **⌘Return** to save and close.

Choose **Dots** at **100% density** and zoom to **five seconds or less** to draw every valid reading with Metal. Live View refreshes that full detail view once per second. In Run Library, zoom or pan to see readings that overlap at a wider scale. Clipping and ADC errors retain their markers.

The Mac writer queue now holds up to 128 frames to absorb brief filesystem stalls. A sustained backlog triggers a controlled Stop and preserves the verified saved prefix. Run Library reports known missing readings separately.

## Sampling rates and averaging

Choose the raw rate and averaging factor directly. The three shortcuts set both controls.

| Profile | UNO R4 Minima | Pico W |
| --- | --- | --- |
| Balanced | 100,000 samples/s, 1× | 100,000 samples/s, 1× |
| Smoothed | 200,000 samples/s, 8× | 500,000 samples/s, 8× |
| Full Detail | 250,000 samples/s, 1× | 500,000 samples/s, 1× |

Uno firmware 1.1 through 1.6.5 accepts 10,000 to 250,000 raw samples/s, including custom requests. The GPT timer can round the configured rate. **Recorded** shows the resulting group rate. Uno firmware 1.0 works at 100,000 and 250,000 at 1×. Signal Bench blocks the old 500,000 Uno setting before recording. Higher factors preserve exact sums and counts of rail hits and ADC errors. At 1× the app retains individual ADC words.

## Uno Device Candidates

With Uno firmware 1.3 or newer, turn on **Device Candidates** at A0, 100,000 samples/s and 1×. Keep the input quiet for the first second so the device can check its reference. The option is off by default. Raw acquisition takes priority and candidate coverage can be skipped under load. In Studio, **Range Review → Compare Selected Range** shows device candidates and Mac Pulse Matches with their coverage and original sample positions. **Fixture Fit → Replay All Six Rates** compares averaging factors using separate independently timed training and held-out fixture runs. Candidate evidence remains diagnostic. Count rate reporting is disabled. On November 18, firmware 1.3 completed one 60 second USB recording with candidates off and one with candidates on. Both saved 6,000,640 consecutive raw readings without a drop. The final block of the enabled run had raw data and no candidate report.

## Manage and import standalone recordings

Connect an Uno with firmware 1.5 or later and open **Headless** to set duration, check free space, or sync the clock. Each recording saves in a separate folder. **Format SD Card…** erases the card after confirmation. Uno firmware 1.4 and 1.4.1 still erase on start.

After the device finishes saving, power off and move the card to the Mac. Open a Project and choose **Run Library → Import Run from MicroSD Card**. Select the mounted card or its copied `SBRUNS` folder. Keep all numbered parts of a Uno run together. Select an interrupted run explicitly to import its verified prefix. The importer copies original readings, flags and the Uno journal. Run Library shows the device start time when available. The card stays untouched. It also supports Pico W 1.11 card recordings. [Firmware and wiring notes](../Firmware/README.md)

## Compare 60 Hz pickup

With a streaming Pico W, open **Diagnosis → 60 Hz Test**, use **Show Wiring** and leave J1 empty and J4 open (LOW). Compare four 20 second recordings, on battery and with the charger connected, at 100,000 and 500,000 samples/s. The app reports the 60 Hz level, clipping and coverage, and retains each raw recording in Run Library. Saved run comparisons also support Uno recordings. Compare raw codes within one board setup, or use voltage units only when the reference is known.

## Play back a saved run

Open a completed or interrupted run from **Run Library** and press **Play** beneath the waveform. The playhead follows the visible time range. Use the slider to seek, change speed from 0.25× to 25×, or return to the start of the range. Zoom for a closer review, or use **Home** to show the entire run. Saving a waveform overview with **Render Waveform** helps when reviewing long recordings. Playback shows the original time axis, including gaps and flags.

## Export several runs together

In **Run Library**, hold **⌘ Command** and click the runs you want. Click **Export ZIP…** under the list, confirm the selected runs, enter an archive name, and choose a destination. Each selected run gets a numbered folder under `Runs/`, with its settings, saved sample CSVs, timing, quality, and any applicable flags, notes, analyses, linked preruns, or curves. Standalone curve runs include the saved curve and a CSV that distinguishes exact from modeled readings.

The root `Main.md` describes the contents. `Runs.json` maps folder names to run IDs and `SHA256SUMS.txt` lists file hashes. Signal Bench reads back and verifies every entry before it publishes the ZIP and reveals it in Finder.

## Export multiple Projects

Choose **File → Export Projects as ZIP…** or use the button on the welcome screen. In the folder picker, hold **⌘ Command** and click each Signal Bench Project folder. Enter an archive name and choose a destination outside the selected folders.

The ZIP includes `Main.md`, a Project index, SHA-256 checksums and each Project in a numbered, named folder. Saved recordings, settings, flags, analyses and prior exports keep their original file formats. Unzip the archive and open any folder under `Projects/` in Signal Bench. The app decodes and verifies every entry before publishing the ZIP. It also verifies Full Run, Original Binary and Curve ZIPs.

## Clean selected runs

In **Run Library**, select recordings and choose **Clean Project**. With no selection, the app uses the current Library filters. Set a maximum unavailable fraction, choose whether to test drift and mains filters, and press **Preview**. The preview shows coverage, excluded readings, filter settling, and measured changes. Use a compatible control recording or the linked dark prerun for comparison. The optional synthetic check exercises the recipe with known pulses and faults.

**Approve Runs** queues only the eligible results. A run with ambiguous disturbances, changed Pulse Matches, or excess unavailable data stays in the preview for review in Studio. Jobs can pause, cancel, and retry. If the inputs changed, prepare a fresh preview. A completed job adds a **Cleaned Revision** under Saved Analyses. Open it to compare with the original and export processed waveform values. **Cleaned CSV** in the standard export picker uses original values with approved run exclusions applied.

Start the LM Studio server outside Signal Bench, then choose and verify a served model in **Settings**. A verified vision model may inspect up to four plots per review. Select **Review with Local AI** in the cleaning sheet to include its findings and suggestions in the preview.

### Review with an MCP client

Choose **Agent Access → Create 1 Hour Grant** in the cleaning sheet for the selected runs. Enable images there if you want the client to request waveform plots. Configure the MCP client to launch the signed app’s `Contents/Helpers/signal-bench-mcp` executable with arguments `--grant` and the grant’s full path. Review the client’s data settings before connecting it. The helper reads the selected Project scope, and the client receives its tool replies.

Use `draft_cleaning` to return a pinned recipe draft. Save its JSON and import it through **Agent Access → Import Recipe Draft**. Preview and approve the result in Signal Bench. **Revoke Project Grants** ends access through existing grants. Project ZIPs omit these grants.

## Review with Local AI

Local AI is optional. In Settings, connect to a loopback LM Studio endpoint, select a model, and choose **Test Tool Calling**. **Waveform Images → Test and Enable** checks image support before allowing an approved review to send up to four rendered waveforms. Numeric review remains available without images. In Studio, ask about the selected range, Device Candidates, or averaging replay. Device Candidates requires a saved Uno run with the option enabled. Diagnostic replay compares the six averaging factors on original Uno A0 1× readings and uses the approved range only. Timed fixture validation remains a separate Studio workflow. Reviews use the approved runs in the open Project. Exclusion approval stays in Studio. The verified model was **qwen/qwen3.5-9b** with **Reasoning Off**. Use numeric results or original sample links when a model estimates timing or amplitude from a plot.

The [1.x guide](../Docs/Signal%20Bench%201.x%20Guide.pdf) documents historical controls and finite capture workflows.

Run `sh Tools/test-app.sh uno`, `sh Tools/test-app.sh prerun`, `sh Tools/test-app.sh curve` or `sh Tools/test-app.sh run-zip` for native checks with synthetic data. These cover board identity and ADC rail accounting, calibration and linked ZIPs, waveform compression and storage, or grouped run export and ZIP verification.
