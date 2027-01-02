# Conformance testing

The graphics layers Hadron adds, KosmicKrisp (Vulkan on Metal) and Zink (OpenGL on Vulkan), are
checked against the Khronos conformance suites. The suites are the ground truth: a bug found by a
test is found once, with a small reproduction, instead of in a game where it could be anything.

What this covers: Direct3D 12 games (vkd3d-proton runs on KosmicKrisp), Vulkan games, and OpenGL
when it goes through Zink. It does not cover Direct3D 9 (mtld3d) or Direct3D 10 and 11 (DXMT):
those translate straight to Metal and never reach KosmicKrisp. Nothing here says anything about
them; their ground truth would be Wine's Direct3D tests, which have not been run against them.

A pass here does not mean a game works. The suites do not cover optional features an
implementation does not claim, and they say nothing about shader size or compile time (see
findings 23 in [findings.md](findings.md)).

## Running

```
scripts/build-cts.sh            # the suites and deqp-runner, once
scripts/cts.sh gles3            # one suite; results in build/cts-results/<name>/
```

| `scripts/cts.sh` | Suite | Tests | Time (6 jobs, M2 Pro) |
|---|---|---|---|
| `vk`, `vk-full` | Vulkan CTS 1.4.6.2, on KosmicKrisp | 3,247,552 | 2 hours 40 minutes |
| `gles2`, `gles3`, `gles31` | dEQP OpenGL ES, on Zink | 14,371 / 42,804 / 37,653 | 2 / 5 / 10 minutes |
| `gl30` ... `gl33` | Khronos OpenGL, on Zink | 878 / 888 / 5,661 / 9,886 | under 5 minutes each |
| `gles2-khr`, `gles3-khr`, `gles31-khr` | Khronos OpenGL ES, on Zink | 473 / 6,498 / 4,101 | under 2 minutes each |

`results.csv` has one line per test, `failures.csv` everything that did not pass or skip, and each
failing test leaves its log next to them.

A list can hang the GPU, and a GPU that keeps restarting takes the whole Mac down: on 2026-12-14
the memory model list restarted it 840 times in 13 minutes, until macOS panicked
([findings](findings.md) #126). So every run is guarded by `scripts/gpu-tripwire`:

- A run does not start while the tripwire has tripped, or after a GPU restart or hang in the last
  10 minutes (`scripts/gpu-tripwire check` says which).
- The first GPU restart or hang during a run stops it: deqp-runner and its test processes, and
  with `vk-full` every list after it. The run exits with status 75, its `gpu-tripwire.log` says
  what was seen, and the tripwire stays tripped until a person has read why and run
  `scripts/gpu-tripwire clear` at a terminal. An agent never clears it.
- The lists in `scripts/cts-skip.txt` hung the GPU and are left out (`vk-default/memory-model.txt`
  for now). `--include-skipped` runs one anyway, to test its fix, with the owner of the Mac told
  first.
- The memory model list runs with one test process, whatever `--jobs` says.
- A lost device's reason is not in the logs: KosmicKrisp logs it only in a debug build of Mesa
  (`-Ddebug=true`).

Rules that keep the results worth something:

- The suite source is never edited. `scripts/build-cts.sh` refuses a modified checkout.
- A driver change is tested before it is installed: `VK_DRIVER_FILES=<icd.json> scripts/cts.sh ...`
  runs the suite on another KosmicKrisp build, for instance an ICD file whose `library_path`
  points into `build/mesa`. Installing over a driver that a run is using mixes two drivers in one
  result.
- A failure that comes and goes is not written off as flaky. Run it with `MESA_SHADER_CACHE_DIR`
  set to an empty directory, and with `MESA_SHADER_CACHE_DISABLE=true`: the one unstable group so
  far was a cache key collision (0036 below).
- The Vulkan validation layer (`brew install vulkan-validationlayers`,
  `ZINK_DEBUG=validation VK_LAYER_PATH=/opt/homebrew/share/vulkan/explicit_layer.d`) tells whether
  Zink or the driver is at fault when Metal rejects something.

## Results

OpenGL and OpenGL ES on Zink on KosmicKrisp, 2026-10-02. "First" is the first full run, "now" is
with the first eight fixes below (0031-0038). Skips are tests for features the implementation does not claim.

| Suite | Tests | First: fail / crash | Now: pass | Now: fail / crash | Skipped |
|---|---|---|---|---|---|
| OpenGL ES 2 (dEQP) | 14,371 | 4 / 0 | 14,310 | 2 / 0 | 57 |
| OpenGL ES 3 (dEQP) | 42,804 | 350 / 19 | 42,459 | 16 / 19 | 305 |
| OpenGL ES 3.1 (dEQP) | 37,653 | 2,551 / 39 | 34,265 | 135 / 41 | 3,198 |
| OpenGL ES 2 (Khronos) | 473 | 3 / 324 | 468 | 0 / 0 | 5 |
| OpenGL ES 3 (Khronos) | 6,498 | 10 / 9 | 6,476 | 0 / 0 | 22 |
| OpenGL ES 3.1 (Khronos) | 4,101 | 20 / 0 | 3,938 | 16 / 0 | 146 |
| OpenGL 3.0 | 878 | 10 / 2 | 859 | 3 / 1 | 15 |
| OpenGL 3.1 | 888 | 10 / 0 | 864 | 3 / 0 | 21 |
| OpenGL 3.2 | 5,661 | 215 / 2 | 5,638 | 4 / 1 | 18 |
| OpenGL 3.3 | 9,886 | 218 / 10 | 9,577 | 7 / 1 | 299 |

Two more tests in ES 2 and five in ES 3 pass with a warning (line interpolation). The first ES 3
run also lost 498 tests to a mistake in the harness (a test named twice in the lists), so its
numbers are from the second run, which already had four of the fixes. In ES 3.1, 13 tests fail
once and pass when run again, different ones each run and mostly `copy_image`; that is counted
as open, not as passing (see below).

Again on 2026-10-03, with the fixes through 0063: OpenGL ES 3.1 (dEQP), 37,653 tests: 35,076
pass, 2 fail (the depth-compare border colours, fixed since by 0070), no crash, no test that needed a second try, 2,575
skipped. OpenGL 4.6 (Khronos), 19,714 tests: 15,296 pass, 6 fail (open item 3, and five fixed since and checked on their own: the 16-bit depth clear by 0064, the two geometry shader side effect tests by 0066, cube map array sampling by 0069, the LOD bias test by 0073), 3 that
passed on a second try, 1 warning, 4,408 skipped. Results in `build/cts-results/gles31-r9` and
`gl46-r9`.

Vulkan on KosmicKrisp, full must-pass list, 2026-10-02 (2 hours 40 minutes at 6 jobs, with all
the fixes below): 3,247,552 tests, 647,905 pass, 2,599,079 skipped, 348 fail, 109 crash, 1 timeout,
6 warnings, and 104 that failed once and passed on a second try. Results in
`build/cts-results/vk-full`; `scripts/cts.sh vk-full` reruns it list by list.

Again on 2026-10-03, with the fixes through 0060 (`build/cts-results/vk-full-r3`): 668,336 pass,
2,578,816 skipped, 136 fail, 109 crash, 1 timeout, 6 warnings, 148 that passed on a second try.
Of those, 111 failures are the sparse format properties (open item 1), 101 crashes are the memory
model tests under load (open item 2), and 6 crashes are `dgc.ext` tests that build graphics
pipeline libraries without asking for `VK_EXT_graphics_pipeline_library`, which the driver does
not offer (a test bug: their support check omits it, and the driver dereferences the state the
library leaves out). Every other failure, crash and the timeout passes on the driver with 0061 to
the latest fix, run again on their own.

Again on 2026-10-04 (`build/cts-results/vk-full-r4`; the lists up to `memory` on the driver with
0067, the rest from `memory-model` on with 0071): 668,582 pass, 2,578,816 skipped, 111 fail,
14 crash, 6 warnings, 23 that passed on a second try. The 111 failures are the sparse format
properties (open item 1). The crashes are the 6 `dgc.ext` tests described above and 8 memory model
tests that Metal's time limit ended with six test processes on the GPU (open item 2; the list
passes in full with one). Of the second tries 16 are memory model tests under the same load; the
other 7 (5 sampler tests, a blit, a descriptor test) pass three times out of three on their own.

