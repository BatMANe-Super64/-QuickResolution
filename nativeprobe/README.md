# Native Map Probe / Sheikah Slate U v0.0.179

v0.0.179: first guarded one-tap equipment test. Wait for exact owned unequipped pouch item after cursor arrival; use ordinary native A action, confirm only if the same item, exact English Equip first-option text and actual native focus coincide. No writes to pouch or game data. Restrict inventory mirror ownership to current verified inventory layout, retaining it during B popup cancel.

v0.0.178: v177 identified exact selected PouchItem at the inventory receiver +0x1B80; record the pre-A focus and allow the exact hardware-confirmed equip flag wrapper signature and caller. Preserve forwarding and capture only while manually armed.

v0.0.177: restore recording, saving and save-result notifications for the experimental trace only. A fresh TV+ZR after a successful save arms the next recording directly.

v0.0.175: capture verified live inventory slots 0x2E/0x2F, read the documented pouch list and observe the native equipment actor/flag calls only if the v208 caller and prologue pass. Exit inventory before saving so deferred actor requests can be recorded. No auto-equip yet.

v0.0.174: remove the unnecessary mirror-receiver prerequisite from the armed A-edge trace; capture both inventory registry candidates on TV submission.

Experimental inventory equip evidence build: arm TV+ZR in gameplay, open inventory, tap an unequipped weapon, wait for the cursor, press A to open the native action menu, wait one second, press A to equip, wait one second. Optionally select food and open its action menu without consuming it. Save with TV+ZR. The bounded EQUIP_TRACE records native receiver/registry snapshots and visible pane identities after physical A edges; it does not inject input or equip anything automatically. The v0.1 RC remains unchanged on experiment/native-map-route.

Current experimental build: live full-screen 854x480 GamePad map with one fixed 480x270 internal native render target at every zoom level, touch selection, native single-A travel, B cancellation, zoom, cache handoff reuse, retained map for mapless interiors, and TV scan mirroring for fast travel and paused map/inventory menus. Slate is disabled on first use; enable it in Aroma configuration before launching BOTW. The saved preference is applied automatically on each launch, including early title/save-load mirroring. TV+Y is a temporary session toggle when enabled. TV+X+Y optionally toggles between HD and stock 192x192. Native HD guards retain the stock fallback. Install only MapProbe.wps.

Optional Slate Pro HUD (off by default): keep the in-game HUD setting on **Normal** and enable **Slate Pro HUD (game HUD:PRO)** in Aroma. The label describes the plugin-provided Pro appearance, not the native game setting. Only confirmed TV HUD groups and the final TV minimap picture draw are suppressed; the native map target, sensor update and normal HUD engine remain active. This experimental option does not modify the native Pro setting or request activation of native screens. Full-map, inventory and loading routes are unchanged.

Sensor pulse: restored the original v164 blue (RGB multiplier 0.16, 0.34, 1.0). Existing timing and native sensor scope remain unchanged; hardware feedback described it as tight. Exact audio-event synchronization has not been measured.

Config changes apply immediately in RAM. A sleeping, event-driven worker saves the preferences after the config menu closes, avoiding the synchronous SD write in the close callback; pending writes are completed at orderly title exit. No periodic preference polling.

Pro HUD compass cleanup: when the verified gameplay AppMap root is active, skip indexed TV-output draws only, including remaining compass decoration. Keep all pane callbacks, source texture binds, offscreen terrain and relocated map icons. Normal HUD, inventory and full-screen map are unchanged. Hardware test required.

Clean notification release behavior: retain the launch activation notice and player-facing selection/travel prompts (including travel unavailable). Diagnostic map/inventory coordinates, cache/HD status, guard/error messages and manual trace status popups are silenced; the underlying guards and opt-in diagnostic capture remain intact. No new overlay or rendering operations.

Faster full-screen map touch tracking: long pans reach 100% native stick deflection earlier (previously 90%), steering easing is more responsive, and the minimum settle wait is 160 ms (previously 200 ms) with the existing velocity-based coast check retained. Close-range gain, predictive braking, snap tolerance, physical cancellation, timeout, and travel/inventory paths are unchanged. Hardware retest required.

Aroma version 0.1 release candidate (internal build v0.0.172). On return from the config menu, stale plugin-owned input tickets are released if there is no fresh interactive Slate surface. Original VPAD input is forwarded until a real live map or verified native menu returns; generic mirror/frozen-map frames do not claim interactive input. No new GPU operations. Hardware regression test: die, return to title, open/close Aroma, navigate and load the save again.

## Historical diagnostics and implementation notes

The following research notes and capture instructions are retained from earlier diagnostic versions; they do not describe the current live-map feature set.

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


## v0.0.64 — opt-in move existing native icon branch into the terrain capture

The v0.0.63 hardware feature capture succeeded in modes 0 and 1 with no table overflow. N_IconArea_00 is an empty native pane in both sampled draws; its sibling N_MapIcon_00 contains Pa_MapIcon_00, the actual icon/name/player/marker subtrees. In normal gameplay the sampled branch has eight native texture binds into the TV target (player and lab marker); the terrain is assembled separately in the existing 192x192 capture surface, then P_MapCapture_00 samples that surface in the TV layout. Fullscreen mode uses a 1500x720 capture at the same image address and many more native marker draws, with gameplay-hidden labels/stamps unlocked by the game's own UI state. Do not attempt this route in fullscreen mode.

TV+Y preserves the v0.0.60 live compass. With that map ON, hold TV and press X for a bounded 300-TV-pass native marker relocation trial; repeat X to cancel. TV+X while map OFF retains the passive feature probe. The trial lazily installs only the color-target observation hook (no scan-out hook/worker or extra GPU draws added by the normal live mode). Observe and name-verify the actual marker subtree under N_Cut_01 and its child Pa_MapIcon_00, in the same native TV layout. On a later pass, at the return of the verified Pa_Map_00 subtree inside N_Capture_00, require map mode 0, same live UI pointers and DrawInfo, exact native Draw slots, matching raw local transforms of the two cut panes and map/icon layout panes, and a last observed same-thread slot-0 target of 192x192 whose image equals the live map texture observed in the previous pass. Then move the existing native N_MapIcon_00 original call to that point. Suppress its exact later original TV call once, using the same TV callback, root identity and DrawInfo. No manual target changes, viewport/projection changes, GPU readback, copies, pane edits or added render pass. No additional draw calls intended on successful relocated frames; a mismatch in the later original callback or target change ends the trial. The notification reports moved, skipped (the original draw suppressed), texture binds, target miss, guard, fault. A zero moved count is a safe refusal, not a visual test failure. This is an experimental relocation and may render icons with different clipping/quality or no visible icons; the native matrix/projection and GPU execution target are not yet hardware-validated. The normal compass and original TV UI are untouched when the trial is off. Native gameplay never draws many of the fullscreen-only label/marker panes, so displaying those is a separate feature after proving the relocation.


## v0.0.65 — earlier relocation and native geometry observation

Hardware v0.0.64 returned 299 relocated and 299 suppressed native marker calls, 2392 texture binds (eight per relocation), zero target misses, one initial discovery guard and zero faults. Nevertheless, markers disappeared from the TV compass and did not appear on the shared GamePad map. Therefore the CPU-side relocation itself succeeded but visible output did not; the last observed color target alone does not establish correct projection, clipping, context or GPU execution.

Keep TV+Y and the normal native map unchanged. TV+X while ON runs the same bounded trial but moves the verified marker subtree earlier, at the return of N_Field_00, while its original Pa_Map_00 parent is still drawing into the existing native capture. The same prior-frame identity, exact 192x192 target image, mode, DrawInfo, transform and suppression guards still apply. No manual viewport, shader, scissor, context or game-object writes. Only selected panes and uniform uploads during the first three TV callbacks are sampled, including one original native marker frame and the attempted relocated frame. Record bounded raw pane/DrawInfo words, observed same-thread GX2 viewport/scissor/context calls, and vertex uniform uploads from selected actual picture panes. Report the successfully installed hook bitmask; missing or deferred calls do not prove the GPU state was unchanged. Allocate the diagnostic memory and start the writer only at explicit trial activation; no added startup buffer. The separate report `native-map-geometry.txt` saves asynchronously after the trial. TV+X while OFF still performs the earlier feature inventory. Correct icon visibility remains experimental.


## v0.0.66 — native marker model-coordinate rebase

The v0.0.65 capture again gave 299 relocated / 299 suppressed calls, eight binds each, no target miss/fault. Both the terrain and relocated marker draws observed the exact same 192x192 target, viewport and scissor. The raw native Pane 3x4 matrix at +0x48 confirmed why the output is invisible: the terrain layout's world origin is (0,0,0), while the matching icon layout has approximately (510,-240,-989.092). The native picture shader model uploads at GX2SetVertexUniformReg offsets 12/16, 12 words, match those world matrices. Capture DrawInfo uses an orthographic projection; moving the original TV-space model there leaves the icons outside its bounds.

For the opt-in trial, require the live Pa_Map_00 and Pa_MapIcon_00 world 3x3 bases to match as well as all prior guards. Derive their live translation difference. Only within the relocated marker subtree, on the verified TV thread, intercept the existing 12-word native model register upload at offsets 12/16. Compare all twelve incoming floats against the currently drawing pane's read-only world matrix (small numerical tolerance), or its already rebased equivalent. Forward a small aligned temporary matrix with just the three translations rebased. No pane/object changes, no shader replacement, no new draw or target changes, no image copies or GPU readback. The original register upload is replaced, not duplicated. Stop and leave the later native TV marker draw intact if the target changed, a candidate model upload failed the match, or no model uploads were validated. This safety fallback can execute both original calls on the single failed attempt. TV+Y and normal mode remain as before. TV+X while ON starts the short rebase trial; report moved/skipped, rebased/local/reject and faults, and upload native-map-geometry.txt. Capture only model/projection uniform uploads during the first three passes to avoid prior table overflow. Correct visible pixels and icon alignment still need hardware verification.


## v0.0.67 — persistent native gameplay markers

Hardware v0.0.66 confirmed visible native icons on both the TV and GamePad. The report recorded 299 relocated and suppressed original calls, 2,392 corrected model uploads, no rejected uploads, no target misses and no faults. Rollback: commit `8eafe60f0d6ec1f02a305224ba024c387f66ad42` (Actions run 52006623556).

TV+Y now enables the live map and the proven marker rebase indefinitely for the title session. TV+X while ON toggles markers independently; TV+X while OFF retains the opt-in passive feature inventory. On a safety fault, marker routing stops and the original TV icons remain available while the terrain compass stays enabled; TV+X can retry. Mode 1 and invalid UI/target identities still refuse the move and normal map mode can reacquire after fullscreen-map exit. No 300-pass limit, geometry allocation, geometry logging or additional viewport/scissor/context/uniform-block hooks for normal live use. Only the existing slot-0 target observation and model-register hook are installed lazily on map enable. No new GPU pass, texture image copy, readback or duplicated draw on a successful move. The GamePad still samples the live native map texture, preserving its automatic gameplay zoom and the original breathing/touch behavior. Manual zoom buttons are a separate pending feature: the game-driven zoom control and safe left-side touch/visual routing must be verified rather than guessed. This build does not add magnifier controls or change native zoom.


## v0.0.68 — native minimap-scale control test

v0.0.67 was hardware-confirmed ALL PASS, including persistent terrain and markers on both displays, native breathing and automatic zoom, touch-to-switch, independent marker toggle and fullscreen-map fallback. Rollback commit `b3168e5e41622dbc539812cdf8bf4fba1f43ad0b` / Actions run 52010051278.

