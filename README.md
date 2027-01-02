# Quick Resolution

https://github.com/user-attachments/assets/91b0164f-b993-4523-ae0b-2cff7a457541

## Reshade Live / Sharpen Live

**0 extra shader passes. 0 extra draw calls for picture processing. 100 Percent WiiU.**

## Full Range RGB, Chroma Precision and Cinematic Colour Mastering

### Full Range RGB (0–255)

Quick Resolution enables full-range RGB HDMI output, using the complete 8-bit range from black (0) to white (255), rather than limited-range RGB (16–235). This provides a foundation for accurate black levels, clean tonal separation and cinematic colour mastering when the display is configured to match.

Set your TV or monitor's HDMI black level / RGB range to Full or the appropriate automatic setting. A range mismatch can produce washed-out blacks or crushed shadow detail. Full-range RGB is not HDR and does not increase the game's internal rendering precision.

### Chroma 4:4:4 Precision and Band Bypass

Quick Resolution exposes additional controls in the Wii U's native display pipeline to reduce chroma subsampling and colour bleed. Fine coloured lettering, thin lines and contrasting texture edges benefit from improved colour separation.

| Chroma setting | Description |
| --- | --- |
| Stock | Original display processing. |
| Chroma Precision (Chroma 4:4:4) | Disables subsampling in the supported display-controller path to preserve chroma detail. |
| Chroma Precision + Band Bypass | Adds a bypass of the supported band-processing path for further refinement of colour edges. |

Chroma controls target supported 720p and 1080p TV paths. Band Bypass is dependent on the active raster and is not available on every path. The Quick Menu (TV + ZL) includes a Chroma row alongside Colour and Sharpness.

### Cinematic Colour Mastering

Developed alongside full-range RGB output, the new cinematic collection focuses on tonal depth, controlled saturation and the separation of shadows, midtones and highlights. Rather than simply increasing global contrast, these profiles use the Wii U's native colour matrices and tone curves to bring out existing scene detail and preserve the artistic character of the image.

| New cinematic colour profile | Description |
| --- | --- |
| **Cinematic Tonal Depth** | Refined tonal separation across the image. |
| **Cinematic Highlight Depth** | Emphasizes upper-midtones and highlight definition. |
| **Cinematic Shadow Depth** | Emphasizes shadow and darker tonal separation. |
| **Cinematic Combined Depth** | Combines shadow and highlight depth into a single grade. |
| **Cinematic Final Depth** | Refined overall cinematic tonal balance. |
| **Cinematic Final Deep** | Deeper midtones and a richer tonal foundation. |
| **Cinematic Final Deep II** | Refined deep tones with balanced scene contrast. |
| **Cinematic Final Deep II Colour** | Deep cinematic tones with enhanced colour separation. |
| **Cinematic Final Deep II Neutral** | Deep cinematic tones with balanced, natural colour. |
| **Cinematic Final Deep II Gentle** | Deep cinematic tones with subtle colour enhancement. |
| **Cinematic Final Deep II Rich** | Deep cinematic tones with richer colour saturation. |
| **Cinematic Final Deep II Highlights** | Deep cinematic tones with enhanced highlight definition. |

All previous colour settings are retained. Colour mastering can be combined with the existing spatial microcontrast and hardware scaling profiles.

These enhancements operate in the native display pipeline, with **0 additional image-processing shader passes and 0 additional draw calls**. They do not change the game's rendering resolution or texture assets.

### Colour and spatial microcontrast

Quick Resolution enhances colour separation, texture definition and scaled image clarity using the Wii U's native display hardware.

- **Reshade Live** — real-time colour and tonal adjustment on TV and GamePad.
- **Sharpen Live** — selectable TV scaling and spatial microcontrast profiles.
- **Spatial Microcontrast** — improved definition of fine surface textures and distant detail.
- **Multi-scale spatial enhancement** — balanced definition across fine and broader image features.
- **Spatial Refined 36%** — refined texture clarity with restrained edge enhancement.

Colour, sharpness and chroma settings are independently selectable. The game's rendering resolution, textures and shaders remain unchanged.

