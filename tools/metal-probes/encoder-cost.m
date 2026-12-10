// encoder-cost.m: what an encoder boundary and a barrier cost the GPU on Metal 4.
//
// Commits one command buffer with N tiny dispatches (one threadgroup of 64 threads each) laid out
// one of several ways, and prints the GPU time from commit feedback, per dispatch.
//
//   encoder-cost <mode> [N] [threads]
//     one        one compute encoder, no barriers
//     intra      one compute encoder, an intra-encoder barrier (dispatch -> dispatch) after each dispatch
//     enc        one encoder per dispatch, no barriers
//     enc-cons   one encoder per dispatch, a consumer barrier (queue dispatch -> dispatch) at its start
//     enc-prod   one encoder per dispatch, a producer barrier (dispatch -> all stages) at its end
//     enc-both   both, as KosmicKrisp does when a Vulkan barrier splits encoders
//     enc-alias  enc-both with ResourceAlias visibility instead of Device
//     cb         one command buffer per dispatch (one encoder each), all in one commit
//     legacy-one legacy Metal (MTLCommandBuffer): one compute encoder
//     legacy-enc legacy Metal: one encoder per dispatch (hazard tracking off, so nothing orders them)
//     legacy-fence legacy Metal: one encoder per dispatch, each waiting on a fence the previous one updates
//     renc       one render encoder per dispatch slot (no draws) on a W x H RGBA16Float target
//                (RT=WxH, default 1920x1080), LOAD=load|clear|dontcare, STORE=store|dontcare
//   Environment: EMPTY=1 dispatches a kernel with no buffers and binds no argument table;
//   NORES=1 attaches no residency set to the queue (only with EMPTY=1).
//
// Build: clang -fobjc-arc -O1 -framework Metal -framework Foundation encoder-cost.m -o encoder-cost

#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *src =
   "#include <metal_stdlib>\n"
   "using namespace metal;\n"
   "kernel void k(device uint *b [[buffer(0)]], uint t [[thread_position_in_grid]]) {\n"
   "   b[t] = b[t] * 3u + 1u;\n"
   "}\n"
   "kernel void k0(uint t [[thread_position_in_grid]]) {}\n";

