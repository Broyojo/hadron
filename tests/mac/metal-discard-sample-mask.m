#import <Metal/Metal.h>
#include <stdio.h>
#include <string.h>

/* Metal's compiler crashes on a fragment function whose sample mask comes from a phi fed by a
 * discard_fragment() branch when a later branch does two device loads indexed by a flat input
 * (findings #123). MTLCompilerService dies with SIGSEGV in llvm::PHINode::removeIncomingValue
 * under the AGX visibility pass, and newRenderPipelineState fails with
 * XPC_ERROR_CONNECTION_INTERRUPTED. Five Nights at Freddy's: Help Wanted 2 hits it through DXMT.
 *
 * Builds three pipelines from plain MSL:
 *   phi     the mask is set inside the discard branch: Apple's front end emits a phi (crashes on
 *           macOS 27.2.1, M4)
 *   select  the same value written as a select, as DXMT now emits it: must compile
 *   nomask  the same shader without the sample mask output: must compile
 * Exit status: 0 when select and nomask compile, whatever phi does; 1 otherwise. The phi line
 * says whether this macOS still has the bug.
 *
 *   clang -fobjc-arc -framework Metal -framework Foundation -o metal-discard-sample-mask \
 *       tests/mac/metal-discard-sample-mask.m
 *   ./metal-discard-sample-mask
 *
 * Each run's sources carry a random token, so no shader cache answers for the compiler. */

static NSString *source(const char *variant, unsigned token)
{
    const char *mask_code, *mask_out, *mask_field;
    if (!strcmp(variant, "phi")) {
        mask_code = "uint m = 15;\n  if (int(k) > 1) { discard_fragment(); m = 0; }\n";
        mask_out = "  o.mask = m;\n";
        mask_field = "  uint mask [[sample_mask]];\n";
    } else if (!strcmp(variant, "select")) {
        mask_code = "if (int(k) > 1) discard_fragment();\n  uint m = select(15u, 0u, int(k) > 1);\n";
        mask_out = "  o.mask = m;\n";
        mask_field = "  uint mask [[sample_mask]];\n";
    } else {
        mask_code = "if (int(k) > 1) discard_fragment();\n";
        mask_out = "";
        mask_field = "";
    }
    return [NSString stringWithFormat:
        @"#include <metal_stdlib>\nusing namespace metal;\n"
         "struct VOut { float4 pos [[position]]; uint4 reg [[user(reg), flat]]; };\n"
         "vertex VOut vs_%u(uint vid [[vertex_id]]) {\n"
         "  VOut o; o.pos = float4(float(vid & 1), float(vid >> 1), 0, 1); o.reg = uint4(vid); return o;\n}\n"
         "struct FOut { float4 c [[color(0)]];\n%s};\n"
         "fragment FOut ps_%u(VOut in [[stage_in]], constant uint *cb [[buffer(0)]],\n"
         "                    device const uint *buf [[buffer(1)]]) {\n"
         "  uint k = cb[0];\n"
         "  %s"
         "  uint r = 0;\n"
         "  if (k > 7) { uint idx = in.reg.y; r = buf[idx] | buf[idx + 2]; }\n"
         "  FOut o; o.c = float4(as_type<float>(r), 0, 0, 0);\n%s"
         "  return o;\n}\n",
        token, mask_field, token, mask_code, mask_out];
}

static BOOL build(id<MTLDevice> dev, const char *variant, unsigned token)
{
    NSError *err = nil;
    id<MTLLibrary> lib = [dev newLibraryWithSource:source(variant, token) options:nil error:&err];
    if (!lib) {
        printf("%-7s library failed: %s\n", variant, err.localizedDescription.UTF8String);
        return NO;
    }
    MTLRenderPipelineDescriptor *desc = [MTLRenderPipelineDescriptor new];
    desc.vertexFunction = [lib newFunctionWithName:[NSString stringWithFormat:@"vs_%u", token]];
    desc.fragmentFunction = [lib newFunctionWithName:[NSString stringWithFormat:@"ps_%u", token]];
    desc.colorAttachments[0].pixelFormat = MTLPixelFormatRGBA16Float;
    id<MTLRenderPipelineState> pso = [dev newRenderPipelineStateWithDescriptor:desc error:&err];
    printf("%-7s %s%s\n", variant, pso ? "compiled" : "FAILED: ",
           pso ? "" : err.localizedDescription.UTF8String);
    return pso != nil;
}

int main(void)
{
    @autoreleasepool {
        id<MTLDevice> dev = MTLCreateSystemDefaultDevice();
        unsigned token = arc4random();
        build(dev, "phi", token);
        BOOL ok = build(dev, "select", token + 1);
        ok &= build(dev, "nomask", token + 2);
        return ok ? 0 : 1;
    }
}
