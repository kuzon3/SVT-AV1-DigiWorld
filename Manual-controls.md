# DigiWorld manual controls for tunes 1–5

Development build v4.3.1-24-animation-dev. The default tune remains 1. Choose a tune for its original optimization and enable only the controls you want. Automatic Animation defaults and the experimental P4 adjustment stay on tune 6.

## Grain preservation

The standalone encoder accepts `--grain-preservation 0–3`. The switch is manual, even on Animation. The first two active modes estimate the source texture. The decoder synthesizes a fresh luma pattern, so individual source grain pixels can differ.

| Value | Behavior |
|---|---|
| 0 | Off by default. Leaves stock SVT grain options available. |
| 1 | Two Profiles. Reuses up to two representative strength curves per analysis group. |
| 2 | Source Matched. Fits a two-profile and per-frame blend to local source strength. Recommended starting point. |
| 3 | Heavy. Adds the original two-profile and per-frame curves at full strength. Can substantially exceed the source. |

Use seekable limited-range SDR 1920×1080 4:2:0 H.264 media via the existing reader, or seekable 10-bit 4:2:0 Y4M. Use 10-bit output, a single pass, no resizing, no skipping and no extra input buffering. Keep `--film-grain` off and omit `--fgs-table` with modes 1–3. For the tested setup use `--keyint 161`. The estimator can leave clean frames untreated. Enable AV1 film grain synthesis in the player to see the result.

