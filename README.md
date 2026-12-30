# SVT-AV1-DigiWorld

**Development build v4.3.1-24-animation-dev** · Windows x64 · AVX2 · CPU encoding

[**Download the Windows x64 ZIP**](https://github.com/kuzon3/SVT-AV1-DigiWorld/releases/download/v4.3.1-24-animation-dev/SVT-AV1-DigiWorld-v4.3.1-24-animation-dev-win-x64.zip) · [Dev release and checksum](https://github.com/kuzon3/SVT-AV1-DigiWorld/releases/tag/v4.3.1-24-animation-dev)

DigiWorld is an experimental [SVT-AV1](https://github.com/AOMediaCodec/SVT-AV1/tree/997cac9ccb55ca91e763019df61d89e5981a490e) fork for anime and other things. Animation protects dark outlines, faint shading and still backgrounds. When bright red effects expose block edges, it checks whether a local correction will make the neighboring edges worse.

**New in revision 24** · [Grain preservation](#grain-preservation) is an optional native feature. In a [full episode test](#full-episode-grain-test), Mode 2 brought median texture strength to **102.44% of the source** with **0.183%** MKV growth.

**Standalone encoding** · One command can read a compatible MKV or MP4, encode 10-bit AV1 and write an MKV with the original audio, subtitles and chapters. The application uses four FFmpeg DLLs alongside the executable. It runs without Python, batch launchers, an installed FFmpeg command or a dedicated GPU.

**Tunes 1–5 support manual overrides.** Use the [manual DigiWorld controls](Manual-controls.md) to enable individual features with your preferred tune. Tune 1 remains the default. Random access on tune 3 (IQ) is experimental.

**Full-episode support is complete for the tested 1080p MKV workflow.** The first three episodes passed all 97 checks. The separate revision 24 grain test passed all 39 checks.

[Getting started](#getting-started) · [Grain test](#full-episode-grain-test) · [Speed presets](#animation-speed-presets) · [Tunes](#tune-roadmap) · [Spatial detail](#spatial-detail-and-blue-correction) · [AC](#animation-movement-detail) · [Repeatability](#repeatability) · [Episode results](#full-episode-results) · [Roadmap](#standalone-roadmap) · [Revision history](#revision-history) · [Controls](#controls) · [Benchmarks](#anime-benchmarks) · [Boundary test](#boundary-protection-experiment) · [Credits](#credits)

## Getting started

Download the Windows x64 ZIP above and extract the whole folder. Keep the four DLLs beside the EXE. On an AVX2-capable PC, open a terminal in the extracted folder and run the command below with your input filename. This unsigned development build is a command-line application. To compile it yourself, see the [Windows build guide](BUILD-DigiWorld.md).

```bat
SVT-AV1-DigiWorld.exe -i "input.mkv" -b "animation.mkv" --tune 6 --preset 6 --crf 28.5 --rc 0 --passes 1 --keyint 161 --static-background 3 --progress 2
```

Use a new output filename. Leave out `--lp` to let the encoder choose CPU parallelism automatically. Lower levels such as `--lp 1` can reduce memory use and throughput. Omitting `--static-background 3` disables both static protection and automatic AC for this command. The encoder displays average encoding FPS with `--progress 2`. The direct reader scans the source once for timestamps and optional maps, then decodes it again during **one AV1 encoding pass**. Leave the input available until the output closes.

- **Input** · Tested on local progressive SDR H.264 4:2:0 in MKV and MP4. The full Animation workflow targets limited-range 1920×1080 and 10-bit 4:2:0 encoder input. The reader assumes limited range if the range tag is absent. The native static and shade scanner requires 1080p. Raw and pipe workflows can still require external maps.
- **Output** · MKV keeps source presentation timestamps at millisecond resolution. Compatible tracks, languages, default and forced flags, chapters and supported attachments can be copied. Incompatible tracks can stop the job. IVF remains available for video only.
- **Stream selection** · Use `--video-stream N`, `--audio-stream N` or `--subtitle-stream N` with an absolute zero-based input stream index. By default the reader chooses the default video or first regular video and attempts to copy all audio and subtitle streams. Use `--video-only` to omit other tracks and chapters. Frame-limited MKV tests with media input require this option.

## Grain preservation

Use `--grain-preservation 2` to bring back the look of film grain on a textured source. The encoder measures texture in quiet areas and signals standard AV1 luma grain parameters. The player synthesizes a fresh pattern at playback. Enable AV1 film grain synthesis in the player to see it.

| Mode | What it does |
| --- | --- |
| 0 · Off | Default for every tune, including Animation. |
| 1 · Two Profiles | Reuses up to two representative texture profiles per analysis group. |
| 2 · Source Matched | Combines the profiles with per-frame measurements and adjusts strength toward the source. Recommended starting point. |
| 3 · Heavy | Adds the two estimates at full strength. Can substantially exceed the original grain. |

Use a seekable, limited-range SDR 1920×1080 source with 4:2:0 sampling. The direct reader supports compatible H.264 media. The grain scan also accepts seekable 10-bit 4:2:0 Y4M. Use 10-bit output and one pass. Leave resizing, frame skipping, extra input buffering and stock film grain off. Omit `--fgs-table`. Clean frames can remain untreated.

### Full episode grain test

**Yu Yu Hakusho, episode 58** · Mode 2 brought the median measured texture strength to **102.44% of the source**, up from **36.38%** in revision 23. A result of 100% means equal strength. The measurement includes fine detail and cannot tell whether individual grain pixels match.

| Measurement | r23 · Grain off | r24 · Source Matched |
| --- | ---: | ---: |
| Median texture strength relative to source · closer to 100% is better | 36.38% | **102.44%** |
| Samples within 80–120% of source strength · higher is better | 0 of 177 (0%) | **170 of 177 (96.05%)** |
| Mean absolute distance from 100% · lower is better | 63.01 percentage points | **4.99 percentage points** |
| AV1 video payload | 197,367,538 bytes | 198,595,046 bytes (+0.622%) |
| Complete MKV | 671,420,168 bytes | 672,648,185 bytes (+0.183%) |
| Maintainer’s playback grade | B++ | **A--** |

We compared high-frequency luma strength in quiet areas at 179 matching positions across the episode. Two had insufficient texture to score. Of the remaining 177, **174 (98.31%)** moved closer to the source, three tied and none moved farther away. Seven stayed below 80%. These percentages describe the sample, not a frame-by-frame grain match across the episode.

FFmpeg with libdav1d verified that all **34,096** decoded frames matched r23 before grain synthesis on Y, U and V. The r24 run passed **39 of 39** technical checks. Playback showed less obvious compression artifacts and banding, though careful inspection still revealed bands. The encoder averaged 81.48 fps versus 90.48 fps for r23 in separate runs under different loads.

To reproduce the Mode 2 settings with your own compatible source, run this from the extracted folder.

```bat
SVT-AV1-DigiWorld.exe -i "input.mkv" -b "grain.mkv" --tune 6 --preset 6 --rc 0 --crf 28.5 --passes 1 --keyint 161 --static-background 3 --spatial-detail-boost 1 --blue-correction 1 --progress 2 --grain-preservation 2
```

## Animation speed presets

Animation (`--tune 6`) now supports speed presets **0 through 13** on compatible inputs. Presets 12 and 13 use effective preset 11 on the tested 1080p random-access configuration. The separate research preset −1 also completed a short test. Check the encoder log for the effective preset.

> [!WARNING]
> **Preset 4 is functional and enabled, but still under development.** Its experimental protection can improve red effects while increasing file size or banding in other scenes. Use preset 6 for the best-tested configuration.

On eligible P4 pictures, Animation lowers the luma Q-index by six for smooth non-reference frames while preserving the chroma target. When a shaded picture contains only neighboring red-effect marks, it keeps the local offsets and applies the extra frame-wide chroma boost only for a sustained group.

In a high-motion test at CRF 28.5 with Uniform protection, P4 improved VMAF and slightly lowered CAMBI against the same build without the P4 adjustment. File size grew 1.66% in that comparison. Against the earlier DigiWorld build before the preset changes, size grew 3.68% and CAMBI increased slightly. The 3% research target is not a file-size guarantee.

Live, Sustained, Half Chroma and static modes 3 and 4 now work beyond preset 6 when their input requirements are met. Full Luma and reference-based CDEF search follow the filter level chosen by the encoder. Short checks across presets establish functional coverage. Quality, memory use and speed still vary by preset and scene.

### Preset 6 speed results

**Baseline speed development is complete and closed.** Animation keeps Full search and all eligible protections. No extra speed switch is needed.

We compared two runs per encoder on the same PC using automatic CPU parallelism and the same 129 frames of mild action. Both encoders used 1080p 10-bit Y4M input, preset 6, single-pass CRF 28.5, a 161-frame keyframe interval and IVF output.

| Encoder | Encoding FPS ↑ | End-to-end FPS ↑ |
| --- | ---: | ---: |
| Stock SVT-AV1 · tune 1 | 54.55 | 49.72 |
| DigiWorld · tune 6, Full search, static mode 3 | 54.92 | 47.02 |

Encoding throughput was comparable on this clip. End-to-end FPS includes setup and input processing, including DigiWorld’s map scan. These short runs do not predict full-episode speeds. The finalized build reproduced the Full search IVF files byte for byte on four test excerpts.

## Tune roadmap

- **Tunes 1–5** support manual overrides for tiling, luminance, static backgrounds, shading, Half Chroma, boundary protection, Spatial Detail Boost and Blue Correction. **Tune 3 (IQ) with random access is experimental** and requires an enabled DigiWorld control. The automatic Animation profile and provisional P4 adjustment remain exclusive to tune 6.
- **`--tune 6` · Animation** enables selective luminance protection at strength 25, a 3% estimated budget and Guarded temporal balancing with Safeguard. Eligible 10-bit encodes enable Focus and Relay. Full Luma runs when the CDEF search level supports it. Group runs automatically on eligible pictures.
- **`--tune 7` · Live Action** is reserved and not yet implemented.
- **`--tune 8` · VHS** is reserved and not yet implemented.

Tune, preset and CRF are independent. The default tune is still 1. Animation accepts single-pass lossy CRF or CQP. Explicit settings take priority over inherited options. Automatic Live detection, red-effect offsets, Sustained and conditional Half Chroma depend on compatible input and settings. For the tested path use the example above with random access, closed keyframes every 161 frames, AQ 2, no skipping, no resizing and no super-resolution. Watch the log for fallback messages.

## Spatial detail and blue correction

Start with the Animation command above. Group runs automatically on eligible pictures. To try either optional feature, add its flag to that command and choose a new output filename for each comparison.

| Feature | How to enable it | What to look for |
| --- | --- | --- |
| Spatial Guarded (Group) | Automatic on `--tune 6` | Dense textures that motion prediction struggles to reproduce. |
| Spatial Detail Boost | `--spatial-detail-boost 1` | Chroma detail and small bright blue highlights. Check file size as well as detail. |
| Blue Correction | `--blue-correction 1` | Sharp color steps along block boundaries in blue effects. |

Both switches default to **0**, including on Animation. They work independently on tunes 1–6 with single-pass lossy CRF or CQP. The [manual guide](Manual-controls.md) covers the 64×64 block requirements and conditions that can leave a picture unchanged.

**Group** gives detail more weight during mode selection on eligible non-reference pictures. It skips regions that already have a quantizer offset. Across eight 1080p clips at preset 6 and CRF 28.5, three changed and five matched revision 20 byte for byte. The largest IVF increase was 0.277%. The current 1,024-block limit excludes typical 4K pictures.

**Spatial Detail Boost** uses separate U and V quantizer offsets across a qualifying picture and can give isolated highlights additional local protection. The largest increase in the Animation comparison was 2.543%. On one 97-frame effects excerpt, size increased 11.54% on experimental tune 3 and 8.02% on tune 4. These percentages describe the samples. The switch has no file-size cap.

**Blue Correction** previews a change to a blue chroma (U) coefficient and checks the estimated green error and nearby contours. It waits for neighboring prediction modes before committing the change on a non-reference picture. That keeps the change out of the encoder’s filter search. It requires 10-bit encoding. Measure the decoded video, since encoder reconstruction output (`-o`) and built-in statistics (`--enable-stat-report 1`) are incompatible with this switch.

### Blue Correction results

Each row compares Blue Correction on against off with all other settings matched. Tests used tune 6, preset 6, CRF 28.5, static background 3 and keyframe interval 161. The 11 cases covered 5,066 frames per configuration, including two overlapping windows. The rows use the same material. IVF changes are rounded to five decimal places.

| Spatial Detail Boost | Blue seam flags removed | New flags | Net change | Net U contour change | Largest IVF increase |
| --- | ---: | ---: | ---: | ---: | ---: |
| Off | 283 | 45 | −238 | −57 | +0.00124% |
| On | 333 | 38 | −295 | −57 | +0.00135% |

Lower flag counts are better. The project’s source-relative checks count sample pairs, so multiple flags can describe one visible seam. Some frames gained U contours even though the totals fell. The decoded Y and V samples matched the controls, and libvmaf CAMBI (lower is better) was unchanged. CAMBI measures luma banding and can miss chroma changes. FFmpeg with dav1d and libaom produced matching decoded samples on all ten changed outputs. Six cases were byte-identical to their controls with either Boost setting.

## Animation movement detail

Animation automatically enables AC on the single-tile 1920×1080 10-bit path with native maps, `--tune 6 --preset 6 --static-background 3 --rc 0 --passes 1` and a CRF value. The example above uses this profile. Look for **Animation AC enabled** in the log. There is no separate AC switch.

AC looks for moving drawings against a steady background. Follow also checks smaller movements. After mode selection, the encoder tries changes to luma transform coefficients to preserve line detail. Shared-edge checks can reject an adjustment that would damage a neighboring block.

We compared AC on and off on four live-action clips covering 4,767 frames per setting. We tested Animation and a private tune 1 override at 1080p. All eight pairs produced byte-identical IVF files. The detector selected areas on 3,696 frames per tune and accepted zero corrections. On the anime control, both tunes accepted corrections on frames 34 and 36. AC stays exclusive to Animation in this build.

## Repeatability

Revision 20 clears unused segmentation data when reusing a picture header. It also waits for the current picture’s deblocking settings before calculating loop-filter adjustments for regions of interest. Earlier encodes could inherit state from an unrelated picture.

In the paired tests of the fix, all ten clips produced identical IVF files across two runs. FFmpeg found **0 differences across 5,348 decoded frames** when comparing 10-bit Y, U and V samples. The two action clips had 949 and 260 differing frames in the corresponding unpatched repeats. The tests used the Animation settings above on one Windows PC. Results on other hardware and profiles remain unverified.

The fix can change the output relative to older builds. Across the ten clips, mean VMAF rose 0.00019 (higher is better) and mean CAMBI rose 0.00049 (lower is better) against the earlier revision 19 runs. On mild action, green edge flags rose to 709 from a range of 688–692. Combined encoding speed on the two action clips was 74.91 FPS with the fix and 75.09 FPS before it.

## Full episode results

**Three complete episodes passed all 97 checks across 106,660 frames.** We used progressive 1080p H.264 MKVs at 24000/1001 fps on one 32 GiB Windows x64 PC. Each run used Animation, preset 6, single-pass CRF 28.5, keyframe interval 161 and Refined Large static protection. The output was 10-bit AV1 in MKV.

| Episode | Build and parallelism | Frames | Checks | Source MKV | Video-only IVF | Complete output MKV | Visual grade |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | Rev 16 · LP 1 · before AC | 37,512 | 29/29 | 4,790.21 MiB | **282.07 MiB** | 1,000.38 MiB | B+ |
| 2 | Rev 19 · auto LP 6 · AC | 34,574 | 34/34 | 4,366.48 MiB | **285.80 MiB** | 892.78 MiB | B++ |
| 3 | Rev 19 · auto LP 6 · AC | 34,574 | 34/34 | 4,403.43 MiB | **231.10 MiB** | 874.08 MiB | B++ |

FFmpeg copied each finished AV1 track into an IVF stream without re-encoding. The measured sizes including IVF headers were **295,774,361**, **299,684,602** and **242,323,399 bytes**, respectively. The MKV column includes two TrueHD audio tracks, two PGS subtitle tracks, chapters and container overhead. The formats have different video framing.

| Episode | Scan | Total time | Encoding FPS | FPS including scan | Peak working set | Peak private commit |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 2m 24s | 41m 55s | 15.82 | 14.91 | 2.14 GiB | 2.16 GiB |
| 2 | 2m 10s | 8m 24s | 92.59 | 68.62 | 4.04 GiB | 4.96 GiB |
| 3 | 2m 33s | 9m 24s | 84.35 | 61.28 | 3.99 GiB | 4.96 GiB |

FFprobe and FFmpeg verified frame timing, keyframe spacing, compressed audio and subtitle payloads, decoded audio and the original chapter lists (5, 6 and 7 chapters). mpv opened and completed three seeks on each output. An external watchdog measured memory. Working set and private commit overlap.

Grades reflect the maintainer’s visual review. Moving characters held more detail against still backgrounds in Episode 2. Banding, fine lines and scenes that rely heavily on spatial prediction still need work. The episodes used different footage and parallelism, so these runs cannot isolate AC’s effect or measure savings against stock AV1. **All three runs predate the revision 20 repeatability fix.**

## Standalone roadmap

- Validate grain strength and playback across more sources. Investigate residual banding and green edge errors.

- Expand spatial and color testing across more titles. Check file growth on tunes 3 and 4, local chroma contours and fine line retention.
- **Complete and closed** · [Preset 6 (Medium) baseline speed development](#preset-6-speed-results). Animation retains Full search with automatic CPU parallelism by default.
- The Live reader now normally buffers 12 frames and can temporarily borrow space to finish a pending group. Continue reducing duplicate map storage and measure peak memory on longer encodes. Test ordinary 8 GiB and 16 GiB PCs and a clean Windows installation.
- Investigate overlapping CPU decoding and analysis with encoding. GPU work is paused. Any future acceleration must reproduce CPU bytes and scores exactly.
- **Complete** · [Three full episodes](#full-episode-results) on the tested Windows workflow.
- Test more playback devices and compare full-episode size and quality with a matched stock encode. Expand codec and container coverage separately. MP4 output, HEVC input and HDR handling remain outside the tested workflow.

## Revision history

The first three version numbers follow the upstream line. The suffix counts accepted features and milestones. The project started from commit [997cac9cc](https://github.com/AOMediaCodec/SVT-AV1/commit/997cac9ccb55ca91e763019df61d89e5981a490e), 58 commits past the v4.3.1 tag. The revision numbers summarize the feature history. Several features first shipped together. The library keeps its upstream version.

| Revision | Feature | What changes |
| --- | --- | --- |
| 1 | Automatic tiling | Chooses a grid from the longer image dimension. Either manual tile option takes priority, including an explicit zero. |
| 2 | Luminance protection | Uses the four darkest 16×16 means in each 64×64 area to protect shadow detail. Stronger existing temporal dependency estimates survive. |
| 3 | Selective luminance | Fades the protection smoothly as average brightness rises from Y 48 to 128 in 8-bit units. |
| 4 | Luminance budget | Estimates the cost of extra protection and scales the additional adjustment across each picture. |
| 5 | Temporal balancing | Adjusts the budget using brightness, motion, texture, reference structure and keyframe demand. |
| 6 | Safeguard | Keeps more of the budget for eligible detailed outlines on temporal layer 3 in Guarded mode. |
| 7 | Static backgrounds | Adds Uniform, Refined Large and Large. The two Large modes can lower the quantization index to 8 in qualifying stable, detailed areas. |
| 8 | Keyframe spacing | Sets a default interval of 161 frames for normal encoding. The raw CLI retains manual control. |
| 9 | Shade Boost 16 | Assigns a local −16 segmentation offset to faint shading. Selective gates whole intervals. Full still requires qualifying cells. |
| 10 | Full Luma | At CDEF level 5 it scores every high-bit-depth luma row. The chroma sampling stride depends on block size and subsampling. A separate level 6 rule keeps a local search when both references indicate strong chroma filtering. |
| 11 | Sustained Half Chroma | Uses the configured −12 chroma offsets on active pictures and holds them across groups with at least half their frames active. |
| 12 | Live detection | Detects moving red ridges, checks local brightness edges and protects a detected cell at −24 and the same location in adjacent frames at −12. Overlapping local offsets use the stronger adjustment. Static cells take precedence. |
| 13 | Native scanner | An AVX2 helper classifies 16×16 source regions and tracks persistence for static and shade maps. |
| 14 | Versioned metadata | Shows the fork identity in the CLI. The native MKV writer records the version in the video encoder tag and container encoded-by field. Raw IVF carries no MKV tags. |
| 15 | Focus | Tries a small change to a red-difference (V/Cr) transform coefficient. It checks the incoming seam and protects outgoing edges in areas with high intra coding density. |
| 16 | Relay | Rejects risky Focus corrections and passes a warning to adjacent blocks inside the same tile to limit propagation. |
| 17 | [Animation AC](#animation-movement-detail) | Preserves moving line detail with Follow and shared-edge protection on the eligible Animation profile. |
| 18 | [Preset 6 speed recovery](#preset-6-speed-results) | Keeps Full search and uses automatic CPU parallelism by default. |
| 19 | [Manual controls on tunes 1–5](Manual-controls.md) | Validates the existing switches across all five tunes. Tune 3 random access remains experimental. |
| 20 | [Repeatable region filtering](#repeatability) | Clears recycled segmentation state and computes region filter adjustments from the current picture. |
| 21 | [Spatial Guarded (Group)](#spatial-detail-and-blue-correction) | Animation favors detail in groups of poorly predicted blocks. |
| 22 | [Spatial Detail Boost](#spatial-detail-and-blue-correction) | Optional paired chroma offsets and isolated highlight protection, with separate U/V matrix signaling. |
| 23 | [Blue Correction](#blue-correction-results) | Optional delayed U correction with green, contour and neighboring prediction checks. |
| 24 | [Grain preservation](#grain-preservation) | Optional native luma grain synthesis with Two Profiles, Source Matched and Heavy modes. |

### DigiWorld commits

The numbered revisions track accepted features and milestones. These Git commits show when the work reached the fork.

- [4b2ef69](https://github.com/kuzon3/SVT-AV1-DigiWorld/commit/4b2ef69a1c1b02abb0096ead9c36c88bb2d43d7c) · Fork plans and anime benchmarks
- [304eec2](https://github.com/kuzon3/SVT-AV1-DigiWorld/commit/304eec2e6f4d809f303b9648ea2456c684af8ae2) · Animation and native MKV support, revisions 1–16
- [55592cd](https://github.com/kuzon3/SVT-AV1-DigiWorld/commit/55592cdd07bb863ab3305b9d65a64c51272e3ad4) · Preset coverage, provisional P4 protection and reduced Live buffering
- [156f6b5](https://github.com/kuzon3/SVT-AV1-DigiWorld/commit/156f6b55cb7c6cb3d06242a58ee9312ecb126ea9) · Manual controls on tunes 1–5
- [d67b023](https://github.com/kuzon3/SVT-AV1-DigiWorld/commit/d67b023bcc457926f3e3528d4a54c955271a016d) · Tune support documentation
- [c91f179](https://github.com/kuzon3/SVT-AV1-DigiWorld/commit/c91f179990973fae04b7f5bc5897539ce4ac3607) · Preset 6 speed results and automatic parallelism
- [d525896](https://github.com/kuzon3/SVT-AV1-DigiWorld/commit/d5258966702e4dae90058856b246428d357f28db) · Animation AC, repeatability and all three episode results
- [da3f3f2](https://github.com/kuzon3/SVT-AV1-DigiWorld/commit/da3f3f26a5f2f2ebb47fc883a3e02b0238eea0d2) · Group, Spatial Detail Boost and Blue Correction
- [Revision 24](https://github.com/kuzon3/SVT-AV1-DigiWorld/tree/v4.3.1-24-animation-dev) · Native grain preservation and first Windows dev package

## Controls

Defaults below apply before Animation or a static profile selects its own settings.

| Option | Base default | Use |
| --- | --- | --- |
| `--auto-tiling` | 0 | 1 selects a layout at the 1920 and 3840 long-side thresholds. |
| `--keyint` | 161 | The Live detector requires 161. |
| `--luminance-protection` | 0 | 1 enables the local shadow adjustment. |
| `--luminance-strength` | 100 | 1–100 percent. The profile uses 25. |
| `--luminance-selective` | 0 | 1 enables the brightness fade. |
| `--luminance-budget` | 0 | Estimated extra rate in percent. The profile uses 3. This does not cap file size. |
| `--luminance-temporal` | 0 | 0 fixed, 1 Guarded with Safeguard, 2 Balanced. Adaptive modes require selective protection and a positive budget. |
| `--static-background` | 0 | 0 off, 1 reserved (warns and uses 2), 2 Uniform, 3 Refined Large, 4 Large. Mode 4 clears `--mbr`. |
| `--shade-boost` | 0 | 0 inherits the static mode, 1 selects qualifying intervals, 2 evaluates every interval. |
| `--half-chroma` | Off on tunes 1–5 | Set 1 to start Live on compatible input or use a supplied 64-pixel ROI. Animation Live enables conditional −12 chroma offsets by default. Set 0 to disable them. Use explicit chroma offsets separately. |
| `--spatial-detail-boost` | 0 | 1 enables paired chroma offsets and isolated highlight protection. |
| `--blue-correction` | 0 | 1 enables delayed blue seam correction on eligible 10-bit U transforms. |
| `--grain-preservation` | 0 | 1 Two Profiles, 2 Source Matched, 3 Heavy. See [grain input requirements](#grain-preservation). |
| `--live-boundary` | 0 | 1 enables Focus and Relay together on eligible non-reference 10-bit transforms. Animation enables them by default on 10-bit input. |

**Reserved mode** · Selecting `--static-background 1` prints a warning before the source scan and continues with `--static-background 2` (Uniform). Slot 1 has no implementation of its own. Omitting the option still selects mode 0 (off).

Static modes use selective luminance at strength 25, budget 3 and Guarded temporal balancing. Tunes 1–6 honor explicit luminance overrides, including zero values. Modes 2 and 3 inherit Selective Shade, and mode 4 inherits Full Shade. The integrated reader prepares the maps in memory. An external ROI replaces automatic Live and cannot be combined with static or shade maps.

## Anime benchmarks

**Stock SVT-AV1 → frozen DigiWorld v4.3.1-16** · Five complete 1080p anime clips · 4,293 frames per encoder

These scores come from the frozen tune 1 recipe. Eight controlled LP 1 comparisons matched the equivalent Animation encodes byte for byte. The episodes above used different settings, including static mode 3.

Across all frames, mean VMAF went from **96.4097 to 96.4309** and mean CAMBI went from **0.97072 to 0.96660**. The combined IVF size rose **1.98%**. Every clip stayed within the project’s 3% allowance. Intense action had the largest increase at +2.80%.

The baseline is our clean build of [SVT-AV1 v4.3.1-58-g997cac9cc](https://github.com/AOMediaCodec/SVT-AV1/commit/997cac9ccb55ca91e763019df61d89e5981a490e) (`SvtAv1EncApp.exe`). Both encoders received the same 10-bit 4:2:0 frames at 24000/1001 fps with preset 6, PSNR tune 1, single-pass CRF 28.5 and a 161-frame keyframe interval. We ran `SVT-AV1-DigiWorld.exe` with the frozen Modern Anime profile, `--static-background 0`, Guarded luminance, Live, Focus and Relay. The files differ in size, so this fixed-CRF test cannot establish which encoder performs better at equal bitrate.

**How to read the scores** · Each pair shows **stock → DigiWorld**. Each encoder was scored against the same source frames. The overall means give every displayed frame equal weight.

- **↑ Higher is better** for VMAF, SSIM, PSNR and both SSIMULACRA2 columns.
- **↓ Lower is better** for CAMBI, which estimates visible banding. Smaller IVF files use less space. A positive size change means DigiWorld used more bytes than stock.

**Testing software** · [FFmpeg](https://ffmpeg.org/) measured all-plane SSIM and average PSNR. Its [libvmaf](https://github.com/Netflix/vmaf) filter measured VMAF with model `vmaf_v0.6.1` and CAMBI. The [SSIMULACRA2](https://github.com/libjxl/libjxl/releases/tag/v0.13.0) executable from libjxl 0.13.0 scored matching 16-bit RGB frames converted with BT.709.

**Perceptual quality, banding and file size**

| Scene | Frames | VMAF ↑ | CAMBI ↓ | IVF bytes ↓ | Change vs stock |
| --- | --- | --- | --- | --- | --- |
| Static dark | 280 | 96.6885 → 96.6824 | 0.68542 → 0.68466 | 411,661 → 414,047 | +0.58% |
| Static light | 331 | 96.6750 → 96.6791 | 0.07854 → 0.07798 | 545,841 → 547,293 | +0.27% |
| Detailed backgrounds | 326 | 95.6201 → 95.6325 | 1.15709 → 1.12022 | 1,414,039 → 1,424,698 | +0.75% |
| Mild action | 1,511 | 96.2385 → 96.2404 | 0.79606 → 0.79666 | 12,199,468 → 12,322,234 | +1.01% |
| Intense action | 1,845 | 96.5995 → 96.6452 | 1.28419 → 1.28085 | 18,236,756 → 18,747,731 | +2.80% |
| **All clips** | 4,293 | 96.4097 → 96.4309 | 0.97072 → 0.96660 | 32,807,765 → 33,456,003 | +1.98% |

VMAF improved on 4 of 5 clips and dipped slightly on Static dark. CAMBI improved on 4 of 5 clips and rose slightly on Mild action. SSIM and PSNR increased on all five. Small numerical differences may be invisible.

**Perceptual quality and weakest frames**

Mean SSIMULACRA2 across all frames went from 79.048 to 79.274. Both the average and the score for the weakest eighth improved on all five clips. Intense action saw the largest gains on both measures. For each build and clip we separately averaged its lowest 12.5% of SSIMULACRA2 scores, rounding the frame count up. The weakest frames can differ between encoders.

| Scene | SSIMULACRA2 ↑ | Weakest eighth ↑ | SSIM ↑ | PSNR (dB) ↑ |
| --- | --- | --- | --- | --- |
| Static dark | 85.936 → 86.015 | 81.995 → 82.339 | 0.994984 → 0.994987 | 51.792 → 51.799 |
| Static light | 86.919 → 86.934 | 85.252 → 85.327 | 0.994597 → 0.994598 | 51.152 → 51.156 |
| Detailed backgrounds | 83.261 → 83.394 | 79.650 → 79.684 | 0.993669 → 0.993679 | 50.365 → 50.378 |
| Mild action | 78.703 → 78.860 | 69.644 → 69.716 | 0.993492 → 0.993534 | 49.184 → 49.217 |
| Intense action | 76.128 → 76.488 | 65.932 → 66.333 | 0.991696 → 0.991814 | 48.335 → 48.414 |

These results cover only the five anime clips. Full episodes and live action are outside this comparison.

## Boundary protection experiment

The DigiWorld boundary test used a custom Python and NumPy script to count abrupt changes and large errors in the V (red-difference) channel. FFmpeg with libvmaf measured CAMBI. **↓ Lower is better** for both error counts and CAMBI. Fewer bytes mean a smaller file.

We compared boundary protection off, Focus alone and Focus with Relay on **3,356 frames** from two action clips. All three runs used the same profile, preset 6, CRF 28.5, one pass and `--lp 1`. The baseline was DigiWorld with boundary protection off.

| Measure | Off | Focus | Focus + Relay |
| --- | --- | --- | --- |
| Sharp V jumps ↓ | 503,183 | 502,765 | 502,762 |
| Severe V errors ↓ | 6,659,171 | 6,658,294 | 6,658,315 |
| Intense clip, IVF bytes ↓ | 18,743,888 | 18,744,216 | 18,744,213 |
| Mild clip, IVF bytes ↓ | 12,320,462 | 12,320,474 | 12,320,474 |

Relay retained all 82 frame wins from Focus on the jump measure. Y and U samples matched the disabled control and no frame had a higher CAMBI banding score. The largest size increase over disabled was 0.001734%. The project's 3% file-size allowance is a validation threshold.

**Trade-offs** · Relay had 21 more severe V errors than Focus despite lower total V squared error. Thirteen frames had more jumps than disabled and the net contour count rose by 36 sites. The jump test covers source-smooth 64×64 seams in the first 1,024 rows. Severe errors count full-frame V samples at least 16 levels from the 10-bit source. These results apply to the two clips and settings above.

## Credits

- [FFmpeg contributors](https://github.com/FFmpeg/FFmpeg/tree/74e4393595cf2b5857f0da925c4e0dd74ea306e5) provide the shared libraries for demuxing, H.264 decoding, pixel conversion and Matroska output. DigiWorld integrates the libraries with its own timing, track selection, map preparation and muxing code. The SDK build uses [zlib](https://github.com/madler/zlib/tree/v1.3.1) for compressed Matroska data. The Windows ZIP includes the four shared FFmpeg libraries, licensing notices, corresponding FFmpeg and zlib sources and SDK build instructions.

- [Alliance for Open Media and SVT-AV1 contributors](https://github.com/AOMediaCodec/SVT-AV1/tree/997cac9ccb55ca91e763019df61d89e5981a490e) provided the encoder, including temporal dependency modeling, rate control, segmentation, transforms and CDEF. DigiWorld modifies those paths and the application. See the [original upstream README](https://github.com/AOMediaCodec/SVT-AV1/blob/997cac9ccb55ca91e763019df61d89e5981a490e/README.md) for project details. The original source headers, license, patent notice and third-party notices remain in place.
- [nekotrix and SVT-AV1-Essential](https://github.com/nekotrix/SVT-AV1-Essential/blob/2a341eb3ac218bfabbf20dc8e5a80ce20370c76c/Source/Lib/Globals/enc_handle.c#L4750-L4788) supplied the long-side tile thresholds and layout policy. DigiWorld reimplemented the selection in enc_handle.c, made it opt-in and preserved manual settings on either axis.
- [5fish and SVT-AV1 contributors](https://github.com/5fish/SVT-AV1/tree/fd0fa673fe35b7ae9d441a3ba54554ab0f3be038) supplied the darkest-quarter luminance signal and nonlinear balancing term. DigiWorld keeps four minima without sorting the full array in picture analysis, converts the strength-3 curve to upstream cost units and applies it as a local floor in source operations. The selective fade, cost limit and temporal guards were added here. The complete 5fish preset, entropy and intra-ratio terms are excluded.

**Research references.** [juliobbv-p’s SVT-AV1-HDR](https://github.com/juliobbv-p/svt-av1-hdr/tree/8aa8109cb9a1cae12772c7ab9ac1333d26be8092) informed an isolated keyframe-filter experiment. [Uranite’s Tritium](https://github.com/Uranite/svt-av1-tritium/tree/6ef3d8769a394ef14d9518dc49409b59b84cbc0e) informed the CDEF, deblocking and Daala scoring evaluation. [neo_f3kdb](https://github.com/HomeOfAviSynthPlusEvolution/neo_f3kdb) informed the separate contour tests. Those experiments and plugin code are outside this encoder. Shade Boost uses SVT-AV1 segmentation.

**The DigiWorld maintainer** led the project, proposed experiments, reviewed visual comparisons and selected the features included here.

**FRIDAY (OpenAI Codex)** assisted with source analysis, implementation, benchmarking, interactive reports, validation and documentation under the project maintainer’s direction.
