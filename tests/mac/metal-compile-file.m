// Compiles a Metal source file the way a driver does at run time, through MTLDevice and the system's
// compiler service (not the metal command-line compiler), and reports how long it took and why it
// failed. For shaders a game's driver could not compile (MESA_KK_FAILED_MSL_DIR keeps them; issue
// #61). Options: -fast uses fast math (the default here is safe math, as KosmicKrisp asks for),
// -entry NAME also makes a compute pipeline state from that function (default main_entrypoint).
// Build: clang -fobjc-arc -O2 metal-compile-file.m -o metal-compile-file -framework Metal -framework Foundation
// Usage: metal-compile-file [-fast] [-nopipeline] FILE.metal...
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <mach/mach_time.h>

static double now(void)
{
    static mach_timebase_info_data_t tb;
    if (!tb.denom) mach_timebase_info(&tb);
    return (double)mach_absolute_time() * tb.numer / tb.denom / 1e9;
}

int main(int argc, char **argv)
{
    @autoreleasepool {
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        BOOL fast = NO, pipeline = YES;
        int failures = 0;
        for (int i = 1; i < argc; i++) {
            if (!strcmp(argv[i], "-fast")) { fast = YES; continue; }
            if (!strcmp(argv[i], "-nopipeline")) { pipeline = NO; continue; }
            NSError *err = nil;
            NSString *src = [NSString stringWithContentsOfFile:@(argv[i]) encoding:NSUTF8StringEncoding error:&err];
            if (!src) { printf("%s: cannot read: %s\n", argv[i], err.localizedDescription.UTF8String); failures++; continue; }
            MTLCompileOptions *opts = [MTLCompileOptions new];
            opts.mathMode = fast ? MTLMathModeFast : MTLMathModeSafe;
            double t0 = now();
            id<MTLLibrary> lib = [dev newLibraryWithSource:src options:opts error:&err];
            double t1 = now();
            if (!lib) {
                printf("%s: library FAILED after %.1f s: %s\n", argv[i], t1 - t0, err.localizedDescription.UTF8String);
                failures++;
                continue;
            }
            printf("%s: library in %.1f s\n", argv[i], t1 - t0);
            if (!pipeline) continue;
            id<MTLFunction> fn = [lib newFunctionWithName:@"main_entrypoint"];
            if (!fn) { printf("  no main_entrypoint\n"); continue; }
            t0 = now();
            id<MTLComputePipelineState> ps = [dev newComputePipelineStateWithFunction:fn error:&err];
            t1 = now();
            if (!ps) {
                printf("  pipeline FAILED after %.1f s: %s\n", t1 - t0, err.localizedDescription.UTF8String);
                failures++;
            } else
                printf("  pipeline in %.1f s, %lu threads max, %lu bytes threadgroup memory\n", t1 - t0,
                       (unsigned long)ps.maxTotalThreadsPerThreadgroup, (unsigned long)ps.staticThreadgroupMemoryLength);
            fflush(stdout);
        }
        return failures != 0;
    }
}
