#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
/* Which Metal 4 barrier visibility option makes a write through one GPU virtual address visible
 * to a later read of the same memory through another. A placement heap backs both a buffer
 * placed on it and a placement sparse buffer whose pages map the same heap pages, so the two
 * buffers alias. Each iteration reads through the reading buffer (to warm caches with old data),
 * writes new data through the writing buffer, issues a barrier, and reads again; the second read
 * must see the new data.
 *
 * Usage: alias-visibility <path> <visibility> <barrier> [iterations]
 *   path: pp (write and read the placed buffer: no aliasing, the control),
 *         ps (write placed, read sparse), sp (write sparse, read placed), ss (sparse only),
 *         tb (write a texture placed at the same heap offset as the buffer, read the buffer),
 *         bt (write the buffer, read the texture), tt (texture only, the control)
 *   visibility: none, device, alias
 *   barrier: encoder (barriers inside one compute encoder), queue (a new encoder after each
 *            barrier, as KosmicKrisp's encoder-ending barriers do) */
static const char *src =
   "#include <metal_stdlib>\n using namespace metal;\n"
   "kernel void wr(constant ulong &dst [[buffer(0)]], constant uint &v [[buffer(1)]],\n"
   "               uint tid [[thread_position_in_grid]]) {\n"
   "  ((device uint *)dst)[tid] = v + tid; }\n"
   "kernel void wt(texture2d<uint, access::write> t [[texture(0)]], constant uint &v [[buffer(1)]],\n"
   "               uint2 tid [[thread_position_in_grid]]) {\n"
   "  t.write(uint4(v, 0, 0, 0), tid); }\n"
   "kernel void rt(texture2d<uint, access::read> t [[texture(0)]], constant ulong &out [[buffer(1)]],\n"
   "               uint2 tid [[thread_position_in_grid]]) {\n"
   "  ((device uint *)out)[tid.y * 256u + tid.x] = t.read(tid).x; }\n"
   "kernel void rd(constant ulong &srcp [[buffer(0)]], constant ulong &out [[buffer(1)]],\n"
   "               uint tid [[thread_position_in_grid]]) {\n"
   "  ((device uint *)out)[tid] = ((device uint *)srcp)[tid]; }\n";

enum { PAGES = 4, PAGE = 65536, WORDS = PAGES * PAGE / 4 };

