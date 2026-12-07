// What Metal 4 keeps of counter-heap resolves and command allocators (docs/findings.md #104).
// Encodes ITER command buffers, each a compute pass with one dispatch and a timestamp, followed by
// RESOLVES separate resolveCounterHeap calls, commits each and prints the allocator's
// allocatedSize. Count the driver's 48 KiB pieces while it runs with
//   vmmap -interleaved <pid> | grep -c 'IOAccelerator.*48K'
// Modes: noreset (one command buffer object, each waited for, allocator never reset), reset (reset
// after each completion), inflight (DEPTH command buffer objects in flight, never reset).
// Usage: resolve-storage MODE ITER RESOLVES [DEPTH]
#import <Metal/Metal.h>
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
  @autoreleasepool {
    const char *mode = argc > 1 ? argv[1] : "noreset";
    int iters = argc > 2 ? atoi(argv[2]) : 4000;
    int resolve = argc > 3 ? atoi(argv[3]) : 1;
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    id<MTL4CommandQueue> q = [dev newMTL4CommandQueue];
    id<MTL4CommandAllocator> alloc = [dev newCommandAllocator];
    id<MTLLibrary> lib = [dev newLibraryWithSource:@"kernel void k(device uint *b [[buffer(0)]], uint i [[thread_position_in_grid]]) { b[i] = i; }" options:nil error:nil];
    id<MTL4Compiler> comp = [dev newCompilerWithDescriptor:[MTL4CompilerDescriptor new] error:nil];
    MTL4ComputePipelineDescriptor *pd = [MTL4ComputePipelineDescriptor new];
    MTL4LibraryFunctionDescriptor *fd = [MTL4LibraryFunctionDescriptor new]; fd.name = @"k"; fd.library = lib;
    pd.computeFunctionDescriptor = fd;
    id<MTLComputePipelineState> pso = [comp newComputePipelineStateWithDescriptor:pd compilerTaskOptions:nil error:nil];
    id<MTLBuffer> buf = [dev newBufferWithLength:65536 options:MTLResourceStorageModeShared];
    id<MTLBuffer> ts = [dev newBufferWithLength:4096 options:MTLResourceStorageModeShared];
    id<MTL4ArgumentTable> at = [dev newArgumentTableWithDescriptor:({ MTL4ArgumentTableDescriptor *d = [MTL4ArgumentTableDescriptor new]; d.maxBufferBindCount = 1; d; }) error:nil];
    [at setAddress:buf.gpuAddress atIndex:0];
    MTL4CounterHeapDescriptor *hd = [MTL4CounterHeapDescriptor new]; hd.type = MTL4CounterHeapTypeTimestamp; hd.count = 64;
    id<MTL4CounterHeap> heap = [dev newCounterHeapWithDescriptor:hd error:nil];
    id<MTLResidencySet> rs = [dev newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:nil];
    [rs addAllocation:buf]; [rs addAllocation:ts]; [rs commit]; [q addResidencySet:rs];
    id<MTLSharedEvent> ev = [dev newSharedEvent];
    int depth = !strcmp(mode, "inflight") ? (argc > 4 ? atoi(argv[4]) : 3) : 1;
    NSMutableArray *cbarr = [NSMutableArray array];
    for (int d = 0; d < depth; d++) [cbarr addObject:[dev newCommandBuffer]];
    for (int i = 1; i <= iters; i++) {
      @autoreleasepool {
        if (i > depth) [ev waitUntilSignaledValue:i - depth timeoutMS:10000];
        id<MTL4CommandBuffer> cb = cbarr[i % depth];
        [cb beginCommandBufferWithAllocator:alloc];
        id<MTL4ComputeCommandEncoder> e = [cb computeCommandEncoder];
        [e setComputePipelineState:pso]; [e setArgumentTable:at];
        [e writeTimestampWithGranularity:MTL4TimestampGranularityRelaxed intoHeap:heap atIndex:i % 64];
        [e dispatchThreads:MTLSizeMake(1024,1,1) threadsPerThreadgroup:MTLSizeMake(64,1,1)];
        [e endEncoding];
        for (int r = 0; r < resolve; r++)
          [cb resolveCounterHeap:heap withRange:NSMakeRange((i + r) % 64, 1) intoBuffer:(MTL4BufferRange){ts.gpuAddress + 8 * r, 8} waitFence:nil updateFence:nil];
        [cb endCommandBuffer];
        const id<MTL4CommandBuffer> cbs[1] = {cb};
        [q commit:cbs count:1];
        [q signalEvent:ev value:i];
        if (depth == 1) [ev waitUntilSignaledValue:i timeoutMS:10000];
        if (!strcmp(mode, "reset")) [alloc reset];
        if (i == 1 || i % (iters / 8) == 0)
          printf("%s resolve=%d iter %5d: allocatedSize %8.2f MB\n", mode, resolve, i, alloc.allocatedSize / 1048576.0);
      }
    }
  }
  return 0;
}
