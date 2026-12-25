#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Findings #131: the shape of KosmicKrisp's residency read of a writable sparse image, in Metal 4
 * alone. An R16Sint 11x37 placement-sparse texture with its 6 levels, all in its mip tail, made
 * writable (tier 1, "main") and read-only (tier 2, "twin", Mesa 0026), both tails mapped to heap
 * page 0, resident through a residency set. One compute dispatch per level, through views of
 * that one level as the Vulkan CTS makes them, reads the value from main and the residency from
 * the twin, as KosmicKrisp's split sparse read does.
 *   VIEW=2d     2D views, texture2d in the shader (KosmicKrisp before Mesa 0097)
 *   VIEW=array  2D-array views, texture2d_array at layer 0 (since 0097)
 *   ACCESS=sample|read|rw   the twin's MSL access qualifier (rw: read_write, memory_coherence_device)
 *   RES=twin|main|none   which texture the residency is read from (main: the tier 1 fault of
 *               sparse-residency-fault.m, run it last or not at all; none: no sparse read)
 *   MAINREAD=0  leave out the plain read of main
 *   COPY=1      fill main's levels by blit from a buffer first, as the test does
 *   OPT=0       make both textures without allowGPUOptimizedContents (KosmicKrisp sets it
 *               for optimal tiling, so it is on in the CTS test)
 *   FMT=r16i|r32i|r16ui  W=11 H=37
 * Prints the residency read of every texel of every level (expect all 1) and any command
 * buffer error. Run only under scripts/gpu-tripwire (findings #131 has the commands). */
static const char *getenv_or(const char *n, const char *d) { const char *v = getenv(n); return v ? v : d; }
int main(void)
{
   @autoreleasepool {
      const char *view = getenv_or("VIEW", "2d"), *access = getenv_or("ACCESS", "read"), *res = getenv_or("RES", "twin");
      const char *fmtn = getenv_or("FMT", "r16i");
      int copy = atoi(getenv_or("COPY", "0")), opt = atoi(getenv_or("OPT", "1")), mainread = atoi(getenv_or("MAINREAD", "1")), nores = !strcmp(res, "none");
      unsigned W = atoi(getenv_or("W", "11")), H = atoi(getenv_or("H", "37"));
      int arr = !strcmp(view, "array");
      MTLPixelFormat fmt = !strcmp(fmtn, "r32i") ? MTLPixelFormatR32Sint : !strcmp(fmtn, "r16ui") ? MTLPixelFormatR16Uint : MTLPixelFormatR16Sint;
      const char *ty = !strcmp(fmtn, "r32i") ? "int" : !strcmp(fmtn, "r16ui") ? "ushort" : "short";
      unsigned bpp = !strcmp(fmtn, "r32i") ? 4 : 2;
      id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
      char src[2048];
      const char *acc = !strcmp(access, "rw") ? ", access::read_write, memory_coherence_device" : !strcmp(access, "sample") ? "" : ", access::read";
      if (arr)
         snprintf(src, sizeof src,
            "#include <metal_stdlib>\nusing namespace metal;\n"
            "kernel void k(texture2d_array<%s%s> twin [[texture(0)]], texture2d_array<%s, access::read_write, memory_coherence_device> mn [[texture(1)]],\n"
            "  device uint *out [[buffer(0)]], uint2 g [[thread_position_in_grid]], uint2 n [[threads_per_grid]]) {\n"
            "  bool r = %s; %s v = %s;\n"
            "  out[g.y * n.x + g.x] = (r ? 1u : 0u) | (uint(v) << 16); }\n", ty, acc, ty,
            nores ? "true" : "twin.sparse_read(g, 0u, 0u).resident()", ty, mainread ? "mn.read(g, 0u, 0u).x" : "0");
      else
         snprintf(src, sizeof src,
            "#include <metal_stdlib>\nusing namespace metal;\n"
            "kernel void k(texture2d<%s%s> twin [[texture(0)]], texture2d<%s, access::read_write, memory_coherence_device> mn [[texture(1)]],\n"
            "  device uint *out [[buffer(0)]], uint2 g [[thread_position_in_grid]], uint2 n [[threads_per_grid]]) {\n"
            "  bool r = %s; %s v = %s;\n"
            "  out[g.y * n.x + g.x] = (r ? 1u : 0u) | (uint(v) << 16); }\n", ty, acc, ty,
            nores ? "true" : "twin.sparse_read(g, 0u).resident()", ty, mainread ? "mn.read(g, 0u).x" : "0");
      NSError *err = nil;
      id<MTLLibrary> lib = [dev newLibraryWithSource:@(src) options:nil error:&err];
      if (!lib) { printf("compile: %s\n%s", err.localizedDescription.UTF8String, src); return 1; }
      id<MTLComputePipelineState> pso = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&err];
      if (!pso) { printf("pso: %s\n", err.localizedDescription.UTF8String); return 1; }

      unsigned L = 1; for (unsigned m = W > H ? W : H; m > 1; m >>= 1) L++;
      MTLTextureDescriptor *d = [MTLTextureDescriptor new];
      d.textureType = MTLTextureType2D; d.pixelFormat = fmt; d.width = W; d.height = H; d.mipmapLevelCount = L;
      d.resourceOptions = MTLResourceStorageModePrivate | MTLResourceHazardTrackingModeUntracked;
      d.placementSparsePageSize = MTLSparsePageSize64; d.allowGPUOptimizedContents = opt ? YES : NO;
      d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsageRenderTarget;
      id<MTLTexture> mn = [dev newTextureWithDescriptor:d];
      d.usage = MTLTextureUsageShaderRead;
      id<MTLTexture> twin = [dev newTextureWithDescriptor:d];
      printf("%s %ux%u %u levels VIEW=%s ACCESS=%s RES=%s MAINREAD=%d COPY=%d OPT=%d | main tier %ld tail %lu/%lu B, twin tier %ld tail %lu/%lu B\n",
             fmtn, W, H, L, view, access, res, mainread, copy, opt, (long)mn.sparseTextureTier, mn.firstMipmapInTail, mn.tailSizeInBytes,
             (long)twin.sparseTextureTier, twin.firstMipmapInTail, twin.tailSizeInBytes);
      if (mn.firstMipmapInTail != 0 || twin.firstMipmapInTail != 0 || mn.tailSizeInBytes > 65536 || twin.tailSizeInBytes > 65536) {
         printf("not the shape under test (whole image in a one-page tail); stopping\n"); return 1;
      }
      MTLHeapDescriptor *hd = [MTLHeapDescriptor new];
      hd.type = MTLHeapTypePlacement; hd.storageMode = MTLStorageModePrivate; hd.size = 1 << 20;
      hd.maxCompatiblePlacementSparsePageSize = MTLSparsePageSize64;
      id<MTLHeap> heap = [dev newHeapWithDescriptor:hd];
      unsigned total = 0; for (unsigned l = 0; l < L; l++) total += (W >> l ? W >> l : 1) * (H >> l ? H >> l : 1);
      id<MTLBuffer> out = [dev newBufferWithLength:total * 4 options:MTLResourceStorageModeShared];
      memset(out.contents, 0xee, total * 4);
      id<MTLBuffer> up = [dev newBufferWithLength:total * bpp + 4096 options:MTLResourceStorageModeShared];
      for (unsigned i = 0; i < total * bpp; i++) ((uint8_t *)up.contents)[i] = (uint8_t)(i % 127);

      MTLResidencySetDescriptor *rd = [MTLResidencySetDescriptor new];
      id<MTLResidencySet> rs = [dev newResidencySetWithDescriptor:rd error:&err];
      [rs addAllocation:heap]; [rs addAllocation:mn]; [rs addAllocation:twin]; [rs addAllocation:out]; [rs addAllocation:up];
      [rs commit];
      id<MTL4CommandQueue> q = [dev newMTL4CommandQueue];
      [q addResidencySet:rs];

      /* main (tier 1) first, then the twin, as kk_queue_bind_image_tail does */
      MTL4UpdateSparseTextureMappingOperation op = {.mode = MTLSparseTextureMappingModeMap,
         .textureRegion = MTLRegionMake3D(0, 0, 0, 1, 1, 1), .textureLevel = 0, .textureSlice = 0, .heapOffset = 0};
      [q updateTextureMappings:mn heap:heap operations:&op count:1];
      [q updateTextureMappings:twin heap:heap operations:&op count:1];

      NSMutableArray *keep = [NSMutableArray new];
      id<MTL4CommandAllocator> alloc = [dev newCommandAllocator];
      id<MTL4CommandBuffer> cb = [dev newCommandBuffer];
      [cb beginCommandBufferWithAllocator:alloc];
      id<MTL4ComputeCommandEncoder> enc = [cb computeCommandEncoder];
      [enc barrierAfterQueueStages:MTLStageResourceState beforeStages:MTLStageDispatch | MTLStageBlit visibilityOptions:MTL4VisibilityOptionDevice];
      if (copy) {
         unsigned off = 0;
         for (unsigned l = 0; l < L; l++) {
            unsigned w = W >> l ? W >> l : 1, h = H >> l ? H >> l : 1;
            [enc copyFromBuffer:up sourceOffset:off sourceBytesPerRow:w * bpp sourceBytesPerImage:w * h * bpp sourceSize:MTLSizeMake(w, h, 1)
                      toTexture:mn destinationSlice:0 destinationLevel:l destinationOrigin:MTLOriginMake(0, 0, 0)];
            off += (w * h * bpp + 3) & ~3u;
         }
         [enc barrierAfterEncoderStages:MTLStageBlit beforeEncoderStages:MTLStageDispatch visibilityOptions:MTL4VisibilityOptionResourceAlias];
      }
      [enc setComputePipelineState:pso];
      unsigned base = 0;
      for (unsigned l = 0; l < L; l++) {
         unsigned w = W >> l ? W >> l : 1, h = H >> l ? H >> l : 1;
         MTLTextureViewDescriptor *vd = [MTLTextureViewDescriptor new];
         vd.pixelFormat = fmt; vd.textureType = arr ? MTLTextureType2DArray : MTLTextureType2D;
         vd.levelRange = NSMakeRange(l, 1); vd.sliceRange = NSMakeRange(0, 1);
         id<MTLTexture> tv = [(!strcmp(res, "main") ? mn : twin) newTextureViewWithDescriptor:vd];
         id<MTLTexture> mv = [mn newTextureViewWithDescriptor:vd];
         [keep addObject:tv]; [keep addObject:mv];
         MTL4ArgumentTableDescriptor *ad = [MTL4ArgumentTableDescriptor new];
         ad.maxTextureBindCount = 2; ad.maxBufferBindCount = 1;
         id<MTL4ArgumentTable> at = [dev newArgumentTableWithDescriptor:ad error:&err];
         if (!at) { printf("argument table: %s\n", err.localizedDescription.UTF8String); return 1; }
         [keep addObject:at];
         [at setTexture:tv.gpuResourceID atIndex:0]; [at setTexture:mv.gpuResourceID atIndex:1];
         [at setAddress:out.gpuAddress + base * 4 atIndex:0];
         [enc setArgumentTable:at];
         [enc dispatchThreads:MTLSizeMake(w, h, 1) threadsPerThreadgroup:MTLSizeMake(w, h, 1)];
         base += w * h;
      }
      [enc endEncoding];
      [cb endCommandBuffer];
      __block NSString *fb = nil;
      MTL4CommitOptions *co = [MTL4CommitOptions new];
      [co addFeedbackHandler:^(id<MTL4CommitFeedback> f) { if (f.error) fb = [f.error.localizedDescription copy]; }];
      id<MTLSharedEvent> ev = [dev newSharedEvent];
      [q commit:&cb count:1 options:co];
      [q signalEvent:ev value:1];
      BOOL done = [ev waitUntilSignaledValue:1 timeoutMS:10000];
      usleep(100000);
      printf("finished %s, error: %s\n", done ? "yes" : "NO (timeout)", fb ? fb.UTF8String : "none");
      const uint32_t *o = out.contents;
      base = 0;
      for (unsigned l = 0; l < L; l++) {
         unsigned w = W >> l ? W >> l : 1, h = H >> l ? H >> l : 1, resident = 0, notres = 0, unwritten = 0;
         for (unsigned i = 0; i < w * h; i++) { uint32_t x = o[base + i]; if (x == 0xeeeeeeee) unwritten++; else if (x & 1) resident++; else notres++; }
         printf("  level %u (%ux%u): resident %u, not resident %u, unwritten %u, first value %x\n", l, w, h, resident, notres, unwritten, o[base] >> 16);
         base += w * h;
      }
   }
   return 0;
}
