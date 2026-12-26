# SVT-AV1-DigiWorld

**The public repository currently contains the source code for the official SVT-AV1 build.** We’ll upload the DigiWorld source code when it’s ready. The features and benchmarks below describe our local development build.

**Development build v4.3.1-16** · Windows x64 · AVX2 · CPU encoding

DigiWorld is an experimental [SVT-AV1](https://github.com/AOMediaCodec/SVT-AV1/tree/997cac9ccb55ca91e763019df61d89e5981a490e) fork for anime. It gives the encoder more room to preserve dark outlines, subtle shading and still backgrounds. During bright red effects, it can correct abrupt color changes along block edges while checking what the correction would do to neighboring blocks.

The reviewed profile uses **one CRF encoding pass** at preset 6. Static and shading modes add a source scan. The profile targets limited-range 1920×1080 SDR video and feeds the encoder 10-bit 4:2:0. It produces silent video.

**Full-episode support is planned.** We’ve tested short clips so far. The first full-episode test will use the Animation tune and single-pass CRF.

[Tune roadmap](#tune-roadmap) · [Standalone roadmap](#standalone-roadmap) · [All 16 changes](#all-16-changes) · [Controls](#controls) · [Anime benchmarks](#anime-benchmarks) · [Boundary experiment](#boundary-protection-experiment) · [Credits](#credits)

## Tune roadmap

Revision 16 accepts `--tune` values 0 through 5. The following tune numbers are reserved for development. They are independent of speed presets.

- **`--tune 6` · Animation** is planned. Full Luma, Fast Live, red-effect detection, temporal offsets and Sustained will be built in. Focus and Relay will default on with manual overrides. Half Chroma will have a manual control.
- **`--tune 7` · Live Action** is not yet implemented.
- **`--tune 8` · VHS** is not yet implemented.

Explicit settings will take priority over tune defaults, followed by the encoder defaults. The plan retains manual controls for tiling, luminance protection, static backgrounds, shade strength and V coefficient retries. The existing eligibility, seam and contour checks stay active for retries.

## Standalone roadmap

**Planned workflow** · Open a video, select a tune and write a finished MKV with one command. Revision 16 currently accepts prepared Y4M or raw YUV and writes video-only IVF. Direct container input and MKV output are planned.

- **One executable** · Integrate profile selection and automatic static and shade map preparation with the existing Live detector in the Windows encoder and any bundled DLLs. Test on a clean installation without Python, batch launchers or separately installed FFmpeg tools.
- **Video input** · Use FFmpeg libraries to decode MKV and MP4 first, then test MOV, AVI, WebM, TS and M2TS. Keep raw YUV, Y4M and standard input available. Check frame order, timestamps and color information against the existing decode path.
- **Container output** · Write AV1 directly to MKV without an intermediate IVF file. Keep IVF available and evaluate MP4 separately. Let users select compatible audio and subtitle tracks for copying, or choose video only. Preserve chapters, languages, track flags, supported attachments and DigiWorld encoder tags. Warn about incompatible tracks before encoding.
- **Full-episode support (planned)** · Test a short file with multiple tracks first, then encode a complete episode with Animation and single-pass CRF. Verify frame count, audio sync, seeking and memory use. Compare file size with stock, inspect gradients and action scenes, and rerun any failed checks.

## All 16 changes

The first three version numbers follow the upstream line. The suffix counts accepted features. The project started from commit [997cac9cc](https://github.com/AOMediaCodec/SVT-AV1/commit/997cac9ccb55ca91e763019df61d89e5981a490e), 58 commits past the v4.3.1 tag. The revision numbers summarize the feature history. Several features first shipped together. The library keeps its upstream version.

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
| 10 | Full Luma | Changes preset 6 CDEF filter search. At level 5 it scores every high-bit-depth luma row and samples alternate chroma rows. A separate level 6 rule keeps a local search when both references indicate strong chroma filtering. |
| 11 | Sustained Half Chroma | Uses the configured −12 chroma offsets on active pictures and holds them across groups with at least half their frames active. |
| 12 | Live detection | Detects moving red ridges, checks local brightness edges and protects a detected cell at −24 and the same location in adjacent frames at −12. Overlapping local offsets use the stronger adjustment. Static cells take precedence. |
| 13 | Native scanner | An AVX2 helper classifies 16×16 source regions and tracks persistence for static and shade maps. |
| 14 | Versioned metadata | Shows the fork identity in the CLI. The separate revision 16 muxer adds the MKV encoder tag, track title and encoded-by field. Raw IVF carries no MKV tags. |
| 15 | Focus | Tries a small change to a red-difference (V/Cr) transform coefficient. It checks the incoming seam and protects outgoing edges in areas with high intra coding density. |
| 16 | Relay | Rejects risky Focus corrections and passes a warning to adjacent blocks inside the same tile to limit propagation. |

## Controls

These controls describe the DigiWorld development build.

| Option | Raw default | Use |
| --- | --- | --- |
| `--auto-tiling` | 0 | 1 selects a layout at the 1920 and 3840 long-side thresholds. |
| `--keyint` | 161 | The Live detector requires 161. |
| `--luminance-protection` | 0 | 1 enables the local shadow adjustment. |
| `--luminance-strength` | 100 | 1–100 percent. The profile uses 25. |
| `--luminance-selective` | 0 | 1 enables the brightness fade. |
| `--luminance-budget` | 0 | Estimated extra rate in percent. The profile uses 3. This does not cap file size. |
| `--luminance-temporal` | 0 | 0 fixed, 1 Guarded with Safeguard, 2 Balanced. Adaptive modes require selective protection and a positive budget. |
| `--static-background` | 0 | 0 off, 1 reserved, 2 Uniform, 3 Refined Large, 4 Large. Mode 4 clears `--mbr`. |
| `--shade-boost` | 0 | 0 inherits the static mode, 1 selects qualifying intervals, 2 evaluates every interval. |
| `--live-boundary` | 0 | 1 enables Focus and Relay together on eligible non-reference 10-bit transforms. |

All active static modes apply selective luminance at strength 25, budget 3 and Guarded temporal balancing. Modes 2 and 3 inherit selective shading. Mode 4 inherits full shading. Revision 16 uses prepared maps for shading and static modes 3 and 4. Scanner memory use grows with the frame count.

Full Luma runs under the preset and CDEF conditions above. Live uses `--roi-map-file @sustained` with preset 6, tune 1, 64-pixel ROI cells, the −12 keyframe and layer chroma offsets, an explicit frame count and the reviewed Y4M format. `@audit` additionally writes the live map. These are special values of an existing option. The reviewed profile combines these settings at CRF 28.5 using tune 1.

## Anime benchmarks

**Stock SVT-AV1 → DigiWorld v4.3.1-16** · Five complete 1080p anime clips · 4,293 frames per encoder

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

**Trade-offs.** Relay had 21 more severe V errors than Focus despite lower total V squared error. Thirteen frames had more jumps than disabled and the net contour count rose by 36 sites. The jump test covers source-smooth 64×64 seams in the first 1,024 rows. Severe errors count full-frame V samples at least 16 levels from the 10-bit source. These results apply to the two clips and settings above.

## Credits

- [Alliance for Open Media and SVT-AV1 contributors](https://github.com/AOMediaCodec/SVT-AV1/tree/997cac9ccb55ca91e763019df61d89e5981a490e) provided the encoder, including temporal dependency modeling, rate control, segmentation, transforms and CDEF. DigiWorld modifies those paths and the application. See the [original upstream README](https://github.com/AOMediaCodec/SVT-AV1/blob/997cac9ccb55ca91e763019df61d89e5981a490e/README.md) for project details. The original source headers, license, patent notice and third-party notices remain in place.
- [nekotrix and SVT-AV1-Essential](https://github.com/nekotrix/SVT-AV1-Essential/blob/2a341eb3ac218bfabbf20dc8e5a80ce20370c76c/Source/Lib/Globals/enc_handle.c#L4750-L4788) supplied the long-side tile thresholds and layout policy. DigiWorld reimplemented the selection in enc_handle.c, made it opt-in and preserved manual settings on either axis.
- [5fish and SVT-AV1 contributors](https://github.com/5fish/SVT-AV1/tree/fd0fa673fe35b7ae9d441a3ba54554ab0f3be038) supplied the darkest-quarter luminance signal and nonlinear balancing term. DigiWorld keeps four minima without sorting the full array in picture analysis, converts the strength-3 curve to upstream cost units and applies it as a local floor in source operations. The selective fade, cost limit and temporal guards were added here. The complete 5fish preset, entropy and intra-ratio terms are excluded.

**Research references.** [juliobbv-p’s SVT-AV1-HDR](https://github.com/juliobbv-p/svt-av1-hdr/tree/8aa8109cb9a1cae12772c7ab9ac1333d26be8092) informed an isolated keyframe-filter experiment. [Uranite’s Tritium](https://github.com/Uranite/svt-av1-tritium/tree/6ef3d8769a394ef14d9518dc49409b59b84cbc0e) informed the CDEF, deblocking and Daala scoring evaluation. [neo_f3kdb](https://github.com/HomeOfAviSynthPlusEvolution/neo_f3kdb) informed the separate contour tests. Those experiments and plugin code are outside this encoder. Shade Boost uses SVT-AV1 segmentation.

**The DigiWorld maintainer** led the project, proposed experiments, reviewed visual comparisons and selected the features included here.

**FRIDAY (OpenAI Codex)** assisted with source analysis, implementation, benchmarking, interactive reports, validation and documentation under the project maintainer’s direction.