int main(int argc, char **argv)
{
   @autoreleasepool {
      const char *mode = argc > 1 ? argv[1] : "one";
      int n = argc > 2 ? atoi(argv[2]) : 1000;
      int threads = argc > 3 ? atoi(argv[3]) : 64;

      id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
      NSError *err = nil;
      id<MTLLibrary> lib = [dev newLibraryWithSource:@(src) options:nil error:&err];
      if (!lib) { fprintf(stderr, "compile: %s\n", err.description.UTF8String); return 1; }
      id<MTL4Compiler> comp = [dev newCompilerWithDescriptor:[MTL4CompilerDescriptor new] error:&err];
      MTL4ComputePipelineDescriptor *pd = [MTL4ComputePipelineDescriptor new];
      MTL4LibraryFunctionDescriptor *fd = [MTL4LibraryFunctionDescriptor new];
      fd.name = getenv("EMPTY") ? @"k0" : @"k"; fd.library = lib;
      pd.computeFunctionDescriptor = fd;
      id<MTLComputePipelineState> pso = [comp newComputePipelineStateWithDescriptor:pd compilerTaskOptions:nil error:&err];
      if (!pso) { fprintf(stderr, "pso: %s\n", err.description.UTF8String); return 1; }

      id<MTLBuffer> buf = [dev newBufferWithLength:threads * 4 options:MTLResourceStorageModeShared];
      memset(buf.contents, 0, threads * 4);
      MTL4ArgumentTableDescriptor *atd = [MTL4ArgumentTableDescriptor new];
      atd.maxBufferBindCount = 1;
      id<MTL4ArgumentTable> at = [dev newArgumentTableWithDescriptor:atd error:&err];
      [at setAddress:buf.gpuAddress atIndex:0];

      if (!strncmp(mode, "legacy", 6)) {
         id<MTLComputePipelineState> lpso = [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:getenv("EMPTY") ? @"k0" : @"k"] error:&err];
         id<MTLFence> fence = [dev newFence];
         id<MTLCommandQueue> lq = [dev newCommandQueue];
         id<MTLBuffer> lbuf = [dev newBufferWithLength:threads * 4 options:MTLResourceStorageModeShared | MTLResourceHazardTrackingModeUntracked];
         bool lfence = !strcmp(mode, "legacy-fence");
         bool lper = !strcmp(mode, "legacy-enc") || lfence;
         for (int rep = 0; rep < 4; rep++) {
            id<MTLCommandBuffer> cb = [lq commandBuffer];
            id<MTLComputeCommandEncoder> enc = nil;
            for (int i = 0; i < n; i++) {
               if (!enc) {
                  enc = [cb computeCommandEncoderWithDispatchType:MTLDispatchTypeConcurrent];
                  [enc setComputePipelineState:lpso];
                  if (!getenv("EMPTY")) [enc setBuffer:lbuf offset:0 atIndex:0];
                  if (lfence && i > 0) [enc waitForFence:fence];
               }
               [enc dispatchThreads:MTLSizeMake(threads, 1, 1) threadsPerThreadgroup:MTLSizeMake(MIN(threads, 64), 1, 1)];
               if (lfence) [enc updateFence:fence];
               if (lper) { [enc endEncoding]; enc = nil; }
            }
            if (enc) [enc endEncoding];
            [cb commit]; [cb waitUntilCompleted];
            if (cb.error) fprintf(stderr, "error: %s\n", cb.error.description.UTF8String);
            if (rep > 0)
               printf("%-9s n=%d threads=%d: GPU %.3f ms, %.2f us per dispatch\n", mode, n, threads,
                      (cb.GPUEndTime - cb.GPUStartTime) * 1e3, (cb.GPUEndTime - cb.GPUStartTime) * 1e6 / n);
         }
         return 0;
      }

      id<MTL4CommandQueue> q = [dev newMTL4CommandQueue];
      id<MTLResidencySet> rs = [dev newResidencySetWithDescriptor:[MTLResidencySetDescriptor new] error:&err];
      [rs addAllocation:buf]; [rs commit];
      if (!getenv("NORES")) [q addResidencySet:rs];
      id<MTL4CommandAllocator> alloc = [dev newCommandAllocator];

      bool per_enc = strncmp(mode, "enc", 3) == 0;
      bool cons = !strcmp(mode, "enc-cons") || !strcmp(mode, "enc-both") || !strcmp(mode, "enc-alias");
      bool prod = !strcmp(mode, "enc-prod") || !strcmp(mode, "enc-both") || !strcmp(mode, "enc-alias");
      bool intra = !strcmp(mode, "intra");
      MTL4VisibilityOptions vis = !strcmp(mode, "enc-alias") ? MTL4VisibilityOptionResourceAlias : MTL4VisibilityOptionDevice;
      MTLStages all = MTLStageVertex | MTLStageFragment | MTLStageDispatch | MTLStageBlit;

      if (!strcmp(mode, "renc")) {
         int w = 1920, h = 1080;
         if (getenv("RT")) sscanf(getenv("RT"), "%dx%d", &w, &h);
         MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA16Float width:w height:h mipmapped:NO];
         td.usage = MTLTextureUsageRenderTarget; td.storageMode = MTLStorageModePrivate;
         id<MTLTexture> rt = [dev newTextureWithDescriptor:td];
         [rs addAllocation:rt]; [rs commit];
         const char *ld = getenv("LOAD") ? getenv("LOAD") : "load", *st = getenv("STORE") ? getenv("STORE") : "store";
         MTL4RenderPassDescriptor *rp = [MTL4RenderPassDescriptor new];
         rp.colorAttachments[0].texture = rt;
         rp.colorAttachments[0].loadAction = !strcmp(ld, "clear") ? MTLLoadActionClear : !strcmp(ld, "dontcare") ? MTLLoadActionDontCare : MTLLoadActionLoad;
         rp.colorAttachments[0].storeAction = !strcmp(st, "dontcare") ? MTLStoreActionDontCare : MTLStoreActionStore;
         for (int rep = 0; rep < 4; rep++) {
            [alloc reset];
            id<MTL4CommandBuffer> cb = [dev newCommandBuffer];
            [cb beginCommandBufferWithAllocator:alloc];
            for (int i = 0; i < n; i++) {
               id<MTL4RenderCommandEncoder> re = [cb renderCommandEncoderWithDescriptor:rp];
               [re endEncoding];
            }
            [cb endCommandBuffer];
            __block double gs = 0, ge = 0;
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            MTL4CommitOptions *opt = [MTL4CommitOptions new];
            [opt addFeedbackHandler:^(id<MTL4CommitFeedback> fb) {
               if (fb.error) fprintf(stderr, "error: %s\n", fb.error.description.UTF8String);
               gs = fb.GPUStartTime; ge = fb.GPUEndTime; dispatch_semaphore_signal(sem);
            }];
            const id<MTL4CommandBuffer> cbs[1] = { cb };
            [q commit:cbs count:1 options:opt];
            dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
            if (rep > 0)
               printf("renc %dx%d %s/%s n=%d: GPU %.3f ms, %.2f us per encoder\n", w, h, ld, st, n,
                      (ge - gs) * 1e3, (ge - gs) * 1e6 / n);
         }
         return 0;
      }

      if (!strcmp(mode, "cb")) {
         for (int rep = 0; rep < 4; rep++) {
            [alloc reset];
            NSMutableArray *list = [NSMutableArray array];
            for (int i = 0; i < n; i++) {
               id<MTL4CommandBuffer> cb = [dev newCommandBuffer];
               [cb beginCommandBufferWithAllocator:alloc];
               id<MTL4ComputeCommandEncoder> enc = [cb computeCommandEncoder];
               [enc setArgumentTable:at];
               [enc setComputePipelineState:pso];
               [enc dispatchThreads:MTLSizeMake(threads, 1, 1) threadsPerThreadgroup:MTLSizeMake(MIN(threads, 64), 1, 1)];
               [enc endEncoding];
               [cb endCommandBuffer];
               [list addObject:cb];
            }
            __block double gs = 1e30, ge = 0;
            dispatch_semaphore_t sem = dispatch_semaphore_create(0);
            MTL4CommitOptions *opt = [MTL4CommitOptions new];
            [opt addFeedbackHandler:^(id<MTL4CommitFeedback> fb) {
               gs = fb.GPUStartTime; ge = fb.GPUEndTime; dispatch_semaphore_signal(sem);
            }];
            id<MTL4CommandBuffer> __unsafe_unretained *cbs = (id<MTL4CommandBuffer> __unsafe_unretained *)calloc(n, sizeof(id));
            for (int i = 0; i < n; i++) cbs[i] = list[i];
            [q commit:cbs count:n options:opt];
            dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
            free(cbs);
            if (rep > 0)
               printf("%-9s n=%d threads=%d: GPU %.3f ms, %.2f us per dispatch\n", mode, n, threads,
                      (ge - gs) * 1e3, (ge - gs) * 1e6 / n);
         }
         return 0;
      }

      for (int rep = 0; rep < 4; rep++) {
         [alloc reset];
         id<MTL4CommandBuffer> cb = [dev newCommandBuffer];
         [cb beginCommandBufferWithAllocator:alloc];
         id<MTL4ComputeCommandEncoder> enc = nil;
         for (int i = 0; i < n; i++) {
            if (!enc) {
               enc = [cb computeCommandEncoder];
               if (!getenv("EMPTY")) [enc setArgumentTable:at];
               [enc setComputePipelineState:pso];
               if (cons)
                  [enc barrierAfterQueueStages:MTLStageDispatch beforeStages:MTLStageDispatch visibilityOptions:vis];
            }
            [enc dispatchThreads:MTLSizeMake(threads, 1, 1) threadsPerThreadgroup:MTLSizeMake(MIN(threads, 64), 1, 1)];
            if (intra)
               [enc barrierAfterEncoderStages:MTLStageDispatch beforeEncoderStages:MTLStageDispatch visibilityOptions:vis];
            if (per_enc) {
               if (prod)
                  [enc barrierAfterStages:MTLStageDispatch beforeQueueStages:all visibilityOptions:vis];
               [enc endEncoding];
               enc = nil;
            }
         }
         if (enc) [enc endEncoding];
         [cb endCommandBuffer];

         __block double gs = 0, ge = 0;
         dispatch_semaphore_t sem = dispatch_semaphore_create(0);
         MTL4CommitOptions *opt = [MTL4CommitOptions new];
         [opt addFeedbackHandler:^(id<MTL4CommitFeedback> fb) {
            if (fb.error) fprintf(stderr, "error: %s\n", fb.error.description.UTF8String);
            gs = fb.GPUStartTime; ge = fb.GPUEndTime;
            dispatch_semaphore_signal(sem);
         }];
         const id<MTL4CommandBuffer> cbs[1] = { cb };
         [q commit:cbs count:1 options:opt];
         dispatch_semaphore_wait(sem, DISPATCH_TIME_FOREVER);
         if (rep > 0)
            printf("%-9s n=%d threads=%d: GPU %.3f ms, %.2f us per dispatch\n", mode, n, threads,
                   (ge - gs) * 1e3, (ge - gs) * 1e6 / n);
      }
   }
   return 0;
}