The Wii U v208-specific [ChangeMiniMapScale action](https://github.com/Producdevity/botw-wiiu-decomp/blob/97d754604faec628db6abaaabee361237c1f4408/src/Game/Actor/Action/actionChangeMiniMapScale.cpp) documents a call from 0x02136C20 to 0x02E17504 with (ScaleLevel, 0). The [game data declaration](https://github.com/MrCheeze/botw-tools/blob/39e57e4731add15b9a0dcedb5dd136215aaba7c7/gamedata/s32_data_0.xml) identifies `App_Map_ForceSetScaleLevelWhenMiniMap` as a program-readable/writable s32 with minimum -1, maximum 3, initial -1 and IsSave=false. Game event data independently uses values 3 and -1. [WiiXLaunch v208 game data research](https://github.com/BladesawStudios/wiixlaunch-botw/blob/0e76240658fa88f59e80b1468196de74d427e38c/include/wiixlaunch/botw/game/gamedata.hpp) documents the s32 by-name reader's signature and read-core offsets. No new GPU rendering, image access, pane writes, code patches or startup hook installations are used by zoom.

While TV+Y live compass is ON in ordinary gameplay, TV+Up selects native level 0 from automatic (-1), then 1, 2, 3. TV+Down reverses the sequence (from automatic it selects 3). TV+Right requests auto (-1), only if the plugin owns the current forced level. This is deliberately a numeric-level calibration, not a promise of which direction maps to zoom-in; verify actual scale/visible coverage on both displays. Every command validates the existing v208 signatures, the actual relative BL to the dedicated setter and the original action's zero second argument, a ready named map UI, fresh source (for steps), data manager, s32 store, and the current flag via the documented native reader. Only an edge-triggered input calls the setter, once. If the game independently owns a forced non-default zoom, decline rather than overwrite it. Read-back notifications distinguish confirmed values from requests. TV+Y off attempts to restore auto if the same game data manager still holds our level; the non-save flag is not intentionally persisted. If a guard fails, the verified v0.0.67 map/markers remain unchanged. Use ordinary exploration away from special event scripted zoom. The left-side magnifier/touch controls are not yet drawn in this diagnostic build; their visual placement and zoom direction will follow the hardware calibration.


## v0.0.69 — zoom reset chord adjustment

TV+A replaces TV+Right for restoring automatic native minimap scale. The TV+Right chord is no longer captured by this plugin. All v0.0.68 map, marker, zoom-level tests, safety guards and other controls are otherwise unchanged. This remains a scale calibration build, without touchscreen magnifier buttons.


## v0.0.70 — exclusive Slate touchscreen and two magnifier buttons

v0.0.69 was hardware-confirmed to zoom both maps, with level 0 widest and level 3 closest. Rollback commit `09c659ab5a57882fc49a143ad6298e25f63154ed` / Actions run 52011911909.

TV+Y ON now consumes the game's VPAD touch data (normal and both filtered samples) for the entire active Slate session; the native touch-to-play screen switch is disabled while Slate owns touch. TV+Y OFF restores stock touch processing after the current contact releases. This includes the stock message fallback when the fullscreen map is open: touch does not switch gameplay while Slate remains ON, and the magnifiers are only active when the live map and controls were drawn recently. Physical gameplay buttons are otherwise unaffected.

The plugin creates a single small original transparent RGBA UI texture (384×216, allocated lazily on map activation) containing two generic magnifier controls at the left edge of the GamePad. The existing suppressed T_Text_00 native UI slot is reused to draw the original verified GamePad background picture with this alternate texture descriptor. This is one UI picture call relative to the live-map-only v0.0.69; no second map draw, new GPU rendering pass, game image copies, readback or shader replacement. The original background geometry/material controls placement/opacity, so actual button visibility and hit alignment need hardware testing. No touch zoom command is dispatched unless that picture returned a verified replacement bind recently. TV+B toggles the experimental button artwork and touch hit actions off/on without unblocking stock touch switching. Use TV+Y OFF to release the touchscreen. If the native material renders transparent pixels incorrectly, TV+B returns to the verified terrain/marker route.

Touch is calibrated to 854×480 using VPADGetTPCalibratedPointEx. New contacts only; dragging or holding does not repeat. Upper magnifier zooms closer (+1), lower magnifier zooms wider (-1), clamped to manual levels 0..3. From AUTO the first directional input chooses the requested extreme (3 closer or 0 wider); the native effective auto level is not yet exposed by the override flag. TV+Up/Down now use the same non-wrapping directional logic; TV+A restores auto. The previously validated native setter and read-back/ownership guards are unchanged. The touch pathway is preparation for pin, stamp and travel selection, not an implementation of those features.


## v0.0.71 — restore the verified map draw; isolate touch zoom

Hardware v0.0.70 confirmed that stock touch-to-play was disabled, but a white overlay obscured the live map; roads and icons remained faintly visible. Remove the extra background-picture draw and all of its generated texture allocation, texture substitution and invalidation code. The original native texture substitution and marker route remain unchanged. No extra UI draw, map rendering pass, image copy or GPU readback.

Touch zoom is now independent of artwork. TV+Y ON consumes stock touch samples and enables two **invisible test zones** on the left side of the 854×480 GamePad: x=14–92, y=156–228 (closer) and y=242–314 (wider). Touch once, release, repeat. The existing verified native map draw and successful stock text suppression refresh the short touch-eligibility timestamp; no fresh map means no touch zoom. TV+B toggles touch zoom without releasing exclusive touchscreen capture. TV+Y OFF restores stock touch after release. TV+Up/Down and TV+A retain the manual scale and auto-reset controls; touch presses give the same native level notification. The magnifier artwork is intentionally absent until a safely bounded visual control can be validated separately. Hardware testing is required.


## v0.0.72 — one-frame native DRC button geometry probe

Hardware v0.0.71 confirmed the clean terrain and working touch zoom. Retain its renderer and invisible touch zones exactly. The intended visual controls are now simple original + and − symbols on the left, rather than magnifiers. No visual overlay is drawn in this build.

With Slate ON in ordinary gameplay, hold TV and press ZR once. Capture the next completed live DRC background picture whose texture swap succeeded and stock text was hidden. A bounded report records the live target dimensions, native picture and DrawInfo words, the original and substituted GX2Texture descriptors (metadata only, never texture contents), model/uniform uploads, actual direct draw or display-list calls, and observed viewport/scissor/context changes. Only one frame is published asynchronously to `native-drc-controls.txt`; no logging on ordinary activation. Optional observation hooks install only on demand, with their masks recorded. Unobserved state is unknown, not a safe basis for a clipped replay. No game object writes, additional draws, new render passes, image copies or readbacks. TV+B continues to toggle the invisible touch controls. This capture is required to choose a safely bounded visual draw rather than repeat the white full-screen overlay.


## v0.0.73 — bounded native +/- geometry

The v0.0.72 hardware capture verified the 854x480 DRC target, 1280x720 centered native background quad, matching 3x4 model at uniform offset 12, perspective projection at 28, and local rectangle at 56. One native unit-0 bind replaces a grayscale 854x480 picture with the RGB 192x192 live map, and one indexed primitive (mode 19, four indices, one instance) follows a 320-byte native display list. No viewport/scissor state was observed; do not assume it is known.

Return to the hardware-confirmed v0.0.71 renderer and touch input. Instead of replaying the full-screen background picture or using an unverified scissor, immediately after its original native indexed draw, issue one extra indexed quad using the same live index buffer, shader, sampler and target. Validate the exact DRC target, pane/world-matrix agreement, native model/projection/local rectangle, texture bind shape, gameplay map mode, primitive signature and previous matching text suppression. Scale and translate only the model into the two existing left touch zones (x=14–92, y=156–314); then rebind the exact original map texture and model before returning. No extra picture traversal, display-list replay, target/viewport/scissor manipulation, new map pass, image readback or texture image copying. The original + and − symbols are generated in a small opaque 64x128 RGBA texture on demand, matching the map descriptor's constant-one alpha selection. If any guard or allocation fails, no extra draw occurs; touch zoom remains available. One additional GPU quad and two pairs of state uploads are used only when artwork is enabled. No normal diagnostic worker or SD capture is added.

TV+Y enables Slate, including the artwork trial. TV+B hides/shows artwork independently of touch zoom; the OFF notification includes the number of completed optional draws. TV+X toggles native markers, TV+A restores auto zoom. TV+Up/Down and both touch zones retain the v0.0.71 behavior. The artwork is an experimental small control strip, not a reconstruction of a specific game interface. Hardware verification of symbol appearance, alignment and performance is required.


## v0.0.74 — texture-free +/- glyphs

Hardware v0.0.73 confirmed the bounded white artwork is visible, both touch controls work and the terrain remains visible. The generated RGBA texture did not show its intended glyphs. Rather than continue experimenting with plugin texture allocation, remove it entirely. Keep the working native quad, projection guards, native map engine, original touch hit boxes and artwork toggle. The plain white + and − consist of three small 34×6 / 6×34 pixel rectangles, centered in the two larger touch zones, with no panel covering the map.

Use the same GPU-visible native source image and exact descriptor already sampled by the GamePad. In a temporary CPU descriptor, verify the original SQ_TEX_RESOURCE_WORD4 packed selectors match 0,1,2,5, then select constant one (5) for all four components, keeping every other register and image pointer unchanged. The [Decaf GX2 texture implementation](https://github.com/decaf-emu/decaf-emu/blob/master/src/libdecaf/src/cafe/libraries/gx2/gx2_texture.cpp) and [Latte register fields](https://github.com/decaf-emu/decaf-emu/blob/master/src/libgpu/latte/latte_registers_sq.h) document the component mapping; [selector enum](https://github.com/decaf-emu/decaf-emu/blob/master/src/libgpu/latte/latte_enum_sq.h) identifies 5 as constant one. Geometry is derived from the same verified v0.0.72 projection and model, with three direct indexed quads after the original native map draw. Restore the exact original texture descriptor and model once before leaving. The plus center may blend slightly brighter where its two strokes overlap. No generated image, texture allocation/upload, readback, GPU copy, map-rendering pass or diagnostic logging. Three tiny UI draws (instead of one larger white panel) when artwork is enabled; at most 612 pixels of rectangular coverage before overlap. TV+B hides the artwork without disabling touch zoom. Hardware confirmation of white glyphs and alignment remains required.


## v0.0.75 — event-driven marker touch selection

Hardware v0.0.74 confirmed the plain +/− artwork and working touch zoom. Preserve all renderer and input behavior. A fresh touch outside the zoom zones with live markers enabled now submits a one-shot hit-test to the next guarded native marker relocation. The prior hardware geometry capture established the 192x192 orthographic map projection (-96..+96 axes) and actual per-picture model rebase. Verify that projection for each requested selection. Only a named icon picture with a valid native unit-0 texture bind and successfully matched/rebased model is a candidate; ancestry retains its native marker instance name (e.g. player, lab, shrine or tower). Transform calibrated DRC coordinates into capture coordinates and choose the closest candidate center within its bounded size-derived hit ellipse. No permanent per-frame icon inventory or SD logging. Optional TV+ZR inverts only the touch Y mapping for hardware calibration if the sampled texture orientation differs, without changing the display.

When the relocation and original-call suppression both succeed, show a notification naming the selected marker type/native instance and enlarge that existing icon picture by 24% for 1.2 seconds through the same already-intercepted model upload on the shared native capture. A miss performs no action. No new GPU draw, image reads/copies, new game object writes, native map selection call, pin creation or fast travel. The existing +/- artwork and controls remain unchanged. This is the touch hit-test and temporary selection feedback stage, not an implementation of the game's travel confirmation or pin placement. Verify with isolated off-center icons as well as the player arrow, at more than one zoom level.


## v0.0.76 — native action-coordinate correlation (opt-in)

Preserves hardware-passed v0.0.75 live terrain, markers, touch selection/pulse, +/- controls, clamped zoom and touchscreen isolation. The new native-action test is read-only and does not call native pin/warp functions or change game/save state.

1. Enter ordinary gameplay and enable Slate with TV+Y. Place a nearby pin via the game's normal full map, if convenient, then return to gameplay.
2. TV+R arms a bounded coordinate trace. Tap the player icon, the pin, a nearby shrine/tower if visible, and empty terrain. Zoom one step and tap the same icons and terrain again. Walk a short distance and tap again. All normal touch selection behaviour is preserved.
3. TV+R again saves `native-map-actions.txt` to the SD root; wait for the saved notification. Up to 24 samples; repeated tests append. Please send the file.

The trace correlates normalized native 192x192 touch/model positions, the player marker position, map manager candidate world bounds at +0x4d4, the player manager candidate position at +0x4c, and last native pin record candidate position at +0x18 using the map manager's +0x4b4 reference. Every memory read is gated by the verified v208 UI, native marker pass and mapped aligned finite values; candidate validity does not prove semantic correctness or freshness of the last-pin record. No extra GPU work, no new draw hooks, no new per-frame capture, no SD writes until the explicit save chord. Native pin placement and travel are not enabled in this build.

Research (Wii U v208 decompilation, exact revision 1e0d1b1081d052ba998367a7e8c07dddded31c31):
- [OpenMap](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/Game/Actor/Action/actionOpenMap.cpp) calls native entry 0x030779c0 with world position and scale. Not called here.
- [Map bounds](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/Game/UI/uiLowBranch14.cpp), [player position accessor](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/Game/UI/uiForwarders.cpp), [accessor implementation](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/Game/UI/uiLowBranch10.cpp).
- [CopyMapPinPosition](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/Game/Actor/Action/actionInitOneShotMethods.cpp) and [native pin command dispatch](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/KingSystem/System/ksysStraightLine19.cpp): coordinates and last record reference are sampled rather than invoking unverified commands.


## v0.0.77 — native map-opening handoff trial

Hardware v76 produced 16 samples at four zoom scales. Bounds centers track Link's X/Z within 0.0003 world units; the same lab icon normalized by the horizontal bound span gives the same candidate X within 0.004 world units across three scales. The last pin slot is unset (-100000 sentinel). The absolute world mapping including Y orientation, scale coefficient, and the native OpenMap action is not yet hardware verified.

With Slate enabled, tap Link first and press TV+R within eight seconds to test opening the native full map at Link's exact verified 3D position. Close the full map, then tap a visible shrine and press TV+R. Finally try a terrain point. The test uses the selected icon center (or empty-touch point) and an isotropic candidate transform from the square source, with native scale argument 0 as an experimental choice. The full map's original confirmation controls remain in charge; this does not set pins, unlock locations, teleport, or write save flags. TV+R+ZR (hold R and ZR before TV) toggles the optional existing v76 action coordinate report, while TV+ZR still flips touch Y. 

The native OpenMap entry is taken from the verified v208 OpenMap::oneShot_ documented in v76, and only runs after the live title's original relative BL matches the expected target, standard entry prologue, matching live map/player objects and fresh render sample. One explicit action per fresh touch; an eight-second expiry and two-second cooldown apply. No call from render hooks, no persistent polling, no additional draw calls. The scale and target position are hypotheses, not guarantees. If the native action does not open the game map or stalls, revert to v0.0.76.


## v0.0.78 — stock menu lifecycle repair

Hardware v77 confirmed the event-action OpenMap entry can open the map UI but left the menu unable to close; it is not equivalent to ordinary player input. Removed its direct call completely. TV+R after selecting a marker now issues only one ordinary Minus button press/release through VPAD; the game's stock pause/UI code handles opening, inventory switching and closing. No selected-point centering in this repair. The coordinate capture remains available using TV+R+ZR. No pin writes or travel calls.

Touch ownership is scoped to a freshly displayed live Slate frame, not merely the enabled setting. When the game has replaced the live map with its own screen, fresh contacts pass through; an already consumed contact is drained through release. This restores stock touch behaviour in full map/inventory without knowingly forwarding touches on the live map itself. Verify the normal menu closes using Minus/B, Link remains paused, and live map/touch controls return after closing. If this fails, return to v0.0.76.


## v0.0.79 — stock map centering trial

Builds on hardware-passed v0.0.78. Select a nearby marker on the live Slate, press TV+R to open the ordinary paused stock map, release the chord, then hold TV+R again to steer toward the candidate world point. Release either button to stop immediately. The game still owns its stock map cursor, pausing, inventory, pin and travel confirmation. No native event-action call, no warp, no pin write, no new rendering.

Only while a target is pending, a named visible full-map pane in the original TV layout, native map mode 1, fresh render evidence, same map manager, stable mode, and inactive live Slate touch surface authorize synthetic analog input. Any other manual control or touch cancels. The bounded hold is limited to three seconds, with a progress check every 450 ms and a 15-second target lifetime; no progress, mode change or invalid bounds stops input. The transform and whether full-map bounds follow the cursor need hardware confirmation. First test Link, followed by a nearby visible marker, and report the center/progress notification. If centering does not reflect the selected marker, use v78 as the safe baseline.


## v0.0.80 — stock map pan trace

The v79 progress guard stopped because the user observed no visible automatic pan. This bounded test records raw and forwarded VPAD button masks and first/last stick samples, stock map bounds, map mode, selected candidate and read-only candidate screen fields. A slightly stronger analog trial (0.65–0.90) supplies the same guarded input to every returned sample, without overwriting any physical stick movement. No virtual button bits or native cursor calls are added.

1. Enable Slate, tap a nearby shrine or landmark, then press TV+R to open the stock map. The pan trace automatically arms.
2. Release both buttons, then hold TV+R again to attempt the pan. Release after the stop notice.
3. Immediately move the physical left stick right for about one second, then up for about one second, while the stock map is open. Release it. Note whether the map moves manually.
4. Press TV+ZR to save `native-map-pan.txt` at the SD root. Wait for the saved notification. The existing TV+R+ZR action-coordinate trace remains available.

The capture stops accumulating after 192 rows or 30 seconds; no writes until the explicit save chord. Logs compare physical controls against the generated stick and candidate full-map bounds. The guard still stops on release, manual controls, mode changes or absent progress. No new GPU work, pins or fast travel. Recovery baseline v78 remains valid.


## v0.0.81 — native cursor feedback

Hardware v80 visibly moved toward the selected destination and overshot. During the 467 ms synthetic analog trial, the world-bounds center stayed at (3753.5, 2056.5), despite forwarded stick (0.479, -0.762). The earlier v63 mode-1 feature inventory identifies the actual `Pa_Cursor_00` inside `N_Cursor_00` under `N_Cut_01`: the cursor and player-marker origin coincided at (296.410, 0). The stock pan now finds those named panes through guarded, bounded parent/child links and compares the exact selected native marker instance against that cursor in their common cut-local coordinate space. It no longer steers using bounds-center error. For terrain touches the world candidate is projected relative to Link using the visible native terrain scale, but is accepted only if the same transform independently matches the real player marker within eight layout units. Otherwise no analog input is generated.

Hold TV+R only after releasing the map-opening chord. Send short (one read to 75 ms), dead-zone-clearing analog pulses, with 200 ms neutral settling and a fresh cursor/target measurement before each further pulse. Stop within six native layout units, at three stalled measurements, 12 pulses or four seconds, or immediately on manual input, stale layout, release or mode change. No automatic A / travel / pin confirmation, native action calls, pane writes, new GPU draws or rendering work. The exact geometry, convergence, and terrain projection require Wii U hardware validation. Existing TV+ZR trace now adds AIM source, cursor and anchor addresses, both coordinates, pulse count and player-projection residual to each eligible row.

Test a nearby **visible named marker** first, then a terrain point if desired. Tap it on Slate, TV+R, release both buttons, hold TV+R until the alignment/stop notification, then release. With the stock map still open, TV+ZR saves `native-map-pan.txt`. Normal Minus/B and all live-map features remain unchanged. v0.0.80 remains the recovery baseline for the proven input route.


## v0.0.82 — sustained cursor-feedback pulses

v81 hardware confirms the same named cursor and original lab marker instance at (295.560, 0.000) and (295.726, -10.316), respectively. Three single-read 0.65-magnitude pulses had no measurable effect. Manual movement subsequently changed those native coordinates, demonstrating that the feedback source is live. Keep the validated v81 cursor/marker measurement and ordinary Minus/menu route unchanged. Initial analog drive uses the successful v80 magnitude (0.90) for 100–180 ms, instead of one read. Forward every eligible returned VPAD sample as before; no digital emulation flags or direct game events. After each pulse, allow at least 250 ms neutral (up to 500 ms if still moving), compare relative cursor-to-target displacement, learn a bounded response gain, and calculate the next duration. Measured no-motion permits 180 then 300 ms, while worsening error despite movement reduces duration. Stop inside six native layout units, after three non-improving settled measurements, at 12 pulses / five seconds, or on any previous safety guard or manual control. Hardware convergence and the absolute terrain mapping remain unverified. The trace now includes pulse duration, neutral state, missed/no-motion counts and learned gain. No new rendering work, game object writes or automatic confirmation.


## v0.0.83 — deliberate native map action

Hardware v82 was reported to reach the selected marker. Preserve that steering controller and the existing live map renderer. Successful settled cursor alignment now arms a single-use ticket for up to 15 seconds; it requires release of the original TV+R chord (all returned samples neutral) first. In the visible stock map only, press TV+A alone to request exactly one ordinary A edge, after rechecking freshness, named cursor, selected pane identity, and six-unit relative alignment. Consume the chord until physical A is released, even when refused, and deliver a single synthetic A release on the next successful read. Do not synthesize a second A, invoke game event actions, edit save data, or initiate a forced warp. Any travel, pin/stamp choice, placement or confirmation is handled by the game's own map menu and ordinary physical controls. Other input, changed map mode, selection invalidation, cursor movement or timeout refuses the ticket. TV+A in live gameplay still resets auto zoom. The pan trace includes ACTION state, sentA and releaseA fields. Test the already proven marker route first; test terrain separately, as its projection and pin placement have not yet been confirmed on hardware.


## v0.0.84 — smooth approach, predictive brake

Hardware v83 successfully opened the native travel menu and completed confirmed fast travel; panning occurred in three distinct sweeps because the feedback controller deliberately stopped between pulses. Keep v83's entire action ticket, one-shot A edge, manual confirmation, and pulse controller as the recovery path. The first approach now forwards continuous ordinary analog input while measuring the cursor/marker relative vector. Start at the hardware-proven 0.90 magnitude and taper toward 0.65 only once movement is observed, using a filtered displacement estimate to predict a conservative 140 ms coast. Release into the game's normal damping once close enough, then check settled alignment. No timer-driven pauses during the main approach. If the cursor overshoots, stalls, diverges, or remains outside the six-unit tolerance after settling, use v83's proven bounded pulse feedback for fine correction. The overall five-second hold, safety checks and 15-second action ticket are unchanged. Trace SMOOTH phase, analog strength and relative velocity. The main continuous trajectory and brake distance are experimental until verified on hardware; earlier v83 remains the exact recovery artifact.


## v0.0.85 — persistent selection and direct-travel research

Hardware v84 still moved in noticeable steps. The desired UI is a persistent live GamePad selection while gameplay continues, followed by the game's actual travel request, not a forced full-map pan. This build deliberately does not claim that direct travel is implemented. It preserves v84's validated stock-map fallback (TV+R, release, hold TV+R, release, TV+A, ordinary A to confirm). No automatic menu opening or steering on touch.

The existing marker hit-test now displays one persistent Aroma dynamic notice with a readable marker type, not the raw pane name. A fresh marker updates that handle; a terrain miss, ordinary A, stock menu cancel, invalidation, zoom reset or plugin/title exit finishes it. Travel-capable-looking categories show “Fast travel? (TV+R)” as a reference to the existing native-map fallback, not evidence that a specific destination is unlocked. Ordinary A in gameplay is not intercepted. Exact localized destination names require native marker record and text lookup, which are not validated yet.

**One opt-in direct-travel capture:** Enable Slate (TV+Y), touch a known unlocked shrine or lab, press TV+R+ZR together (hold R and ZR before TV), then independently open the normal map with Minus and use the ordinary controls to confirm one fast-travel trip. After arrival press the same chord to save `native-map-travel.txt` at the SD root (within 60 seconds of arming). Do not use the automated pan for this capture. TV+L+R+ZR retains the earlier action-coordinate probe if needed. The notification should continue to display until the user confirms, cancels or selects elsewhere.

Candidate native event dispatcher `0x031fb278` (one pointer, u32 return) and scene request `0x0338c5fc` (two SafeStrings, two u32 arguments) are identified in the Wii U v208 decompilation. Only install on explicit capture and after the title/version, original prologue and known relative call site verify. Each trampoline calls the original exactly once. Sample a bounded 64 rows of requests, guarded input edges and candidate SafeString fields for at most 60 seconds; no SD writes except explicit save. Never call either request on our own, write game/save data, or alter the native map's eligibility checks. The public map research explicitly documents that the real shrine travel gate remains unidentified. The actual request and its caller must be confirmed on Wii U before a live A-to-travel implementation.

References:
- [Native event request buffer and dispatch](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/Game/UI/uiStraightLine13.cpp)
- [Native ChangeScene dispatch](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/Game/Actor/Action/actionChangeScene.cpp)
- [WiiXLaunch marker research (including the corrected shrine travel-gate assumption)](https://github.com/BladesawStudios/wiixlaunch-botw/blob/main/include/wiixlaunch/botw/game/map.hpp)

No new map draw, texture copy, GPU readback, render path or pan algorithm change. Real hardware verification is required for the persistent notification and dispatch capture.


## v0.0.86 — native travel capture recovery

The previous capture refused to arm if neither candidate hook passed verification. Arm with **TV+ZR** after selecting a known unlocked shrine on the live map. The notification reports which pass-through hooks are available, but capture continues even if both are unavailable. Open the normal map with Minus, select the same shrine, and confirm one ordinary fast-travel trip. The recorder saves `native-map-travel.txt` automatically after return to gameplay and six seconds of quiet, or at the 90-second limit. TV+ZR can save early. The old TV+R+ZR chord also arms capture when pressed together.

Record bounded snapshots of native map state, physical A/B/Minus transitions, selected location and native instruction/caller guard evidence, including the reason for rejecting a hook. The known callers may verify via relative BL or B; the mapped entry and safe-prologue checks still apply. Native requests remain pass-through only. No native request is synthesized and no game/save data is written. The live map, markers, zoom, and existing fallback travel controls remain unchanged. One-touch selection followed by one physical A to travel is the target, not yet implemented.

Reference: [Wii U v208 requestLoadSlot caller](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/KingSystem/System/ksysStraightLine18.cpp).


## v0.0.87 — accept only hardware-confirmed travel wrappers

The v86 Wii U capture confirmed the executable signatures and all three independently documented caller branches. Both native hooks were refused solely because their frameless wrappers did not begin with a stack-frame prologue. Only the exact eight-word signatures and relative branch offsets/opcodes observed on hardware are authorized now; ordinary layout/pane-hook guards are unchanged. FunctionPatcher's original-call trampoline prepares the return branch before replaying the original first instruction, preserving the r4/r12 destination registers of these entries.

Arm with TV+ZR and perform one ordinary native fast travel; the expected arm notification is `event 1, scene 1` (real-hardware patch activation is not yet verified). The diagnostic records the original requests without synthesizing or changing native calls. Native callbacks use the last VPAD-path mode sample instead of traversing live UI objects from another thread. Reserve trace space for requests after the first native A, and retain the raw SafeString fields for scene requests even when string validation fails. Automatic save requires a visited stock map before a return to gameplay; manual save and 90-second timeout are unchanged.

The cursor-alignment fallback remains guarded, including when a distant marker is not visible in the stock map. A direct, distance-independent A-to-travel path still requires proof of the game's native destination/eligibility dispatch. No rendering, marker, zoom, or pan change.

Reference: [FunctionPatcherModule original-call trampoline](https://github.com/wiiu-env/FunctionPatcherModule/blob/main/source/PatchedFunctionData.cpp).


## v0.0.88 — filter polling, observe actual event manager and player warp

The v87 hardware trace verified both previous hooks active and the tester confirmed arrival at the selected shrine. All 69 legacy request records came from the same periodic caller (link return 0x0383b5e8); the candidate scene wrapper was never observed. Count that polling caller separately, coalesce immediate repeated rows, and keep independent quotas for each observer with space reserved until native A is pressed.

Observe three additional candidates, installed only after explicit TV+ZR arming and two independently documented relative caller branches plus a mapped conventional relocatable entry check:
- EventMgr request 0x031ca008: two-pointer ABI and original u32 return. Read the documented 0x40-byte request only if the receiver is the live EventMgr singleton; capture the entry pointer and its validated string fields at +0x14, +0x60 and +0xec.
- Event-entry constructor 0x031cf3d4: observe its four pointer arguments, including three C-string names; call the original unchanged.
- Common WarpPlayer action enter 0x0215c3e8: two-pointer ABI, log the common object header without assuming the derived action type; call the original unchanged.

Arm notification now includes event, scene, mgr, entry and warp activation flags. With Slate active, tap an unlocked shrine, arm TV+ZR, use Minus and two ordinary A presses to travel in the game's native map, and after arrival press TV+ZR to save immediately if the auto-save notification has not appeared. The trace still appends at the SD root. Two native A edges plus 35 seconds and a quiet interval now provide a fallback auto-save even if map-mode sampling stays stale after a successful trip.

No input, rendering or native game-state changes. No direct travel is synthesized and no eligibility gate is bypassed. New candidate activation and dispatch correlation must still be verified on Wii U.

References: [UI event dispatch](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/Game/UI/uiStraightLine7.cpp), [RequestEvent](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/Game/Actor/Action/actionRequestEvent.cpp), [entry copy](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/KingSystem/System/ksysStraightLine10.cpp), [WarpPlayer](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/Game/Actor/Action/actionWarpPlayer.cpp), [WarpPlayerToDestination](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/src/Game/Actor/Action/actionWarpPlayerToDestination.cpp).


## v0.0.89 — follow the confirmed warp caller and destination identity

v88 hardware successfully activated all five observers and captured a normal shrine travel. Immediately after the native confirmation, EventMgr received event/entry `Demo005_0` from link return 0x02de0424. The later ChangeScene request from 0x02138828 received `MainField/I-7`, `StartPos_CDungeon039`, fade type 2 and mode 0. These are observed results from one specific trip, not reusable hard-coded destinations. The event header alone does not identify the selected shrine.

For the first matching event in an explicitly armed capture, read a bounded code window around that caller and up to three validated upstream PPC call frames. Only follow a stack backchain when its saved return address matches the observed native LR; otherwise record the first code window alone. Copy raw bounded frame data, not a new native call. At arm, sample the documented map-manager marker buffer at +0x1ec if its size and pointer validate; accept shrine records only when their name at +0x4c and number at +0x54 agree. Record selected pane and bounded manager/screen state at native input edges for correlation. Do not retain any discovered pointer as a live action target or infer an eligibility check from a shrine name. Save automatically 15s after a matched warp and scene request have gone quiet even if VPAD stops polling during loading, or manually with TV+ZR after arrival.

Test: enable Slate, tap a known unlocked shrine, arm TV+ZR, open the normal map and manually travel to the same shrine. Upload native-map-travel.txt after save. If convenient, repeat with a different unlocked shrine in the same boot (after automatic save, first TV+ZR acknowledges, next TV+ZR arms). No new hooks, native calls, rendering changes, or game writes. The single-A control remains unimplemented until the destination-selection/eligibility path is verified.

References: [WiiXLaunch map marker research](https://github.com/BladesawStudios/wiixlaunch-botw/blob/main/include/wiixlaunch/botw/game/map.hpp), [sead Buffer layout](https://github.com/Producdevity/botw-wiiu-decomp/blob/1e0d1b1081d052ba998367a7e8c07dddded31c31/lib/sead/include/container/seadBuffer.h), [ZeldaMods warp demo list](https://zeldamods.org/wiki/Demo).


## v0.0.90 — validate the named native travel route and marker pool

The successful v89 trace identifies the native named-destination wrapper at 0x0307d6ac and the event builder at 0x02de0328, reached from the game’s checked travel flow. Verify both exact entry signatures and the two observed relative branches before reporting the route as verified. Record the actual map/spawn SafeStrings from the trusted wrapper frame and the native callback’s thread, plus read-only code windows of the upstream travel checks. The map marker pool is a count/capacity/pointer PtrArray (v89: 2397, 2397, 0x448c7a10), not the assumed two-word buffer. Validate the array bounds, scan once on explicit arm, reject invalid or duplicate shrine records, and log pointer links to the selected pane alongside bounded object samples. These are correlation data only; no destination is inferred from approximate coordinates, no new native function is called, and no travel restriction is bypassed.

Test: enable Slate, tap an unlocked shrine, arm TV+ZR, use the normal Minus map and confirm the same shrine with the game's own two A presses. After arrival save with TV+ZR if auto-save has not occurred; upload native-map-travel.txt. The trace now includes NAMED_TRAVEL, GATE_CODE, MARKER_POOL and SHRINE records. No extra rendering passes, new hooks, per-frame marker scan or direct travel yet. 


## v0.0.91 — exact shrine identity and native request discovery

v90 hardware verified the named native warp route and recovered all 136 shrine records among 2397 map markers. The selected pane's +0xb4 owner pointer exactly matches Dungeon039's +0x04, and pane +0x1c/+0x20 equals the marker's +0x24/+0x28. Its world position (3387.707, 255.592, 2215.130) also produces the same candidate map section and spawn name as the completed native warp. Resolve this relationship once on touch, require unique matching owner, XY, validated native name/ID and finite coordinates; no nearest-coordinate inference. Show the identified shrine number, preserving the existing stock-map action fallback. Native game state and rendering are unchanged. Never infer travel eligibility from an ID, coordinate, or observed flag bit.

An explicitly armed trace records the exact selection, candidate/native destination comparison, native request state at arm/input/dispatch/scene, and suppressed legacy poll thread IDs. During SD save only, scan bounded mapped UI/state code for paired stores to the confirmed pending destination fields and log candidate windows and shrine vtable code. Read only; no extra hooks, no direct travel, no save writes except the existing diagnostic log. This investigates the native request setter and eligibility instead of calling a low-level warp on the wrong thread.

Test: enable Slate; tap a different unlocked shrine if possible and check that the selection notice has its number. Arm TV+ZR, open Minus and travel to that same shrine normally. Wait for the save notification or save manually after arrival using TV+ZR. Upload native-map-travel.txt.


## v0.0.92 — find the native destination producer

v91 confirmed Dungeon119 exactly matches the game's named native request (MainField/J-6 / StartPos_CDungeon119). The paired stores at 0x030482BC and 0x030482C4 actually clear the two destination pointers after the legitimate native dispatch; they are not the setter. Verify the consumer's complete observed load/call/clear signature, then search the full mapped U-King.rpx text (up to 64 MiB) during explicit SD log saving. Exclude direct stack stores and include non-stack paired stores across a wider instruction window. Independently identify references to the relocation-adjusted travel state singleton and trace simple register aliases to direct writes of its +0x40c70/+0x40c74 fields. Report candidate words and bounded context with read masks, scan coverage and truncation; yield during the scan and stop when leaving the title. These are static leads, not proof of an executable producer or eligibility function. No game state is written and no candidate is called. All v91 selection, native fallback and capture hooks remain unchanged. Single-A direct travel remains disabled until the producer and eligibility path are verified.

Test: TV+Y, tap a known unlocked shrine (prefer Dungeon039 or Dungeon119 if not already there), TV+ZR to arm, Minus to open the stock map, then travel normally to the same shrine. After arrival wait for the SD save notification (the expanded scan can take longer) or save with TV+ZR if still armed. Upload native-map-travel.txt. Relevant new rows: QUEUE_CONSUMER, ROOT_REF/ROOT_STORE, QUEUE_CANDIDATE, QUEUE_SCAN.


## v0.0.93 — trace the shared request-finalization candidate

v92 scanned 9,315,260 instructions and confirmed the fixed-destination producer uses an update-form store at 0x02F53AB4 followed by a low-offset store at 0x02F53AB8. It calls 0x0305931C immediately after writing the destination fields. The preceding getters select fixed built-in strings, not dynamic shrine names; this is not a verified shrine setter. Verify the exact observed write/call signature as well as the known consumer, then trace direct callers of the possible finalizer and the fixed producer/wrapper. Include non-stack slot-address addi, stw, stwu and stmw references, flag nearby low-offset pairs and record bounded code windows and per-category scan coverage. No additional runtime hooks, game writes, candidate invocation, render operations or per-frame scanning.

Test: enable Slate with TV+Y. Press TV+ZR to arm, release, then TV+ZR again to save. A stock-map trip is not required for this static investigation. Wait for the saved notification and upload native-map-travel.txt. The scan is restricted to the explicitly requested SD save on a verified title; the consumer signature is required, and the fixed-producer signature gates the caller search. Existing shrine selection and stock travel fallback are unchanged. Direct A travel and English shrine names remain outstanding.


## v0.0.94 — observe dynamic destination getters

v93 found three calls of 0x0305931C immediately following destination pointer stores. In the dynamic candidate at 0x02EDB8F4/0x02EDB8F8, native functions at 0x02E96B6C and 0x02E96CB8 return the two pointers. Their observed callers explicitly pass only the object in r3 and consume the r3 return. On explicit arm only, verify the full captured call/store sequence, exact branches, mapped function entries and conventional relocatable prologues before registering passive getter observers. Skip unsupported entries rather than guessing a trampoline. Each observer forwards the native call unchanged and logs a returned pointer/string and bounded receiver sample only for the exact observed caller. Compare the observed value and pointer to the native named warp. No direct travel, no extra GPU operations and no additional per-frame marker scanning.

During SD save, record targeted code windows around the dynamic producer, both getter entries and the finalizer's verified tail branch (not a callable ABI assumption); scan for direct references to these and nearby conventional function-entry candidates. The previous broad field/root scan is superseded for this test. Observers may reject unfamiliar prologues; the static code is still recorded.

Test: TV+Y, tap another unlocked shrine, TV+ZR to arm, then Minus and travel normally to the same shrine. Wait for the save notification or save with TV+ZR after arrival. Upload native-map-travel.txt. Relevant rows GETTER_CAPTURE, GETTER, DYNAMIC_PRODUCER, DYNAMIC_ENTRY_CANDIDATE, DYNAMIC_XREF_TOTAL, FINALIZER_TAIL. Do not invoke either getter directly or bypass eligibility.


## v0.0.95 — observe the real native state transition

v94 both dynamic getter observers activated, but neither recorded a call during a verified normal trip to Dungeon082. Remove those observers. The actual shared finalizer at 0x03055864 writes state +0x40808 = 4 and copies current mode into +0x40804 when its native guard allows. The independent community reconstruction identifies a single receiver, void return. The v94 native stack also identifies the real dispatcher at 0x03058580, with its consumer call at 0x030585DC. Register at most two passive observers on explicit arm after exact entry-word and native caller/branch verification. The dispatch observer forwards the original GPR return and samples only the live singleton; while armed it records destination-bearing/state-4 entries, not every frame. Record pre/post state, raw destination pointers, read-only strings, thread, caller and bounded validated backchain; correlate with the independently observed named warp. Do not alter native calls, eligibility conditions or game data. No new GPU operations or marker enumeration.

During SD save, capture the manager update region and actual observed caller windows, and scan for branches to all three finalizer forwarding entries, its body, and the dispatch/global wrapper. This supersedes the previous broad and getter scans. No direct travel yet.

Test: TV+Y, tap a different unlocked shrine and confirm that its number appears (the v94 trip did not include a captured Slate selection), TV+ZR, Minus and normal fast travel to the same shrine. Save after arrival using TV+ZR unless already saved; upload native-map-travel.txt. Relevant rows ROUTE_CAPTURE, ROUTE, ROUTE_BEFORE, ROUTE_AFTER, ROUTE_LIVE_CALLER and ROUTE_XREF_TOTAL.

Reference for the one-receiver finalizer and forwarding entries: [UI reconstruction](https://github.com/Producdevity/botw-wiiu-decomp/blob/af539b608cf311f80dfc52f63141282efaef4273/src/Game/UI/uiStraightLine20.cpp), [UI forwarders](https://github.com/Producdevity/botw-wiiu-decomp/blob/af539b608cf311f80dfc52f63141282efaef4273/src/Game/UI/uiForwarders.cpp).

## v0.0.96 — native producer receiver and selection chain

v95 verified a normal trip matching Slate's exact Dungeon082 selection. The finalizer was reached via native producer 0x02EDB688, through the confirmed call at 0x02F6846C. The manager already held the two exact named destination pointers before finalization; its dispatcher consumed the request two milliseconds later. The v94 empty getter observations did not exclude the dynamic route. The producer's own code loads its selection through receiver+0x2A8 followed by wrapper+8, checks the byte at receiver+0x230, and performs additional native eligibility and selection checks before committing travel.

On explicit arm, register one additional passive observer only if the eight observed producer entry words and the exact native direct branch match. Forward the original receiver once and preserve the GPR return; the observed caller ignores it. Capture the receiver, selection wrapper, record, owner/vtable and bounded raw fields before the original call, correlate with the exact touched shrine and named warp, and sample the known singleton state before/after. Do not follow the selection chain after the original call. Input-thread snapshots at arm and ordinary stock-map A edges retain screen and UI registry pointers for correlation without dereferencing registry slots. Retain v95 finalizer/dispatch observers. On SD save, record targeted producer/selection getter/upstream caller code windows, direct cross-references and nearby candidate selection/gate stores. No candidate invocation, native state writes, new GPU operations or per-frame marker enumeration. Hardware validation is required; direct A travel and English shrine names remain outstanding.

Test: TV+Y, tap a different unlocked shrine and confirm its number, TV+ZR to arm (producer 1 indicates active), Minus and travel normally to that same shrine. After arrival wait for the saved notification or TV+ZR to save if still armed. Upload native-map-travel.txt. Relevant rows: PRODUCER_CAPTURE, PRODUCER, PRODUCER_BEFORE/AFTER, SELECTION_CONTEXT, RECEIVER_CONTEXT, SELECTION_STORE and ROUTE_XREF_TOTAL.

## v0.0.97 — selection-time identity and actual confirmation

v96 captured Dungeon045's exact native record, owner, vtable, ID and both destination pointers, all matching the touched shrine and the subsequent named warp. The native producer ran 70 times during the stock prompt, filling its original eight trace rows before the final A. The native icon template address is reused for different shrines; the late arm-time pane snapshot does not necessarily identify the icon selected earlier.

Capture the winning touched icon's owner and raw XY words while its actual native picture draw is in scope. At the completed, verified touch frame, scan the native pool once, require a unique matching owner/XY and validated shrine name/ID, and reread the stable pool slot and record identity. Do not reread the reusable icon pane at frame end to identify the hit. Publish the resolved ID together with the touch result so a competing action-target lock cannot demote a verified ID to a generic notification. Preserve the generic label when the exact record cannot be proven, rather than guess. SHRINE_TOUCH logs the frozen pointer/coordinate evidence and resolution reason (1 unavailable, 2 pool invalid, 3 no validated match, 4 ambiguous, 5 changed, 6 exact). The pane hint pointers are diagnostic only.

Keep two early producer calls and reserve six rows for the second stock-map A edge. Save the exact live producer receiver separately at the nested native finalizer, even if the ordinary producer buffer filled. Capture bounded read-only pointer correlations in known UI objects once, only on the corroborated native input thread. During SD save, examine the actual upstream lookup at 0x03605C54 and a broader but bounded selection-class store window. No native calls are synthesized and no travel eligibility checks or game data are altered. No added GPU operations and no per-frame marker enumeration.

Test: enable Slate with TV+Y; tap the shrines that previously only displayed Shrine and note whether a number appears. Arm TV+ZR after selecting one of those shrines, open the stock map with Minus and, if unlocked, travel normally to that same shrine. Wait for the saved notice or save manually after arrival. Upload native-map-travel.txt. If still generic, arm and save immediately after touching that marker so SHRINE_TOUCH retains its actual draw evidence. Direct single-A travel and English shrine names remain outstanding.

## v0.0.98 — common native marker identity

The v97 unnamed shrine was confirmed as Dungeon082 by the native producer. The touched private pane was at 44A7E124, exactly wrapper 44A7E0A4 + 0x80, with wrapper+0 pointing to wrapper+0x28 and wrapper+8 pointing to native record 448E83C4, whose first word pointed back to the wrapper. The old pane+0xb4 owner test had zero matches on this layout. Require the observed private wrapper shape, native wrapper vtable, bidirectional record link and membership in the current native marker pool. Retain unique owner/XY resolution for the shared layout. Both paths are read-only, and the private layout requires hardware retest. Generalize to named map-icon groups (villages, stables, towers, labs and others). Show the native name key or a unique pool index when no key is available; localized English names and labels drawn on the map itself are not yet implemented. A failed identity may still display the category only. No guessed names or direct travel.

The native upstream receiver lookup 03605C54(screen,1,0) uses a checked grouped pointer array. Reproduce its read-only lookup under exact entry/tail/caller signature checks and compare the result against the confirmed producer's actual receiver. Do not call it or modify the selection. Replace the redundant full-text cross-reference scan on save with targeted selection-code windows. No extra GPU operations, marker enumeration only on completed touches or explicit diagnostic arm.

Test: tap previously generic shrines and other map markers. Arm and save after a failed identity, or travel normally to a selected unlocked shrine and upload native-map-travel.txt. EXACT_MARKER, SHRINE_TOUCH, MAP_RECEIVER, RECEIVER_CONTEXT show the new evidence.

## v0.0.99 — guarded experimental single-A shrine travel

A plain A edge with an exact Slate shrine selection queues one attempt on the native AppMap update callback at 02F684D4, verified against its original entry and the observed native warp stack. Do not synthesize Minus or open the stock map. Revalidate the live UI, game-owned receiver, native pool slot, shrine name/ID/type, reciprocal wrapper link, candidate unlock flag and idle travel manager. Require the exact native confirmation/getter/producer signatures, the receiver's observed vtable and self-link, and an idle or already-matching selection. Write only the verified native selection wrapper field (+2A8) when empty. Invoke the candidate native confirmation routine 02EE505C; only if the game itself sets the gate, make one native producer call. The game's restrictions and state machine remain unchanged. Never write the confirmation gate, destination or travel-manager fields. Restore our temporary selection only when the gate is clear, no request is accepted and the native field is still ours. Refuse if the game does not accept the native conditions; a native prompt can still appear. This is a hardware trial, not proof of direct travel. Towers and labs retain the stock-map fallback.

Test: enable Slate, tap a known unlocked shrine, arm TV+ZR, then press A alone (no Minus or TV+R). If nothing travels, save with TV+ZR and upload native-map-travel.txt. DIRECT_TRAVEL reason=1 busy, 2 stale/invalid UI, 3 receiver, 4 code signature, 5 identity, 6 unlock candidate, 7 busy travel manager, 8 selection conflict, 9 native refused, 10 confirmation pending, 11 native request accepted. If the native update is not reached, the ticket expires without invoking a candidate. No extra GPU operations or per-frame marker scanning. Previous stock-map route is available with TV+R. English names and on-map geographic text remain outstanding.

## v0.0.100 — native place-name evidence and shop labels

Keep both proven marker identity layouts and the v99 direct-travel experiment unchanged. For a matched marker, examine only the selected record for an alternate native location key with a recognized SafeString vtable; accept a unique location key only, never infer a name from coordinates or a pool number. Preserve existing keys. Recognize shop types from explicit native pane identifiers, retaining the unique marker index when no place key exists. Unrecognized panes remain generic. Capture the selected record and parameter words and the winning native pane names for follow-up. Capture a bounded native label-pane inventory once per explicitly armed map mode, without enabling hidden text or issuing additional GPU operations.

Test: enable Slate, tap a shop whose notification was generic, arm TV+ZR, open the stock map with Minus, then save TV+ZR. Upload native-map-travel.txt. MARKER_LABEL, LABEL_KEY and LABEL_LAYER will show the available native name source and differences between layouts. Fully localized English names and visible geographic labels remain outstanding.

## v0.0.101 — true higher-resolution map research

The GamePad is currently sampling the native 192x192 RGBA8 tiled map capture. Merely enlarging its picture does not increase detail. The next target is 384x384 (four times the source pixels, before any additional terrain or raster cost). To avoid an invalid write outside the original game allocation, this version does not change dimensions or GPU state. With Slate and markers on, hold X+Y together and press TV (TV+X+Y). The next eligible TV map-layout callback records only a bounded sequence of the existing color/depth target binds, viewport/scissor calls, clear calls, context and display-list setup, and source/terrain texture metadata. Capture the exact color target and its validated native call stack with bounded code windows; write native-map-resolution.txt asynchronously on SD. The capture is one-shot, no image data, no GPU operations added, no per-frame marker enumeration, and no GPU state changes. Existing live map, controls and travel remain unchanged. Extra observational hooks install only when explicitly armed and perform no collection outside the single captured frame. A higher-resolution allocation and true native rendering are the next step, pending the hardware evidence.

## v0.0.102 — direct A input fix and map-only resolution capture

The v101 trace was filled by unrelated native HUD targets before the 192x192 map bind. Record only the exact native map image and its following target switch, its active viewport/scissor/context/depth/clear and a bounded set of native display lists and textures. Reserve rows for the actual color target, clear and source texture. No rendering changes yet. TV+X+Y captures native-map-resolution.txt as before.

Fix the shared stock-action guard that explicitly rejected ordinary A without TV, even for the new direct-A ticket. Permit plain A only in the exact selected-shrine direct path; the stock chord remains unchanged. Log rejected input (12), stale map (13), callback timeout (14) and queued ticket (15), plus callback count/caller. Retain all existing identity, game eligibility, native gate and signature checks and the TV+R fallback. This remains a hardware trial; no native travel success is assumed. TV+ZR arms the travel log before a single A attempt, then TV+ZR saves it. Build packages contain MapProbe.wps only.

## v0.0.103 — real 384x384 native render trial

v102 captured the actual 192x192 target bind (03A7701C), matching viewport (030C452C), scissor (030A4DA0), native terrain draws and texture sampling (03C58160). Hold X+Y then press TV with Slate enabled to toggle the experimental 384x384 target. Allocate a separate GPU surface, initialize matching color/texture descriptors, substitute the existing map color bind and double the exact native viewport/scissor. Reuse the same game terrain and marker draws, and the same logical map projection, hit testing, zoom and world coverage. Publish the replacement only after both state guards pass; invalidate its color/texture caches once per completed capture. No extra map draw or rendering pass, image copy, readback, or marker scan. Higher-resolution rasterization and one cache handoff cost additional GPU work. Toggle off to restore stock 192x192; any state or allocation failure does so automatically. Hold L as well for the optional prior diagnostic capture.

Direct A: v102 proved the fullscreen update callback does not run in live gameplay; the exact native event poll at 0383B5E8 ran 257 times. Service a single pending A request after this original poll on the native update thread, retaining all selection, manager, eligibility, state and signature guards. The native request may still refuse. TV+R remains the fallback. Hardware verification required.

## v0.0.104 — native GamePad resolution and one-A confirmation trial

v103's 384x384 rendering passed real hardware. Increase the replacement target to 854x480 using the same native draws, unchanged logical 192-unit projection and hit-test geometry, actual 854x480 viewport/scissor, and one color-to-texture cache handoff. TV+X+Y toggles original/higher resolution. Retain the independent allocation and native state guards. Larger raster area is not zero GPU cost. No additional map rendering pass, copy, readback or marker enumeration.

v103 direct travel succeeded to Dungeon039; first A produced gate=01000000, state=0; actual second A occurred at native VPAD caller 030D9F4C with screen+0x0C=10A3611C; the producer finalizer then queued the matching request. After an explicit A on the live selected shrine and the verified native gate, wait for physical A release and the observed native prompt state. Revalidate the same screen, receiver, wrapper, record, exact shrine ID and eligible flag plus idle native manager. On the exact game input caller emit one native A edge and one release. Abort on any manual action, changed identity/state or timeout; native manual confirmation remains available. No game gate/eligibility bypass or direct warp state write. This trial can briefly display the native prompt; do not claim invisible confirmation until tested. AUTO_CONFIRM result=1 pending, 2 sent, 3 invalidated, 4 timeout, 5 manual input, 6 screen, 7 record/gate, 8 manager. No automatic retry.

## v0.0.105 — native cache handoff reuse

Preserve the hardware-confirmed 854x480 native target. Defer the replacement target's cache handoff until its first exact native map texture bind, allowing any existing game cache operation after the final map color target switch to be reused. Redirect only exact original 192x192 image range (0x24000 bytes) and matching GPU color/texture modes on the same native owner thread. Require color flush followed by texture invalidation; if either is missing, explicitly perform that missing operation before allowing the high-resolution texture to be sampled. Never alter unrelated buffers or CPU cache modes. Native-complete path adds no cache operation; fallback retains the safe v104 handoff. Notify native map cache reused, native color flush reused, or safe cache fallback once when the path changes. Maintain the same rendering, map projection, marker input and travel code. TV+X+Y toggles HD as before. No automatic SD logging or additional render passes.

## v0.0.106 — native confirmation state correction

v104 direct travel succeeded manually again; AUTO_CONFIRM result=5 prompt=107324AC. The prompt guard was erroneously reading the screen vtable at +0x0C. The actual successful button trace reads its fourth screen word at +0xDC (confirmed value 10A3611C). Fix that offset, preserving all exact selected marker, native gate, input caller, manager and physical input safety checks. Emit and release the single authorized A on the same verified caller rather than also arming the older stock-action release. No repeated confirmation attempts. Result 9 indicates the final input sample could not be forwarded. The native confirmation may still briefly display. Keep the v105 854x480 cache-handoff path unchanged.

## v0.0.107 — settled native confirmation pulse

v106 reached AUTO_CONFIRM result=2 but manual A was still needed. Wait at least 650 ms from native confirmation and 200 ms from physical release. Forward one trigger with a bounded 100 ms hold across returned samples on the same verified reader, ending immediately if the matching native gate, prompt, selection, manager or neutral-input guard changes. No retries or eligibility bypass. Preserve the 854x480 native target and v105 cache reuse/fallback unchanged.

## v0.0.108 — selection prepares native confirmation

Verified shrine touch queues native preparation after finger release. The real A and B inputs now confirm and cancel normally; remove the automatic confirmation pulse entirely. The native confirmation routine opens UI registry slot 0x3e. Suppress only an exact matching TV draw callback for this dialog while its selection remains pending. If the callback receiver is not the dialog object, preserve stock rendering and record at most 16 distinct receivers in the existing travel log. Keep the 854x480 target and cache handoff unchanged.

## v0.0.109 — correct native confirmation screen lookup

The v108 hardware trace shows the active dialog in verified AppMap UI manager slot 62 (slot 42 is the AppMap). Use that registry, not a separately translated global. Validate both slots before suppressing the exact matching TV draw. Preserve a bounded root-pane sample if the native dialog shares a layout callback. No warp, zoom, resolution or cache changes.

## v0.0.110 — suppress actual confirmation pane

The v109 hardware trace identifies shared GameSceneLayout receiver (not the dialog), and the dialog-specific RootPane and N_Capture_00 at slot62-0x490 and slot62-0x784 with drawInfo at slot62-0xDC. Match the exact native TV callers, slot identities, pane names, parent links and the verified PaneDraw hook before returning from only those visual callbacks. Suppress the root and separately entered capture subtree without mutating dialog, destination, eligibility or input state. Fall back to normal visible UI if the observed layout differs. No new GPU operations, no repeated marker scans. Keep zoom, native resolution, cache reuse and one-A travel unchanged.

## v0.0.111 — hide native cancellation fade

Retain the hardware-confirmed v110 dialog/capture suppression after a physical B cancellation only while the same native dialog and live-map mode remain active. End on dialog removal, mode change, new selection preparation or a two-second visual watchdog. Clear selection and pass physical B immediately, without adding any input delay or new GPU operations. Native full-map presentation remains unchanged. Preserve warp, zoom, native 854x480 and cache path.

## v0.0.112 — native fast travel beyond shrines

Exact non-shrine marker records can use the common native travel confirmation path if the game record carries the native 0x200 condition and is not one of the four special action classes (0x1c, 0x1d, 0x16, 0x1a) in the verified confirmation function. Revalidate the exact pool index, owner, vtable, reciprocal wrapper, type/class, native ID/key and current flags; call the original native confirmation routine and let its predicate and producer decide eligibility and destination. Do not synthesize coordinates, destinations, unlocks or inputs. Existing shrine checks, hidden confirmation and cancellation fade handling, zoom, resolution and cache path remain unchanged. Other travel categories require hardware confirmation.

## v0.0.113 — mirror native scene loading to GamePad

When Slate is enabled, install only the existing scan-copy hook and signature-checked native scene request hook (no diagnostic session). Arm on the verified scene caller 02138828 with flags 2/mode 0, wait until the live Slate draw is no longer fresh, then mirror the original wide TV scan source to DRC using the native GX2 scan transfer. Skip a subsequent stock DRC transfer only while a recent mirrored frame exists. Restore regular DRC output as soon as the live map draw returns; bounded safety timeout and Slate-off reset. No cached TV colorbuffer pointers, no per-frame marker lookup, no extra GPU operations during gameplay. Loading may add a scan transfer; source-size scaling and scene timing require hardware confirmation. Other scene-request shapes are not yet enabled.

## v0.0.114 — hide shared confirmation focus candidate

The v109 trace records a separate root in UI registry slot 37, RootPane at +0x2628, N_All_00 at +0x26D0 and drawInfo at +0x2240. Treat it as the candidate shared menu focus highlight reported still visible after dialog suppression. Suppress its exact observed visual root only while the matching Slate dialog is active or finishing its cancellation fade, with registry slots, names, parents, caller and gameplay mode checked. Do not change A/B or native focus input. Fullscreen stock map, loading mirror and native map rendering unchanged. Hardware confirmation required for the candidate focus layer.

## v0.0.115 — replace idle selected wrapper

The native selection updater at 02EE3120/3224 replaces the selected wrapper at +0x2a8 irrespective of prior selection caches. Remove the stale-wrapper equality refusal only while the native manager is idle and dialog gate is clear. Verify the native stores, replace only +0x2a8, and restore the old raw slot if native confirmation rejects it without committing. Leave previous/other selection caches and native eligibility/pending state untouched. Hide the user-facing guard-8 number for genuine busy states. Explicit travel trace captures a bounded remaining focus-pane inventory for residual blue highlights; no pane-name scans otherwise.

## v0.0.116 — departure and arrival handoff

Use the signature-checked native finalizer and exact producer caller 02EDB904 to begin TV mirroring only after a committed destination (native stage 4 with map/spawn pointers), covering the departure animation. The existing verified scene request continues mirroring through loading. After the live map has disappeared, detect the first new native TV map source publication, stop copying TV frames to DRC and retain the last submitted loading scan buffers until the first fresh Slate DRC draw. Bound the hold to two seconds and the departure/loading phases to watchdogs; no stored framebuffer pointer, new render pass, or extra gameplay copy. Hardware test required for departure/arrival transitions.


## v0.0.117 — native HD default

Enable the existing guarded 854x480 target automatically when Slate is enabled with TV+Y and marker and resolution hooks are available. No zoom-level condition is added. TV+X+Y retains the manual toggle and existing allocation/state guards retain the 192x192 fallback. Preserve current geographic coverage, logical projection, touch hit testing, cache handoff and loading transition. Hardware confirmation at all zoom levels remains pending.


## v0.0.118 — extend loading mirroring

Preserve the proven fast-travel departure and arrival path. Also arm on direct, validated native scene-wrapper calls with non-null map/destination and a live receiver, or on a successful native requestLoadSlot dispatch (caller 033CA39C). For these new routes wait until both TV map publication and DRC map drawing are quiet before copying; preserve the loading-only arrival hold and watchdog. No mirroring based solely on a missing map, no new map render pass or gameplay scan copy. Active only when Slate is enabled. Entrances/exits, reloads and other loading types must be tested on hardware; routes that bypass both verified native hooks are not yet covered.


## v0.0.119 — reduced raster workload

Use a 426x240 native capture target by default at all zoom levels (102,240 pixels versus 409,920; 75.06% fewer target pixels). Keep the physical 854x480 GamePad output, original logical projection, texture guards, input mapping, native cache handoff, 192x192 toggle/fallback, and v118 loading mirror unchanged. The hardware trace sampled 90x90 terrain textures; the precise visible texel density at closest zoom remains unmeasured. This is an experimental performance target, not a measured optimum.


## v0.0.120 — native paused-menu mirror

Retain the hardware-confirmed 426x240 target and restore the exact v116 fast-travel loading trigger after the title-load slowdown report; remove general scene/save-load mirroring so initial/title loads use stock behavior. The cause of the title-load report is not established. Mirror only a fresh native paused TV map frame (known map mode 1 and visible named panes), or a TV layout frame with an allocated slot 0x20 pause-menu receiver matching the v208 class vtables and a live layout pointer while the live Slate is absent. The inventory candidate derives from uiLowBranch18.cpp and uiLowBranch14.cpp in the v208 decompilation. It is unconfirmed on hardware. Never mirror on map absence alone, never enumerate markers or menu items, and never modify native pause/menu input. Separate bounded scan state yields immediately to fast-travel loading or a fresh live Slate frame. No extra scan transfer during ordinary gameplay; one native scan transfer during a confirmed menu. Test inventory, full map, fast travel and initial load independently.


## v0.0.121 — inventory scan-time detection

Full-screen map mirroring passed hardware; inventory stayed on the stock GamePad placeholder. Keep map and fast-travel paths unchanged. An ordinary Plus edge from a fresh Slate or mirrored map now arms a four-second inventory receiver check on final TV scan submissions, independently of map layout pass 8. Restrict to the documented native inventory/shop slots 0x20 and 0x21 of the same registry, with mapped native vtables and a layout pointer; accept the known pause-menu class or a newly allocated receiver following that physical input. Stop on missing receiver, live-map return or loading takeover. If the initial receiver check times out, emit one short on-screen type report for the two candidates; no SD logging, no marker enumeration, no new rendering pass. The second route remains hardware-experimental.


## v0.0.122 — default-enabled Slate and placeholder fallback

Add an Aroma configuration Boolean, saved independently from Quick Resolution, default ON. Install the existing scan-copy hook only after verifying the running v208 executable, then mirror TV before gameplay and during save loading; leave the native map renderer inactive until the known game map texture bind and valid gameplay map UI appear. Automatically activate the existing Slate path, announce Sheikah Slate U : active after the first fresh map draw, and keep TV+Y as a temporary session toggle. The observed native DRC background placeholder now permits TV fallback when no Slate draw is available, independent of menu class. Keep touchscreen contacts available to Slate and consume contacts on mirrored placeholder/transition screens so they cannot accidentally toggle the native display. Live-map touch controls remain unchanged; native mirrored-map/inventory hit testing is not implemented here. Normal unmirrored game menus retain stock input. Initial TV mirroring, placeholder fallback, timing/performance and Aroma persistence require hardware tests.

## v0.0.123 — opt-in automatic activation

Default the persistent Aroma setting to OFF on first use or missing/invalid storage. Preserve existing explicit ON/OFF settings. An enabled setting automatically activates the existing early title/save-load mirror and live map path without waiting for gameplay or a manual chord. No rendering or loading-detection changes.

## v0.0.124 — launch notification

Show Sheikah Slate U : active on BOTW launch when the saved Aroma setting is ON. Suppress the duplicate notification on the first live map frame; manual reactivation remains announced. No render-path or loading changes.

## v0.0.125 — native opacity-cycle handoff

A successful map texture substitution remains a map frame even if the text callback is absent during the native breathing opacity cycle. Reject ambiguous placeholder mirroring while the existing gameplay source is freshly published, except for genuine armed inventory intent. Preserve confirmed world-map, inventory and fast-travel routes. Retain raw-touch suppression through a short dark frame without granting new map hit testing. No extra render pass, marker enumeration or logging. Hardware test pending.

## v0.0.126 — native interior availability trial

Observe exact native SafeString scene requests through the already verified scene hook. Identify CDungeon/DungeonNNN and MainFieldDungeon/Remains* without guessing from overworld travel markers. Announce recognized interior requests once and keep all existing map/menu/fast-travel rendering guards. TV+Minus reports scene, native map mode, fresh source, actual live draw and TV mirror state; no SD writes. Test from Hyrule, enter a shrine, wait for gameplay, then sample once and separately open its native Minus map if available. A distinct AppMapDungeon_00 layout exists in the public Cemu GUI research; its actual Wii U receiver and any live dungeon texture are not yet established. No invented dungeon map or compass fallback.

## v0.0.127 — retain the last outdoor map

When the verified native scene request recognizes a shrine or dungeon, stop rendering into the existing plugin-owned 426x240 HD target. Keep the last cache-completed map allocation intact until return to Hyrule. Prefer an actually available native live map; if its normal source guards fail, the verified DRC background can sample the retained allocation instead. Frozen frames do not grant touch/selection/travel or draw zoom controls, and emit one last-outdoor-map notice. Existing full map, explicit menu intent, inventory receiver and loading routes take precedence. Resume normal HD rendering on a recognized Hyrule request. No copied scene-owned pointers, new allocations, GPU copies or new render passes. Requires observed scene identity and a previously completed HD map; no retained frame is available on a cold boot directly into an interior. Hardware confirmation required.

## v0.0.128 — mapless-mode fallback independent of scene name

Hardware reported Hyrule, mode 0, source no, draw no, mirror yes inside a shrine. Permit the retained HD target in a verified mode-zero native DRC background after the previously live source is absent for 250 ms, even if the scene request did not expose the interior name. Keep explicit menu input, confirmed map/inventory receivers and existing loading states ahead of fallback; clear the menu intent on return of a real live map or ordinary closing input. The HD frame ticket is invalidated before a new native HD render. Existing capture and texture ownership unchanged. TV+Minus additionally reports retained and frozen. Other unclassified mapless gameplay scenes may also show the last map; cold starts with no retained HD texture cannot. Hardware test pending.

## v0.0.129 — clean frozen-to-live scan handoff

Hardware confirmed the retained shrine map but observed a single TV frame on exit. Record the last normal DRC scan of the frozen map. For up to 500 ms after it, suppress ambiguous TV fallback and skip only a replacement DRC scan that lacks a fresh map, retaining the existing GamePad scan buffer. Release immediately on an actual live native texture substitution, explicit menu intent/receiver, or loading takeover. No extra GPU copy, rendering pass or allocation. Title and fast-travel loading logic unchanged; hardware confirmation pending.

## v0.0.130 — opt-in adaptive native map resolution

The established 426x240 baseline remains default. New persisted Aroma setting Adaptive map resolution (experimental) selects 426x240 at manual level 3 and automatic mode, 456x256 at level 2, 480x270 at level 1, and 512x288 at level 0. Only the existing event-driven manual zoom selection is used; no per-frame game-data query or extra draw pass. Lazy plugin-owned render targets stay alive until title exit, with allocation failure falling back to the baseline, and the most recently cache-completed tier remains available to the shrine fallback. Preserve the projection, logical hit testing, existing native cache handoff and menu/loading scan routes. Maximum adaptive target is 44% more pixels than the baseline, still 64% fewer than 854x480. This is a visual/performance experiment, not a guarantee of sharper terrain or unchanged frame rate.

## v0.0.131 — adaptive zoom settling

Hardware confirmed improved appearance at all adaptive levels, but a glitch at zoom initiation. Stamp the existing native zoom command before calling the setter. Keep the prior cache-completed render target for 650 ms after the most recent zoom edge, then choose only the final requested tier at the existing guarded target bind. Repeated zoom inputs postpone the resolution change, avoiding simultaneous native zoom interpolation and target-size changes. No new game-data reads, GPU copies or render passes. Baseline and adaptive tier dimensions unchanged. Test whether the visual glitch moves to target activation or disappears.

## v0.0.132 — default adaptive resolution

Enable adaptive resolution by default when no valid saved preference exists; preserve explicit saved ON/OFF. The primary Slate activation setting remains opt-in. Hardware confirmed improved clarity at all tiers, but a transient single-layer glitch remains during zoom. Use the hardware-confirmed 426x240 target throughout the existing 650 ms zoom-settle interval rather than keeping the previous (possibly larger) target. Apply the selected higher-detail tier after settling. This targets the observed regression during native zoom interpolation without additional game-data reads or rendering passes. Hardware retest required.

## v0.0.133 — same native target and published generation for terrain and markers

Latch the adaptive tier once per TV layout pass. Rebinds of the exact existing verified map color buffer preserve the native HD target instead of ending its composite. Map full-target viewport/scissor state consistently through scalar and register-based setters; within the already verified map target only, scale bounded logical subrect scissors after full-target setup. Other state remains guarded. Capture the exact texture tier sampled by the native TV picture and publish that descriptor with its existing source ticket, rather than re-resolving the mutable global HD tier during DRC rendering. No extra render pass or texture-image copy. The actual source of the single-layer zoom glitch remains unconfirmed until hardware testing.

## v0.0.134 — one fixed native map target

Replace adaptive tiers with one fixed 480x270 native render target at every manual and automatic zoom level. Remove the adaptive Aroma setting and its zoom timing logic; preserve the primary saved Slate enable setting and existing stock emergency fallback. The old adaptive setting is ignored. No new resolution allocations or target-size switches on zoom; 26.8% more map pixels than the 426x240 baseline. Keep the v133 target-rebind, viewport/scissor, and exact published texture synchronization, as well as all map/menu/loading/retained-frame routes. Hardware clarity and smoothness test pending.

## v0.0.135 — remaining confirmation focus brackets

The hardware photo confirms the native selection corner highlights remain visible with the dialog hidden. Extend the guarded slot-37 focus suppression to both the exact observed root and its independently dispatched N_All_00 child, including draws outside the TV map pass. Require the same native dialog, gameplay mode, registry identity, draw-info pointer, pane names and callers. Native confirmation and cancellation are unchanged, as are the fixed 480x270 map target and loading routes. An explicitly armed bounded travel trace can now capture remaining focus candidates outside the TV map pass if this candidate is not the actual bracket renderer. Hardware verification is still required.

## v0.0.136 — standalone confirmation cursor

The v135 hardware trace confirms dialog and slot-37 suppression each occurred 210 times while the four brackets remained visible. It identifies an independent Pa_Cursor_00 at 43DCD5E8, parent/root 43DCD540, drawInfo 43DCD34C and caller 03C4ABA4; registry slot 68 at 43DCD188 gives relative offsets +0x460, +0x3B8 and +0x1C4. Restore slot 37's ordinary draws and suppress only the standalone cursor child matching those offsets, root/child names and parent link, caller, current registry and Slate-owned prompt, including its existing cancellation fade. Do not hide AppMap's separate cursor or ordinary fullscreen menu focus. No changes to input, travel, resolution, or loading paths. Hardware confirmation required.

## v0.0.137 — first minus zoom step

From native automatic scale (-1), the first minus input now sets manual level 2 instead of jumping to the widest level 0. Assume the normal initial close view corresponds to level 3; the native automatic effective level is not exposed by the override flag. Plus continues to select level 3, subsequent manual steps remain clamped to levels 0..3, and TV+A restores automatic mode. Retain the game-owned override guard and all v136 travel, rendering and loading behavior. No additional reads or rendering. Hardware retest required.

## v0.0.138 — relative initial zoom and persistent zoom preference

Replace the assumed initial level with an event-driven measurement of the actual live native world bounds (+0x4D4). The v76 hardware captures measured widths 16444.44, 7400, 2642.857 and 740 (levels 0 through 3). Select the next wider or closer level relative to that observed extent, with a settled-level tolerance and range/aspect validation; refuse rather than guess if the scale is unavailable. Store explicitly changed manual levels (or TV+A automatic mode) in the existing WUPS storage, and restore the saved manual level once a fresh live map is available after activation. Do not override game-owned forced zoom or erase the preference when disabling Slate. No new GPU operations, per-frame map scans, or background worker. A storage save occurs only when the preference changes. Hardware confirmation pending.

## v0.0.139 — follow the native minimap only

Remove v138 zoom preference storage and automatic restoration. The live native minimap is the sole zoom authority when Slate starts or is enabled. Retain v138's measured live-bounds relative first zoom step; subsequent owned manual steps use the native level, and TV+A restores native automatic behavior. Any old mapZoom storage key is ignored. No saved zoom override, new draw pass, or extra ongoing polling. Hardware retest pending.

## v0.0.140 — silent zoom controls

Remove ordinary native zoom request/confirmation, automatic-reset and limit notifications, including the extra getter used only to format confirmation text. Keep guard failure notices and the exact v139 native relative zoom behavior, touch controls, travel and rendering paths. Hardware confirmation pending.

## v0.0.141 — guarded mirrored menu touch trial

On a new contact only, allow original VPAD touchscreen samples through when a recent actual TV-to-DRC menu copy corroborates the named native fullscreen map (mode 1) or the existing validated Plus-armed inventory receiver. Revalidate held contacts and drain after a menu exit; exclude startup, loading, live Slate touch, pending native travel, and retained map. Confirm whether the stock game actually routes such touches to menu controls or switches displays; this is input passthrough, not implemented touch-to-slot selection. No synthetic presses, added draw calls or new continuous menu scanning. Hardware test required.

## v0.0.142 — restore v140 touch isolation

Hardware v141 found neither stock mirrored menu accepts the passed-through touch input, and reported a native selection-busy refusal after returning to the live map. Remove the entire v141 touch passthrough experiment, restoring the last good v140 input path. Do not bypass or clear the native selection gate. Retest normal map/inventory exit and live fast travel before implementing custom menu touch selection.

## v0.0.143 — native menu touch navigation trial

Keep raw touchscreen isolation. In the verified freshly mirrored full map, project a tapped pixel into the native terrain model, then steer ordinary stick input toward that terrain-local point using the real native cursor. In the validated mirrored inventory, try bounded ordinary D-pad focus steps toward a tap within the left item grid using the native standalone focus pane. Both are experimental geometry assumptions, stop on physical input, stale mirror, modal, menu change, no progress or timeout, and never synthesize A/equip/travel. For an idle manager with the exact active native confirmation and gate value 0x01000000, issue one ordinary B to recover a stale selection, and reprepare once only if the game clears the gate itself. Do not write the gate. Silence guard-6 rejection notifications while retaining native eligibility restrictions. No additional GPU operations or continuous marker scans. Hardware test required.

## v0.0.144 — safe mirrored touch registration

Hardware v143 reported an inventory crash after a tap. Remove both experimental menu navigation drivers and their input-thread native pane reads; keep only calibrated contact registration with a short coordinate notice, using the existing mirror scan's map/Plus-intent classification. No generated input or new game-data reads for mirrored-menu touches. Establish safe registration before implementing native menu selection on the proper update thread. For shrine selections failing the already-existing travel eligibility guard, show their ID and Travel unavailable rather than Preparing travel or a disappearing notice; apply the known eligibility bit when identifying candidates and keep the authoritative revalidation unchanged. Existing one-B busy recovery remains guarded. Hardware retest pending.

## v0.0.145 — original native shrine eligibility and optional menu layout trace

Hardware confirmed Shrine 033 is normally travelable despite the plugin-only 0x00200000 flag requirement; earlier native pool samples show the exact Dungeon033 type/class 2 record without that flag. Remove the redundant shrine-only flag test; retain exact pool/wrapper/ID/type/class/name, native signature and idle manager guards. Verify the original native predicate and availability check for all travel categories. The native routine decides whether a prompt opens: clean refusal is displayed as Travel unavailable. No eligibility flags or warp gates are changed. Hardware also confirmed both mirrored touch coordinates register in v144. Keep that safe input path and add an optional bounded, touch-triggered actual PaneDraw geometry capture only when the existing TV+ZR trace is explicitly armed. Capture live cursor/terrain/item names, model, size and parent in the established native-map-travel.txt. No synthetic menu input or additional GPU operations. Hardware retest pending.

## v0.0.146 — automatic full-map geometry

The v145 hardware trace confirmed inventory item-grid geometry, but no full-map panes were captured. When armed, capture the known native full-map terrain and cursor hierarchy directly at the completed TV layout, automatically on opening and again on arbitrary map taps. Inventory trace records distinct tap generations and parent names to compare focus before and after manual navigation. This is a diagnostic build, not yet native touchscreen selection. No generated input, changes to travel, GPU work or additional unarmed marker scanning.

## v0.0.147 — explicit menu ownership and full-map touch trial

Hardware v146 misclassified an inventory tap as map because the map object remained live. Explicit physical Plus ownership now overrides background map evidence for touch classification and trace. A touch inside a deliberate Minus-opened full map projects into the confirmed terrain transform on the native completed TV layout. Only numeric feedback crosses to VPAD; bounded ordinary left-stick panning starts after touch release, stops on physical input, menu change, stale copy/geometry, divergence or timeout; never sends A or changes native travel. Inventory stays diagnostic until the actual focus is identified. Hardware test required.

## v0.0.148 — inventory focus evidence

Hardware v147 correctly distinguished inventory and map taps and captured the real inventory grid. The standalone cursor pane has a zero model origin even when it draws actual selection highlights. When armed, record the verified native cursor receiver, its projection and existing drawing uniforms on the tapped inventory, plus a delayed sample automatically after physical D-pad movement. Report actual item hit locations from live slot geometry. No GPU work, no generated inventory inputs, no changes to fast travel or the map touch trial.

## v0.0.149 — native inventory touch selection

Hardware v148 confirmed the standalone focus cursor four model uploads center on (-476,97) before physical movement and (-280,97) afterward, while the tapped live item pane centered on (-378,97). A Plus-menu tap now collects actual grid cells and validates that four-corner native focus against those cells. A bounded series of normal D-pad presses advances toward the touched item after release, with fresh render-feedback and stop on manual input, menu exit, stale focus, no progress or timeout. No auto-confirm/equip/use, no game object reads on VPAD input or additional GPU calls. The map touch-to-center path is unchanged. Hardware test required.

## v0.0.150 — touch refinements

Full-map taps now search the actual marker draw groups on one completed post-touch native map pass and snap to the nearest visible icon within 36 layout units (about 24 GamePad pixels), excluding the player. Empty terrain still pans normally. Snapped positions use bounded fine alignment pulses. An empty live Slate touch during a pending travel prompt reuses the existing verified marker hit test without changing the selection epoch; only a verified miss queues one ordinary native B and release, preserving the existing fade handling and travel guards. Inventory navigation advances on fresh native focus progress after a short release instead of a fixed 240 ms wait between cells. This speeds up traversal, not a direct native slot setter. No additional GPU operations. Hardware retest required.

## v0.0.151 — continuous full-map panning

Replace v150 stop/start fine-alignment pulses with continuous eased analog steering, render-measured velocity, predictive braking, native coast and at most one continuous residual correction. Retain the one-touch marker snap radius, normal manual input cancellation, and fresh native map/mirror validation. A brief render-lock collision may reuse only the recent validated numeric command in the same retained Minus session; no pointer reads in the input path. No changes to inventory selection or live fast travel. No additional GPU operations or continuous marker scanning. Hardware retest required.

## v0.0.152 — cancel and immediate reselection

A B press in the full map may merely dismiss a native submenu; preserve a separate touch-ownership ticket until actual live gameplay returns or the user switches screens. This ticket is never used to force mirroring. On live Slate, raw release rearms contact detection while filtered samples remain drained. A new tap during the prior native B cancellation is retained and replayed only after the same prompt is confirmed closed and the live map is fresh; normal native eligibility/selection guards remain. Briefly defer new native prompt preparation for 180 ms after closure. Preserve v151 pan and v150 inventory navigation. Hardware retest required.

## v0.0.153 — native sensor and map breathing evidence

Only when the existing TV+ZR trace is explicitly armed, find the documented MainScreen Pa_Sensor_00 subtree in actual TV layout calls and capture bounded animation/opacity/transform samples. Also record existing vertex and pixel uniform uploads during the verified live DRC map picture, along with its native breathing alpha. The optional pixel-register hook forwards the original upload unchanged. This identifies real detection animation and a safe tint input rather than guessing sensor events or changing the map renderer. No additional GPU draws, no shader changes, no unarmed sensor traversal. Test with sensor quiet then detecting a shrine, ideally in Pro HUD mode. Preserve v152 behavior.

## v0.0.154 — compile fix

Move the sensor probe reset after the complete native guard if/else. No functional changes to v153.

## v0.0.155 — native sensor blue breathing

Hardware v154 captured detection gauge alpha at exactly zero while quiet, rising to 213–255 during detection and returning to zero afterward. The verified live DRC picture uses pixel register 4, four floats, RGB approximately (1,.988,.776) times native breathing and alpha 1. Resolve MainScreen sensor gauges through the hardware-observed root+0xa8 direct parent once per actual HUD identity; sample only those three native alpha values when that HUD draws. During a fresh real detection, substitute the already-issued map picture RGB multiplier, blending toward light blue as breathing darkens; restore the original values automatically when detection is lost or native scope/values do not match. No additional GPU operations, new passes, per-frame marker scanning or game memory writes. Normal HUD only until native map source in Pro HUD is restored. Hardware test required.

## v0.0.156 — adaptive blue sensor pulse

Preserve v155 native detection and render scope. Use native gauge sum to accelerate the blue breathing pulse; resync on rising native Sensor+ glow when available. Exact audio beep synchronization remains unverified. Dark trough is deeper blue, bright peak retains normal map colours; original breathing returns on loss of detection. No additional draw calls or GPU passes.

## v0.0.157 — Pro HUD source evidence and sensor timing

Delay the detection and native glow phase anchors by 80 ms to compensate for the hardware-reported visual lead. Actual audio synchronization remains subject to testing. A manually armed TV+ZR trace now compares native target binds, source picture binds, map pane draw calls and the visibility chain of the verified map/icon panes. No extra GPU work or unarmed pane scanning. This is a diagnostic step toward independent Pro HUD map production, not a confirmed Pro HUD fix.

## v0.0.158 — sensor timing refinement

Increase the blue pulse phase delay from 80 to 100 ms. No other behavior changes.

## v0.0.159 — native Pro HUD transition evidence

Hardware v158 reports mode 1 while walking in Pro HUD, zero native 192x192 targets and picture binds, and no new live-map publications. Expand the armed trace to cover HUD setting changes and record bounded map-update and map-transition code windows plus nearby accesses to map manager mode field +0x640. Do not patch unknown mode decisions or force a map field. Retain sensor delay at 100 ms and existing gameplay behavior.

## v0.0.160 — scoped Pro HUD map-state query trial

Compare existing captures: native manager +0x47c is 0 during Normal gameplay, 2 during Pro gameplay, and 0x11 in the full map. The +0x640 readiness field alone cannot distinguish Pro from the full map. When Slate is enabled, allow activation on the verified Pro pane identity and flags. Hook the hardware-captured mode predicate at 02EA3F34 only when its complete comparison signature and the exact 02F60244 call match. Only on that map screen call with mode 0 and verified Pro receiver, return the normal predicate result true, without changing the saved HUD setting or writing manager flags. Permit native map source capture; treat Pro as gameplay for input only after a fresh native publication. No plugin-added draw calls, but native map production must run for Pro. Experimental; TV minimap may reappear or source may remain absent. Diagnostics report native flags, predicate hits/overrides and source counts. Sensor delay remains 100 ms.

## v0.0.161 — Pro HUD cold-start activation and mirror handoff

The v160 Pro cold-start trace showed raw mode 0, flags 0, all named map ancestry visible, but Slate never activated (live=0, query=0, GPU source count 0). Preserve normal bind-based startup and add a fallback requiring two stable checks of the exact visible gameplay map and icon ancestry. A successful non-frozen native DRC map substitution now establishes touch readiness even if the stock text is not drawn; this lets existing startup mirroring release on the actual live map. No additional GPU draw calls or per-frame marker scans. The native Pro source recovery and sensor timing are unchanged; hardware test required.

## v0.0.162 — native Pro map screen activation trial

The v161 trace establishes that Slate activation succeeds, but its normal publication path stops in Pro. The verified screen 42 receiver is closed in Pro (screen+94/98/9c = 00000000/01000000/00000131), while Normal is open (00000200/01010000/00000031). Call the exact signature-checked native screen activation request at 03A3E830, priority zero, from the existing gameplay update callback once per closed-screen episode, after a stable source gap and strict menu/loading/scene guards. No direct game memory writes. Existing touch eligibility, retained-map protection and sensor delay remain intact. This is an experimental native screen opening request: exact effect and TV HUD visibility need hardware validation.

## v0.0.163 — rollback native activation trial

Following the hardware-reported hard console freeze entering inventory on v162, remove the experimental native screen activation request and all associated runtime state. Restore v161 functional behavior. Keep only the read-only screen-state observations when a trace is armed. Normal HUD and Pro retained-map behavior should match v161; Pro live source remains unresolved.
