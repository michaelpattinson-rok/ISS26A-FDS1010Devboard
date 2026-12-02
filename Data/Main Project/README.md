# Main Signal Bench Project

This snapshot includes all seven runs present in Main, with 855,939,264 saved ADC readings. It includes original project and run manifests, raw chunks, frame timing indexes, flags, and other saved project files. Finder metadata and transient writer locks were omitted. The [earlier December 1 snapshot](../2026-12-01/) remains available and includes a Manual run absent from the current Project.

| Run | Dec 1 Pacific time | Status | Requested samples/s | Saved readings | Known missing |
| --- | --- | --- | ---: | ---: | ---: |
| Huh? Cesium and foil | 15:08 | Complete | 100,000 | 13,083,360 | 0 |
| Main recording 1796166904 | 15:15 | Interrupted | 250,000 | 13,974,832 | 0 |
| ITSWORKING - 1, grounded and all the other stuff removed | 15:17 | Complete | 100,000 | 16,590,560 | 0 |
| Main With Cesium Run | 15:20 | Complete | 100,000 | 180,005,600 | 0 |
| Main recording 1796187123 | 20:52 | Complete | 100,000 | 2,274,016 | 0 |
| No Cesium Good | 20:52 | Complete | 100,000 | 180,004,576 | 0 |
| 30min Noise Gathering | 21:32 | Complete | 250,000 | 450,006,320 | 0 |

The [run index](Run%20Index.json) lists original identifiers and UTC times. The interrupted run retains its complete saved prefix. Time after recording stopped is outside the known missing count.

## Download and verify

Download the 82 numbered files in `Parts/` and the three checksum files. From a fresh directory containing the downloaded files, run the checks and open the extracted **Main** folder in Signal Bench.

```sh
set -e
test ! -e Main
test ! -e 'Main Signal Bench Project.zip'
shasum -a 256 -c 'Parts SHA256SUMS.txt'
cat Parts/'Main Signal Bench Project.zip'.part-* > 'Main Signal Bench Project.zip'
shasum -a 256 -c 'Archive SHA256SUMS.txt'
unzip 'Main Signal Bench Project.zip'
shasum -a 256 -c 'Project SHA256SUMS.txt'
```