The estimator is compiled as C into the Windows media build. It shares the source scan and needs no Python runtime, generated table files or additional libraries. [Full episode grain test](README.md#full-episode-grain-test)

## Blue Correction

Use `--blue-correction 1` to enable the delayed U coefficient correction on tunes 1–6. The default is **off**, including Animation. Omit it or pass `0` for the previous behavior. It can run independently of `--live-boundary` and `--spatial-detail-boost`.

The switch requires single-pass lossy 10-bit CRF/CQP. It searches eligible inter transforms in 64×64 superblocks on non-reference pictures. A 128×128 configuration keeps its original block size and logs that Blue Correction is inactive. There is no extra analysis pass or sidecar file.

The search looks for a blue-dominant source with U at least 608 on the 10-bit scale and four or more seam flags. It previews one U AC coefficient change and checks the green reconstruction, neighboring steps and contours. Once nearby modes are known, it skips corrections near intra predictors. The encoder keeps its original filter decisions. The final decoder sees the corrected coefficients.

Encoder reconstruction output (`-o`) and encoder statistics (`--enable-stat-report 1`) cannot reflect these late edits. Disable those outputs and measure the decoded file instead. The 3% file-size allowance was a test criterion. No bitrate cap is implied. Some frames still gained U contours, and Blue left several clips unchanged. [Results](README.md#spatial-detail-and-blue-correction)

## Spatial Detail Boost

Revision 22 added one manual switch for Paired 12 and Isolated. It defaults to **off** even on Animation. Use `--spatial-detail-boost 1` to enable it on tunes 1–6 with single-pass lossy CRF/CQP. Omit it or pass `0` to keep the earlier behavior. No separate map, script or additional pass is required.

On non-reference inter pictures with 64×64 superblocks, the encoder looks for dense, poorly predicted texture with strong V transitions. At least 1% of the blocks must qualify, rounded up with a minimum of two. Paired reduces the existing U and V AC/DC offsets by 12 and 48 Q-index units respectively, clipped to the legal range. These offsets affect the whole eligible picture, including regions outside the selected blocks.

Isolated gives a small number of bright blue highlights a further 48-unit local Q-index reduction and favors fidelity during mode search. At 1080p this requires one to five matching blocks. The local change skips existing regional Q adjustments and pictures already using block delta-Q. Both stages skip resized and super-resolution pictures. The local protection is separate from automatic Group selection.

The switch can increase size and alter contour counts. The 6% allowance was a test criterion. The encoder does not enforce it. One 97-frame effects sample grew 11.54% on experimental tune 3 and 8.02% on tune 4. Leave the switch off for those tunes if size is the priority. Enabling independent U and V signaling can change stream bytes even when decoded pictures match. [Results](README.md#spatial-detail-and-blue-correction)

## Spatial Guarded (Group)

Since revision 21 the encoder automatically evaluates Group with `--tune 6`. There is no separate switch. Group gives more weight to detail in dense, poorly predicted 64×64 blocks on eligible non-reference frames. It skips blocks with existing region quantizer offsets. Small groups and widely scattered groups with weak evidence are left alone.

The current implementation requires 64×64 superblocks, at most 1,024 blocks per picture, and no resize or super-resolution. Typical 4K pictures exceed that limit. The approved comparisons used 1080p, 10-bit, preset 6, single-pass CRF 28.5 and static background 3. Group has no dedicated file-size cap. [Results](README.md#spatial-detail-and-blue-correction)

## Animation movement detail

Animation automatically enables AC on the single-tile 1920×1080 10-bit path with native maps, `--tune 6 --preset 6 --static-background 3 --rc 0 --passes 1` and a CRF value. The [Animation example](README.md#getting-started) uses this profile. Look for **Animation AC enabled** in the log. There is no separate AC switch.

AC looks for moving drawings against a steady background. Follow also checks smaller movements. After mode selection, the encoder tries changes to luma transform coefficients to preserve line detail. Shared-edge checks can reject an adjustment that would damage a neighboring block.

## Example using tune 2

Run this from the directory containing the encoder with a compatible progressive 1080p H.264 input and a new output filename.

```bat
SVT-AV1-DigiWorld.exe -i "input.mkv" -b "output.mkv" --preset 6 --tune 2 --crf 28.5 --rc 0 --passes 1 --keyint 161 --static-background 3 --luminance-strength 42 --luminance-budget 2 --luminance-selective 1 --luminance-temporal 2 --shade-boost 2 --live-boundary 1 --half-chroma 1 --progress 2
```

## Supported tunes

| Tune | Behavior |
|---|---|
| 1 · PSNR | Manual controls. Existing preset 6 offset behavior remains available. |
| 2 · SSIM | Manual controls with native SSIM optimization. |
| 3 · IQ | All-intra and experimental low delay remain available. Random access is experimental and requires an enabled DigiWorld control. The encoder prints a warning. |
| 4 · MS-SSIM | Manual controls with native quantization matrix and variance settings. |
| 5 · VMAF | Conditional Half Chroma is combined with the tune’s native sharpening adjustment. |

## Control reference

| Switch | Effect |
|---|---|
| `--auto-tiling 1` | Select tiles by resolution. Explicit tile counts take priority. |
| `--keyint 161` | Use a fixed 161-frame key interval for Live. |
| `--luminance-protection 1` | Enable dark-region protection in temporal dependency modeling (TPL). Explicit 0 disables it even in a static profile. |
| `--luminance-strength 1..100` | Set the strength of enabled protection. |
| `--luminance-selective 1` | Fade the adjustment as average brightness increases. 0 disables the fade. |
| `--luminance-budget 0..100` | Set an estimated extra rate percentage for luminance. Zero removes this limit. Final file size can exceed this percentage. |
| `--luminance-temporal 0..2` | 0 fixed, 1 Guarded with Safeguard, 2 Balanced. Modes 1 and 2 need protection, selective fade and a positive budget. |
| `--static-background 0..4` | 0 off, 1 reserved with a warning and fallback to 2, 2 Uniform, 3 Refined Large, 4 Large. Mode 4 ignores maximum bitrate. |
| `--shade-boost 0..2` | 0 inherit, 1 Selective, 2 Full. Modes 2 and 3 inherit Selective. Mode 4 inherits Full. Without a static mode, 0 disables shade protection. |
| `--half-chroma 1` | Start Live with Sustained detection for compatible input unless a 64-pixel ROI map is provided. Apply the conditional −12 chroma adjustment. Explicit chroma offsets are separate and incompatible. |
| `--blue-correction 0..1` | 0 off (default), 1 enables delayed blue seam correction on eligible 10-bit U transforms. |
| `--spatial-detail-boost 0..1` | 0 off (default), 1 enables paired offsets and isolated highlights. |
| `--live-boundary 1` | Allow Focus and Relay corrections on eligible non-reference 10-bit V blocks. The detector can reject every proposed correction. |
| `--roi-map-file @sustained` | Manually run Live without requiring Half Chroma. Use `@audit` to also record the detector map. An external ROI file replaces Live and cannot be combined with static or shade maps. |

Static modes inherit luminance protection, strength 25, selective fade, budget 3 and Guarded mode. Explicit luminance options win in either order. Disabling a prerequisite also disables inherited Guarded mode. Explicitly requesting an incompatible temporal mode raises an error.

Use single-pass lossy CRF, AQ 2 and random access for the complete workflow. The integrated static scanner requires 1920×1080 without resizing or super-resolution. Live requires AVX2, 10-bit 4:2:0 encoder input, a known frame count, a closed GOP of 161, no skipping and no extra input buffering. All-intra and low delay disable TPL. A 10-bit encode is required for live boundary corrections.

The automatic reader belongs to the standalone CLI. Library callers supply their own ROI events. Use the parameter parser or set the corresponding `SVT_AV1_USER_*` bits for explicit profile overrides.

## Validation

Before the spatial and blue features were added, short-clip checks covered presets 4, 6 and 11 with combined controls. Preset 6 also crossed the keyframe at frame 161. Fourteen control encodes across tunes 0–6 matched the previous build byte for byte with the new overrides omitted. All five manual tunes produced AV1 video with audio and subtitles in MKV. These checks establish functionality. File size and visual quality depend on the source and settings.

Revision 23 was checked on tunes 1–6 with red boundary protection disabled and on presets 4, 6, 8 and 11 without static protection. In these 97-frame comparisons with Blue Correction on versus off, only the U plane changed. Tune 3 made no changes to the test excerpt with static protection enabled. See [Blue Correction results](README.md#blue-correction-results).

[Back to the project README](README.md)
