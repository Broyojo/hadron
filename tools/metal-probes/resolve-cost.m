// What MTL4CommandBuffer resolveCounterHeap costs the GPU (docs/findings.md, Subnautica 2).
// Work: 200 command buffers of 2 dispatches each. Variants add, to each command buffer or once,
// resolves of timestamp entries written by writeTimestampIntoHeap, with and without fences.
// Usage: resolve-cost
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <mach/mach_time.h>
static id<MTLDevice> dev; static id<MTL4CommandQueue> q; static id<MTLComputePipelineState> work;
static id<MTL4ArgumentTable> table; static id<MTL4CounterHeap> heap; static uint64_t dst; static id<MTLBuffer> dst_buf; static id<MTL4CommandAllocator> al[1024];
static double now_ms(void) { static mach_timebase_info_data_t tb; if (!tb.denom) mach_timebase_info(&tb); return mach_absolute_time() * (double)tb.numer / tb.denom / 1e6; }
// per cb: nts timestamps, nres resolve calls each of per entries; fence: 0 none, 1 encoder updates a fence the resolve waits on
static int every; // > 0: a command buffer of its own after every `every` work command buffers resolves their entries
static double run(int nwork, int nts, int nres, int per, int fence, int final_res)
{
   id<MTL4CommandBuffer> cbs[512]; int n = 0; id<MTLFence> f = [dev newFence]; uint32_t ts = 0;
   for (int c = 0; c < nwork; c++) {
      id<MTL4CommandBuffer> cb = [dev newCommandBuffer]; [al[n] reset]; [cb beginCommandBufferWithAllocator:al[n]];
      id<MTL4ComputeCommandEncoder> enc = [cb computeCommandEncoder];
      [enc setArgumentTable:table]; [enc setComputePipelineState:work];
      for (int d = 0; d < 2; d++) [enc dispatchThreads:MTLSizeMake(2048, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
      if (fence) [enc updateFence:f afterEncoderStages:MTLStageDispatch];
      [enc endEncoding];
      uint32_t first = ts % 4000;
      for (int t = 0; t < nts; t++) [cb writeTimestampIntoHeap:heap atIndex:ts++ % 4000];
      for (int r = 0; r < nres; r++) {
         uint32_t i = (first + r * per) % 3900;
         [cb resolveCounterHeap:heap withRange:NSMakeRange(i, per) intoBuffer:(MTL4BufferRange){ dst + i * 8, per * 8 } waitFence:fence ? f : nil updateFence:nil];
      }
      [cb endCommandBuffer]; cbs[n++] = cb;
      if (every && (c + 1) % every == 0) {
         id<MTL4CommandBuffer> r = [dev newCommandBuffer]; [al[n] reset]; [r beginCommandBufferWithAllocator:al[n]];
         uint32_t i = (ts - every) % 3900;
         [r resolveCounterHeap:heap withRange:NSMakeRange(i, every) intoBuffer:(MTL4BufferRange){ dst + i * 8, every * 8 } waitFence:nil updateFence:nil];
         [r endCommandBuffer]; cbs[n++] = r;
      }
   }
   if (final_res) {
      id<MTL4CommandBuffer> cb = [dev newCommandBuffer]; [al[n] reset]; [cb beginCommandBufferWithAllocator:al[n]];
      for (int r = 0; r < final_res; r++) { uint32_t i = (r * 16) % 3900;
         [cb resolveCounterHeap:heap withRange:NSMakeRange(i, 16) intoBuffer:(MTL4BufferRange){ dst + i * 8, 16 * 8 } waitFence:nil updateFence:nil]; }
      [cb endCommandBuffer]; cbs[n++] = cb;
   }
   double t0 = now_ms(); id<MTLSharedEvent> ev = [dev newSharedEvent];
   [q commit:cbs count:n]; [q signalEvent:ev value:1]; [ev waitUntilSignaledValue:1 timeoutMS:60000];
   return now_ms() - t0;
}
static double med(int ncb, int nts, int nres, int per, int fence, int final_res)
{
   double r[5]; run(ncb, nts, nres, per, fence, final_res);
   for (int i = 0; i < 5; i++) r[i] = run(ncb, nts, nres, per, fence, final_res);
   for (int i = 0; i < 5; i++) for (int j = i + 1; j < 5; j++) if (r[j] < r[i]) { double x = r[i]; r[i] = r[j]; r[j] = x; }
   return r[2];
}
// Correctness of a resolve in a later command buffer: N command buffers each write one timestamp
// (cb: writeTimestampIntoHeap after the encoder; enc: precise in the encoder after a dispatch, then
// KosmicKrisp's all-stages to blit barrier); one command buffer after them resolves all N.
static void check(int N, int enc_ts, MTL4VisibilityOptions vis)
{
   id<MTL4CommandBuffer> cbs[1024]; int n = 0;
   memset((void *)[dst_buf contents], 0, 4096 * 8);
   for (int c = 0; c < N; c++) {
      id<MTL4CommandBuffer> cb = [dev newCommandBuffer]; [al[n] reset]; [cb beginCommandBufferWithAllocator:al[n]];
      id<MTL4ComputeCommandEncoder> enc = [cb computeCommandEncoder];
      [enc setArgumentTable:table]; [enc setComputePipelineState:work];
      for (int d = 0; d < 2; d++) [enc dispatchThreads:MTLSizeMake(2048, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
      if (enc_ts) {
         [enc writeTimestampWithGranularity:MTL4TimestampGranularityPrecise intoHeap:heap atIndex:c];
         [enc barrierAfterStages:MTLStageDispatch | MTLStageBlit beforeQueueStages:MTLStageBlit visibilityOptions:vis];
      }
      [enc endEncoding];
      if (!enc_ts) [cb writeTimestampIntoHeap:heap atIndex:c];
      [cb endCommandBuffer]; cbs[n++] = cb;
   }
   id<MTL4CommandBuffer> r = [dev newCommandBuffer]; [al[n] reset]; [r beginCommandBufferWithAllocator:al[n]];
   [r resolveCounterHeap:heap withRange:NSMakeRange(0, N) intoBuffer:(MTL4BufferRange){ dst, N * 8 } waitFence:nil updateFence:nil];
   [r endCommandBuffer]; cbs[n++] = r;
   id<MTLSharedEvent> ev = [dev newSharedEvent];
   [q commit:cbs count:n]; [q signalEvent:ev value:1]; [ev waitUntilSignaledValue:1 timeoutMS:60000];
   const uint64_t *v = [dst_buf contents]; int zero = 0, back = 0;
   for (int i = 0; i < N; i++) { if (!v[i]) zero++; else if (i && v[i] < v[i - 1]) back++; }
   printf("check %-3s %-13s N=%d: %d zero, %d decreasing\n", enc_ts ? "enc" : "cb", !enc_ts ? "" : vis == MTL4VisibilityOptionNone ? "none" : "resource-alias", N, zero, back);
}
int main(void)
{
   @autoreleasepool {
      dev = MTLCreateSystemDefaultDevice(); q = [dev newMTL4CommandQueue];
      id<MTLBuffer> buf = [dev newBufferWithLength:4 << 20 options:MTLResourceStorageModePrivate];
      id<MTLResidencySet> rs = [dev newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:nil];
      NSError *err = nil;
      id<MTLLibrary> lib = [dev newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;\nstruct A { device float *p; };\n"
         "kernel void w(constant A &a [[buffer(0)]], uint i [[thread_position_in_grid]]) { float x = i; for (int k = 0; k < 400; k++) x = fma(x, 1.0001f, 0.5f); a.p[i & 0xfffff] = x; }" options:nil error:&err];
      work = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"w"] error:&err];
      MTL4ArgumentTableDescriptor *ad = [MTL4ArgumentTableDescriptor new]; ad.maxBufferBindCount = 1;
      table = [dev newArgumentTableWithDescriptor:ad error:&err];
      id<MTLBuffer> arg = [dev newBufferWithLength:8 options:MTLResourceStorageModeShared];
      *(uint64_t *)arg.contents = buf.gpuAddress; [table setAddress:arg.gpuAddress atIndex:0];
      id<MTLBuffer> res = [dev newBufferWithLength:4096 * 8 options:MTLResourceStorageModeShared]; dst = res.gpuAddress; dst_buf = res;
      [rs addAllocation:buf]; [rs addAllocation:arg]; [rs addAllocation:res]; [rs commit]; [q addResidencySet:rs];
      MTL4CounterHeapDescriptor *hd = [MTL4CounterHeapDescriptor new]; hd.type = MTL4CounterHeapTypeTimestamp; hd.count = 4096;
      heap = [dev newCounterHeapWithDescriptor:hd error:&err];
      for (int i = 0; i < 1024; i++) al[i] = [dev newCommandAllocator];
      for (int k = 0; k < 3; k++) { check(200, 0, 0); check(200, 1, MTL4VisibilityOptionResourceAlias); check(200, 1, MTL4VisibilityOptionNone); }
      if (getenv("CHECK_ONLY")) return 0;
      int N = 200; double base = med(N, 0, 0, 1, 0, 0);
      printf("%d command buffers of 2 dispatches: %.2f ms\n", N, base);
      struct { const char *name; int nts, nres, per, fence, fin; } v[] = {
         { "1 cb timestamp, no resolve", 1, 0, 1, 0, 0 },
         { "1 timestamp, 1 resolve of 1", 1, 1, 1, 0, 0 },
         { "1 timestamp, 1 resolve of 1, fence", 1, 1, 1, 1, 0 },
         { "4 timestamps, 1 resolve of 4", 4, 1, 4, 0, 0 },
         { "16 timestamps, 1 resolve of 16", 16, 1, 16, 0, 0 },
         { "4 timestamps, 4 resolves of 1", 4, 4, 1, 0, 0 },
         { "1 timestamp, resolve of 256", 1, 1, 256, 0, 0 },
         { "1 timestamp each, 1 final cb, 13 resolves of 16", 1, 0, 1, 0, 13 },
         { "1 timestamp each, 1 final cb, 1 resolve of 16", 1, 0, 1, 0, 1 },
      };
      for (unsigned i = 0; i < sizeof(v) / sizeof(v[0]); i++) {
         double m = med(N, v[i].nts, v[i].nres, v[i].per, v[i].fence, v[i].fin);
         printf("%-48s %7.2f ms  %+7.1f us per command buffer\n", v[i].name, m, (m - base) * 1e3 / N);
      }
      int ks[] = { 1, 2, 5, 10, 25, 50 };
      for (unsigned k = 0; k < 6; k++) {
         every = ks[k]; double m = med(N, 1, 0, 1, 0, 0);
         printf("1 timestamp each, resolve cb after every %-6d %7.2f ms  %+7.1f us per command buffer\n", every, m, (m - base) * 1e3 / N);
      }
   }
}
