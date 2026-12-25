#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
/* CPU only: no command queue, no command buffer, nothing runs on the GPU.
 * Creates placement-sparse textures the way KosmicKrisp does for a sparse residency
 * storage image (main: read|write|render target, twin: read only), and prints each one's
 * sparse tier, first mip in tail and tail size, and the same for 2D-array views of each level,
 * as kk_image_view makes them since Mesa 0097, and plain 2D views as before it. */
static id<MTLTexture> mk(id<MTLDevice> dev, MTLPixelFormat f, unsigned w, unsigned h, MTLTextureUsage u, unsigned levels, BOOL opt)
{
   MTLTextureDescriptor *d = [MTLTextureDescriptor new];
   d.textureType = MTLTextureType2D; d.pixelFormat = f; d.width = w; d.height = h; d.depth = 1;
   d.mipmapLevelCount = levels; d.arrayLength = 1; d.usage = u; d.allowGPUOptimizedContents = opt;
   d.resourceOptions = MTLResourceStorageModePrivate | MTLResourceHazardTrackingModeUntracked;
   d.placementSparsePageSize = MTLSparsePageSize64;
   return [dev newTextureWithDescriptor:d];
}
static unsigned nlevels(unsigned w, unsigned h) { unsigned m = w > h ? w : h, l = 1; while (m > 1) { m >>= 1; l++; } return l; }
static void show(const char *what, id<MTLTexture> t)
{
   printf("    %-26s tier %ld tail from %lu, %lu B, levels %lu, parent %s, rid %llx\n", what, (long)t.sparseTextureTier,
          t.firstMipmapInTail, t.tailSizeInBytes, t.mipmapLevelCount, t.parentTexture ? "yes" : "no", t.gpuResourceID._impl);
}
int main(int argc, char **argv)
{
   @autoreleasepool {
      id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
      printf("%s\n", dev.name.UTF8String);
      static const struct { MTLPixelFormat f; const char *n; } fmts[] = {
         {MTLPixelFormatR16Sint, "r16i"}, {MTLPixelFormatR16Uint, "r16ui"}, {MTLPixelFormatR16Unorm, "r16"},
         {MTLPixelFormatR32Sint, "r32i"}, {MTLPixelFormatR8Sint, "r8i"}, {MTLPixelFormatRG16Sint, "rg16i"},
         {MTLPixelFormatRGBA16Sint, "rgba16i"}, {MTLPixelFormatRGBA32Sint, "rgba32i"}};
      static const unsigned sz[][2] = {{11,37},{128,128},{503,137},{512,256}};
      for (unsigned fi = 0; fi < sizeof(fmts)/sizeof(fmts[0]); fi++) for (unsigned si = 0; si < 4; si++) {
         unsigned w = sz[si][0], h = sz[si][1], L = nlevels(w, h);
         MTLSize tile = [dev sparseTileSizeWithTextureType:MTLTextureType2D pixelFormat:fmts[fi].f sampleCount:1 sparsePageSize:MTLSparsePageSize64];
         printf("%s %ux%u (%u levels), tile %lux%lu\n", fmts[fi].n, w, h, L, tile.width, tile.height);
         id<MTLTexture> main = mk(dev, fmts[fi].f, w, h, MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsageRenderTarget, L, YES);
         id<MTLTexture> twin = mk(dev, fmts[fi].f, w, h, MTLTextureUsageShaderRead, L, YES);
         if (!main || !twin) { printf("    create failed\n"); continue; }
         show("main (writable)", main); show("twin (read-only)", twin);
         for (unsigned l = 0; l < L; l++) {
            char n[64];
            MTLTextureViewDescriptor *vd = [MTLTextureViewDescriptor new];
            vd.pixelFormat = fmts[fi].f; vd.textureType = MTLTextureType2DArray;
            vd.levelRange = NSMakeRange(l, 1); vd.sliceRange = NSMakeRange(0, 1);
            snprintf(n, sizeof n, "twin 2D-array view L%u", l); show(n, [twin newTextureViewWithDescriptor:vd]);
            vd.textureType = MTLTextureType2D;
            snprintf(n, sizeof n, "twin 2D view L%u", l); show(n, [twin newTextureViewWithDescriptor:vd]);
            if (l == 0) { vd.textureType = MTLTextureType2DArray; show("main 2D-array view L0", [main newTextureViewWithDescriptor:vd]); }
         }
      }
   }
   return 0;
}