| Group | Count | What it is |
|---|---|---|
| `api.info.image_format_properties` | 173 fail | Sparse binding was limited to 2D single-sample colour images, while the driver reports `sparseBinding`, which requires it for every image type and sample count a format supports. Fixed by 0042 except for 3D (open item 1): 57 remain. |
| `texture.swizzle`, `texture.compressed` | 134 fail | A Metal bug: in a sparse texture of a block-compressed format, blit copies address the mip tail levels differently from the sampler. Sampled data differs from what was copied in for 265 of 1,225 sizes from 4x4 to 140x140 (BC1 and BC7; `tools/metal-probes/sparse-bc-sampler.m`), and for 39 of them (43 for BC7) copies place one level on another level's blocks (`sparse-bc-tail.m`; a 51x65 BC1 texture loses a level-0 block to level 3). It happens with the older `MTLHeapTypeSparse` textures too. Uncompressed formats are clean (0 of 1,225 sizes through the sampler, 0 of 2,209 through copies), and so are non-sparse textures. Checked by an independent review of the probes. 0044 keeps compressed formats out of sparse images: these tests are now unsupported, 54 `image_format_properties` tests for compressed formats fail instead, and 1,486 sparse tests on compressed formats that passed are skipped. |
| `memory_model.message_passing`, `write_after_read` | 79 crash, most of the 104 retries | Lost devices, first put down to Metal ending the command buffer with a timeout. Wrong for most of them: with the driver's reason printed, the crashes that also happen with one test process are the driver's own 64-bit atomic lock giving up (fixed by 0071). What is left with six test processes is Metal's time limit, which also hits tests without 64-bit atomics; open item 2. |
| `glsl.440.linkage.varying.component.frag_out` | 22 crash | `nir_lower_blend` expects one store per colour output; outputs written per component broke it. Fixed by 0043. |
| `spirv_assembly...opfma.fp32...denorm_preserve` | 16 fail | The emulated `fma` for denormal operands rounded twice. Fixed by 0039. |
| `clipping.user_defined` through tessellation and geometry | 10 fail | The evaluation shader's compute pass computed wrong positions and colours for some vertices when a geometry shader followed: a Metal bug in indirect thread dispatch. Fixed by 0068. |
| `dgc.ext` | 6 crash (SIGSEGV) | Device-generated commands, an experimental feature. |
| Stencil: `multisample.std_sample_locations...stencil`, `depth_stencil_write_conditions...d32sf_s8ui`, `transient_attachment_bit.stencil_load_store_op_test_local_bit` | 10 fail | Stencil kept across render passes or written with discards, on the combined depth/stencil format. Fixed by 0061. |
| `glsl.builtin.precision.atan2.highp` | 4 fail | `atan(y, x)` with `x` far larger than `y` returns 0 where a tiny value is expected. Fixed by 0062. |
| `spirv_assembly...float16...tessc` | 2 crash | 16-bit floats in a tessellation control shader. |
| `tessellation.geometry_interaction.limits.output_required_max_geometry` | 1 timeout | Passes with 0068. |

