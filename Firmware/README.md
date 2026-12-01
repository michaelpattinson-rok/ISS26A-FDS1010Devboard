# Firmware

| Hardware | Source | Image and build |
| --- | --- | --- |
| Raspberry Pi Pico W, original RP2040 | [Pico](Pico/) | [1.10 UF2](Images/Signal%20Bench%20Pico%20W%201.10.uf2). Run `sh Tools/build-pico.sh` from the repository root. |
| Raspberry Pi Pico W plus microSD | Optional GP26 card recorder with USB streaming | [1.11 microSD UF2](Images/Signal%20Bench%20Pico%20W%201.11%20microSD.uf2) · [FatFs notice](Images/FatFs%20Notice.txt) |
| Arduino UNO R4 Minima, Renesas RA4M1 | [SignalBenchUno](UNO%20R4%20Minima/SignalBenchUno/) | [1.6.5 BIN](Images/Signal%20Bench%20UNO%20R4%20Minima%201.6.5.bin). [Earlier images](Images/) include USB only, standalone and OLED revisions. |
| Legacy standalone hosts | [Standalone](Standalone/) | The earlier Pico family and classic ATmega328P Uno/Nano acquisition sketches and tests. Classic AVR and Uno R4 Minima are different targets. |

Pico builds use an installed Pico SDK 2.3.1 with TinyUSB, Arm GNU 15.2.1, CMake, Ninja and picotool. The script defaults to the standard Pico VS Code extension tool folders. Set `PICO_SDK_PATH`, `PICO_TOOLCHAIN_PATH`, `CMAKE`, `NINJA` and `PICOTOOL` if your installed tools are elsewhere. The image used by Signal Bench comes from **signal_bench_stream** on `pico_w`. Its separate finite and legacy targets are retained. For programming, hold BOOTSEL while reconnecting USB, then copy the released UF2 to RPI-RP2. When it reboots, connect in Signal Bench and check firmware 1.10 in the status bar.

Run `sh Tools/build-uno.sh` from Devboard E. It uses Arduino CLI, Renesas UNO core 1.6.0 and FatFs from the installed Pico SDK. Set `ARDUINO_CLI`, `ARDUINO_DIRECTORIES_DATA` or `FATFS_SOURCE` for other installation paths. The build verifies that the actual startup vector uses the 4 KiB stack reservation and that the 2 KiB heap is separate. Use the Minima USB port and the build's image folder to load the rebuilt image.

```sh
arduino-cli upload --fqbn arduino:renesas_uno:minima --port /dev/cu.usbmodemYOURDEVICE \
  --input-dir .build/uno/images "Firmware/UNO R4 Minima/SignalBenchUno"
```

Check the connected board type and serial port before uploading. Verify the bundled images with `(cd Firmware/Images && shasum -a 256 -c SHA256SUMS.txt)`. The build scripts compile locally. `sh Tools/test-firmware.sh /path/to/output` runs native, sanitizer, simulated SDK and protocol checks. Use `build-pico.sh` and `build-uno.sh` separately for hardware target compilation. Use the image checksums to identify the released binaries. The [Pico protocol](Pico/README.md) describes binary framing, averaging and device stop codes.

For initial recording, use Main at **100,000 samples/s, 1×**. Pico W keeps 12 bit ADC words and flags. Its optional AVG1 modes record group sums and fault counters. The Uno keeps 14 bit ADC words at 1× and supports onboard averaging on firmware 1.1 and later. Firmware 1.3 and later limit configured rates to 250,000 samples/s and offer optional Device Candidates at A0, 100,000 samples/s and 1×. Earlier Uno A0 checks transported 100,000 and 250,000 samples/s for ten minutes each. At 500,000, the older firmware failed to rearm the ADC transfer. Pico and Uno rate evidence measures transport, while stable input, dark detector and fixture tests qualify waveform behavior separately. [Firmware identity and USB summaries](../Docs/Verification/)