[**Current stable download**](https://github.com/BatMANe-Super64/-QuickResolution/releases/latest/download/QuickResolution.wps) · [Development builds](https://github.com/BatMANe-Super64/-QuickResolution/actions) · [Install](#install) · [Release notes](https://github.com/BatMANe-Super64/-QuickResolution/releases/latest)

## How the Wii U does the work

**Reshade Live** uses the Wii U’s built-in colour processor. When you select a profile, Quick Resolution prepares the settings separately for the TV and GamePad. For a colour matrix, the CPU calculates how much red, green and blue to mix into each output channel. Some profiles also use lookup tables to adjust tones such as shadows and highlights.

**Sharpen Live** uses the Wii U’s TV scaler. Quick Resolution calculates the weights that tell the scaler how to blend neighbouring pixels when it resizes the image. Switching from Balanced Mitchell to High Detail Lanczos changes those weights while the game keeps rendering normally. Spatial Microcontrast adds normalized, zero-sum spatial enhancement to the interpolation kernel. It improves the visibility of existing detail, rather than increasing the game's rendering resolution.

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
| D-pad ↑ / ↓ | Switch between Colour, Sharpness and Chroma |
| D-pad ← / → | Apply the previous or next profile |
| B | Close the menu |

## Picture settings

Your selections persist across game launches and reboots and are restored after you close the HOME Menu.

| Setting | Output | Choices, including Stock |
| --- | --- | --- |
| Colour | TV and GamePad | 50 |
| Sharpness | TV hardware scaler | 20 |
| Chroma | Supported TV output paths | 3 |

### Colour

50 colour settings, including Stock, available on TV and GamePad.

| Colour profile | Description |
| --- | --- |
| **Stock** | Original Wii U colour presentation. |
| **Shadow Detail** | Brighter shadows with improved dark-area visibility. |
| **Deep Tone** | Deeper midtones and richer shadows. |
| **Balanced Contrast** | Balanced tonal contrast with natural midtones. |
| **HDR (SDR)** | Brighter shadows and midtones. |
| **HDR Ultra (SDR)** | Enhanced brightness and shadow visibility. |
| **High Contrast** | Pronounced separation between dark and light tones. |
| **Invert All Colours** | Photographic negative with inverted colours. |
| **Golden Hour** | Warm amber tones. |
| **Arctic** | Cool icy-blue tones. |
| **Velvet** | Violet shadows and rosy highlights. |
| **Cinema 35** | Cool teal shadows with warm highlights. |
| **Channel 0 Suppression** | Reduced channel 0 intensity. |
| **Channel 1 Suppression** | Reduced channel 1 intensity. |
| **Channel 2 Suppression** | Reduced channel 2 intensity. |
| **Silver Screen (Monochrome)** | Classic monochrome presentation. |
| **Sepia Gold** | Warm golden sepia tones. |
| **Classic Photographic** | Strong photographic contrast with subtle warmth. |
| **Muted Colour** | Restrained colour saturation. |
| **Vivid Natural** | Natural, richer colour saturation. |
| **Technicolor** | Bold, vivid colour saturation. |
| **OLED Cinema** | Rich colours and deep contrast. |
| **1920s Cinema** | Faded film appearance with warm tones and softened blacks. |
| **Old West** | Dusty copper tones and deep contrast. |
| **Flavour Country** | Strong orange warmth. |
| **Acid Trip** | Surreal colour shifts and pronounced contrast. |
| **Technicolor Noir** | Deep shadows, warm highlights and restrained colour. |
| **Bleach Bypass** | Cool, desaturated tones and strong contrast. |
| **Kodachrome** | Rich colour and warm slide-film tones. |
| **Pastel Cinema** | Soft highlights, lifted blacks and muted pastel colours. |
| **Midnight Blue** | Blue shadows with neutral highlights. |
| **Emerald Cinema** | Green shadows and warm highlights. |
| **Silver Gelatin** | High-contrast monochrome. |
| **Cinematic Teal & Orange** | Cool shadows and warm orange highlights. |
| **Velvia** | Rich saturation and pronounced contrast. |
| **Cinematic Detail** | Improved colour separation and gentle tonal contrast. |
| **Cinematic Matrix** | Enhanced colour separation with original tonal balance. |
| **Cinematic Tone** | Subtle cinematic tonal contrast with original colour balance. |
| **Cinematic Tonal Depth** | Refined tonal separation across the image. |
| **Cinematic Highlight Depth** | Emphasizes upper-midtones and highlight definition. |
| **Cinematic Shadow Depth** | Emphasizes shadow and darker tonal separation. |
| **Cinematic Combined Depth** | Combines shadow and highlight depth into a single grade. |
| **Cinematic Final Depth** | Refined overall cinematic tonal balance. |
| **Cinematic Final Deep** | Deeper midtones and a richer tonal foundation. |
| **Cinematic Final Deep II** | Refined deep tones with balanced scene contrast. |
| **Cinematic Final Deep II Colour** | Deep cinematic tones with enhanced colour separation. |
| **Cinematic Final Deep II Neutral** | Deep cinematic tones with balanced, natural colour. |
| **Cinematic Final Deep II Gentle** | Deep cinematic tones with subtle colour enhancement. |
| **Cinematic Final Deep II Rich** | Deep cinematic tones with richer colour saturation. |
| **Cinematic Final Deep II Highlights** | Deep cinematic tones with enhanced highlight definition. |

**HDR (SDR)** and **HDR Ultra (SDR)** adjust the brightness curve within SDR. They do not enable HDR output.

### Sharpness

20 selectable sharpness profiles, including Stock.

> **TV only · Requires 720p → 1080p scaling.** Set the Wii U’s TV output to **1080p**. Custom sharpness profiles apply when the TV scaler receives a 720p picture and scales it to 1080p. A native 1080p signal skips that step, so selecting 1080p alone doesn’t guarantee the filters will engage.

Here’s every setting in Quick Menu order.

| Sharpness profile | Description |
| --- | --- |
| **Stock** | Original Wii U scaling. |
| **High Detail Lanczos** | Crisp fine detail and texture definition. |
| **Balanced Mitchell** | Balanced clarity and softness. |
| **Crisp Catmull-Rom** | Clean, crisp edges and silhouettes. |
| **Reduced-ringing Lanczos** | Clear detail with reduced edge halos. |
| **Soft B-spline** | Soft, smooth image presentation. |
| **V Precision + Y** | Enhanced vertical detail and definition. |
| **V Ultra + Y** | Refined vertical clarity with smoother transitions. |
| **X Catmull-Rom** | Crisp horizontal detail. |
| **Y Smoothstep** | Smooth vertical transitions. |
| **Nearest** | Hard pixel boundaries and a pixelated appearance. |
| **Smoothstep Clean** | Clean edges and smooth detail. |
| **Smoothstep Detail** | Enhanced fine detail. |
| **Smoothstep Boost** | Stronger overall definition. |
| **Spatial Microcontrast 12%** | Gentle fine-texture enhancement. |
| **Spatial Microcontrast 24%** | Stronger natural texture definition. |
| **Spatial Fine 24%** | Enhanced small-scale texture detail. |
| **Spatial Multi-scale 24%** | Balanced detail across multiple spatial scales. |
| **Spatial Multi-scale 36%** | Stronger fine and broad texture definition. |
| **Spatial Refined 36%** | Refined natural texture clarity with restrained edge enhancement. |

Both settings are also available in Aroma under **V Ultra Colour (TV + GamePad)** and **TV Hardware Filter (experimental)**.

## Change TV resolution

**Save your game first.** Applying a resolution restarts the current game. Unsaved progress may be lost. If you’re on the Wii U Menu, Quick Resolution restarts the Menu instead.

1. Open the Aroma plugin configuration menu and select **Quick Resolution**.
2. Under **Display Resolution (staged until Apply)**, choose **1080p**, **1080i**, **720p**, **480p** or **480p 4:3**. Selecting a mode alone leaves the current output unchanged.
3. Select **Apply Resolution & Restart Game**.

**480p 4:3** can be selected directly from Aroma without visiting System Settings, particularly useful for native Virtual Console titles and 4:3 displays.

Only choose a mode your display supports. **1080i is experimental** and hardware validation is pending. There is no automatic rollback if your display loses the picture.

### Resolution switching benchmark

| Method | Measured time on Wii U |
| --- | ---: |
| Wii U System Settings | 59 seconds |
| Quick Resolution | 18 seconds |

Quick Resolution saved **41 seconds** in this Wii U Menu test. The System Settings measurement excludes the additional 10 seconds it took to open System Settings. Timings may vary.

## Requirements

- A Wii U running Aroma
- NotificationModule (`notifications.wms`) for the on-screen notification interface
- The WUT/WUPS plugin toolchain for local builds
- Docker for the provided container build workflow


## Still to do

**Some of the sepia filters need balancing  
** COLOUR AND Sharpness Doesn't work in some HOMEBREW installed titles Like Cuphead...yet.


## Build

With the Wii U development toolchain and WUPS dependencies installed, run the following from the repository root.

```sh
make clean
make
```

The build produces `QuickResolution.wps`. See the [Dockerfile](Dockerfile) for dependencies and [GitHub Actions](https://github.com/BatMANe-Super64/-QuickResolution/actions) for build artifacts.

## License

[GNU GPL v3.0](LICENSE) · Made by **Super64**