The skipped tests are features the driver does not report: shader objects and graphics pipeline
libraries, ray tracing, variable rate shading, mesh shaders, the primitives generated query,
custom border colours (off by default), several formats, and many things that do not
apply on a Mac (other platforms' memory sharing, separate queue families, video).

## Bugs found and fixed

All are Mesa patches in `patches/mesa`, numbered as in the queue since it moved to Mesa main on
2026-11-23; findings #74 maps the old numbers to the new. Two rows are fixes that upstream has
made its own since, marked "upstream": they left the queue with that move.

| Patch | Bug | Tests it fixed |
|---|---|---|
| 0031 | KosmicKrisp converted the value a fragment shader writes when its type differs from the render target's (float written to an integer target became `uint(value)`). Vulkan leaves this undefined, hardware drivers keep the bits, and Zink's copy shaders depend on that: every upload, read back or copy between a signed and an unsigned integer format gave zeros. | 204 per OpenGL 3.2+ run (`packed_pixels`), 2,417 in ES 3.1 (`copy_image`) |
| 0032 | Reading `gl_ClipDistance` or `gl_CullDistance` as a whole array in a later stage asserted: only writes were split into scalars before the pass that requires it. | 1 to 9 crashes per run |
| 0033 | A 3D image gets a 2D array twin for 2D views. With depth larger than width and height, the twin was asked for more mip levels than a 2D texture of that size can have, and Metal aborted. | 324 crashes (`texture_3d`), 5 failures |
| 0034 | Zink told the Vulkan driver that infinities and NaNs never occur in any OpenGL shader. Drivers for hardware ignore the hint; KosmicKrisp turns it into Metal fast math, where `isinf(1e2048)` is false. OpenGL ES 3 requires infinities to work. | `number_parsing` (2); the `aggressive_optimizations` cosine tests (6) pass with it as well |
| 0035 | Draws that had to be unrolled into an index list for another reason (8-bit indices, a restart index Metal does not have) also had their vertices reordered for the OpenGL provoking vertex, even when no input is flat shaded. Reordered lines start from the other end and no longer match the same lines drawn without indices. | `primitive_restart` (72), `buffer.map` and `buffer.write` index arrays (36) |
| 0036 | The shader cache key had "is a point list" but not "lines or triangles", while the transform feedback stage is compiled for one of the two. A program that captured lines and then triangles got the lines variant back from the cache, in the same process or from disk on the next launch. | half of `transform_feedback` (about 250), unstable from run to run |
| 0037 | Render targets whose channels are stored in another order in Metal (RGBA4 and the other 16-bit formats) swizzle the fragment output. A shader writing fewer than four components was swizzled from components it does not have. | `fragment_out` (20) |
| 0038 | `vkCmdDrawIndirectByteCountEXT` was not implemented (`transformFeedbackDraw` was false), so `glDrawTransformFeedback` drew nothing. A small kernel now turns the captured byte count into an indirect draw. | `transform_feedback.draw_xfb_*` (3 per desktop run); 30 Vulkan suite tests that were skipped now run and pass |
| 0039 | The emulated `fma` used when an operand is denormal multiplied and added with two roundings; an FMA rounds once. Found by the review of #13 and by the Vulkan suite. | 16 `opfma` tests |
| 0040 | Switching a shader class to locked 64-bit atomics waited only for re-recorded command buffers, not ordinary ones, and let new submissions in meanwhile, so native and locked atomics could run at once. Device teardown also freed its buffers before waiting for the GPU. Both now wait for all queue work. | Found by review; the teardown order by the Vulkan suite once completion callbacks read device memory |
| 0041 | 64-bit atomic loads and stores on shared memory and images were not serialised with the locked read-modify-write operations; image locks hashed an undefined coordinate for 1D images; a lock timeout entered the critical section without the lock. A timeout now loses the device instead of corrupting memory. | Found by the review of #13 |
| 0042 | Sparse binding on 1D, multisampled and depth/stencil images (see the table above). | 173 `image_format_properties` tests minus the 57 3D ones |
| 0043 | Colour outputs written per component are gathered into one store before blend lowering. | 22 crashes |
| 0044 | Block-compressed formats no longer take part in sparse images, because of the Metal mip tail bug above. Direct3D 12 games that use tiled BC textures see them reported as unsupported; a workaround would have to avoid Metal's tail layout for those formats. | 134 texture tests: unsupported instead of wrong |
| 0045 | Zink, when the driver has no `VK_EXT_primitives_generated_query`, emulates `GL_PRIMITIVES_GENERATED` with two Vulkan queries per GL query. Copying their results counted each start of the GL query once per Vulkan query, so after the first restart the later starts were never copied and their primitives were lost. The overflow predicate over four streams had the same fault. | `transform_feedback2_states` (3 primitives instead of 5) |
| 0046 | The same emulation restarts its queries when transform feedback or a geometry shader is switched on or off between draws, and did that inside a render pass even for queries begun outside it, which Vulkan forbids (an assertion in Zink). It now ends the render pass first when such a query is active, and a query start without draws takes the new state without a restart. | `transform_feedback2_states` (crash) |
| 0047 | Texel buffers in the three-component 32-bit formats (`R32G32B32_SFLOAT`, `_UINT`, `_SINT`). Metal has no such texture format, so the shader reads the three words from the buffer's address, with bounds checks. This is what Zink needed for `ARB_texture_buffer_object_rgb32`, the last requirement for OpenGL 4.0: Zink now reports OpenGL 4.6 core and compatibility instead of 3.3. | the OpenGL 4.x suites run at all |
| 0048 | Zink counts a line loop's vertices twice (it draws it as lines) and halves the count when it reads a query back, but not when it writes the result into a buffer object (`GL_QUERY_BUFFER`). | `pipeline_statistics_query` vertices with line loops |
| 0049 | Pipeline statistics counted a primitive restart index as a vertex and computed primitives as if the indices had no restarts. With restart enabled and a statistics query active, a kernel now walks the index buffer and counts each run between restarts. | `pipeline_statistics_query` primitives and vertices with restart (832 mismatches) |
| 0050 | Varyings that share a location with different types or interpolation (a `float` in `.xy` and a flat `uint` in `.z`, which Vulkan allows and Zink and vkd3d-proton emit) became one Metal struct member per location, with the type and interpolation of whichever store came last. Every user varying is now one member per component, each with its own type and interpolation, in the vertex output and the fragment input alike, so the two stages agree without seeing each other. Metal interpolates a scalar member to the same bits as a vector component (`tools/metal-probes/varyings.m`), and its limit is in components, not members, so nothing is lost. Outputs that go to memory (a vertex shader before tessellation or a geometry shader, an evaluation shader before a geometry shader) keep their stores. | OpenGL 4.6 `draw_elements_base_vertex` (5 crashes), ES 3.1 `tessellation.user_defined_io` (36 crashes and 27 failures down to 9 failures) |
| 0051 | The geometry shader emulation asserted when one output location had components of different types. It now keeps such a location as raw 32-bit words and forwards each component with its own type. | the same crashes, through a geometry shader |
| 0052 | The driver reported 128 fragment input components. Metal's documented limit is 124 user components (built-ins do not count); a fragment shader with 127 or more makes Metal's compiler service abort instead of reporting the limit. It reports 124 now. Vertex, evaluation and geometry outputs stay at 128: Vulkan counts `gl_Position` in those. | `pipeline.*.max_varyings`: 3 tests that were skipped now run and pass |
| 0053 | A 2D view of a 3D image (for rendering into one slice) was served by a 2D array texture aliasing the 3D texture's memory. Rendering now goes to the 3D texture itself, with the slice as Metal's depth plane, so it does not depend on Metal laying out both alike. | OpenGL 4.6 `copy_image` into 3D textures (45, all packed 32-bit formats, which Zink converts by drawing) |
| 0054 | Image copies that change format go through a buffer. Between a 3D image and a layered one they passed the 3D texture an array slice index and sized the buffer without the depth. Found by reading the code: no test in the suites reaches this path with more than one slice. | none (the 16,868 cross-format 3D copy tests pass before and after) |
| 0055 | Zink exposed `ARB_sparse_texture` when the driver had sparse 2D images only, but the extension includes 3D textures. It now requires sparse 3D images too, and `ARB_sparse_texture2` and `_clamp` require the base extension. | 120 `sparse_texture_tests` per OpenGL 4.3+ suite: unsupported instead of failing |
| 0056 | Custom border colours mixed all five components of a sparse sample, the residency code included, which the Metal emitter cannot express. | 144 Vulkan `texture_functions...clamp_to_border.sparse_*` crashes once 0057 was on |
| 0057 | `VK_EXT_custom_border_color` is on by default (it was behind `MESA_KK_EXPERIMENTAL=custom_border`). The emulation costs one branch per sample, and a second sample only for samplers that have a custom colour. | 100 of 102 ES 3.1 `texture.border_clamp`, OpenGL 4.6 `texture_border_clamp` (11), ES 3.1 Khronos (11) |
| 0058 | Dead code left after leaving SSA reached the Metal emitter, whose type inference had no type for it (`UNTYPED!` in the source). | ES 3.1 `shaders.builtin_constants.core.max_compute_work_group_{count,size}` (2 crashes) |
| 0059 | OpenGL's last-vertex provoking convention rotated the vertices of every primitive when the fragment shader had flat inputs, so a program with flat inputs rasterized to slightly different depth than one without (`shaders.invariance.*.loop_2`, speckles in a depth pre-pass with `GL_EQUAL`). Such draws are now unrolled without reordering, and the vertex shader runs a second time for the provoking vertex of its primitive, keeping only the flat outputs. Only draws with flat inputs under the last-vertex convention pay for it, as before. | `shaders.invariance` (2 per ES suite) |
| 0060 | `mipmapPrecisionBits` was 8; Apple GPUs blend mip levels with 6-bit weights (`tools/metal-probes/filter-precision.m`). | none: reporting what the hardware does |
| 0061 | A depth/stencil image whose depth view needs a format change (the stencil plane of `D32_SFLOAT_S8_UINT` is viewed as `X32_S8`) was rendered through a separate view texture. Attachments now always render into the image's own texture, so stencil written in one render pass is there in the next. | `transient_attachment_bit.stencil_load_store_op_test_local_bit` and the other stencil tests in the table above |
| 0062 | NIR's `atan2` builds `y/x` as a scaled reciprocal so huge operands do not overflow. Fast math reassociated the scaling away and the quotient underflowed to 0 for `x` far larger than `y`. The two operations are now marked exact. | `glsl.builtin.precision.atan2.highp` (4); all 544 builtin precision tests pass |
| 0063 | Zink gives stages where the Vulkan driver has no subgroup operations (on KosmicKrisp: vertex, tessellation and geometry) subgroups of one invocation, but lowered only the size, votes and masks; `ballotARB`, `readInvocationARB`, `readFirstInvocationARB`, shuffles, reductions and `gl_SubGroupInvocationARB` stayed real SIMD operations in a stage Vulkan does not allow them in, disagreeing with the size of 1 the shader saw. All of them are now lowered for one invocation. | `shader_ballot_tests` (3 per OpenGL 4.3+ suite) |
| 0064 | Metal truncates a 16-bit depth clear value (undocumented; Vulkan and OpenGL allow either neighbour and prefer the nearest) (`tools/metal-probes/depth16-clear.m`: 1/65535 stores 0, and half of all values store one less). The OpenGL suite expects the nearest value; the driver now clears to the rounded value plus a quarter step, which Metal stores exactly. | OpenGL 4.6 `clear_tex_image` on a 16-bit depth texture |
| 0065 | Custom border colours were not applied to depth comparison samplers: the texture was sampled with the clamp-to-1 border. A comparison against a border texel can only come out as it would against depth 0 or depth 1, so the shader samples with both borders and takes the one whose comparison with the reference agrees with the comparison against the custom border depth (clamped to [0, 1]); the sampler's compare op now reaches the shader in the descriptor. This is exact for every compare op except EQUAL and NOT_EQUAL with a reference exactly equal to a border depth other than 0 or 1. | ES 3.1 `texture.border_clamp.depth_compare_mode` gathers with borders outside [0, 1] |
| 0066 | The geometry shader emulation ran a shader with side effects more than once: the count pass and the rasterization vertex shader, which runs the whole shader again for each output vertex to pick that vertex's outputs, kept every store and atomic. A geometry shader that writes memory now runs once, in the main compute pass, with all its side effects; that pass writes every emitted vertex (and its place in the strip, for transform feedback) to a buffer, and also writes the counts the count pass would have, and the rasterization shader reads its vertex back instead of running the shader. The prefix sum and transform feedback setup move after the main pass. Shaders without side effects keep the old path. | `shader_atomic_counters.basic-usage-gs`, `geometry_shader.api.max_shader_storage_blocks` (OpenGL 4.6); the Vulkan geometry, tessellation, clipping, transform feedback and query lists (25,103 tests) and the OpenGL 4.6 (579) and ES 3.1 (1,873) geometry and tessellation groups pass in full |
| 0067 | Zink lowered mediump to 16-bit floats in every stage. A mediump `inverse(mat3)` in a vertex shader then overflowed half precision at the vertices where the matrix is close to singular, which fragment shaders never sample exactly. Mediump stays 32-bit outside fragment shaders now, which the specification allows and which keeps vertex results within range. | `shaders.matrix.inverse.dynamic.{lowp,mediump}_mat3_float_vertex` (ES 3); all 18 matrix inverse tests pass |
| 0068 | A Metal bug (`tools/metal-probes/indirect-threads.m`): a compute pipeline built with `maxTotalThreadsPerThreadgroup` and dispatched with `dispatchThreadsWithIndirectBuffer` computes wrong values in most threads once the kernel holds enough values live, while the same dispatch made directly is right. The emulation passes whose thread counts come from the GPU (vertex or evaluation shader before a geometry shader, the geometry shader's count and main passes, the stages before tessellation in indirect draws) were dispatched that way. They are now dispatched as indirect threadgroups (`dispatchThreadgroupsWithIndirectBuffer`, right in every case `indirect-threads.m` tried) with a bounds check at the start of each pass, so they keep their 64-thread (or patch-sized) limit and the buggy call is not used at all. The setup kernels write the threadgroup counts next to the thread counts. Found as zero positions from the evaluation shader before a geometry shader in `clipping.user_defined.*.vert_tess_geom`. A first fix, which built the passes at Metal's default thread limit, was undone by this one and left the queue on 2026-11-23. Upstream's own workaround for M1 and M2 (`KK_WORKAROUND_19`) does not cover the tessellation passes of indirect draws (findings #74). | `clipping.user_defined.*.vert_tess_geom` (10), ES 3.1 `per_patch_block_array` (9) and `tessellation_geometry_interaction` passthrough and limits (4), OpenGL 4.6 `gpu_shader_fp64.fp64.varyings` and `.max_uniform_components` (which also never finished) and `geometry_shader.primitive_counter.*_to_points_rp` (3), Vulkan `tessellation.geometry_interaction.limits.output_required_max_geometry` (timeout). The Vulkan tessellation, geometry, clipping and transform feedback lists pass in full (6,955 tests). The 2026-11-23 build without this patch, with upstream's workaround only, draws 676 of 1,024 patches wrong in an indirect tessellation draw whose vertex and control shaders hold 64 floats live (`tests/mac/gl-tess-indirect.sh`, findings #74); with it, none. |
| 0069 | Zink emulates non-seamless cube maps (OpenGL's default outside ES; Metal only filters across faces) by binding a 2D array view of the cube texture and compiling the shader to sample it as one, guided by a mask of which bound textures are cubes. Binding a stage's textures cleared that mask for every slot first, and a slot whose texture had not changed was skipped before its bit was set again. When the same cube map array was bound again, the mask lost it: the shader was compiled for a cube array, while the slot still held the 2D array view. Metal then read level 0 at every level. Slots unbound at the end of the range also kept their bit; both are fixed. This was open item 4, which looked like a problem of stages that run as Metal compute kernels: those were the stages where the test bound the same texture again. | OpenGL 4.6 `texture_cube_map_array.sampling` (416 of 720 cases); all 47 OpenGL 4.6 and 6,386 ES 3.1 cube map tests pass |
| 0070 | Replaces 0065's choice between the two borders, which could not give the right answer when neither depth 0 nor depth 1 compares like the custom border depth: a reference of 1.25 against an infinite border on a 32-bit float depth texture passes `LESS`, and Metal's 0 and 1 borders both fail it. 0065 also clamped every border depth to [0, 1], which OpenGL and Vulkan do only for fixed-point depth formats. The shader now samples with the clamp-to-1 border, then twice more with a reference that separates depth 0 from depth 1 (0.5, or 1 for `EQUAL` and `NOT_EQUAL`), once with each border: the difference is how much the border texels weigh in the result (0 or 1 per gathered texel). It adds that weight times the difference between the comparison against the custom border and against 1. This is exact for every compare op. The image view's descriptor now says whether its depth is fixed point: there the border and the reference are clamped to [0, 1], as Metal clamps the reference itself (`tools/metal-probes/depth-compare-range.m`). Metal does not clamp 32-bit float depth texels or references, so `VK_EXT_depth_range_unrestricted` needs nothing more here. Only depth comparison samplers with a custom border colour take the extra samples. | ES 3.1 `texture.border_clamp.depth_compare_mode.depth32f_stencil8.gather_size_*` (the last 2 ES 3.1 failures); all 618 ES 3.1, 32 OpenGL 4.6 and 30 ES 3.1 Khronos border clamp tests pass, and the 39,434 Vulkan sampler border and shadow tests that passed before still do |
| 0071 | The lock behind the emulated 64-bit atomics (every operation but `min` and `max`, which Metal has) let the lanes of a SIMD group take turns, since lanes run in lockstep and a lane holding the lock cannot go on while another lane of its group still spins. That structure does not hold up: the kernel the driver emitted stalls for a second per dispatch, with threads giving up on a free lock table, once it is dispatched three or more times in one command buffer with a Metal 4 barrier after each, which is what the memory model tests do (`tools/metal-probes/turn-lock-stall.m` runs that kernel without the driver). One or two dispatches, or no barriers, are fine; so is the same kernel after any small change that does not alter what it does, and a kernel where all lanes spin at once stalls the same way with a single dispatch. Why the turns fail there is not established: no Metal bug is claimed. The lock no longer depends on turns: every stage now uses the state machine the stages without SIMD-group built-ins already had, in which a lane that gets the lock runs its locked section inside the same loop, so it never waits for its group. The spin limit, a safety net for a lock left held by a killed command buffer, goes from about 1 to about 8 seconds, above the pauses a holder sees when test processes share the GPU. How often it failed depended on the machine: a few tests per run of the list with the display on, every 64-bit read-modify-write test with it off. | Memory model list with one test process: 3,896 pass, no crash, no retry (2 crashes and 2 retries before, and every 64-bit read-modify-write test with the display off). 640 other atomic tests, 2,728 image atomic tests and `tools/atomic64-test` pass. With six processes 16 crashes instead of 101: all of them Metal's time limit |
| 0072 | Waiting for a fence or semaphore blocked on a Metal shared event with no way out. When Metal ends a command buffer with an error, the event behind a later signal may never fire, and `vkWaitForFences` with no timeout hung instead of reporting the lost device (seen as a test process idle for minutes after `MTL4CommandQueueErrorTimeout`). The wait now sleeps in slices of 100 ms and returns `VK_ERROR_DEVICE_LOST` once the device is lost. | The reproduction (a kernel Metal ends for running too long, then an infinite wait) returns `VK_ERROR_DEVICE_LOST` in seconds; 31,869 synchronization and fence tests pass |
| 0073 | The sampler's LOD bias reached the shader as a 16-bit float and was added to the shader's bias or LOD in 16 bits. Between 8 and 16 a 16-bit float resolves 1/128, so a sampler bias of -10.277 and a shader bias of 12.874 added up to 2.586 instead of 2.598: one step of the mip blend weight. The bias is now a 32-bit float in the descriptor and the sum is taken in 32 bits (an option of the shared lowering; its default stays 16-bit). This was listed as a limit of Apple's 6-bit mip weights; that was wrong. Metal truncates the LOD fraction to 64ths and gives a passing result for the LOD the test asks for, in compute, vertex and fragment functions alike (`tools/metal-probes/mip-weight-vertex.m`, `mip-weight-bias.m`). | OpenGL 4.6 `texture_lod_bias.texture_lod_bias_all` (its fragment shader half; the log labels it "vertex shader"). 20,941 Vulkan LOD, mipmap and bias tests, 100 in OpenGL 4.6, 268 in ES 3.1 and 1,125 in ES 3 pass |
| 0074 | macOS has no `pthread_barrier`, so Mesa builds one from a mutex and a condition variable. That version told every thread it was the "serial" one, where the real one tells exactly one. `util_queue_finish` destroys its barrier in the serial thread, so on macOS the last thread to arrive destroyed the mutex and condition variable while the others were still waking up inside them, and one of them could block for good: a test process sat idle at exit in Zink's screen teardown for an hour (seen once, with the machine under load; an OpenGL program would hang when it quits). The barrier now returns true to the last thread only, and only after the others have left it. | A stress test of the barrier alone: the old version hangs within a minute, the new one passes 200,000 reuse rounds and 20,000 barriers destroyed by their serial thread |
| upstream | Zink submits a finished batch from a separate thread, and a read of a buffer waits for the batch that last wrote it. Two races between the two, both seen in `shader_atomic_counter_ops`, which reads a buffer straight after `glFlush`. The reader checked the batch's "not submitted yet" flag and then waited on a condition variable without looking again, so when the submit thread finished in between, the wake-up was already gone and the read waited for good (25 of 300 runs of those four tests; a program doing this would freeze). And the check for "does this buffer have a pending use" read the batch's id and then the flag while the submit thread wrote both: the old id with the new flag reads as "no use", and the read returned without waiting (6 of 300 runs: the first buffer still held its input, the second, read microseconds later, was complete, and reading the first again gave the right value). The flag is now cleared under the batch's mutex and the reader waits on it as a predicate; the flag is read before the id, with an ordered load. The wrong-value race is established from the compiled code, the captured values and the comparison below, not reproduced by injection. Upstream fixed both races the same way in merge request 45147 (`aa6740cae14`, `5c3c8e94c0c`), which replaced this patch (then 0083). | 0 of 200 runs fail, beside 31 of 300 for the build before it, run at the same time. A delay injected between the reader's check and its wait hung 2 of 2 runs before and 0 of 3 after. `gl46-r12` has no retried test |
| 0076 | The driver reported no depth bounds test below Apple GPU family 10, where Metal has none; DOOM (2016) needs it. It is emulated now: the render pass is ended before a draw with the test on so that the depth is in memory, and a variant of the fragment shader reads each sample's depth and drops the samples outside the bounds (a draw that writes depth reads a copy). The variant is built on first use, as the statistics one was, which 0076 generalises: in every shader it would turn off hidden surface removal for every Zink pipeline. Details and what is left out in findings #57. | 3,821 depth bounds tests pass where 1,844 did, 0 fail; `tests/mac/vk-depth-bounds-msaa.sh` for multisampled images, which the CTS does not test |
| 0077 | A buffer descriptor whose range runs past the end of its buffer, which is invalid but which DOOM (2016) writes, aborted on an assertion in Mesa's shared code; without the assertion its reads would have gone past the buffer into other memory. The range of a buffer descriptor and of a transform feedback buffer is clamped to the buffer now, so such reads are out of bounds like any other. Findings #58. | 52,804 robustness, uniform buffer, transform feedback and descriptor tests pass (one in three of those lists), 0 fail; `tests/mac/vk-ubo-range-past-end.sh` for the invalid range, which the CTS does not test |
| upstream | Upstream's fix (bb172922a46): a texture Metal fails to create returns `VK_ERROR_OUT_OF_DEVICE_MEMORY` instead of crashing on a null texture. Carried as 0087 until the pin moved past it. | taken as is from Mesa main |
| 0078 | Depth bounds that cover [0, 1] cannot reject a sample when depth is limited to [0, 1], so 0076's emulation is skipped for them: DOOM (2016) made a copy of its depth attachment for each such draw and grew to 30 GB (findings #62). | 26,830 depth bounds cases: 1,986 pass, the rest not supported, unchanged case for case; `tests/mac/vk-depth-bounds-memory.sh` for the memory, `tests/mac/vk-depth-bounds-msaa.sh` passes |
| 0079 | The Metal emitter typed each load and store of device memory after the value: a `float` stored through a `device float*` and read back through a `device uint*`. Metal's compiler follows C++'s aliasing rules and assumes accesses of different types never overlap, so it moved such a load before the store or reused an older value (checked with `xcrun metal -O2 -S -emit-llvm`: the load is gone, and comes back with `-fno-strict-aliasing`). Global loads and stores are now always unsigned integers of their size, as shared and scratch memory already were, and the value is bitcast. Seen once upstream scalarized the tessellation control shader's outputs (`26e66124a0b`): Zink packs varyings into components of `gl_Position`, and the scalar read-modify-write of those components came out typed `float` and `uint` in turns. | ES 3.1 `tessellation.user_defined_io.per_vertex_block` (18); the ES 3.1 tessellation and geometry groups (655 pass), OpenGL 4.6 `tessellation_shader` and `geometry_shader` (278 pass) and the Vulkan geometry, tessellation, clipping and transform feedback lists (1,885 pass) pass in full |
| 0088 | Upstream's barrier rework (`2768560fc3f`) stopped putting a full barrier at the end of each encoder and around each internal kernel; the statistics, transform feedback, device generated commands and geometry shader code of the queue had relied on them. Each now orders what its kernels read and write, and the stage map knows the transform feedback and command preprocess stages. Findings #103. | Found by comparing 216,730 Vulkan tests with the driver before the move: the statistics list crashed throughout, 1,200 transform feedback tests asserted, about 130 device generated commands tests and 8 transform feedback query tests failed. With 0088, 50,281 pass and the old driver's results are matched but for one test |
| 0089 | Timestamps were resolved from the counter heap one by one at the end of every encoder; Metal's driver encodes each `resolveCounterHeap` as a pass and the command buffer object keeps that pass's memory, which grew Subnautica 2 by 2 GB. They are now resolved when the command buffer ends or a query command needs them, consecutive entries with one call. Findings #104. | `dEQP-VK.query_pool.*` and `dEQP-VK.pipeline.monolithic.timestamp.*`, 18,532 cases: 18,384 pass and 148 skip, the same as without it |
| 0090 | Every timestamp query pool had Metal counter heaps of its own, and Metal lets a process create 32, so the 33rd timestamp pool (vkd3d-proton makes one per D3D12 timestamp query heap) failed with `VK_ERROR_OUT_OF_DEVICE_MEMORY`. The pools now share heaps kept on the device, in chunks of 64 entries. Findings #105. | `dEQP-VK.query_pool.*` and `dEQP-VK.pipeline.*.timestamp.*`, 19,204 cases: 18,384 pass and 820 skip, the same as without it; `tests/mac/vk-many-timestamp-pools.c` (100 pools of 70 queries), which the CTS does not test: failed at pool 33, passes |
| 0091 | Compute timestamps were written with relaxed granularity, with which Metal fills only the first four entries written in an encoder and leaves the rest 0, so a command buffer that writes timestamps between dispatches read 0 for every query after the fourth. They are written with precise granularity now. Findings #105. | The same 19,204 cases, the same results; `tests/mac/vk-many-timestamp-pools.c` read 0 for 6,996 of 7,000 queries, now for none |
| 0092 | Timestamps written inside a render pass were taken in the render encoder, where Metal records at most four, with one value for the pass, and none with no draw before them, so some read 0 or went backwards. They now all resolve from one command-buffer timestamp taken right after the encoder. Findings #105. | The same 19,204 cases, the same results; `tests/mac/vk-render-timestamps.c` (108 timestamps in four render passes), which the CTS does not test: failed with two zeros and nine decreases, passes |
| 0093 | A copy of only the depth or only the stencil aspect between two images of the same depth/stencil format went to Metal's texture to texture copy, which copies every plane, so it overwrote the other aspect. Single-sampled ones now go through a buffer with the blit option for that aspect. Findings #108. | vkd3d-proton's `test_copy_subresource_depth_stencil_batch` (11 failures); the 4,104 CTS copy and blit cases on depth/stencil formats do not look at the other aspect and give the same results |
| 0094 | NIR remapped the local invocation ID for quad derivatives in compute shaders, but a backend that reads the global invocation ID from the hardware kept the unshuffled layout, so shaders addressing data by global ID paired the wrong threads in quad operations and derivatives. The global ID is now built from the shuffled local ID. Findings #110. | vkd3d-proton's `test_shader_sm66_quad_op_semantics` and `test_shader_sm66_compute_derivatives` (256 failures each); the 1,042 CTS compute derivative and quad cases give the same results |
| 0095 | A texel buffer view at the advertised maximum, at an offset that was not 16-byte aligned, asked Metal for a texture one texel wider than it makes, and Metal aborted the process. The maximum now leaves room for the alignment lead, and a view past it keeps what fits instead of aborting. Findings #111. | vkd3d-proton's `test_large_buffer_descriptors` (aborted, now passes) and `test_large_texel_buffer_view` (aborted, now fails only past Metal's width); the CTS's 22,999 texel buffer and buffer view cases give the same results |
| 0096 | The null descriptor check put a sparse access in an if and merged its five-component result (value and residency code) in one phi, which MSL cannot express: the compiler asserted, or without assertions the shader failed to compile. The value and the code are now merged apart. Findings #112. | vkd3d-proton's `test_sparse_default_mapping` and `test_texture_feedback_instructions_{dxil,sm51}` (aborted, now pass); the CTS's 115,921 sparse and robustness cases give the same results |
| 0097 | A shader's plain 2D image given a 2D_ARRAY view (or the reverse, or a plain cube given a CUBE_ARRAY view), as Vulkan allows, became a Metal texture argument of another type than the view, and reads returned another texture's data. Views of 2D, multisampled and cube images are now Metal arrays and shaders access them as arrays. Findings #113. | `tests/mac/vk-plain-image-array-view.sh` (5 of 10 checks failed, now passes); the CTS has no case for it: 172,636 image, texture, sampler, binding, robustness, copy, render pass, sparse and multisample cases give the same results. Linear images report no storage atomics now (Metal's atomics through an array view of a linear texture land on other texels): the 54 `image.atomic_operations.*.2d.*_end_result_linear` cases that failed with the views are not supported |
| 0098 | Every command buffer that wrote a timestamp ended with its own `resolveCounterHeap` calls, which Metal runs as passes that cost the GPU about 75 µs each between two command buffers' work, so games that time many command lists lost a large share of each frame to them. A submission's resolves now run in one command buffer after it, and earlier, before any command buffer that copies or resets the queries. Speed, not a conformance fix. Findings #117. | `tests/mac/vk-timestamp-resolve-order.c` (passes; with the early resolve removed, its copy cases fail in all 200 iterations); 19,333 query pool, pipeline timestamp and command buffer cases give the same results (18,446 pass, 887 skip) |
| 0099 | A timestamp written while a compute encoder was open was a precise timestamp in the encoder, which waits only for the encoder's own work: with command buffers overlapping it could read earlier than a timestamp of an earlier command buffer, while Vulkan takes a bottom-of-pipe timestamp after all earlier commands. Every timestamp of an encoder, compute or render, now resolves from one command-buffer timestamp taken after the encoder ends. Findings #117. | `tools/metal-probes/resolve-cost.m` (in-encoder timestamps decreased in 3 to 59 of 200 overlapping command buffers, command-buffer ones in none); `tests/mac/vk-timestamp-resolve-order.c` passes, though its ordering case passes with the old build too; 19,333 query pool, pipeline timestamp and command buffer cases give the same results (18,446 pass, 887 skip) |
| 0100 | Zink handed every new shader to its four-thread queue for `zink_shader_init()`, and a queued shader kept its whole NIR until the job ran; the queue grows without limit. SpaceEngine links on eight threads, the queue fell behind, and the first start grew to 22 GB on a 16 GB Mac. Once as many shaders are queued as the queue has threads, the creating thread initializes the next one itself (findings #124). | On the mini, with and without it on Mesa main: ES 3.1 35,078 pass, ES 3 42,494 pass and 5 warnings, OpenGL 4.6 15,303 pass and the same 2 known failures; nothing changes |
| 0101 | 0071's spin limit bounds one lane. When a lock is stuck, every other lane of the dispatch and every dispatch queued after it spins to the limit too (about 8 s each at 2^25 tries), although the first lane to give up has already lost the device: fifty such dispatches per command buffer, as the memory model tests record, keep the GPU busy for minutes, which is how macOS comes to restart it. A waiting lane now reads the timeout flag (a relaxed device-scope atomic load) every 1024 tries and gives up once it is set. The flag is never cleared, so only work whose device is reported lost gives up early; without a timeout the lock does what it did. The Metal source, dumped on the CPU from a shader with one 64-bit `atomicAdd`, gains one branch in the waiting path, not taken when the lock is free, with the load inside it. The dump also caught a constant placed before the phi in the first version, which NIR's validation rejects. Lowering the limit itself is proposed in findings #126. | Not run on the GPU yet: the memory model list is on `scripts/cts-skip.txt` (findings #126). Mesa builds; `scripts/check-patches.sh` applies the queue |
| 0102 | KosmicKrisp lowers alpha to coverage and alpha to one into the fragment shader, but its fragment shader key left both out, so two pipelines that differed only there shared one cache entry. With the disk cache (0086) a cache filled by `samples_N.sample_mask_and_alpha_to_coverage` served `samples_N.sample_mask_only` a shader with alpha to coverage, and the second failed: in the 0.4.2 conformance run, `samples_3` and `samples_4`, on every rerun until the cache was emptied (findings #130). | ES 3.1 `texture.multisample` run in the order that failed: passes with the fix, fails without it, from an empty cache each time. The whole ES 3.1 list on the 0.4.2 release candidate: 35,078 pass, 0 fail, as on 2026-12-14 |
| 0103 | The same kind of gap: KosmicKrisp compiles depth clip and clamp emulation, the depth bounds variant and the input and color attachment location maps into its shaders, but its keys held none of it (the dynamic bits included), so pipelines that differed only there shared shaders, through the disk cache and the device's memory cache (0086) alike (findings #132). | A CPU-only key harness (10 colliding state pairs before, none after), then on the mini: the 29 tests the 0.4.2 run failed and `040-vk-full` passed (19 `extended_dynamic_state`, `ds_state.depth_bounds_1`, 6 `local_read`, 4 `attachment_allocation.roll`) fail from a cache before it and pass with it; with every cache off they pass either way. The two `extended_dynamic_state` and `ds_state` groups: 16 failures before, none after |
| 0104 | The barrier rework (#103) also made the barrier between two commands of one compute encoder flush only to the device coherence point (`MTL4VisibilityOptionDevice`). Memory reached through two virtual addresses, two sparse images bound to the same memory for instance, then reads stale data through the second one; `tools/metal-probes/alias-visibility.m` (findings #114) shows that only the resource alias flush makes such addresses agree. The barrier uses it again, as every other barrier in the driver does and this one did before the rework (findings #133). | On the mini (M4): 300 of the 480 `sparse_resources.image_sparse_memory_aliasing` tests that run fail without it and all 480 pass with it; a driver from before the move (0.4.1) passes them too |
| 0105 | Zink drew `GL_QUADS` through a geometry shader of its own, and KosmicKrisp runs geometry shaders as compute work, which ends the Metal render pass at each draw. An old OpenGL game that draws its menu as quads made some 160 passes a frame, each loading and storing the multisampled framebuffer: Half-Life's menu took 95 ms of GPU time a frame. Zink now leaves quads out of the modes it reports on KosmicKrisp, so the front end turns them into triangle lists (findings #149). | Half-Life's menu: 4.3 ms of GPU time a frame. On the mini (M4), with the queue through 0105: OpenGL 4.6 15,303 pass and the 2 known failures, 4.2 with the compatibility profile 10,954 pass, ES 3.1 35,078 pass, ES 3 42,494 pass and its 5 warnings, as without it. A first version that converted triangle fans too failed `pipeline_statistics_query_tests_ARB.functional_primitives_vertices_submitted_and_clipping_input_output_primitives` |
| 0106 | `nir_to_msl` wrote a brace for every if and loop around a piece of code, and Metal's compiler stops at 256. A chain of more than 255 ifs, or of early returns, failed to compile; Tempest Rising has one (issue #287). What does not fit in 250 levels is now written flat, behind bools (findings #152). | `tests/mac/vk-deep-control-flow.py`: 10 of 38 cases right before, 38 after. CTS lists for control flow (20,339) and for arithmetic and float controls (27,509): no result changed on the M4. |
| 0107 | Shaders with `SignedZeroInfNanPreserve`, all of vkd3d-proton's among them, could lose the sign of zero: Metal compiles a unary minus as fast math whatever its `math_mode` pragma says (a Metal bug, `tools/metal-probes/negate-zero.m`), and instructions ran in the relaxed mode, which is documented to ignore that sign. Negations are now subtractions from -0.0, and all but divisions use the safe mode with contraction (findings #153). | `tests/mac/vk-signed-zero.py`: 46 of 284 values wrong before, none after. CTS lists for control flow (20,339) and for arithmetic and float controls (27,509): no result changed on the M4. |

0034, 0045, 0046, 0048, 0055, 0063, 0067 and 0069 are in Zink, 0051 and 0066 in the geometry shader emulation shared with other Mesa drivers, 0062 in NIR, part of 0073 in NIR's texture lowering and 0074 in Mesa's shared utilities. The rest are in the Vulkan driver, so they are not specific
to OpenGL: they can equally be hit by a Direct3D 12 game through vkd3d-proton or by a Vulkan game.

## Where it stands (2026-10-04) and what is left on purpose

With the patches through the Zink submission race fix (then 0083, now upstream's), on an M2 Pro with macOS 27:

| Suite | Pass | Fail | Other |
|---|---|---|---|
| Vulkan, full must-pass list (`vk-full-r4`) | 668,582 | 111 | 14 crash, 23 passed on a second try, 6 warnings |
| OpenGL 4.6 (`gl46-r13`) | 15,304 | 1 | 1 passed on a second try (a process crashed at exit, below), 1 warning |
| OpenGL 4.2 with the compatibility profile (`gl42-r13`) | 10,954 | 0 | none retried |
| OpenGL ES 3.1 (`gles31-r13`) | 35,078 | 0 | none retried |
| OpenGL ES 3 (`gles3-r13`) | 42,494 | 0 | 5 warnings (line interpolation, sample counts) |
| OpenGL ES 2 (`gles2-r13`) | 14,312 | 0 | 2 warnings (line interpolation) |

The OpenGL rows are from Zink built without LLVM (`-Ddraw-use-llvm=false`, 2026-10-04). Mesa's
software vertex stage, which serves feedback and selection mode and `glRasterPos`, otherwise takes
a JIT from LLVM and makes the OpenGL library need a 144 MB LLVM at run time; without it the
results are the same as with it. In `gl46-r13` one test process ended with SIGSEGV after its last
test had passed, with no crash report; the same 500 tests ran eight more times without it. Seen
once, cause unknown, and not known to be tied to this build.

On 2026-11-23 the queue moved to Mesa main (findings #74). Samples of the suites on that build
match this table; 18 ES 3.1 `tessellation.user_defined_io.per_vertex_block` tests that failed
on it pass with 0079. One Khronos ES 3.1 test,
`geometry_shader.layered_fbo.fb_texture_invalid_level_number`, fails with the new Zink: Mesa now
follows ES 3.1 on levels of immutable textures (upstream `384eddfdbf7`), and the test, which
expected ES 3.2's error, was fixed after CTS 1.4.6.2 (findings #74). It is expected to fail until
the suites are built from a CTS with that fix.

The full runs on that build (Mesa main of 2026-11-23 with the queue through 0079, 2026-11-24, six
jobs, results in `build/cts-results/040-*`), each against the last full run:

| Suite | Pass | Fail | Notes |
|---|---|---|---|
| Vulkan, full must-pass list | 676,693 | 118 known | 8,111 more passes than `vk-full-r4`; 7 tests that failed there pass. The 118 are the sparse format properties and the 6 `dgc.ext` crashes, as before. The 8 memory model crashes and 19 second tries are open item 2 again; the 8 pass with one job (`040-vk-recheck`) |
| OpenGL 4.6 | 15,303 | 1 known, 1 test bug | `limits.max_fragment_input_components` as before. `direct_state_access.buffers_errors` expects `GL_INVALID_VALUE` for flag bit 0x4000, which Mesa now accepts for its `GL_MESA_map_buffer_client_pointer` (upstream `c0bcffb1b0a`); the test learnt that bit in VK-GL-CTS `1d845abcb986` (2026-10-13), after 1.4.6.2 |
| OpenGL ES 3.1 | 35,078 | 0 | the same as `gles31-r13` |
| OpenGL ES 3 / ES 2 | 42,494 / 14,312 | 0 / 0 | |
| Khronos ES 3.1 / ES 3 / ES 2 | 3,951 / 6,457 / 141 | 1 test bug / 0 / 0 | the ES 3.1 failure is the `layered_fbo` test above; 20, 19 and 327 tests that failed in the older Khronos runs pass |

The 0.4.2 release candidate's runs on the Mac mini (M4, macOS 27.2.1, Mesa main of 2026-12-06 with
the queue through 0104, 2026-12-22 and 23, findings #131 to #133): OpenGL 4.6, 4.2, ES 3 and ES 3.1
match the table above. The Vulkan run stopped in `sparse-resources` at a GPU restart, a GPU page fault
that `shader_intrinsics.2d_sparse_read.r16i.11_37_1_nontemporal` causes, alone too (findings #131). The 83 lists before it: 29 tests failed that pass in
`040-vk-full`, all from shader key gaps that 0103 fixes. The sparse list up to the restart: 300 more,
the aliasing tests 0104 fixes, and `shader_intrinsics.2d_sparse_read.r16i.11_37_1_nontemporal`. The 13
lists after it, run on their own with 0104: 129,598 pass, 3 fail, the
`float_controls.fp32.input_args.sin_denorm_flush_to_zero` tests (compute, vertex, fragment), which pass
in `040-vk-full` on the M2 Pro and fail on the M4 with 0.4.1's driver too; 46 tests unsupported there
pass. Not run on the release candidate: the rest of `shader_intrinsics` and `transfer_queue`, and the
memory model list (`scripts/cts-skip.txt`).

Zink now prints, once per test process, that "incorrect rendering will happen" because the device
lacks `rectangularLines` (a check upstream added in `75e2bbad1f6`); no test fails for it.

What is left, and what was decided about it with the project owner on 2026-10-04. "Left" means
left for the alpha with the reason written here, not forgotten. The one gap that was ours and was
to be fixed, `shader_atomic_counter_ops` failing in about one run in five, is fixed by the race fix in that row (now upstream's).

| Gap | Tests | Kind | Decision |
|---|---|---|---|
| Fragment input components: Metal takes 124, OpenGL 4.6 asks for 128 | `limits.max_fragment_input_components` | Metal's documented limit | Left. No program uses 31 full varyings; reporting 128 honestly needs the extra inputs passed through a buffer and interpolated in the fragment shader, in every draw path. Build it only if the conformance mark itself is wanted |
| Sparse 3D images | 57 `image_format_properties` | Metal bug (open item 1) | Left. Sparse is off for the alpha. Mapping the tail one position at a time may work around it; only worth it if a game needs sparse 3D textures |
| Sparse block-compressed formats | 54 `image_format_properties` | Metal bug (0044) | Left. No workaround known; the formats stay out of sparse images |
| `dgc.ext` tests that build pipeline libraries without the extension | 6 crashes | Bug in the test suite | Left. They pass only once graphics pipeline libraries exist, a feature for when a game needs it |
| Lost devices when six test processes share the GPU | 8 crashes and 16 second tries in the memory model list | macOS ends GPU work that runs about 50 ms while others wait (open item 2) | Left; every such test passes with one process. To check once, with the performance work: whether a game in the foreground gets the same limit |

## Open failures, by cause

Ordered by how much they matter.

1. **Sparse 3D images.** Vulkan lets an application bind the mip tail of a sparse image page by
   page, from different memory. Metal maps the tail of a 3D texture in units of several pages
   that its API does not describe (4, 4 and 2 pages for a 1024x128x8 RGBA8 texture, one unit of
   64 pages for 256x256x256). Mapping the whole tail in one operation from consecutive pages reads
   back right, but for 6 of 30 shapes and formats tried it writes past the size `tailSizeInBytes`
   reports, into whatever memory follows: RGBA8 1024x128x8 (10 pages reported, page 10 written),
   2048x64x4 (37, page 40), 1000x10x3 (4, page 4); R8 1024x128x8 (20, page 22), 2048x64x4 (10,
   page 10); RGBA32 1000x10x3 (14, page 15). All are textures with few slices
   (`tools/metal-probes/sparse-3d-units.m`). `tailSizeInBytes` itself is right: mapping each tail
   position in an operation of its own, back to back, fills exactly that many pages and every level
   reads back right in all six shapes (`sparse-3d-positions.m`); the single operation for the whole
   tail misplaces the positions. That would be a workaround if the driver knew how many pages each
   position takes, which only measurement shows, and a tail bound in pieces from scattered memory
   still could not be mapped exactly. Sparse binding stays off for 3D images; the
   57 `image_format_properties.3d` failures stay with it. Zink no longer exposes
   `ARB_sparse_texture` (or `_texture2`, `_clamp`) without sparse 3D images (0055), so OpenGL loses
   sparse textures until this is solved.
2. **Lost devices under load.** (The OpenGL tests that used to pass on a second try, about a
   dozen per ES 3.1 run, were processes hanging at exit; fixed by 0074.) The Vulkan memory model
   tests when six test processes share the GPU: Metal ends a
   command buffer that has run for about 50 ms while other processes wait
   (`MTL4CommandQueueErrorTimeout`; "Impacting Interactivity" in the older API), and the device is
   lost. The tests dispatch 61,504 threads fifty times per command buffer. With 0071, all 89 lost
   devices of a six-process run were this limit (median 0.048 s on the GPU), in 65 test groups of
   which 18 were running tests without 64-bit atomics, and none was the driver's lock; with one test process the list passes in full (3,896 tests, no
   retry). Whether the limit applies to a game in the foreground the way it does to background
   test processes is not known. After such an error a process could
   hang in `vkWaitForFences` on an event Metal never signals; 0072 makes the wait return the
   lost device. Several ES 3.1 crashes
   (`layout_binding.sampler`, a `copy_image` cube map case) and tessellation tests pass when run
   alone.
3. **Fragment inputs: 124 components, OpenGL 4.6 asks for 128.** Metal takes 124 user varying
   components into a fragment shader (`tools/metal-probes/varyings.m`), so the driver reports 124
   (0052) and Zink passes that on as `GL_MAX_FRAGMENT_INPUT_COMPONENTS`, under OpenGL 4.6's
   minimum of 128.
4. Warning from Zink at start: no `rectangularLines` (wide lines are drawn as parallelograms).


- **Test bug, not counted:** the 4 crashes in `dgc.ext.graphics.misc.reuse_dgc_for_normal_fast_lib_*`
  and `dgc.ext.graphics.tess_state.dynamic_states.fast_lib.*` (CTS `f6a2970`, 2026-08-06). Their
  `checkSupport` does not check the pipeline construction type, so they create graphics pipeline
  libraries on a driver that does not expose `VK_EXT_graphics_pipeline_library`. The runtime then
  hands the driver a pre-rasterization library without input assembly or vertex input state, which
  is only valid with that extension, and `kk_hash_graphics_state` reads the missing state. An
  application cannot get there without enabling the extension.

## What the first day showed

Eight bugs in about 123,000 tests, none of which a game had shown yet. The pattern in most of
them is the same: Vulkan
leaves something undefined or optional, hardware drivers all do the same obvious thing, Zink and
vkd3d-proton were written against those drivers, and KosmicKrisp does something else that is
equally legal. The Vulkan suite cannot catch that class, because it only tests what the
specification defines. The OpenGL suites on Zink do, which makes them worth running even for the
Direct3D 12 path.
