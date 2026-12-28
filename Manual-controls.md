# DigiWorld manual controls for tunes 1–5

Development build v4.3.1-20-animation-dev. The default tune remains 1. Choose a tune for its original optimization and enable only the controls you want. Automatic Animation defaults and the experimental P4 adjustment stay on tune 6.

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
| `--live-boundary 1` | Allow Focus and Relay corrections on eligible non-reference 10-bit V blocks. The detector can reject every proposed correction. |
| `--roi-map-file @sustained` | Manually run Live without requiring Half Chroma. Use `@audit` to also record the detector map. An external ROI file replaces Live and cannot be combined with static or shade maps. |

Static modes inherit luminance protection, strength 25, selective fade, budget 3 and Guarded mode. Explicit luminance options win in either order. Disabling a prerequisite also disables inherited Guarded mode. Explicitly requesting an incompatible temporal mode raises an error.

Use single-pass lossy CRF, AQ 2 and random access for the complete workflow. The integrated static scanner requires 1920×1080 without resizing or super-resolution. Live requires AVX2, 10-bit 4:2:0 encoder input, a known frame count, a closed GOP of 161, no skipping and no extra input buffering. All-intra and low delay disable TPL. A 10-bit encode is required for live boundary corrections.

The automatic reader belongs to the standalone CLI. Library callers supply their own ROI events. Use the parameter parser or set the corresponding `SVT_AV1_USER_*` bits for explicit profile overrides.

## Validation

The short-clip checks covered presets 4, 6 and 11 with combined controls. Preset 6 also crossed the keyframe at frame 161. Fourteen control encodes across tunes 0–6 matched the previous build byte for byte with the new overrides omitted. All five manual tunes produced AV1 video with audio and subtitles in MKV. These checks establish functionality. File size and visual quality depend on the source and settings.

[Back to the project README](README.md)
