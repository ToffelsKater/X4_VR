# Native stereo through Vulkan multiview: implementation plan

Plan of 2026-12-04, high priority (issue #16). It replaces the comm-camera experiment on branch
`native-stereo` and the five-step list in STATUS.md.

**Status 2026-12-12 (branch `multiview`):** nothing changes in the game yet.
- Stage 1 is done: `src/spirv_patch.*` with `tests/spirv_patch_tests.cpp`.
- Stage 0 is done: recorded in X4 without a headset, report in `docs/MULTIVIEW_FRAME_MAP.md`.
- Stage 2: X4 runs with the hooks and both eyes are identical (gate B). The validation layer reports only
  X4's own errors (gate A; the last fix was checked at the main menu only). Cost: 1.86x
  the GPU time of one eye (gate C). Stage 2 is done.
- Stage 3: X4 runs with the headset's eye distance and the right eye matches X4's own camera. Open: the
  headset check, and the HUD (no depth yet).

## Measured 2026-12-12 from the captures of September (before the 2026-12-03 hotfix)

Where this section and the plan below differ, this section is right.

- **Corpus:** 823 unique modules, all valid for spirv-val. 799 hold a vertex and a fragment stage.
  X4's linker gives each stage its own variables for the same uniform block, so camera and object
  blocks must be looked up per stage.
- **Main camera:** view matrix identity, `P = [0.942 0 0 0; 0 -1.778 0 0; 0 0 0 0.1; 0 0 1 0]`.
  Camera +z is forward, w = z. Fact 1 is confirmed on Windows.
- **One pipeline layout** for all of X4's graphics shaders, with every set visible to all stages.
  Set 0 also has binding 8 (storage images, 53306 entries), so mirror bindings 5 to 8.
- **Vertex shift, changed:** `clip.x -= sx * d`, without `clip.z`.
  - It is the same for a point with w = 1, and all X4 shaders use w = 1.
  - Some shaders scale `gl_Position.z` afterwards (`ALPHADEPTHSCALE`). The `clip.z` form would give
    those a wrong eye distance.
  - The shift applies only if the matrix is a perspective one (row 3 xyz not zero), so 2D draws
    stay put without a separate rule.
- **World shaders, extended:** 718 of 823. 697 use `M_worldviewprojection` (5 of them also
  `M_viewprojection`); 21 only use `M_projection` (point, spot, box and area light volumes,
  particles, trails, smoke, stars). The plan below had missed those 21.
- **sx:** from the camera block if the module has one. Otherwise (29 modules) from
  `dot(row0(MVP), row0(M_world)) / |row0(M_world)|^2`, which is exact for uneven object scale too.
- **Lighting fix, narrowed:** every use of the inverse projection is `M * vec4(x, y, z, 1)`; the
  patch corrects the product (`p.x += d * p.w`).
  - Exception: a constant z. The starfield (2 modules) uses z = 1 to get the direction through a
    pixel; the fix would bend those directions by up to about 18 degrees.
- **Not handled:** fragment shaders that project back to the screen (SSR, god rays). Both effects
  must stay off.

## Measured 2026-12-12 in X4 (9.00, build 27093066, RTX 3090, 3840x2160, no headset)

One run of 10 minutes, 90900 presents, no failed present. The user was asked to visit the cockpit, a
station, the external views, the map, a comm call, on foot and the menus. No new kind of pass or
transfer appeared after second 149. The recorder does not know which frame belongs to which place.
Where this section and the plan below differ, this section is right.

- **Device:** multiview supported (32 views). X4 chains `VkPhysicalDeviceVulkan11Features` with
  multiview off, so set it there.
- **Render passes:** 75 created, 29 distinct, all v1, without pNext and with one subpass. None is used
  with both plain and layered targets, so one version per pass is enough.
- **Cube faces and the comm picture have no passes of their own.** X4 draws them into the main
  targets and copies the color image into a 512x512 cube face or a 768x512 image. They get the left
  eye's shift (half the IPD), which should not be visible; check it in stage 3.
- **Shadow maps must stay single-layer (plan error).** They are 2048x2048 D16 and their passes stay
  single-view. With two layers, layer 1 would never be drawn and the right eye would read an empty
  shadow map. So do not double D16 images; the main depth is D32F.
- **Present:** the last pass ends in COLOR_ATTACHMENT_OPTIMAL. No render pass uses PRESENT_SRC_KHR, so
  find the present pass by its swapchain framebuffer, and rewrite the layout in the barrier.
- **Glow is not compute here.** With `glow` 1 it is a chain of render passes, 1920x1080 down to 7x4
  and back, so it can probably stay on.
- **Compute:** with ssao, ssr, volumetric and antialiasing off, the recorded frames held two
  dispatches (32x32x1 and 1x1x1), neither at screen size.
- **Texture tables:** 10941 of 53306 entries used, so the upper half (from 26653) is free. X4 uses no
  descriptor copies.
- **Memory:** doubling adds at most about 600 MiB at 3840x2160. The largest doubled image is 128 MiB
  and X4's big blocks are 253 MiB, so every target fits.
- **Copies to widen:** scene color to its full-size copy, the clear of the UI target, and uploads into
  color targets (768x512, 768x428, 8x8).
- **Shaders:** 101 modules were new compared with September. All 924 patch and validate, 0 refused.

## Why

- **AFR (today):** one eye per X4 frame, so 45 Hz per eye. The two eyes show different moments.
  A CPU-bound player gets half their frame rate per eye.
- **Comm-camera native stereo (branch `native-stereo`, 2026-10-08):**
  - It reuses X4's own second scene view, so both eyes come from one game step.
  - X4 culls and submits the scene twice, which drops one cockpit scene from 77.2 to 57.2 fps at
    full resolution.
  - The right eye has no HUD and different light.
  - It is pinned to one X4.exe hash, which the 2026-12-03 Steam update (build 27093066) already
    broke.
- **Multiview (Patola's X4VRMOD, Linux, v1.0.1):**
  - X4 records the frame once, and the GPU draws every per-eye pass into two image layers
    (`VK_KHR_multiview`).
  - A small vertex shader patch moves each layer to its eye.
  - The CPU cost stays close to mono. Fragment work doubles for the per-eye passes; shadows and
    exposure are shared.
- **Goal:** an opt-in mode `stereo=2` on Windows.
  - Both eyes from every X4 frame, with one pose and the HUD in both eyes.
  - AFR stays the default until measurements show `stereo=2` is better.

## What we take from X4VRMOD, and what we skip

**License.** X4VRMOD and its docs are GPL-3.0-or-later with a Linux-only linking exception.
Their docs were read as a source of facts. Write our code from this plan and our own
measurements. Do not open their source, and do not copy their wording or shader snippets.

**Facts that carry over.** All were measured on Linux 9.00; Stage 0 confirms them on Windows.

1. **Camera and projection:**
   - X4 renders relative to the camera. `M_view` is identity, and each object's
     `M_worldviewprojection` is built on the CPU.
   - The projection is reversed-Z with an infinite far plane: `clip.z = near * w`, and near is
     0.1.
   - sx (`M_projection[0][0]`) changes with zoom and aspect, so read it live, not baked.
2. **Eye shift:** an eye at offset d along camera x changes only one entry of
   `P * T(-d) * P^-1`, the x row, z column. The effect is `clip.x -= (sx * d / near) * clip.z`.
   Points at infinity (w = 0, stars) do not move.
3. **Lighting:** deferred lighting rebuilds positions from depth with `M_invprojection` and
   `M_invprojection_uj`.
   - Both must become `T(d) * M` per eye.
   - Missing `_uj` caused their 28-take "#57" brightness bug in one eye.
4. **Render passes:**
   - X4 uses only `vkCreateRenderPass` v1 and no dynamic rendering.
   - Depth-only passes (shadow cascades) stay single-view. All other passes get viewMask 0b11,
     including the 4096x1 exposure reductions, which then compute one shared exposure.
   - X4 creates render passes in identical pairs, so classify from the create info, not the
     handle.
5. **Images:**
   - Double attachment images to 2 layers when X4 creates them.
   - Never double an image beyond X4's memory pool block. X4's allocator refuses it silently
     and the target stays empty.
6. **Image views:**
   - X4's 2D views must be clamped to layer 0.
   - Framebuffers and input-attachment descriptors need 2-layer array views. `subpassLoad` is
     view-indexed automatically. Fixing this cured their "second view never lit" bug.
7. **Bindless textures:**
   - Set 0 holds bindless tables (bindings 5 and 7 sampled, 6 storage) with 53306 entries.
     X4 uses about 11000.
   - Mirror every descriptor write to entry + 26653, using a layer-1 view for doubled images.
   - In per-eye passes, add `ViewIndex * 26653` to the table index, exactly once per access.
     Adding it twice put the index out of range and blacked out their right eye.
8. **Outside render passes:**
   - Transfers and clears only touch layer 0, and nothing reports an error. Widen them by hand.
   - The same holds for compute. SSAO, SSR, glow, AA and upscalers are compute or temporal, so
     turn them off at first.
9. **Present:** X4's final composite must write a 2-layer image. Hand X4 layer-owned 2-layer
   swapchain images, and copy layer 0 to the real swapchain for the monitor.
10. **SPIR-V:**
    - X4's modules are SPIR-V 1.2, so add `OpCapability MultiView` and
      `OpExtension "SPV_KHR_multiview"`.
    - Each module holds a vertex and a fragment entry point. Attribute every access per entry
      point through the call graph.
    - Name members by `OpMemberName` or `Offset`, not by position.
    - Vector `OpSelect` is not allowed in 1.2, so blend per view with
      `a + float(ViewIndex) * (b - a)`.
    - Validate everything with `spirv-val --target-env vulkan1.2`.
11. **HUD and UI:** they are 2D, with positions projected on the CPU, so they have no depth to
    shift. X4VRMOD tried a near canvas (0.7 m) and settled on infinity, which fuses everywhere.
12. **Runtime objects:** OpenVR and OpenXR create Vulkan objects on X4's device in-process. These
    must pass through untouched; treating them as X4's froze NVIDIA with SteamVR. Never call into
    the runtime while holding a lock that X4's threads wait on (their ABBA deadlock).

**What we skip, because our design differs.** This is why our scope is far smaller than their
500 takes.

- **Head-look write, pose descriptor set 31, roll stereo:** FreeTrack already puts yaw, pitch,
  roll and lean into X4's camera. Camera x is therefore the eye axis, and d is a constant per
  session.
- **UI field scaling, hit-test patches, shadow cascade cover patch:** these were needed because
  they widened X4's field. We keep X4's fov at 1.3333, as AFR does.
- **Config forks, gamescope, SDL cursor:** our launcher edits config.xml (with a backup), and the
  cursor is an overlay.
- **Upscaler duplication, fog and nebula replacement, off-axis field:** later stages, or not
  needed.

## Design

### Mode and fallback

- New value `stereo=2` in stereo.txt, read once at `vkCreateDevice`. Changing it later needs an X4
  restart.
- `FTGetData` sends the head-centre pose: eye offsets 0, eye-at-use offsets off, `turn_comp` off.
- **Fallback to AFR**, decided before X4 creates any image, with the reason logged:
  - the multiview feature is missing;
  - the bindless layout differs from the expected one (odd count, other bindings);
  - the device feature chain cannot be edited safely.

### Math

- **Eye offsets:** d0 = -ipd/2 (view 0, left) and d1 = +ipd/2.
  - ipd comes from `eye_setup` (head_from_eye x translation) times `ipd_scale`.
  - It is baked into the patched modules, so an IPD change needs a restart.
- **Vertex shift:** `clip.x -= (sx * d / near) * clip.z`, with `d = d0 + float(ViewIndex) * (d1 - d0)`.
- **Lighting:** every load of camera member offset 128 (`M_invprojection`) or 256
  (`M_invprojection_uj`) gets `col.x += d * col.w` for each of the 4 columns.
- **Per-eye projection:** each eye gets X4's symmetric frustum moved to that eye, which is what AFR
  renders today. So eye bounds, padded eye textures and the black band stay as they are.
- **Specular:** it uses the head centre (`V_cameraposition` is shared). The error is small and
  accepted.

### SPIR-V patcher: `src/spirv_patch.hpp`, `src/spirv_patch.cpp` (new, no OS code)

**Interface:**
- In: module words, variant, d0, d1, bindless half.
- Out: patched words, or "refused" with the original returned byte-identical.

**Steps:**
1. **Common:** add `MultiView`, `SPV_KHR_multiview` and a `BuiltIn ViewIndex` input.
   - Mark it `Flat` where the fragment stage needs it.
   - Use one shared variable or one per entry point, whichever spirv-val accepts.
   - Add it to each entry point's interface.
   - Reuse existing type ids; duplicate scalar types are invalid.
   - Refuse the patch when a piece it needs is missing (e.g. `GLSL.std.450` for sqrt).
2. **Shift, vertex entry, full variant only:** before every `OpReturn` of the vertex entry
   function, load Position, shift x, and store it again.
   - sx and near come from the camera block (set 1 binding 0, offset 64) when the module
     declares it.
   - Otherwise they come from `M_worldviewprojection` (set 3 binding 0, offset 0):
     `sx = sqrt(|row0.xyz|^2 / |row3.xyz|^2)` and `near = row2.w`.
   - Guard zero, because X4's blocks are all zero before the first frame.
   - A module is World when its vertex entry reads set 3 offset 0 or camera `M_viewprojection`
     (offset 448, the instanced light volumes).
3. **Lighting:** the column fix-up after each load at camera offset 128 or 256.
4. **Bindless:** in `OpAccessChain` or `OpInBoundsAccessChain` whose base variable is set 0
   binding 5, 6 or 7, the first index becomes `index + ViewIndex * half`.
   - Only chains based directly on the variable are patched, never a chain built from another.

**Variants**, chosen per pipeline from its render pass class:
- `original`: single-view passes.
- `full` (steps 1-4): World modules in per-eye passes with depth.
- ~~`noshift` (steps 1, 3, 4): per-eye passes without depth, all-LDR passes and UI.~~ Dropped in stage 3: it
  flattened the cockpit HUD.

### Layer hooks: new `src/multiview.cpp`, called from `src/observe_layer.cpp`

| Hook | Change |
|---|---|
| `vkCreateDevice` (observe_layer.cpp:366) | Set `multiview` in X4's chained `VkPhysicalDeviceVulkan11Features`. Append `VkPhysicalDeviceMultiviewFeatures` only if X4 chains neither. Check support first. |
| `vkCreateImage` / `vkDestroyImage` | arrayLayers 1 -> 2 for 2D, non-cube images with COLOR, DEPTH or INPUT_ATTACHMENT usage, except D16 (shadow maps). Keep 1 layer if the doubled size exceeds X4's pool block, except INPUT_ATTACHMENT images. Pool block = max(class, VRAM MiB / 96), about 255.8 MiB on 24 GB; measure in Stage 0. |
| `vkCreateImageView` / destroy | Clamp 2D views of doubled images to layer 0. Create twins: a layer-1 2D view and a 2-layer 2D_ARRAY view. |
| `vkCreateRenderPass` (+2) | viewMask and correlation mask 0b11 for every pass with a color attachment. Depth-only passes stay single-view. Store `has_depth` and `all_ldr`. Find the present pass by its swapchain framebuffer. |
| `vkCreateFramebuffer` | Per-eye pass: use the 2D_ARRAY twins. layers stays 1. |
| `vkCreateShaderModule` (observe_layer.cpp:475) | Keep the words. |
| `vkCreateGraphicsPipelines` (observe_layer.cpp:525) | Swap in the variant module for the render pass class. Patch lazily and cache per (module, variant). The pipeline count does not change. |
| `vkUpdateDescriptorSets` (observe_layer.cpp:1584) | INPUT_ATTACHMENT -> array twin. Bindless set: mirror each write to entry + half. If X4 ever writes at or above half, log it and fall back at the next start. |
| `vkCmdPipelineBarrier` | Widen layer-0, count-1 ranges on doubled images to 2 layers. |
| `vkCmdCopyImage`, `vkCmdBlitImage`, `vkCmdResolveImage`, `vkCmdClearColorImage`, `vkCmdClearDepthStencilImage`, `vkCmdCopyBufferToImage` | Widen layer-0 regions when both images are doubled. When only the destination is doubled, add a region into layer 1. |
| `vkGetSwapchainImagesKHR` | Return layer-owned 2-layer images (swapchain format, extent and usage, plus TRANSFER_SRC). Recreate them with the swapchain. |
| all `vkDestroy*` above | Forget the handle; handles get reused. |

- **Hot path:** command hooks look up a concurrent set and allocate only when they change a call.
- **Runtime calls:** a thread-local guard around every call into OpenVR or OpenXR (`session.cpp`,
  `runtime_bootstrap.cpp`, `openxr_runtime.cpp`) makes all hooks pass through untouched.

### Presenter and submission

- **`presenter_copy`** (observe_layer.cpp:785-904): mono mode already fills both eye rings from
  one present with one pose.
  - In `stereo=2`, eye target e copies `baseArrayLayer = e` of the substituted image.
  - The same command buffer copies layer 0 into the real swapchain image for the monitor.
  - If the driver rejects `PRESENT_SRC_KHR` on a non-swapchain image, rewrite that pass's
    finalLayout to `TRANSFER_SRC_OPTIMAL` and adjust the barrier.
- **`compositor_loop`, OpenVR, OpenXR:** unchanged. `match_pair` passes trivially.
- **Pacing:** check `pace` and `release_late` with both eyes per frame. X4 must not be quantised
  to 45 fps.

### X4 settings for `stereo=2`

New launcher check rows (`tools/launcher/launcher_settings.hpp:120`), applied with X4 closed and a
backup made.
- **Required:**
  - antialiasing none or non-temporal; upmode none; dlss false; dlssg and fsr3g off.
  - ssao 0, ssr false, glow 0, volumetric 0, chromaticaberration false, distortion false.
- **Kept from AFR:** fov 1.3333, fullscreen, presentmode immediate, no frame limit.
- Each setting comes back only after it passes the identical-eyes gate in Stage 5.

### HUD, cursor, menus

- **HUD and UI:** the cockpit HUD has real depth (stage 3 notes); only 2D drawing is the same in both eyes. `hud_fixed` stays.
- **Cursor:** the overlay moves to a large distance in `stereo=2`, so it fuses with the UI.
- **Full-screen menus and F2/F3:** the theater path is unchanged and gets layer 0.

## Stages and gates

- Every stage ends with a measured gate.
- A headset run happens only where a gate says so, and only after asking. The user loads the
  save.
- Sizes: S = one session, M = 1-2 sessions, L = 3-5 sessions.

### Stage 0: Windows ground truth (S)

**Done 2026-12-12**, results at the top of this file. To repeat it after an X4 update, run without a
headset (recorder: `src/frame_inventory.*`):
`scripts/observe.ps1 -Target Game -BuildDirectory build-next -Inventory -Shaders -GameArgs "-skipintro -nocputhrottle"`.
It writes a frame to events.jsonl whenever a new kind of pass or transfer shows up, at most one per
120 presents, so stay a few seconds in each place. Then
`python tools/frame_map.py <capture directory> --output docs/MULTIVIEW_FRAME_MAP.md`.

spirv-val comes from the Android NDK r27c, and Unreal Engine 5.6 ships a validation layer, so no
Vulkan SDK download is needed.

**Setup:**
- Commit the pending STATUS.md edits on main, then create branch `multiview`. `native-stereo`
  stays as research.
- Install the Vulkan SDK for spirv-val and the validation layer. The download needs the user's
  OK.
- Unpack `shadergl` from X4's cat files into `reference/` (git-ignored), to read which shaders
  use which camera members.

**Inventory mode (`mv_inventory=1`) logs:**
- X4's device feature chain and limits (multiview, maxMultiviewViewCount).
- Every render pass: attachments, formats, load/store ops, final layouts, subpasses.
- Framebuffers, images (create info and memory size), descriptor set layouts (bindless counts).
- Per frame: pass order with sizes, compute dispatches, transfers, barrier layer counts.
- X4's memory block sizes.

**Runs:** the new 9.00 build (27093066) in the cockpit, at a station, on foot, on the map, in a
comm call and in menus.

**Gate:**
- `docs/MULTIVIEW_FRAME_MAP.md` lists every pass with its role and class.
- Each Linux fact from the list above is confirmed or corrected.

### Stage 1: SPIR-V patcher offline (M)

**Done 2026-12-12.** Both variants of all 823 modules pass spirv-val, 0 refused. 718 position, 554
lighting and 8488 texture table places patched; 29 modules need no patch. The same test draws with
patched shaders on the GPU (RTX 3090): each eye's outline matches a camera that really moved, with 0
pixels difference, and positions rebuilt from depth are within 0.004 mm. The shaders of the Stage 0
run pass too (924 modules in total).

- **Code:** `src/spirv_patch.*` and `tests/spirv_patch_tests.cpp`.
- **Corpus:** the local capture set (`reports/captures`, about 229 unique modules). It is
  Egosoft's data and is never committed. The test skips when the corpus is absent, like
  `code_scan_tests`.
- **Checks:**
  - Every variant of every module passes spirv-val.
  - Refused modules stay byte-identical.
  - The World, NonWorld and refused counts are printed.
  - A deliberately broken patch must fail (negative control).
- **Math test** in `tests/backend_tests.cpp`:
  - The x shift equals `P * T(-d) * P^-1` on random points, including w = 0.
  - The lighting fix equals `T(d) * P^-1`.
- **Gate:** 0 validation failures, and the counts match the Stage 0 frame map.

### Stage 2: plumbing with identical eyes, d0 = d1 = 0 (L, the hard part)

**Written 2026-12-12:** `src/multiview.*`, switched on by `stereo=2` or
`X4VR_MULTIVIEW=1`. Differences from the hook table above:
- The hooks sit below all other hooks of the layer, which reach them through `multiview::get_proc`.
- A doubled image gets its own memory. X4's pool limit (GPU memory / 96, so about 85 MiB on 8 GB)
  then only applies to the single-layer size, which X4 handles today. X4 must be told that true size:
  its texture loader sizes upload buffers by it. Its own reservation stays unused (about 600 MiB at
  3840x2160).
- The present hook copies layer 0 to the window in one extra submission. The presenter only picks
  the layer per eye.
- `multiview_hooks` (ctest) draws like X4 through the hooks: shadow map, scene, copies, clears,
  uploads, texture table, input attachment, swapchain. Identical eyes: 0 px different. With an eye
  distance: 0 px different from a camera that really moved. No validation errors. Five hooks were
  broken on purpose, and the test caught each.
- Not built: the per-pass probe. `-CompareEyes n` compares both layers of the final image instead;
  add the probe only if that shows a difference.
- If the GPU has no multiview, `stereo=2` shows the same picture to both eyes; the fall back to AFR
  is still to do.

**First X4 run (2026-12-12):** menu and a loaded save, 120 comparisons up to present 14400, all with
0 different pixels. Then X4 crashed in its texture loader (0x1031bcb), because the layer reported a
too small image size; fixed. Eight shaders built before the texture table existed were not patched;
fixed too.

**Second X4 run (2026-12-12), gate B passed:** 22980 frames, 4.5 minutes. The user was asked to visit
the places of the Stage 0 run and says it looked normal. 191 comparisons, all with 0 different
pixels; no shader refused, no broken framebuffer, clean exit. 60 to 100 fps in the save, with the
comparison stalls; not measured against a run without the hooks.

**Validation runs (2026-12-12), gate A:** with the hooks, 6500 frames in the menu and a save, clean exit,
nine kinds of error. Without the hooks, main menu only, X4 causes seven of them itself: 03328, 04748,
pNext-pNext (device and semaphore creation), 03011 (binding flags), 00627, 08784 (buffer usage), 06038
(input attachment index). Two came from the hooks: 08600, set 0 not bound, for draws and indexed draws.

Cause: Vulkan makes all command buffer state undefined when a render pass with several views begins, and
X4 binds its sets before the passes. NVIDIA keeps the state, so the picture was right; other drivers may
not. Fix: the hooks record the state commands X4 uses (sets, pipelines, index and vertex buffers, viewport,
scissor, depth bias) and repeat them after each begin. The validation layer does not report a lost
viewport, so the hooks test checks all of them with a stub driver. Confirmed in X4
at the main menu (1500 frames): 08600 is gone, only X4's seven kinds remain, eyes identical.
The layer reports each kind at most ten times, so a hook error of the seven kinds could hide.

**Speed (2026-12-12), gate C passed:** RTX 3090, 3840x2160, a loaded save, standing still in the cockpit,
GPU at about 100 % in both runs. The user was asked to load the same save twice.

| Run | Frame time | GPU memory in use |
|---|---|---|
| without the hooks (one eye) | 5.5 ms | 10.9 GB |
| with the hooks (two eyes) | 10.25 ms | 11.6 GB |

That is 1.86x one eye. Alternate-eye rendering needs two X4 frames for a pair, so about 11 ms here: in a
GPU-bound scene multiview is only slightly cheaper, but both eyes show the same moment. A scene limited by
the CPU should gain more, because a pair needs one game step instead of two; not measured yet.

X4 run without a headset:
`scripts/observe.ps1 -Target Game -BuildDirectory build-next -Multiview -CompareEyes 120 -GameArgs "-skipintro -nocputhrottle"`,
then once more with `-Validation <directory of the Khronos layer>` (slow) for gate A.

**Build:** all hooks above.

**Instruments:**
- One counters line in events.jsonl: doubled images, images kept single by the pool rule,
  per-eye passes, single-view passes, widened transfers and barriers, mirrored writes, refused
  modules, fallbacks.
- `mv_probe=1`: after `vkCmdEndRenderPass` of render pass instance k (round robin), copy both
  layers of its attachments to a host buffer and compare them. The final layout is known, so no
  layout tracking is needed. Report the first pass whose layers differ.

**Gates:**
- **A (headset off):** the validation layer shows no new error types compared with a `stereo=0`
  baseline run.
- **B:** `eye-0.raw` and `eye-1.raw` are byte-identical in the cockpit, at a station, on foot,
  on the map and in a comm call, and the probe shows every pass equal.
- **C:** the extra GPU cost shows, but frame time stays under about 2.2x mono at the same
  resolution.

### Stage 3: per-eye stereo (M)

**Written 2026-12-12:**
- The layer reads the eye distance from the headset when X4 creates its device, times `ipd_scale`, and
  logs it (`multiview_eyes`). OpenXR knows it only after the first present, so there it assumes 63 mm.
- X4 gets the pose of the left eye (first the point between the eyes, see below), added at use like the eye offsets of AFR, so pose and
  image are matched the same way. The part of the eye positions that both eyes share goes there too.
- The mode is fixed when X4 creates its device (`fix_multiview`): editing stereo.txt later cannot mix the
  two modes, and `stereo=2` on a GPU without multiview means AFR.
- Turn compensation is off, and both images of a frame step back together if one is late.
- **Gate changed:** `tools/multiview_check.py` compares the right eye with X4's own camera moved by the
  eye distance, in one paused X4. That is stricter than a comparison with AFR, which needs a second run
  in which the scene has moved on.

**X4 run (2026-12-12), paused cockpit near a station, Aero, 68.3 mm:** cockpit, hull, station, planet, stars,
light and shadows of the right eye match X4's own moved camera: 23.5 grey levels between the eyes, 0.9
against X4's camera. What differs:
- The HUD: both eyes got the same picture, so it sat at infinity, behind the console it floats over. User in
  the headset: depth of the scene good, HUD unusable. Fixed, see below.
- A nebula patch seen through the side window and shiny hull parts, up to 14 grey levels. Probably
  reflections, which use the point between the eyes; not proven.

**The HUD has real depth (plan error, item 11 and `noshift`).** X4 draws the cockpit HUD with perspective
cameras that stand in the cockpit and follow the head in metres (read from the running game), but in passes
without depth. The `noshift` variant for those passes is gone: every pass gets the shift, and the matrix test
keeps 2D drawing in place. In the stage 0 recording this reaches seven more vertex shaders: six UI ones, and
one that draws smoke volumes into an R16F target, which were wrong before too.
**Second X4 run, same cockpit:** crosshair, radar, message panel, "Game paused" and target markers match X4's own
camera. One-sided difference of the tiles around the HUD at most 1.2 grey levels (36.8 before). The nebula patch, shiny
hull parts and the cannon barrels still differ a little.
User in the headset: "Ship hud is good". Map and menus not judged yet.

**Too few new images in the headset (found 2026-12-12 in `pair_stats.txt`, fixed, not run in X4 yet).** X4 ran
at 65 to 72 fps on the GPU limit, but of 180 submissions in 2 s about 132 repeated the last image: about 25
new images per second. Each eye had a ring of 3 images. With AFR an eye gets every second X4 frame; with
multiview both eyes get every frame, so a finished image was overwritten before the headset's next tick. A
small simulation shows the same (3 images: nearly none, 6 images: every X4 frame, with up to 3 frames in
flight). Native stereo now uses 6 images per eye. The eye images no longer carry an unused depth image, so
that takes the same memory as before, and AFR takes half.
Check after the next run: `stale_L` in `pair_stats.txt` near 180 minus twice X4's frame rate.

**Third X4 run (2026-12-13), flying, map, menus, a comm call.** User: "very fluid". In stereo flight the
median eye got 90 new images per second, one per headset frame (worst tenth: 65); before the ring fix 25.
Map and menus sat to the right of the mouse: the theater screen shows eye 0, which the shaders had moved half
an eye distance to the left. **Changed (not run in X4 yet):** the left eye is now X4's own camera (eye
positions 0 and d, X4 gets the left eye's pose), so eye 0 is the plain picture: theater, menus, mouse and the
copies into cube faces need no special case. Cost: reflections (`V_cameraposition`) are now exact in the left
eye and one full eye distance off in the right one, instead of half in each.
The comm picture had depth in the headset, "like a 3D movie". **Changed:** a copy of part of a doubled image
(the comm picture, 768x512 out of the main picture; the 512x512 copies) puts the left eye into both layers, so
it is flat like a screen; whole-image copies keep both eyes. GPU test: the copied corner picture.

**Fourth X4 run (2026-12-13):** user: map, menus, mouse, comm call and flight "Looks 👍". `multiview_check.py`
in flight (not paused): right eye against X4's camera 3.3, eyes apart 41.3, noise 1.7: OK. 0 refused modules.

Run: SteamVR on, FreeTrack path set to `build-next`, then
`scripts/observe.ps1 -Target Game -OpenVRBootstrap -CrashWatch -Multiview -BuildDirectory build-next -GameArgs "-skipintro -nocputhrottle"`.

- **Build:** d0 and d1 from the headset, as above.
- **Gate (headset off, synthetic pose):** compare `stereo=2` eye e with AFR eye e at the same
  pose. AFR is the reference renderer.
  - The starfield shifts 0 px.
  - NCC is above 0.9.
  - Per-tile difference, in linear light (invert the tone map), is small and not one-sided.
    This catches the "#57" class of bug.
  - Repeat with ship zoom, to check that sx is read live.
- **Then a headset check (ask first):** depth, scale and comfort, plus `head_sync.py` lag 0.

### Stage 4: UI, present and edge cases (M)

- **Check:** HUD in both eyes with `hud_fixed`, cursor distance, theater menus, F2/F3, map,
  docking, on foot, comm call, loading screens, resolution change (swapchain and substitute
  images recreated), alt-tab.
- **Gate:** no `Submit failed`; headset checklist (ask first).

**Done 2026-12-13 (c834e23).** The user checked every item in the headset: all good. Log of the
last run: 0 `Submit failed`, the swapchain recreated once (resolution change), no refused shaders.
Found and fixed on the way:
- The launcher overwrote `stereo=2` with 0/1: it has a *Native stereo* mode now.
- X4 puts the interaction menu 0.19 m from the eyes (measured eye offset 450 px). `stereo_near`
  (0.5 m) caps the offset of anything nearer; the cursor floats no farther than that, or it
  looked both in front of and behind the menu.
- The interaction menu (`widget_fullscreen`) and the "Game paused" text (`infobar4`) moved
  against the head, 1.5x, like the HUD in issue #19. `hud_fixed` covers them now (`hud_layers`),
  except while a fullscreen menu shows (the main menu layout broke). Measured with synthetic
  turns: menu 1.01x/0.97x, text 0.97x/1.00x of the world's motion.
- Also added on request: `walk_pitch_lock` (on foot the mouse turns sideways only) and Ctrl+F10
  (hold the cursor in the middle of the screen).

### Stage 5: cost and settings (S-M)

**A-B-A runs** with X4 focused, in the cockpit scene used for the comm-camera numbers (77.2 fps
mono). Compare AFR with `stereo=2` on:
- X4 fps;
- fresh images per eye per second (`pair_stats`);
- GPU busy (PresentMon, if the user installs it);
- VRAM.

**Settings sweep with Gate B:** glow, colorcorrection, uiglow, volumetric, chromatic aberration,
distortion, FXAA, MSAA, SSAA, SSAO, SSR, FSR1. Each one that passes is VR-safe and gets its
launcher row relaxed.

**Gate:** numbers recorded in STATUS.md, and a decision on the default. `stereo=2` becomes the
default only if it is better on the 3090 with the Aero and on an 8 GB tester card.

### Stage 6: experimental release (S)

- **Launcher:** a "Stereo mode: AFR / Native (experimental)" option and the check rows.
- **Docs and release:** README, NEXT_RELEASE, a pre-release.
- **Testers:** RSRaven (RTX 2080 8 GB, Quest 3, SteamVR) and MastaFoo (RTX 4090, Quest 3).
- **8.00:** if an 8.00 install is available, run the Stage 0 inventory and Gate B on it.

## Later (not in this plan)

- **DLSS:** a Streamline second viewport, or duplicated NGX calls.
- **Upscalers and screen-space effects:** FSR1/FSR3 compute doubling; SSAO and SSR.
- **Per-eye off-axis projection with a wider X4 field:** removes the black band and uses more
  pixels per eye. It needs UI field scaling and pick fixes.
- **A depth plane for 2D drawing** (menus, target markers), if infinity feels wrong in the headset.
- **Linux:** port `src/multiview.cpp` and `src/spirv_patch.*` into `src/linux/observe_layer.cpp`.
- **AFR cleanup:** retire the AFR eye-at-use path if `stereo=2` wins.

## Risks

- **Silent pool refusal:** X4's allocator leaves oversized images empty with no error. The pool
  rule and the Stage 0 block measurement cover this. At 3840x2160, an RGBA16F target is 66 MB per
  layer, well under the block when doubled.
- **VRAM:** doubling at 4K costs several hundred MB, up to about 1 GB. 8 GB cards may need a
  lower resolution; measure in Stage 5.
- **First-run stutter:** patched modules miss X4's pipeline cache once.
- **Runtime objects and lock order:** see fact 12. The thread-local guard and the existing lock
  rules apply.
- **Version drift:** the multiview code depends on Vulkan objects and shader block names, not on
  X4 code addresses, so a hotfix like 2026-12-03 should not break it. The Stage 0 inventory
  confirms each version.
