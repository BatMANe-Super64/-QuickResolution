# Native Map Probe v0.0.59

This separate diagnostic does not change the recovery branch or alter the game's map presentation.
It validates two Wii U v208 instruction signatures from the Cemu GUI patch before sampling screen 42 from the research-documented UI manager. It also observes the known 192x192 map candidate binds, last slot-0 GX2 color target, and scan-out buffers. Texture-bind target association is only a proxy: display lists can delay execution.

## One capture
1. Replace the existing MapProbe.wps with the new test file (do not install both).
2. Launch BOTW normally and wait until gameplay is active.
3. For passive capture, hold TV and L and press Y. Walk for about two seconds, open the normal map (minus), wait about three seconds, close it and walk until the saved notification.
4. Retrieve native-map-probe.txt from the SD card. Repeating the chord appends another capture without rebooting.
5. If the SIGNATURE row shows verified=0, native UI memory inspection is skipped. The native callback hook is enabled only after both signatures and pane names match, the map mode is valid, and the entry instruction is safe to relocate.

No GX2CopySurface, GX2DrawDone, buffer writes, or per-frame SD writes. v0.0.54 conditionally installs two native pass-through instruction hooks, removed with the other hooks at title exit. The SD writer runs once after each capture. This is not a live map display build. The addresses and structure offsets are version-specific hypotheses, not proof of correct GamePad routing.