## Pico W microSD firmware 1.11

The microSD build retains ordinary USB recording and reserves GP16 through GP21. Use the [Pico W microSD wiring diagram](../Pico%20W%20microSD%20Wiring.png). With a FAT32 microSDHC card inserted, press the button for a five second countdown and a 30 minute GP26 raw run at 100,000 samples/s. Two repeating LED flashes indicate the file closed. Power down before removing the card. In Signal Bench use **Run Library → Import Run from MicroSD Card**. The regular 1.10 UF2 remains available. Physical card write qualification is pending. The ISS workspace retains the archived SD variant source and build evidence.

## Uno firmware 1.6.5

A Stop hold ends with the run, even if the run finishes before the button is released. The OLED and USB status flag an unreadable save receipt and preserve the raw recording. Ejecting a card clears its saved status. The Uno target built and passed virtual FAT32 checks with Signal Bench 3.8.5. A physical standalone run followed by import still needs bench verification.

## Uno microSD firmware 1.6.4

The OLED shows formatting progress from the FAT32 sectors written. It shows **Format Complete** after the Uno mounts the card and creates its recording folder. The bar appears for formats started on the Uno or in Signal Bench.

Firmware 1.6.3 rotates the OLED 90° clockwise from 1.6.2 for the new assembly. Connect joystick VRY to A3, VRX to A2 and SW to D2. Mount the joystick with its wires at the top. VRX moves up and down and VRY moves left and right. Use the Uno 5 V rail and common ground. A1 remains available for USB diagnosis.

Use the [Uno wiring diagram](../Arduino%20UNO%20R4%20Minima%20Devboard%20and%20microSD%20Wiring.png) for the OLED, button and Adafruit #254 card reader. The OLED uses A4/A5 at 100 kHz with the Uno pullups off and the SMBus input threshold. SDA and SCL need pullups to 3.3 V only. Use the OLED's pullups if present. With the reader powered through its 5V pin, leave its 3V output open. The reader's direct DO connection to D12 needs bench qualification. Disconnect the external 5 V feed before connecting Mac USB power.

Set the duration from the OLED or **Headless**, from one minute to 24 hours. Hold D7 for five seconds with the app disconnected. The Uno checks space, creates a new run folder, and waits 15 seconds before recording raw A0 at 100,000 samples/s. Hold D7 again to cancel during the countdown or to stop and save after recording begins. Wait for **RUN SAVED** before removing power or the card. Each run has its own folder. **Main Menu → About** shows the firmware version, total card capacity, and free FAT32 space. Use **Card → Format SD Card** or the separate format action in Signal Bench only when you intend to erase the card.

Use the joystick to move the **>** selector. Move left at the edge of a screen to go back. In menus, moving up from the first item selects the **<** at the top left. Click it to go back. In Live View, move right to the dots, then up or down to change pages. Move left to return to the page. During a run, Back opens the Run Menu and recording continues. Select **Add Flag** on the recording overview to mark the run. When idle, **Live View** starts on A0 ambient noise. Back stops preview sampling before returning control to the main menu. The signal quality and last ten seconds of the waveform update every five seconds. The upper left shows the current UTC time in hours, minutes and seconds. Open **Clock → Set Date and Time** to edit the date and time in UTC. Use left and right to move between fields, up and down to change a value, and **Save UTC** to apply it. The seconds field moves by one second per tilt, including across midnight. Use **+1 Second** and **−1 Second** on the Clock screen to nudge the running clock, or sync it from Signal Bench. After a power loss, the Uno can still record and preserve elapsed timings with calendar time marked unknown. Import the mounted card or its `SBRUNS` folder. The app keeps flags and a run journal with each imported run.

Virtual card checks covered two saved runs, cancellation during the countdown, card swaps, removal during recording, and import. A physical OLED, button and card session with the intended standalone power supply still needs qualification.
