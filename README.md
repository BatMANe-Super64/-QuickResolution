# Quick Resolution v2.0

## Reshade Live / Sharpen Live

**0 extra shader passes. 0 extra draw calls for picture processing. 100 Percent WiiU.**

The game keeps its own rendering resolution and shaders. Quick Resolution changes how the Wii U displays the finished frame.

Press **TV + ZL** on the GamePad and use **← / →** to see the picture change as you play. Press **↑ / ↓** to switch between the two controls.

- **Reshade Live** · Change colour on the TV and GamePad. Compare 26 settings, from Stock to Vivid Natural, Golden Hour and Silver Screen.
- **Sharpen Live** · Switch between 11 TV scaling options. Flip from Stock to High Detail Lanczos and watch fine textures come into focus.

[**Download QuickResolution.wps**](https://github.com/BatMANe-Super64/-QuickResolution/releases/latest/download/QuickResolution.wps) · [Install](#install) · [Release notes](https://github.com/BatMANe-Super64/-QuickResolution/releases/latest)

## How the Wii U does the work

**Reshade Live** uses the Wii U’s built-in colour processor. When you select a profile, Quick Resolution prepares the settings separately for the TV and GamePad. For a colour matrix, the CPU calculates how much red, green and blue to mix into each output channel. Some profiles also use lookup tables to adjust tones such as shadows and highlights.

**Sharpen Live** uses the Wii U’s TV scaler. Quick Resolution calculates the weights that tell the scaler how to blend neighbouring pixels when it resizes the image. Switching from Balanced Mitchell to High Detail Lanczos changes those weights while the game keeps rendering normally.

Quick Resolution writes these settings directly to the display controller. Once configured, the hardware applies them to each frame on its way to the display. The CPU doesn’t have to process every pixel, and the game doesn’t need an extra shader pass or draw call for the filters.

**We calculate the coefficients. The silicon does the work.**

## Install

1. Start with a Wii U running [Aroma](https://github.com/wiiu-env/Aroma) and the Wii U Plugin System (WUPS).
2. Copy `QuickResolution.wps` to `sd:/wiiu/environments/aroma/plugins/`. If you’re upgrading, replace the previous copy.
3. Restart your Wii U.

## In-game Quick Menu

| GamePad control | Action |
| --- | --- |
| TV + ZL | Open the Quick Menu |
| D-pad ↑ / ↓ | Switch between Colour and Sharpness |
| D-pad ← / → | Apply the previous or next profile |
| B | Close the menu |

**Try it first.** Leave Colour on **Stock** and switch Sharpness from **Stock** to **High Detail Lanczos**. Look at distant textures or fine lettering. Then try **Vivid Natural** for colour. Set either row back to **Stock** to restore its original look.

## Picture settings

Your selections persist across game launches and reboots and are restored after you close the HOME Menu.

| Setting | Output | Choices, including Stock |
| --- | --- | --- |
| Colour | TV and GamePad | 26 |
| Sharpness | TV hardware scaler | 11 |

### Colour

For subtle adjustments, try **Shadow Detail** or **Balanced Contrast**. For a more stylised look, try **Golden Hour**, **Silver Screen (Monochrome)** or **Old West**. **HDR (SDR)** and **HDR Ultra (SDR)** are SDR colour presets. They do not enable HDR output.

### Sharpness

Choose **Balanced Mitchell** for a softer alternative to **High Detail Lanczos**, or **Reduced-ringing Lanczos** if you notice halos around high-contrast edges. Other options include **Crisp Catmull-Rom**, **Soft B-spline**, **V Precision + Y**, **V Ultra + Y**, **X Catmull-Rom**, **Y Smoothstep** and **Nearest**.

Both settings are also available in Aroma under **V Ultra Colour (TV + GamePad)** and **TV Hardware Filter (experimental)**.

## Change TV resolution

**Save your game first.** Applying a resolution restarts the current game. Unsaved progress may be lost. If you’re on the Wii U Menu, Quick Resolution restarts the Menu instead.

1. Open the Aroma plugin configuration menu and select **Quick Resolution v.2.0**.
2. Under **Display Resolution (staged until Apply)**, choose **480p**, **720p**, **1080i (experimental)** or **1080p**. Selecting a mode alone leaves the current output unchanged.
3. Select **Apply Resolution & Restart Game**.

Only choose a mode your display supports. **1080i is experimental** and hardware validation is pending. There is no automatic rollback if your display loses the picture.

### Resolution switching benchmark

| Method | Measured time on Wii U |
| --- | ---: |
| Wii U System Settings | 59 seconds |
| Quick Resolution | 18 seconds |

Quick Resolution saved **41 seconds** in this Wii U Menu test. The System Settings measurement excludes the additional 10 seconds it took to open System Settings. Timings may vary.

## Build

With the Wii U development toolchain and WUPS dependencies installed, run the following from the repository root.

```sh
make clean
make
```

The build produces `QuickResolution.wps`. See the [Dockerfile](Dockerfile) for dependencies and [GitHub Actions](https://github.com/BatMANe-Super64/-QuickResolution/actions) for build artifacts.

## License

[GNU GPL v3.0](LICENSE) · Made by **Super64**
