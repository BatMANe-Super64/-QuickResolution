# Quick Resolution

https://github.com/user-attachments/assets/91b0164f-b993-4523-ae0b-2cff7a457541

## Reshade Live / Sharpen Live

**0 extra shader passes. 0 extra draw calls for picture processing. 100 Percent WiiU.**

## Full Range RGB, Chroma Precision and Cinematic Colour Mastering

> **Development preview — v2.2 RC4.** The following features are available in the [Repaint development branch](https://github.com/BatMANe-Super64/-QuickResolution/tree/experiment/repaint-rc2). The stable release and the existing profile counts below may differ.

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

Chroma controls target supported 720p and 1080p TV paths. Band Bypass is dependent on the active raster and is not available on every path. The Quick Menu (TV + ZL) includes a Chroma row alongside Colour and Sharpness in the development build.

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
| **Cinematic Final Deep II** | Further refinement of the deep cinematic tone curve. |
| **Cinematic Final Deep II Colour** | Combines the Deep II tone curve with the Cinematic Detail colour matrix. |
| **Cinematic Final Deep II Neutral** | Deep II with a neutral, luma-weighted 10% saturation boost. |
| **Cinematic Final Deep II Gentle** | Deep II with a restrained 5% saturation boost. |
| **Cinematic Final Deep II Rich** | Deep II with a stronger 15% saturation boost. |
| **Cinematic Final Deep II Highlights** | Alternative cinematic tone curve emphasizing highlight depth. |

All 38 previous colour settings are retained, bringing the development collection to **50 colour settings, including Stock**. Colour mastering can be combined with the existing spatial microcontrast and hardware scaling profiles.

**Recommended starting point:** Full Range RGB with a matching display setting, Chroma Precision, Cinematic Final Deep II Neutral and Spatial Refined 36% where supported.

These enhancements operate in the native display pipeline, with **0 additional image-processing shader passes and 0 additional draw calls**. They do not change the game's rendering resolution or texture assets.

### Colour and spatial microcontrast

**Richer colour. Clearer textures. Wii U hardware unleashed.**

Quick Resolution now addresses both colour separation and the soft appearance of scaled Wii U output, using the console's native display hardware.

- **Spatial Microcontrast** — six new sharpness profiles enhance small differences between neighbouring pixels, revealing existing texture detail across shadows, midtones and highlights.
- **Multi-scale spatial enhancement** — combines fine and broader spatial responses to bring out surface definition in grass, rocks, buildings, distant terrain, icons and lettering.
- **Spatial Refined 36%** — the flagship profile, refined through real Wii U testing to emphasize fine texture detail rather than broad edge sharpening. Its normalized kernel preserves flat-field brightness and minimizes sampling-phase error.
- **Three Cinematic colour profiles** — Cinematic Detail combines improved colour separation with a gentle contrast curve; Cinematic Matrix and Cinematic Tone let you use each component independently.
- **38 colour settings × 20 sharpness settings = 760 combinations**, including Stock. All previous colour and sharpness profiles are retained.

### Recommended: Spatial Refined 36%

1. Set TV output to **1080p** and open a game that uses 720p → 1080p scaling.
2. Press **TV + ZL** and select **Sharpness**.
3. Compare **Stock** with **Spatial Refined 36%** in the same scene.
4. Try **Spatial Microcontrast 24%** for a gentler alternative, or **Spatial Multi-scale 36%** for a different balance of fine and broader detail.
5. Choose your preferred Colour profile independently.

Look at the texture *inside* surfaces, not just their outlines. In real-hardware testing with Breath of the Wild, the refined profile made small surface features, distant ridges and interface icons appear more clearly defined, without the overly sharpened appearance of the wider experimental kernel.

The game keeps its own rendering resolution, texture assets, LOD and shaders. Quick Resolution changes how the Wii U displays the finished frame. Colour changes are available on both screens; spatial enhancement applies wherever the supported TV scaling path is active, not just in Breath of the Wild.

**No additional image-processing shader passes or draw calls.** The display controller performs the enhancement.

Press **TV + ZL** on the GamePad and use **← / →** to see the picture change as you play. Press **↑ / ↓** to switch between the two controls.

### TV · Bring back the colour and bring out the texture

If the picture looks washed out, start with **Vivid Natural**. Look at the greens in a sunlit field or the warm tones in a wooden deck. Then leave Colour where it is and switch **Sharpen Live** from **Stock** to **Spatial Refined 36%**. Look again at the blades of grass, the wood grain and the rigging against the sky. Compare with **High Detail Lanczos** to see the difference between conventional interpolation and spatial microcontrast.

### GamePad · Richer colour and clearer detail

If the GamePad picture feels soft, try **Reshade Live**. Switch Colour from **Stock** to **OLED Cinema** and watch how lettering stands out against a busy background. Deeper shadows and richer colour can make fine details look sharper at the GamePad’s native resolution. Try **Vivid Natural** for a gentler boost.

Choose from **[38 colour settings](#colour)** on both screens and **[20 sharpness settings](#sharpness)** on the TV. Custom TV sharpness requires the Wii U to scale a 720p picture to 1080p.

The feature list below reflects the current development branch; the latest published stable release may not yet include the newest profiles.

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
| D-pad ↑ / ↓ | Switch between Colour and Sharpness |
| D-pad ← / → | Apply the previous or next profile |
| B | Close the menu |

**Try it first.** Leave Colour on **Stock** and switch Sharpness from **Stock** to **Spatial Refined 36%** or **High Detail Lanczos**. Look at distant textures or fine lettering. Then try **Vivid Natural** or **Cinematic Detail** for colour. Set either row back to **Stock** to restore its original look.

## Picture settings

Your selections persist across game launches and reboots and are restored after you close the HOME Menu.

| Setting | Output | Choices, including Stock |
| --- | --- | --- |
| Colour | TV and GamePad | 38 |
| Sharpness | TV hardware scaler | 20 |

### Colour

**One scene, 38 settings.** Find a spot where sunlight cuts across a shadow. Press **TV + ZL**, select **Colour** and tap **← / →**. Watch the same light turn amber in **Golden Hour**, ice blue in **Arctic**, then split into cool shadows and warm highlights in **Cinema 35**. You can do it all while the game keeps running.

Here’s every setting in Quick Menu order, available on both TV and GamePad.

| Colour profile | What to look for |
| --- | --- |
| **Stock** | The original Wii U picture. Start here for a direct comparison in the same scene. |
| **Shadow Detail** | Lifts darker tones so you can pick out stonework in a dim corridor. |
| **Deep Tone** | Darkens midtones for richer shadows and a moodier picture. |
| **Balanced Contrast** | Gently deepens shadows and brightens highlights while keeping midtones close to Stock. |
| **HDR (SDR)** | Lifts shadows and midtones for a brighter picture in SDR. |
| **HDR Ultra (SDR)** | A stronger lift than HDR (SDR), especially in dark areas. |
| **High Contrast** | Pushes dark and light tones further apart for bold silhouettes. |
| **Invert All Colours** | Turns the entire picture into a photographic negative. |
| **Golden Hour** | Warms the scene with amber light. Try it on grass, stone and sunlit rooftops. |
| **Arctic** | Adds an icy blue cast to water, snow and moonlit scenes. |
| **Velvet** | Pairs violet shadows with rosy highlights. |
| **Cinema 35** | Pairs cool teal shadows with warm highlights. Look for the split where sunlight meets shade. |
| **Channel 0 Suppression** | Dials back channel 0 through the midtones, leaving the other two channels dominant. |
| **Channel 1 Suppression** | Dials back channel 1. Compare it with the neighbouring settings to see how the colour balance shifts. |
| **Channel 2 Suppression** | Dials back channel 2 for the third variation on the same effect. |
| **Silver Screen (Monochrome)** | Strips away colour so light, shadow and texture carry the scene. |
| **Sepia Gold** | Adds a golden tint to a nearly monochrome image, like a warm photographic print. |
| **Classic Photographic** | Combines strong contrast with a faint warm tint for a darkroom look. |
| **Muted Colour** | Softens intense colours while keeping the scene in colour. |
| **Vivid Natural** | Gives foliage, skies and clothing a gentle boost in saturation. |
| **Technicolor** | Doubles the saturation boost of Vivid Natural for bold arcade colours. |
| **OLED Cinema** | Combines the colour of Vivid Natural with stronger contrast. Pair it with a Sharpness profile to tune edges separately. |
| **1920s Cinema** | Lifts the black level slightly and adds a warm tint for a faded film look. |
| **Old West** | Deepens contrast and adds a dusty copper tint. Try it on timber, leather and desert landscapes. |
| **Flavour Country** | Turns up the heat with a strong orange cast while keeping the scene in full colour. |
| **Acid Trip** | Remaps each colour channel differently for surreal hues and punchy contrast. |
| **Technicolor Noir** | Deep shadows and warm highlights with restrained colour. Try a street scene after dark. |
| **Bleach Bypass** | Cooler tones, muted colour and hard contrast bring out concrete and steel. |
| **Kodachrome** | Warm highlights and richer colour give sunlit landscapes a slide-film look. |
| **Pastel Cinema** | Lifted blacks, softer highlights and muted colour for a faded pastel palette. |
| **Midnight Blue** | Blue shadows deepen the mood of night scenes while highlights stay neutral. |
| **Emerald Cinema** | Green shadows and warm highlights give forests a cinematic tint. |
| **Silver Gelatin** | High-contrast monochrome. Compare it with Silver Screen on clouds and stonework. |
| **Cinematic Teal & Orange** | Cool shadows and warm highlights pull in opposite directions. Try a sunset over water. |
| **Velvia** | Strong saturation and punchy contrast bring out foliage and blue skies. |
| **Cinematic Detail** | Rec.709-weighted TV colour separation and a gentle S-curve; native GamePad luma retained. |
| **Cinematic Matrix** | The Cinematic colour matrix with the stock tone response. |
| **Cinematic Tone** | Gentle, near-stock S-curve contrast with the stock colour matrix. |

**HDR (SDR)** and **HDR Ultra (SDR)** adjust the brightness curve within SDR. They do not enable HDR output.

**Try this pairing** — select **OLED Cinema** for colour and **High Detail Lanczos** for TV sharpness. Look at distant roof tiles, wood grain or lettering, then switch one setting at a time back to **Stock** to see what each one adds.

### Sharpness

**20 ways to see the same scene.** Look past your character at the grain in a wooden door, the rigging on a ship or the lettering on a distant sign. Open **TV + ZL**, select **Sharpness** and tap **← / →** to compare how the Wii U scales those details in real time.

> **TV only · Requires 720p → 1080p scaling.** Set the Wii U’s TV output to **1080p**. Custom sharpness profiles apply when the TV scaler receives a 720p picture and scales it to 1080p. A native 1080p signal skips that step, so selecting 1080p alone doesn’t guarantee the filters will engage.

Here’s every setting in Quick Menu order.

| Sharpness profile | What to look for |
| --- | --- |
| **Stock** | The Wii U’s original scaling. Use it as your reference for fine textures and text. |
| **High Detail Lanczos** | Brings out fine detail in wood grain, stonework and distant roof tiles. Start here for a crisp picture. |
| **Balanced Mitchell** | Balances definition and softness. Try it on foliage or hair if fine edges look too busy. |
| **Crisp Catmull-Rom** | Gives outlines a crisp, clean shape. Look at lettering, character silhouettes and thin railings. |
| **Reduced-ringing Lanczos** | Blends Lanczos with linear scaling to tame bright or dark halos. Try it on branches against a bright sky. |
| **Soft B-spline** | Smooths hard edges and fine texture. Try it on noisy backgrounds or pre-rendered video. |
| **V Precision + Y** | Blends Lanczos, Catmull-Rom and Smoothstep for vertical scaling, with more weight on Lanczos. Watch the gaps between horizontal slats. |
| **V Ultra + Y** | Shifts some of V Precision’s Lanczos weight to Smoothstep. Compare the two on stair edges or rows of bricks as you move. |
| **X Catmull-Rom** | Uses Catmull-Rom on the horizontal axis. Look at the upright strokes of letters and the edges of fence posts. |
| **Y Smoothstep** | Uses a smooth transition between rows. Watch thin horizontal lines, like roof edges or the bars of a HUD. |
| **Nearest** | Keeps pixel boundaries hard by picking the nearest source pixel. Try it on pixel art. At 1.5× scaling, some pixels appear wider or taller than others. |
| **Smoothstep Clean** | Combined sharpening preset. |
| **Smoothstep Detail** | Combined sharpening preset. |
| **Smoothstep Boost** | Combined sharpening preset. |
| **Spatial Microcontrast 12%** | Gentle spatial enhancement of fine texture differences. |
| **Spatial Microcontrast 24%** | Stronger natural-looking texture definition. |
| **Spatial Fine 24%** | Favors smaller spatial features at fractional sampling phases. |
| **Spatial Multi-scale 24%** | Combines fine, medium and wide spatial enhancement. |
| **Spatial Multi-scale 36%** | Stronger multi-scale detail with less wide-radius emphasis. |
| **Spatial Refined 36%** | Recommended flagship: fine-weighted multi-scale microcontrast for natural-looking texture definition, with first-moment-aware coefficient quantization to minimize sampling-phase error. |

**Try it in motion.** Leave Colour on **Stock** and slowly pan across a treeline. Start with **Spatial Refined 36%** for leaf detail, switch to **High Detail Lanczos** to check the skyline for halos, then try **Balanced Mitchell**. Pick the one you like best while the camera moves.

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