int
main(int argc, char **argv)
{
   @autoreleasepool {
      if (argc < 4) {
         fprintf(stderr, "usage: %s pp|ps|sp|ss|tb|bt|tt none|device|alias encoder|queue [iterations]\n", argv[0]);
         return 2;
      }
      const char *path = argv[1];
      MTL4VisibilityOptions vis = !strcmp(argv[2], "none")     ? MTL4VisibilityOptionNone
                                  : !strcmp(argv[2], "device") ? MTL4VisibilityOptionDevice
                                                               : MTL4VisibilityOptionResourceAlias;
      const int queue_barrier = !strcmp(argv[3], "queue");
      const int iters = argc > 4 ? atoi(argv[4]) : 200;

      id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
      NSError *err = nil;
      id<MTLLibrary> lib = [dev newLibraryWithSource:@(src) options:nil error:&err];
      if (!lib) {
         fprintf(stderr, "%s\n", err.localizedDescription.UTF8String);
         return 1;
      }
      id<MTLComputePipelineState> wr =
         [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"wr"] error:&err];
      id<MTLComputePipelineState> rd =
         [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"rd"] error:&err];
      id<MTLComputePipelineState> wt =
         [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"wt"] error:&err];
      id<MTLComputePipelineState> rt =
         [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"rt"] error:&err];
      const int tex_write = path[0] == 't', tex_read = path[1] == 't';

      MTLHeapDescriptor *hd = [MTLHeapDescriptor new];
      hd.type = MTLHeapTypePlacement;
      hd.storageMode = MTLStorageModePrivate;
      hd.hazardTrackingMode = MTLHazardTrackingModeUntracked;
      hd.size = 4 * PAGES * PAGE;
      hd.maxCompatiblePlacementSparsePageSize = MTLSparsePageSize64;
      id<MTLHeap> heap = [dev newHeapWithDescriptor:hd];
      id<MTLBuffer> placed = [heap newBufferWithLength:PAGES * PAGE
                                               options:MTLResourceStorageModePrivate |
                                                       MTLResourceHazardTrackingModeUntracked
                                                offset:0];
      MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR32Uint
                                                                                      width:256
                                                                                     height:256
                                                                                  mipmapped:NO];
      td.storageMode = MTLStorageModePrivate;
      td.hazardTrackingMode = MTLHazardTrackingModeUntracked;
      td.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
      td.allowGPUOptimizedContents = NO;
      id<MTLTexture> tex = [heap newTextureWithDescriptor:td offset:0];
      if (!tex) {
         fprintf(stderr, "no placed texture\n");
         return 1;
      }
      id<MTLBuffer> sparse =
         [dev newBufferWithLength:PAGES * PAGE
                          options:MTLResourceStorageModePrivate | MTLResourceHazardTrackingModeUntracked
          placementSparsePageSize:MTLSparsePageSize64];
      id<MTLBuffer> out0 = [dev newBufferWithLength:PAGES * PAGE options:MTLResourceStorageModeShared];
      id<MTLBuffer> out1 = [dev newBufferWithLength:PAGES * PAGE options:MTLResourceStorageModeShared];
      id<MTLBuffer> args = [dev newBufferWithLength:4096 options:MTLResourceStorageModeShared];

      id<MTL4CommandQueue> q = [dev newMTL4CommandQueue];
      MTLResidencySetDescriptor *rsd = [MTLResidencySetDescriptor new];
      id<MTLResidencySet> rs = [dev newResidencySetWithDescriptor:rsd error:&err];
      for (id<MTLAllocation> a in @[ heap, placed, sparse, tex, out0, out1, args ])
         [rs addAllocation:a];
      [rs commit];
      [q addResidencySet:rs];

      MTL4UpdateSparseBufferMappingOperation map = {
         .mode = MTLSparseTextureMappingModeMap, .bufferRange = NSMakeRange(0, PAGES), .heapOffset = 0};
      [q updateBufferMappings:sparse heap:heap operations:&map count:1];

      id<MTLSharedEvent> ev = [dev newSharedEvent];
      uint64_t ev_value = 0;
      /* Order the mapping before any use of the sparse buffer. */
      {
         id<MTL4CommandAllocator> alloc = [dev newCommandAllocator];
         id<MTL4CommandBuffer> cb = [dev newCommandBuffer];
         [cb beginCommandBufferWithAllocator:alloc];
         id<MTL4ComputeCommandEncoder> enc = [cb computeCommandEncoder];
         [enc barrierAfterQueueStages:MTLStageResourceState
                         beforeStages:MTLStageDispatch
                    visibilityOptions:MTL4VisibilityOptionDevice];
         [enc endEncoding];
         [cb endCommandBuffer];
         [q commit:&cb count:1];
         [q signalEvent:ev value:++ev_value];
         [ev waitUntilSignaledValue:ev_value timeoutMS:10000];
      }

      const uint64_t wva = path[0] == 's' ? sparse.gpuAddress : placed.gpuAddress;
      const uint64_t rva = path[1] == 's' ? sparse.gpuAddress : placed.gpuAddress;
      /* args: [0] write address, [1] value, [2] read address, [3] out0, [4] out1 (8-byte slots) */
      uint64_t *a = args.contents;
      a[0] = wva;
      a[2] = rva;
      a[3] = out0.gpuAddress;
      a[4] = out1.gpuAddress;

      MTL4ArgumentTableDescriptor *atd = [MTL4ArgumentTableDescriptor new];
      atd.maxBufferBindCount = 2;
      atd.maxTextureBindCount = 1;
      id<MTL4ArgumentTable> at_w = [dev newArgumentTableWithDescriptor:atd error:&err];
      id<MTL4ArgumentTable> at_r0 = [dev newArgumentTableWithDescriptor:atd error:&err];
      id<MTL4ArgumentTable> at_r1 = [dev newArgumentTableWithDescriptor:atd error:&err];
      [at_w setAddress:args.gpuAddress atIndex:0];
      [at_w setAddress:args.gpuAddress + 8 atIndex:1];
      [at_r0 setAddress:args.gpuAddress + 16 atIndex:0];
      [at_r0 setAddress:args.gpuAddress + 24 atIndex:1];
      [at_r1 setAddress:args.gpuAddress + 16 atIndex:0];
      [at_r1 setAddress:args.gpuAddress + 32 atIndex:1];
      for (id<MTL4ArgumentTable> t in @[ at_w, at_r0, at_r1 ])
         [t setTexture:tex.gpuResourceID atIndex:0];
      const MTLSize tgrid = MTLSizeMake(256, 256, 1), ttg = MTLSizeMake(16, 16, 1);

      const MTLSize grid = MTLSizeMake(WORDS, 1, 1), tg = MTLSizeMake(256, 1, 1);
      int bad_iters = 0;
      long bad_words = 0;
      NSDate *t0 = [NSDate date];
      for (int iter = 0; iter < iters; iter++) {
         const uint32_t v = 0x1000000u * (uint32_t)(iter + 1);
         *(uint32_t *)&a[1] = v;

         id<MTL4CommandAllocator> alloc = [dev newCommandAllocator];
         id<MTL4CommandBuffer> cb = [dev newCommandBuffer];
         [cb beginCommandBufferWithAllocator:alloc];
         id<MTL4ComputeCommandEncoder> enc = [cb computeCommandEncoder];
         /* warm: read the old data */
         [enc setArgumentTable:at_r0];
         [enc setComputePipelineState:tex_read ? rt : rd];
         if (tex_read)
            [enc dispatchThreads:tgrid threadsPerThreadgroup:ttg];
         else
            [enc dispatchThreads:grid threadsPerThreadgroup:tg];
         [enc barrierAfterEncoderStages:MTLStageDispatch beforeEncoderStages:MTLStageDispatch
                      visibilityOptions:MTL4VisibilityOptionDevice];
         /* write */
         [enc setArgumentTable:at_w];
         [enc setComputePipelineState:tex_write ? wt : wr];
         if (tex_write)
            [enc dispatchThreads:tgrid threadsPerThreadgroup:ttg];
         else
            [enc dispatchThreads:grid threadsPerThreadgroup:tg];
         if (queue_barrier) {
            [enc barrierAfterStages:MTLStageDispatch beforeQueueStages:MTLStageDispatch visibilityOptions:vis];
            [enc endEncoding];
            enc = [cb computeCommandEncoder];
         } else {
            [enc barrierAfterEncoderStages:MTLStageDispatch beforeEncoderStages:MTLStageDispatch
                         visibilityOptions:vis];
         }
         /* read again */
         [enc setArgumentTable:at_r1];
         [enc setComputePipelineState:tex_read ? rt : rd];
         if (tex_read)
            [enc dispatchThreads:tgrid threadsPerThreadgroup:ttg];
         else
            [enc dispatchThreads:grid threadsPerThreadgroup:tg];
         [enc endEncoding];
         [cb endCommandBuffer];
         [q commit:&cb count:1];
         [q signalEvent:ev value:++ev_value];
         if (![ev waitUntilSignaledValue:ev_value timeoutMS:10000]) {
            fprintf(stderr, "timeout\n");
            return 1;
         }

         const uint32_t *r = out1.contents;
         int bad = 0;
         /* A texture written with one value v reads back v in every word of its memory, whatever
          * its layout; a buffer written with v + index reads back, through a texture, values in
          * [v, v + WORDS). Older iterations wrote smaller values. */
         for (unsigned i = 0; i < WORDS; i++) {
            if (tex_write)
               bad += r[i] != v;
            else if (tex_read)
               bad += r[i] < v || r[i] >= v + WORDS;
            else
               bad += r[i] != v + i;
         }
         if (bad && bad_iters < 3)
            printf("iter %d: %d of %d words stale (first %#x, want %#x)\n", iter, bad, WORDS, r[0], v);
         bad_iters += bad != 0;
         bad_words += bad;
      }
      printf("%s %s %s: %d of %d iterations stale, %ld words, %.2f ms per iteration\n", path, argv[2],
             argv[3], bad_iters, iters, bad_words, -[t0 timeIntervalSinceNow] * 1000.0 / iters);
      return bad_iters != 0;
   }
}
