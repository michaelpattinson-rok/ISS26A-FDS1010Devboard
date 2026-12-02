# December 1, 2026 Signal Bench recordings

Five runs from the Main Project on an Arduino UNO R4 Minima. The archive preserves the raw ADC readings, timing indexes, run settings, flags, and Project identity. Only the five listed runs are included. The interrupted run retains its saved coverage. Zero known missing samples does not include time after the recording stopped.

| Run | Status | Samples/s | Saved readings | Known missing |
| --- | --- | ---: | ---: | ---: |
| Huh? Cesium and foil | Complete | 100,000 | 13,083,360 | 0 |
| Main recording 1796166904 | Interrupted | 250,000 | 13,974,832 | 0 |
| ITSWORKING - 1, grounded and all the other stuff removed | Complete | 100,000 | 16,590,560 | 0 |
| Main With Cesium Run | Complete | 100,000 | 180,005,600 | 0 |
| Manual recording 1796169125 | Complete | 250,000 | 66,543,920 | 0 |

Download the 38 numbered parts and the three checksum files into the same folder. Run these commands from that folder, then open **Dec 1 Signal Bench Project** in Signal Bench.

```sh
shasum -a 256 -c 'Parts SHA256SUMS.txt'
cat 'Dec 1 Signal Bench Project.zip'.part-* > 'Dec 1 Signal Bench Project.zip'
shasum -a 256 -c 'Archive SHA256SUMS.txt'
unzip 'Dec 1 Signal Bench Project.zip'
shasum -a 256 -c 'Project SHA256SUMS.txt'
```

Keep the extracted Project folder together. The recordings retain their original gain and source metadata. Waveform excursions and pulse matches require separate validation before being counted as detector events.
