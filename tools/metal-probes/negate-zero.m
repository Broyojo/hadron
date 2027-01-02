/* Whether Metal keeps the sign of a zero that is negated under "#pragma METAL fp math_mode(safe)",
 * and what else gives the right value. Computes -(a - b) for a == b, which is -0.0, and 1 / -(a - b),
 * which is -inf: with unary minus, with -0.0 - x and by flipping the sign bit, in a library compiled
 * with each MTLCompileOptions.mathMode, without a pragma and with each.
 *
 *   clang -fobjc-arc -framework Foundation -framework Metal negate-zero.m -o negate-zero
 */
#import <Metal/Metal.h>

int main(void)
{
    id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
    id<MTLCommandQueue> queue = [dev newCommandQueue];
    NSString *modes[] = {@"safe", @"relaxed", @"fast"};   /* MTLMathModeSafe, Relaxed, Fast */
    NSString *pragmas[] = {@"", @"safe", @"relaxed"};
    printf("%-22s %-10s %-10s %-10s\n", "library, pragma", "-x", "-0.0 - x", "sign bit");
    for (int mode = 0; mode < 3; mode++)
        for (int p = 0; p < 3; p++) {
            NSString *pragma = p ? [NSString stringWithFormat:@"\n#pragma METAL fp math_mode(%@)\n", pragmas[p]] : @"";
            NSMutableString *src = [NSMutableString stringWithString:@"#include <metal_stdlib>\nusing namespace metal;\n"
                "kernel void f(device float *b [[buffer(0)]]) {\n"];
            NSString *negations[] = {@"-d", @"-0.0f - d", @"as_type<float>(as_type<uint>(d) ^ 0x80000000u)"};
            for (int i = 0; i < 3; i++)
                [src appendFormat:@"{ %@ float d = b[%d] - b[%d]; float n = %@; b[%d] = n; b[%d] = 1 / n; }\n",
                    pragma, 2 * i, 2 * i + 1, negations[i], 8 + i, 12 + i];
            [src appendString:@"}\n"];
            MTLCompileOptions *o = [MTLCompileOptions new];
            o.languageVersion = MTLLanguageVersion4_0;
            o.mathMode = (MTLMathMode)mode;
            NSError *e = nil;
            id<MTLLibrary> lib = [dev newLibraryWithSource:src options:o error:&e];
            id<MTLComputePipelineState> pipe = lib ? [dev newComputePipelineStateWithFunction:[lib newFunctionWithName:@"f"] error:&e] : nil;
            if (!pipe) { NSLog(@"%@", e); return 1; }
            id<MTLBuffer> buf = [dev newBufferWithLength:64 options:0];
            float *b = buf.contents;
            for (int i = 0; i < 8; i++) b[i] = 1;
            id<MTLCommandBuffer> cmd = [queue commandBuffer];
            id<MTLComputeCommandEncoder> enc = [cmd computeCommandEncoder];
            [enc setComputePipelineState:pipe];
            [enc setBuffer:buf offset:0 atIndex:0];
            [enc dispatchThreads:MTLSizeMake(1, 1, 1) threadsPerThreadgroup:MTLSizeMake(1, 1, 1)];
            [enc endEncoding]; [cmd commit]; [cmd waitUntilCompleted];
            if (cmd.error) { NSLog(@"%@", cmd.error); return 1; }
            printf("%-8s%-15s", modes[mode].UTF8String, p ? pragmas[p].UTF8String : "none");
            for (int i = 0; i < 3; i++) printf("%4g %-6g", b[8 + i], b[12 + i]);
            putchar('\n');
        }
    return 0;
}
