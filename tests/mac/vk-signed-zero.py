#!/usr/bin/env python3
"""The sign of zero, infinities and NaNs in a shader with SignedZeroInfNanPreserve, which Vulkan says
"must not be ignored" by OpFNegate, OpFAdd, OpFSub, OpFMul, OpFDiv, OpDot, OpIsNan, OpIsInf and the
comparisons (Vulkan specification, "Precision and Operation of SPIR-V Instructions").

  vk-signed-zero.py <vk-compute> <driver dylib> <work dir>

Each case is computed in a shader without NoContraction and in one with it ("precise"); in one shader
the compiler would merge the two. The last round uses shader_float_controls2 instead, with no fast-math
flag allowed ("fc2"); that binds the functions of EXTRA too. 16-bit cases repeat the 32-bit ones. Exits 1 if a value is wrong, or 75 if the GPU tripwire stopped it.
"""
import os, re, struct, subprocess, sys, pathlib
from vk_guard import guard
NAN, INF = float("nan"), float("inf")
Z, N = "00000000", "80000000"
T, F = "00000001", "00000000"
CASES = [  # name, expression, a, b, expected 32-bit word ("nan": any NaN)
    ("-(a - b)", "-(a - b)", 1, 1, N), ("-(a + b)", "-(a + b)", 1, -1, N), ("-(a - b), 3 - 1", "-(a - b)", 3, 1, "c0000000"),
    ("-a - b", "-a - b", 1, -1, Z), ("a + 0", "a + F(0.0)", -0.0, 0, Z), ("0 - a", "F(0.0) - a", 0.0, 0, Z),
    ("a - 0", "a - F(0.0)", -0.0, 0, N), ("a * b + 0", "a * b + F(0.0)", -0.0, 5, Z), ("a / b + 0", "a / b + F(0.0)", -0.0, 5, Z), ("0 / a", "F(0.0) / a", -5, 0, N),
    ("1 / a, -0", "F(1.0) / a", -0.0, 0, "ff800000"), ("1 / a, -inf", "F(1.0) / a", -INF, 0, N), ("1 / (1 / a)", "F(1.0) / (F(1.0) / a)", -INF, 0, "ff800000"),
    ("a / b, -0 / -5", "a / b", -0.0, -5, Z), ("-(a / b)", "-(a / b)", 0.0, 5, N), ("-a / b + 0", "-a / b + F(0.0)", 0.0, 5, Z),
    ("0 - a / b", "F(0.0) - a / b", 0.0, 5, Z), ("a / b - b / a, 1", "-(a / b - b / a)", 2, 2, N), ("a / b * 0", "a / b * F(0.0)", -2, 2, N), ("a + -0", "a + F(-0.0)", -0.0, 0, N), ("-(a*b - b*a)", "-(a * b - b * a)", 3, 7, N),
    ("a * 0, a = -1", "a * F(0.0)", -1, 0, N), ("a * 0, NaN", "a * F(0.0)", NAN, 0, "nan"), ("a * 0, inf", "a * F(0.0)", INF, 0, "nan"),
    ("-(a * b)", "-(a * b)", 0.0, 5, N), ("-a", "-a", 0.0, 0, N), ("-dot", "-dot(V(a, b), V(b, -a))", 3, 7, N),
    ("1 / -(a - b)", "F(1.0) / -(a - b)", 1, 1, "ff800000"), ("a / a, 0", "a / a", 0.0, 0, "nan"),
    ("isnan(-a)", "B(isnan(-a))", NAN, 0, T), ("isinf(-a)", "B(isinf(-a))", INF, 0, T), ("isnan(-(a + b))", "B(isnan(-(a + b)))", INF, -INF, T),
    ("isnan(a * b)", "B(isnan(a * b))", 0.0, INF, T), ("-a < b, NaN", "B(-a < b)", NAN, 1, F), ("!(-a < b), NaN", "B(!(-a < b))", NAN, 1, T),
    ("-a != -a, NaN", "B(-a != -a)", NAN, 1, T), ("a > 0 ? a : -a", "(a > F(0.0) ? a : -a)", 0.0, 0, N),
    ("a < 0 ? -a : a", "(a < F(0.0) ? -a : a)", -0.0, 0, N), ("a < b ? a : b, zeros", "(a < b ? a : b)", -0.0, 0.0, Z),
    ("a < b ? a : b, NaN", "(a < b ? a : b)", NAN, 2, "40000000"), ("b < a ? a : b, zeros", "(b < a ? a : b)", 0.0, -0.0, N),
]
EXTRA = [
    ("a - a, inf", "a - a", INF, 0, "nan"),
    ("isnan(abs(a))", "B(isnan(abs(a)))", NAN, 0, T), ("isnan(floor(a))", "B(isnan(floor(a)))", NAN, 0, T), ("isnan(trunc(a))", "B(isnan(trunc(a)))", NAN, 0, T),
    ("isnan(roundEven(a))", "B(isnan(roundEven(a)))", NAN, 0, T), ("isnan(fract(a))", "B(isnan(fract(a)))", NAN, 0, T), ("isnan(sqrt(a))", "B(isnan(sqrt(a)))", NAN, 0, T),
    ("isnan(sin(a))", "B(isnan(sin(a)))", NAN, 0, T), ("isnan(exp2(a))", "B(isnan(exp2(a)))", NAN, 0, T), ("isnan(fma(a, b, a))", "B(isnan(fma(a, b, a)))", INF, 0, T),
    ("isinf(log2(a))", "B(isinf(log2(a)))", 0.0, 0, T), ("isinf(abs(a))", "B(isinf(abs(a)))", -INF, 0, T), ("isinf(floor(a))", "B(isinf(floor(a)))", -INF, 0, T),
    ("trunc(-0.5)", "trunc(a)", -0.5, 0, N), ("1 / trunc(-0.5)", "F(1.0) / trunc(a)", -0.5, 0, "ff800000"), ("1 / ceil(-0.5)", "F(1.0) / ceil(a)", -0.5, 0, "ff800000"),
    ("1 / roundEven(-0.25)", "F(1.0) / roundEven(a)", -0.25, 0, "ff800000"), ("1 / abs(-0)", "F(1.0) / abs(a)", -0.0, 0, "7f800000"), ("-fma(a, b, -a)", "-fma(a, b, -a)", 3, 1, N),
]
tool, driver, work = sys.argv[1:4]
work = pathlib.Path(work); work.mkdir(parents=True, exist_ok=True)
guard(work / "gpu-tripwire.log")
data = [w for c in CASES + EXTRA for w in struct.unpack("<2I", struct.pack("<2f", c[2], c[3]))]
base, bad = work / "signed-zero", 0
base.with_suffix(".bin").write_bytes(struct.pack(f"<{len(data)}I", *data))
for bits, q in ((32, ""), (32, "precise "), (16, ""), (16, "precise "), (32, "fc2"), (16, "fc2")):
    cases = CASES + EXTRA if q == "fc2" else CASES
    src = ["#version 450", "#extension GL_EXT_spirv_intrinsics : require", "#extension GL_EXT_shader_explicit_arithmetic_types : require",
           f'spirv_execution_mode(extensions = ["SPV_KHR_float_controls"], capabilities = [4466], 4461, {bits});',
           "layout(local_size_x = 1) in;", "layout(std430, binding = 0) buffer Buf { uint data[4096]; };",
           f"#define F float{bits}_t", f"#define V f{bits}vec2", "#define B(x) ((x) ? F(1.0) : F(0.0))", "void main() {"]
    for i, (name, expr, *_ ) in enumerate(cases):
        src.append(f"{{ F a = F(uintBitsToFloat(data[{2 * i}])), b = F(uintBitsToFloat(data[{2 * i + 1}])); {'' if q == 'fc2' else q}F r = {expr}; "
                   f"data[{1024 + i}] = " + ("floatBitsToUint(r)" if bits == 32 else "uint(float16BitsToUint16(r))") + "; }")
    src.append("}")
    base.with_suffix(".comp").write_text("\n".join(src) + "\n")
    subprocess.run(["glslangValidator", "-V", "--target-env", "vulkan1.2", "--quiet", base.with_suffix(".comp"), "-o", base.with_suffix(".spv")], check=True)
    if q == "fc2":
        asm = subprocess.run(["spirv-dis", "--raw-id", base.with_suffix(".spv")], check=True, capture_output=True, text=True).stdout
        kind = re.search(rf"(%\d+) = OpTypeFloat {bits}\n", asm)[1]
        asm = re.sub(r"(%\d+) = OpTypeInt 32 0\n", r"\g<0>%9999 = OpConstant \1 0\n", asm)
        asm = asm.replace('SPV_KHR_float_controls"', 'SPV_KHR_float_controls2"').replace("SignedZeroInfNanPreserve\n", "FloatControls2\n")
        asm = re.sub(r"OpExecutionMode (%\d+) SignedZeroInfNanPreserve \d+", rf"OpExecutionModeId \1 FPFastMathDefault {kind} %9999", asm)
        subprocess.run(["spirv-as", "--target-env", "vulkan1.3", "--preserve-numeric-ids", "-", "-o", base.with_suffix(".spv")], check=True, input=asm, text=True)
        subprocess.run(["spirv-val", "--target-env", "vulkan1.3", base.with_suffix(".spv")], check=True)
    p = subprocess.run([tool, driver, base.with_suffix(".spv"), base.with_suffix(".bin")], capture_output=True, text=True,
                       env={**os.environ, **({"VK_COMPUTE_FLOAT_CONTROLS2": "1"} if q == "fc2" else {})})
    (work / f"signed-zero-{bits}-{q.strip() or 'plain'}.log").write_text(p.stdout + p.stderr)
    if p.returncode: sys.exit(f'{bits} {q}: ' + p.stdout[-300:] + p.stderr[-300:])
    words = [int(w, 16) for l in p.stdout.splitlines()[-64:] for w in l.split()][1024:]
    for i, (name, _, _, _, want) in enumerate(cases):
        v = struct.unpack("<f", struct.pack("<I", words[i]))[0] if bits == 32 else struct.unpack("<e", struct.pack("<H", words[i]))[0]
        if want == "nan": ok = v != v
        else:
            w = float(int(want, 16)) if want == T else struct.unpack(">f", bytes.fromhex(want))[0]
            ok = struct.pack("<d", v) == struct.pack("<d", w)
        if not ok:
            bad += 1; print(f"WRONG {bits}-bit {q or 'plain ':8}{name}: {v}, expected {want if want == 'nan' else w}")
print(f"{bad} of {6 * len(CASES) + 2 * len(EXTRA)} values wrong")
sys.exit(bad != 0)
