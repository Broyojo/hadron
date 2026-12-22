// Texture atomics on a linear (buffer-backed) R32Uint texture through a 2D view and a 2DArray view
// of it, against a tiled texture: add, max and increment, five threads per texel. Prints the
// wrong texels per case (docs/findings.md #113).
//   clang -fobjc-arc -framework Metal -framework Foundation -o /tmp/mla tests/mac/metal-linear-array-atomics.m && /tmp/mla
#import <Metal/Metal.h>
#include <stdio.h>
static const char *src =
"#include <metal_stdlib>\nusing namespace metal;\n"
"kernel void add2d(texture2d<uint, access::read_write> t [[texture(0)]], uint2 g [[thread_position_in_grid]]) {\n"
"  uint2 c = uint2(g.x % 64, g.y); t.atomic_fetch_add(c, g.x + g.y * 1000 + 1); }\n"
"kernel void addarr(texture2d_array<uint, access::read_write> t [[texture(0)]], uint2 g [[thread_position_in_grid]]) {\n"
"  uint2 c = uint2(g.x % 64, g.y); t.atomic_fetch_add(c, 0, g.x + g.y * 1000 + 1); }\n"
"kernel void max2d(texture2d<uint, access::read_write> t [[texture(0)]], uint2 g [[thread_position_in_grid]]) {\n"
"  uint2 c = uint2(g.x % 64, g.y); t.atomic_fetch_max(c, g.x + g.y * 1000 + 1); }\n"
"kernel void maxarr(texture2d_array<uint, access::read_write> t [[texture(0)]], uint2 g [[thread_position_in_grid]]) {\n"
"  uint2 c = uint2(g.x % 64, g.y); t.atomic_fetch_max(c, 0, g.x + g.y * 1000 + 1); }\n"
"kernel void inc2d(texture2d<uint, access::read_write> t [[texture(0)]], uint2 g [[thread_position_in_grid]]) {\n"
"  uint2 c = uint2(g.x % 64, g.y); t.atomic_fetch_add(c, 1u); }\n"
"kernel void incarr(texture2d_array<uint, access::read_write> t [[texture(0)]], uint2 g [[thread_position_in_grid]]) {\n"
"  uint2 c = uint2(g.x % 64, g.y); t.atomic_fetch_add(c, 0, 1u); }\n";
enum { W = 64, H = 64, N = 5 };
static uint32_t expect(const char *op, int x, int y) {
  uint32_t r = 0;
  for (int i = 0; i < N; i++) { uint32_t v = (x + i * W) + y * 1000 + 1;
    if (op[0] == 'a') r += v; else if (op[0] == 'm') r = v > r ? v : r; else r += 1; }
  return r;
}
int main(void) { @autoreleasepool {
  id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
  NSError *err = nil;
  id<MTLLibrary> lib = [dev newLibraryWithSource:@(src) options:nil error:&err];
  if (!lib) { printf("compile: %s\n", err.description.UTF8String); return 1; }
  id<MTLCommandQueue> q = [dev newCommandQueue];
  NSUInteger align = [dev minimumLinearTextureAlignmentForPixelFormat:MTLPixelFormatR32Uint];
  NSUInteger stride = ((W * 4 + align - 1) / align) * align;
  const char *ops[] = { "add", "max", "inc" };
  for (int lin = 0; lin < 2; lin++) for (int o = 0; o < 3; o++) for (int arr = 0; arr < 2; arr++) {
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Uint width:W height:H mipmapped:NO];
    d.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite | MTLTextureUsageShaderAtomic | MTLTextureUsagePixelFormatView;
    id<MTLBuffer> buf = [dev newBufferWithLength:stride * H options:MTLResourceStorageModeShared];
    memset(buf.contents, 0, stride * H);
    id<MTLTexture> tex;
    if (lin) { d.storageMode = MTLStorageModeShared; tex = [buf newTextureWithDescriptor:d offset:0 bytesPerRow:stride]; }
    else { d.storageMode = MTLStorageModeShared; tex = [dev newTextureWithDescriptor:d];
           [tex replaceRegion:MTLRegionMake2D(0,0,W,H) mipmapLevel:0 withBytes:buf.contents bytesPerRow:stride]; }
    id<MTLTexture> view = [tex newTextureViewWithPixelFormat:MTLPixelFormatR32Uint
        textureType:(arr ? MTLTextureType2DArray : MTLTextureType2D) levels:NSMakeRange(0,1) slices:NSMakeRange(0,1)];
    if (!tex || !view) { printf("%s %s %s: no texture/view\n", lin?"linear":"tiled", ops[o], arr?"2darray":"2d"); continue; }
    NSString *fn = [NSString stringWithFormat:@"%s%s", ops[o], arr ? "arr" : "2d"];
    id<MTLComputePipelineState> ps = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:fn] error:&err];
    id<MTLCommandBuffer> cb = [q commandBuffer];
    id<MTLComputeCommandEncoder> e = [cb computeCommandEncoder];
    [e setComputePipelineState:ps]; [e setTexture:view atIndex:0];
    [e dispatchThreads:MTLSizeMake(W * N, H, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
    [e endEncoding]; [cb commit]; [cb waitUntilCompleted];
    if (cb.error) { printf("cb error %s\n", cb.error.description.UTF8String); continue; }
    uint32_t *out = malloc(stride * H);
    if (lin) memcpy(out, buf.contents, stride * H);
    else [tex getBytes:out bytesPerRow:stride fromRegion:MTLRegionMake2D(0,0,W,H) mipmapLevel:0];
    int bad = 0, first = -1;
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) {
      uint32_t got = out[y * (stride / 4) + x], want = expect(ops[o], x, y);
      if (got != want) { if (first < 0) { first = y * W + x; printf("  first bad (%d,%d) got %u want %u\n", x, y, got, want); } bad++; }
    }
    printf("%s %s %s: %d of %d texels wrong (stride %lu)\n", lin?"linear":"tiled", ops[o], arr?"2darray":"2d", bad, W*H, (unsigned long)stride);
    free(out);
  }
} return 0; }
