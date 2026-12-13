// What a timestamp costs the GPU in Metal 4, by how it is written (docs/findings.md, Subnautica 2).
// Runs E encoders of D independent dispatches of ALU work, one command buffer per C encoders, and
// writes a timestamp after each encoder in one of these ways:
//   none        no timestamp
//   precise     a 1-thread dispatch, then a precise timestamp in the compute encoder (KosmicKrisp)
//   relaxed     the same, relaxed (unusable past four per encoder, findings #105; cost reference)
//   cb          the encoder ends, then the command buffer's writeTimestampIntoHeap
//   own-cb      a command buffer of its own holding the 1-thread dispatch and a precise timestamp
//   own-cb-cbts a command buffer of its own holding only writeTimestampIntoHeap
// and, as KosmicKrisp resolves them (the barrier is the one end_encoder adds before the resolve):
//   precise+res precise, an all-stages to blit barrier at the encoder's end, one resolve per command buffer
//   own+res     own-cb with that barrier and a resolve of its entry in the same command buffer
//   own+res-nb  the same without the barrier
//   cbts+res    own-cb-cbts with a resolve of its entry
// Prints the median wall time of five runs and the GPU time per timestamp over none.
// Usage: timestamp-cost [E] [D] [threads per dispatch] [encoders per command buffer]
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <mach/mach_time.h>
static id<MTLDevice> dev; static id<MTL4CommandQueue> q;
static id<MTLComputePipelineState> work, tiny; static id<MTL4ArgumentTable> table;
static id<MTL4CounterHeap> heap; static uint64_t dst; static const MTLStages all_stages = MTLStageDispatch | MTLStageBlit; static id<MTL4CommandAllocator> al[1024];
static uint32_t E, D, T, C;
enum { NONE, PRECISE, RELAXED, CBTS, OWNCB, OWNCBTS, PRES, OWNRES, OWNRESNB, CBTSRES, NMODES };
static const char *names[] = { "none", "precise", "relaxed", "cb", "own-cb", "own-cb-cbts", "precise+res", "own+res", "own+res-nb", "cbts+res" };
static double now_ms(void) { static mach_timebase_info_data_t tb; if (!tb.denom) mach_timebase_info(&tb); return mach_absolute_time() * (double)tb.numer / tb.denom / 1e6; }
static double run(int mode)
{
   id<MTL4CommandBuffer> cbs[4096]; uint32_t ncb = 0, nal = 0, ts = 0;
   id<MTL4CommandBuffer> cb = nil;
   for (uint32_t e = 0; e < E; e++) {
      if (!cb) { cb = [dev newCommandBuffer]; [al[nal] reset]; [cb beginCommandBufferWithAllocator:al[nal++]]; }
      id<MTL4ComputeCommandEncoder> enc = [cb computeCommandEncoder];
      [enc setArgumentTable:table];
      [enc setComputePipelineState:work];
      for (uint32_t d = 0; d < D; d++) [enc dispatchThreads:MTLSizeMake(T, 1, 1) threadsPerThreadgroup:MTLSizeMake(256, 1, 1)];
      uint32_t first_ts = ts;
      if (mode == PRECISE || mode == RELAXED || mode == PRES) {
         [enc setComputePipelineState:tiny]; [enc dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
         [enc writeTimestampWithGranularity:mode != RELAXED ? MTL4TimestampGranularityPrecise : MTL4TimestampGranularityRelaxed intoHeap:heap atIndex:ts++ % 4096];
      }
      if (mode == PRES) [enc barrierAfterStages:all_stages beforeQueueStages:MTLStageBlit visibilityOptions:MTL4VisibilityOptionResourceAlias];
      [enc endEncoding];
      if (mode == CBTS) [cb writeTimestampIntoHeap:heap atIndex:ts++ % 4096];
      if ((e + 1) % C == 0 || e + 1 == E) {
         if (mode == PRES) { uint32_t n = (e % C) + 1, f = (ts - n) % 4096; if (f + n > 4096) n = 4096 - f;
            [cb resolveCounterHeap:heap withRange:NSMakeRange(f, n) intoBuffer:(MTL4BufferRange){ dst + f * 8, n * 8 } waitFence:nil updateFence:nil]; }
         [cb endCommandBuffer]; cbs[ncb++] = cb; cb = nil; }
      (void)first_ts;
      if (mode == OWNCB || mode == OWNCBTS || mode == OWNRES || mode == OWNRESNB || mode == CBTSRES) {
         id<MTL4CommandBuffer> t = [dev newCommandBuffer]; [al[nal] reset]; [t beginCommandBufferWithAllocator:al[nal++]];
         uint32_t idx = ts % 4096;
         if (mode != OWNCBTS && mode != CBTSRES) {
            id<MTL4ComputeCommandEncoder> te = [t computeCommandEncoder];
            [te setArgumentTable:table]; [te setComputePipelineState:tiny];
            [te dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
            [te writeTimestampWithGranularity:MTL4TimestampGranularityPrecise intoHeap:heap atIndex:ts++ % 4096];
            if (mode == OWNRES) [te barrierAfterStages:all_stages beforeQueueStages:MTLStageBlit visibilityOptions:MTL4VisibilityOptionResourceAlias];
            [te endEncoding];
         } else [t writeTimestampIntoHeap:heap atIndex:ts++ % 4096];
         if (mode == OWNRES || mode == OWNRESNB || mode == CBTSRES)
            [t resolveCounterHeap:heap withRange:NSMakeRange(idx, 1) intoBuffer:(MTL4BufferRange){ dst + idx * 8, 8 } waitFence:nil updateFence:nil];
         [t endCommandBuffer]; cbs[ncb++] = t;
      }
   }
   double t0 = now_ms();
   id<MTLSharedEvent> ev = [dev newSharedEvent];
   [q commit:cbs count:ncb]; [q signalEvent:ev value:1];
   [ev waitUntilSignaledValue:1 timeoutMS:60000];
   return now_ms() - t0;
}
int main(int argc, char **argv)
{
   @autoreleasepool {
      E = argc > 1 ? atoi(argv[1]) : 50; if (E > 500) E = 500; D = argc > 2 ? atoi(argv[2]) : 8; T = argc > 3 ? atoi(argv[3]) : 16384; C = argc > 4 ? atoi(argv[4]) : 50;
      dev = MTLCreateSystemDefaultDevice(); q = [dev newMTL4CommandQueue];
      id<MTLBuffer> buf = [dev newBufferWithLength:4 << 20 options:MTLResourceStorageModePrivate];
      id<MTLResidencySet> rs = [dev newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:nil];
      [rs addAllocation:buf]; [rs commit]; [q addResidencySet:rs];
      NSError *err = nil;
      id<MTLLibrary> lib = [dev newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;\nstruct A { device float *p; };\n"
         "kernel void w(constant A &a [[buffer(0)]], uint i [[thread_position_in_grid]]) { float x = i; for (int k = 0; k < 400; k++) x = fma(x, 1.0001f, 0.5f); a.p[i & 0xfffff] = x; }\n"
         "kernel void t(constant A &a [[buffer(0)]], uint i [[thread_position_in_grid]]) { a.p[1048575] = 1; }" options:nil error:&err];
      if (!lib) { printf("%s\n", err.description.UTF8String); return 1; }
      work = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"w"] error:&err];
      tiny = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"t"] error:&err];
      MTL4ArgumentTableDescriptor *ad = [MTL4ArgumentTableDescriptor new]; ad.maxBufferBindCount = 1;
      table = [dev newArgumentTableWithDescriptor:ad error:&err];
      id<MTLBuffer> arg = [dev newBufferWithLength:8 options:MTLResourceStorageModeShared];
      *(uint64_t *)arg.contents = buf.gpuAddress; [table setAddress:arg.gpuAddress atIndex:0];
      id<MTLBuffer> res = [dev newBufferWithLength:4096 * 8 options:MTLResourceStorageModeShared]; dst = res.gpuAddress;
      [rs addAllocation:arg]; [rs addAllocation:res]; [rs commit];
      MTL4CounterHeapDescriptor *hd = [MTL4CounterHeapDescriptor new]; hd.type = MTL4CounterHeapTypeTimestamp; hd.count = 4096;
      heap = [dev newCounterHeapWithDescriptor:hd error:&err];
      for (int i = 0; i < 1024; i++) al[i] = [dev newCommandAllocator];
      printf("E=%u encoders, D=%u dispatches of %u threads, %u encoders per command buffer\n", E, D, T, C);
      double med[NMODES];
      for (int m = 0; m < NMODES; m++) {
         double r[5]; run(m);
         for (int i = 0; i < 5; i++) r[i] = run(m);
         for (int i = 0; i < 5; i++) for (int j = i + 1; j < 5; j++) if (r[j] < r[i]) { double x = r[i]; r[i] = r[j]; r[j] = x; }
         med[m] = r[2];
         printf("%-12s %8.2f ms  %+7.1f us per timestamp\n", names[m], med[m], m ? (med[m] - med[0]) * 1e3 / E : 0);
      }
   }
}