## Public research references
- [Cemu GUI patches](https://github.com/cemu-project/cemu_graphic_packs/blob/master/src/BreathOfTheWild/Graphics/patch_GUIAspectRatio.asm)
- [Cemu screen names](https://github.com/cemu-project/cemu_graphic_packs/blob/master/src/BreathOfTheWild/Graphics/patch_GUIScreens.asm)
- [WiiXLaunch v208 map pane notes](https://github.com/BladesawStudios/wiixlaunch-botw/blob/main/include/wiixlaunch/botw/gui/map_layer.hpp)
- [WiiXLaunch v208 symbol records](https://github.com/BladesawStudios/wiixlaunch-botw/blob/main/data/symbols-wiiu-v208.csv)

## v0.0.51

The v0.0.50 log did not distinguish unreadable instructions from a failed effective-to-physical translation. This build logs those separately, tests a known plugin data word, and uses the effective-address readability check on aligned words. It records a bounded histogram of map-candidate, TV, and DRC caller return addresses. The original signatures must still both match before the UI globals are dereferenced. A return address may belong to a shared wrapper/trampoline rather than the game. No native game function is patched or called.

## v0.0.52

The v0.0.51 capture proved the published link-time text addresses are unmapped on hardware, while the actual GX2 callers are mapped. Resolve against the loaded U-King RPX's textAddr via OSDynLoad_GetNumberOfRPLs and OSDynLoad_GetRPLInfo (the same patched loader APIs used by FunctionPatcherModule for offset-based hooks). Log module ownership and translate each observed caller into a link-time offset only if it is within the main executable text. A missing/ambiguous module or signature mismatch leaves UI inspection disabled. Candidate data roots must be within the reported main module's data range; native pane names still need verifying. No game code is patched, called or rewritten.

Reference: https://github.com/wiiu-env/FunctionPatcherModule/blob/main/source/PatchedFunctionData.cpp

## v0.0.53 — native layout pass correlation

Preserves the 10-second v0.0.52 capture. At the first capture, after verifying both v208 code signatures, both pane names and map mode, check the translated GameScene_Layout entry for a safe standard PPC prologue. Register one title/version-scoped FunctionPatcher hook for the documented layout delegate. A rejected or inactive hook leaves the original v0.0.52 diagnostics available. The hook calls the original exactly once with unchanged arguments and does not draw or redirect anything. Only during recording, inspect the documented step/pass and render-buffer metadata; correlate matching 192x192 candidate binds within the original callback on the same CPU thread. No lock is held across the original callback; fixed-size tables, no image reads, no GPU waits. 

Look for LAYOUT status=active, PASS step=1 pass=8, actual passTarget dimensions, and scoped candidate counts in each ROW. If no candidate is scoped, the bind may occur outside layout or through recorded display lists; do not infer absence of a map. The hook is not yet a map display implementation.

Reference: [WiiXLaunch layout callback](https://github.com/BladesawStudios/wiixlaunch-botw/blob/main/include/wiixlaunch/botw/graphics/gx2.hpp#L1117-L1223).

## v0.0.54 — native pane and DRC draw contexts

Hardware v0.0.53 captured 349/349 candidate binds within TV pass 8 and DRC draw passes 9, 13, 25 with no candidate binds. Preserve that layout hook and inspect the native map/icon pane virtual Draw and DrawSelf slots. The additional Pane::Draw hook is enabled only if at least one independently name-verified pane's virtual Draw slot matches the translated executable entry, that entry has a relocatable standard PPC prologue, and the version-scoped layout hook is active. The hook invokes the original exactly once with unchanged arguments. During recording, match only known pane pointers or a small DRC sampling window (first 32 draw calls per DRC pass/target). Log actual drawInfo addresses, pane names, call sites, visibility and vtable slots. No additional draws, pane mutations or render-state changes. Since the base Draw may be called by many panes, this second hook is a diagnostic, not intended for a release build. 

Read PANEHOOK, PANE lines, and per-interval mapDraws, iconDraws, drcPaneSamples. DRC samples are bounded, not exhaustive. A drawInfo pointer is valid only during the original render invocation, not a safe object to cache and reuse later.

## v0.0.55 — guarded opt-in native GamePad replay

The v0.0.54 hardware capture verified both named map panes use the same base Pane::Draw entry with zero this-delta, and both share the same TV DrawInfo. DRC pass 9 uses its own live DrawInfo and a RootPane whose normal-mode subtree includes Nt_GamePadBG_00 and T_Text_00. In ordinary TV+Y captures no rendering is injected. TV+Down starts a 10-second map-only trial; TV+Right starts a separate 10-second map-and-icons trial. Repeat any test chord during a running trial to cancel replay (capture still completes). No persistent enable, no new draws at boot or title transitions.

The original TV layout must have just completed on the same render thread with both visible, verified map panes and a shared DrawInfo. Only the next DRC pass 9 RootPane caller (confirmed link PC 03C54500) is eligible, and the original DRC root must have drawn the visible normal-mode background using that same live DRC DrawInfo. Fresh UI lookup must still confirm map mode 0, exact same source pointers and matching base Draw slots with zero delta. Consume the ticket once, then call the original Pane::Draw trampoline with the current DRC DrawInfo after the DRC root's normal drawing. Map-only first; icons optional. No manual render-state writes, no offscreen copy/readback or GPU synchronization, no game object rewrites. A new draw can still disturb the engine's GPU state or fail due to implicit TV-only context; this is an experimental opt-in trial, not a release. Geometry unchanged; map may appear small, clipped or misplaced. Do not open full-screen map during the first preview; mode 1 is intentionally skipped.

PREVIEW reports sourcePairs, DRCroots, backgroundMatches, attempts, mapReturned and iconReturned. DRC candidate binds, if present, indicate the original game renderer used during the preview, not proof of final display pixels. If the title locks up, restore v0.0.54. Standard TV+Y remains passive, and the hook remains pass-through outside the capture.

## v0.0.56 — hardware-proven trigger

The TV+D-pad test did not visibly arm on hardware. No native render-path changes from v0.0.55. Use TV+Y for map-only, TV+Y+X for map and icons, and TV+Y+L for passive capture. Hold any modifier before pressing Y; L takes priority. Repeat TV+Y to cancel replay during recording. The plugin announces its version and main shortcut at title initialization when the notification module is available, and capture activation reports 56. A missing notice does not itself establish that no log was produced.

## v0.0.57 — substitute verified GamePad text draw

v0.0.56 completed 129 native map replays inside DRC pass 9 but no visible map was reported. Replace only the visible T_Text_00 drawing call (verified caller and virtual DrawSelf) within the already-verified normal-mode GamePad background root, instead of appending after the root returns. The TV map and icons remain unchanged. If replay guards fail, draw the original text as normal. If the native call returns but the map is invisible, the text should disappear for the successful substitution frames, providing a visual control. TV+Y uses the live DRC DrawInfo; TV+X+Y additionally draws icons. Optional TV+ZR+Y uses the same-frame AppMap TV DrawInfo with the DRC text draw substituted, which may have hidden dependencies on the TV renderer and is a separate, higher-risk trial. TV+L+Y remains passive. No persistent mode or manual GPU state changes. The first 8 TV pass-8 invocations trace the innermost active native Pane::Draw for candidate 192x192 texture binds. Optional pass-through GX2 draw/display-list hooks count calls only during replay; metricsMask documents successfully installed hooks. Numeric zero means no calls observed through these hooks, not proof no GPU work executed. No image readbacks, copies or fences. The preview still ends automatically after the 10-second capture.

## v0.0.58 — substitute the actual live map picture texture

v0.0.57 showed text flicker, proving the DRC text substitution ran. All 127 map replays returned; 1706 indexed draw observations, but zero 192x192 candidate binds in the replay. The trace identified the actual P_MapCapture_00 picture and its native 192x192 unit-0 bind. TV+Y now selects mode 4: identify that picture dynamically during the first 8 TV layout passes, and refresh its original GX2Texture descriptor every frame while the native picture is drawn. The original game image is not copied, read back, converted or resampled by the plugin. Only a 156-byte CPU descriptor is copied; its image pointer and hardware texture registers are preserved. Within a fresh same-thread TV-to-DRC pair, scope only the verified Nt_GamePadBG_00 picture in DRC pass 9, allowing its original Pane::Draw to run unchanged except for substitution of the first valid unit-0 texture binding. No additional GPU draw calls. Suppress the verified T_Text_00 text pane only for frames where a replacement bind returned. The background's existing UV coordinates, vertex colors, material shader and geometry remain unchanged, so the map may initially be stretched, tinted, clipped or absent. The 10-second capture reports TEXTURE_ROUTE sourceUpdates, prepared, bound, returned, textHidden, original texture and source texture dimensions. TV+L+Y remains passive; TV+X+Y and TV+ZR+Y retain the earlier legacy replay experiments. Do not open the full map during mode 4. No persistent changes, no extra GPU copies or waits; hardware verification still required.

## v0.0.59 — stabilize the proven texture route

v0.0.58 displayed the live minimap on hardware. Captures had 299/300 source updates, 135/169 successful texture substitutions out of 298/297 DRC pass-9 callbacks, no failed prepared binds, and no guard failures. Decouple the TV source ticket from the DRC draw's CPU thread/root-pane observation. Publish the exact native texture descriptor upon completion of TV pass 8. A scoped DRC pass-9 owner may sample the newest complete descriptor (at most 120 ms old), even when the TV/DRC layout threads differ, provided the live map mode is 0, both verified pane identities still match and the named source picture is valid and visible. No texture pixel data is read or copied. The original picture draw must match the independently verified Nt_GamePadBG_00 name, visibility, base Draw and picture DrawSelf; suppress matching text only after a successful texture substitution in that DRC pass and DrawInfo. There is no longer a dependency on observing three separate root/normal/background callbacks in sequence, and text suppression is render-thread scoped rather than competing for the capture lock. The short descriptor publication lock never spans a native call. Avoid installing the five optional GPU draw/display-list metric hooks in mode 4; also skip the noisy GX2SetColorBuffer last-target heuristic while that trial is active. STABILITY reports source publication, actual DRC passes/background calls, same-source reuse, expiry, busy and mode/identity skips. The 10-second TV+Y trial and original geometry remain unchanged. This is still a guarded diagnostic build, not a persistent/release mode. If the gameplay state changes, stale sources expire and the original layout draws. The exact 0.0.58 artifact and commit remain the rollback baseline.


## v0.0.60 — persistent session toggle

Two v0.0.59 hardware captures returned 300/300 successful substitutions each, with no expiry, busy, guard or identity skips. TV+Y now toggles the validated native texture route on indefinitely for the current title session, then off to restore the original GamePad display. It starts off at title launch; no persisted SD setting. The normal-map-mode and 120 ms freshness guards remain active, so other map modes or missing sources fall back to the original draw. Reacquire source/background pane identities when native UI changes. The live path skips scan-out sampling, generic texture candidate tracing and pane diagnostics; the initial/recovery picture discovery is bounded per attempt, and unrelated layout passes do not populate diagnostic rows. The SD report worker and extra scan-out/target hooks are installed only when requesting the optional passive TV+L+Y 10-second diagnostic session. No additional GPU draw, texture image copy, GPU readback or rendering pass. The native picture's geometry and material remain unchanged, and native icon routing is deferred to a separate test. Hardware verification is still required for long-running toggle and UI transitions.


## v0.0.61 — native map feature inventory (passive opt-in)

The v0.0.60 persistent compass, breathing animation, native touch-to-switch and automatic fullscreen-map fallback are hardware-confirmed. Ordinary TV+Y retains that exact route. The v208 layout research identifies the native map picture and N_IconArea_00 icon subtree as distinct layers; markers, cursor and other UI may already be composited into another target or may draw straight into the TV layout. Do not assume the terrain texture includes them.

With the live map OFF, hold TV+L and press Y to start the ten-second passive capture. Stay in gameplay for about two seconds, open the fullscreen map for several seconds, then close it. The feature capture samples one settled TV pass-8 native Pane::Draw call tree in each observed map mode (0 and 1). It records pane names, real call ancestry, raw transform/visibility metadata, texture descriptors (all texture units and dimensions), and the most recent slot-0 color target on the same CPU thread. The report retains relevant map branches and their nearby siblings, including cursor/label/marker candidates. If no expected pane is observed it reports all sampled panes. The bounded tables indicate overflow explicitly. These are CPU-side observations, not proof of deferred GPU execution or a composited image. Read FEATURE, FPANE, FTEX and FEATURE_END in native-map-probe.txt.

No image data reads, copies, new draws, manual GPU state changes, layout mutations or icon rendering in this build. The additional inventory runs only in the passive capture; normal live mode has no inventory or logging. This build locates the native feature layers before choosing a rendering approach; it does not yet display additional markers or labels on the GamePad.


## v0.0.62 — independent probe shortcut

Hardware reported that TV+L+Y activated the live map rather than the passive mode, possibly because TV+L is claimed by another Aroma plugin. Keep the v0.0.61 renderer and feature inventory unchanged. TV+Y toggles the live map, TV+X starts the passive 10-second feature probe (with the live map off). Separate button-edge detection avoids relying on a three-button chord. If TV+X is pressed while the live map is on, prompt to turn it off first. Hold TV and tap X in gameplay; remain in gameplay for two seconds, open fullscreen map for five seconds, then close it and wait for the saved notification.


## v0.0.63 — lazy feature inventory allocation

The v0.0.62 build (#301) was reported to prevent Aroma boot. The new feature inventory added approximately 480 KiB of static pane and texture records in v0.0.61; this is a plausible startup memory pressure regression, not a confirmed cause. Move both capture tables to a checked, nothrow allocation performed only on an explicit TV+X passive probe, only while idle. Release the tables after the SD report finishes (before returning to idle) and at quiescent title exit. Decline the probe if allocation is unavailable. The native v0.0.60 texture route, TV+Y toggle, full-map fallback, and breathing/touch behaviour remain unchanged. No new boot-time allocations or renderer changes. If boot still fails, remove this plugin and restore the user-confirmed v0.0.60 artifact rather than modifying the rest of Aroma.
