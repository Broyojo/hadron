// Timestamps written into one Metal 4 compute encoder, relaxed against precise (docs/findings.md #105).
// Writes N timestamps, each after a fillBuffer or a dispatch, in one compute encoder or one encoder
// each, resolves them on the CPU after completion and counts entries left at 0. On an M4 with
// macOS 27.2.1, one encoder: relaxed leaves all but the first four at 0 (those four share one
// value), with fills or dispatches; precise gives N increasing values after dispatches and the
// same four-then-zeros after fills. One encoder each: no zeros (encoders overlap, so not ordered).
// Usage: timestamp-granularity [N]
#import <Metal/Metal.h>
#include <stdio.h>
static id<MTLComputePipelineState> pso;
static id<MTL4ArgumentTable> table;
static int use_dispatch;
static void run(id<MTLDevice> dev, id<MTL4CommandQueue> q, id<MTLBuffer> buf, uint32_t n, MTL4TimestampGranularity g, int per_encoder)
{
   MTL4CounterHeapDescriptor *d = [MTL4CounterHeapDescriptor new]; d.type = MTL4CounterHeapTypeTimestamp; d.count = n;
   id<MTL4CounterHeap> heap = [dev newCounterHeapWithDescriptor:d error:nil];
   id<MTL4CommandAllocator> al = [dev newCommandAllocator];
   id<MTL4CommandBuffer> cb = [dev newCommandBuffer];
   [cb beginCommandBufferWithAllocator:al];
   id<MTL4ComputeCommandEncoder> enc = nil;
   for (uint32_t i = 0; i < n; i++) {
      if (!enc) enc = [cb computeCommandEncoder];
      if (use_dispatch) { [enc setComputePipelineState:pso]; [enc setArgumentTable:table]; [enc dispatchThreads:MTLSizeMake(64, 1, 1) threadsPerThreadgroup:MTLSizeMake(64, 1, 1)]; }
      else [enc fillBuffer:buf range:NSMakeRange((i % 64) * 64, 64) value:(uint8_t)i];
      [enc writeTimestampWithGranularity:g intoHeap:heap atIndex:i];
      if (per_encoder) { [enc endEncoding]; enc = nil; }
   }
   if (enc) [enc endEncoding];
   [cb endCommandBuffer];
   id<MTLSharedEvent> ev = [dev newSharedEvent];
   [q commit:&cb count:1]; [q signalEvent:ev value:1];
   [ev waitUntilSignaledValue:1 timeoutMS:5000];
   NSData *data = [heap resolveCounterRange:NSMakeRange(0, n)];
   const uint64_t *v = data.bytes; uint32_t zeros = 0, back = 0;
   for (uint32_t i = 0; i < n; i++) { if (!v[i]) zeros++; else if (i && v[i - 1] && v[i] < v[i - 1]) back++; }
   printf("%-8s %-8s %-12s n=%u: %u zero, %u decreasing; first values:", g == MTL4TimestampGranularityPrecise ? "precise" : "relaxed", use_dispatch ? "dispatch" : "fill",
          per_encoder ? "encoder each" : "one encoder", n, zeros, back);
   for (uint32_t i = 0; i < n && i < 6; i++) printf(" %llu", (unsigned long long)v[i]);
   printf("\n");
}
int main(int argc, char **argv)
{
   @autoreleasepool {
      uint32_t n = argc > 1 ? atoi(argv[1]) : 70;
      id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
      id<MTL4CommandQueue> q = [dev newMTL4CommandQueue];
      id<MTLBuffer> buf = [dev newBufferWithLength:4096 options:MTLResourceStorageModePrivate];
      id<MTLResidencySet> rs = [dev newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:nil];
      [rs addAllocation:buf]; [rs commit]; [q addResidencySet:rs];
      NSError *err = nil;
      id<MTLLibrary> lib = [dev newLibraryWithSource:@"#include <metal_stdlib>\nusing namespace metal;\nstruct A { device uint *p; };\nkernel void k(constant A &a [[buffer(0)]], uint i [[thread_position_in_grid]]) { a.p[i] += 1; }" options:nil error:&err];
      pso = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"k"] error:&err];
      MTL4ArgumentTableDescriptor *ad = [MTL4ArgumentTableDescriptor new]; ad.maxBufferBindCount = 1;
      table = [dev newArgumentTableWithDescriptor:ad error:&err];
      id<MTLBuffer> arg = [dev newBufferWithLength:8 options:MTLResourceStorageModeShared];
      *(uint64_t *)arg.contents = buf.gpuAddress;
      [table setAddress:arg.gpuAddress atIndex:0];
      [rs addAllocation:arg]; [rs commit];
      for (use_dispatch = 0; use_dispatch < 2; use_dispatch++)
      for (int pe = 0; pe < 2; pe++) {
         run(dev, q, buf, n, MTL4TimestampGranularityRelaxed, pe);
         run(dev, q, buf, n, MTL4TimestampGranularityPrecise, pe);
      }
   }
}
