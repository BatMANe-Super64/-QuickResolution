# Quick Resolution v2.0

Adjust colour and sharpness while you play, or switch your Wii U’s TV resolution and jump straight back into the same game.

[**Download QuickResolution.wps**](https://github.com/BatMANe-Super64/-QuickResolution/releases/latest/download/QuickResolution.wps) · [Install](#install) · [Release notes](https://github.com/BatMANe-Super64/-QuickResolution/releases/latest)

## Install

1. Start with a Wii U running [Aroma](https://github.com/wiiu-env/Aroma) and the Wii U Plugin System (WUPS).
2. Copy `QuickResolution.wps` to `sd:/wiiu/environments/aroma/plugins/`. If you’re upgrading, replace the previous copy.
3. Restart your Wii U.

## In-game Quick Menu

Press **TV + ZL** on the GamePad to open the Quick Menu. Changes take effect immediately. You can compare profiles in the same scene without restarting the game.

| GamePad control | Action |
| --- | --- |
| TV + ZL | Open the Quick Menu |
| D-pad ↑ / ↓ | Switch between Colour and Sharpness |
| D-pad ← / → | Apply the previous or next profile |
| B | Close the menu |

**Try it first.** Leave Colour on **Stock** and switch Sharpness from **Stock** to **High Detail Lanczos**. Look at distant textures or fine lettering. Then try **Vivid Natural** for colour. Set either row back to **Stock** to restore its original look.

## Picture settings

Quick Resolution uses the Wii U’s display hardware without adding a shader pass. Your selections persist across game launches and reboots and are restored after you close the HOME Menu.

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
