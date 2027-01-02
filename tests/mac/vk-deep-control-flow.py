#!/usr/bin/env python3
"""Compute shaders whose control flow goes deeper than Metal's compiler takes braces (256), against
the same program run here (issue #287).

  vk-deep-control-flow.py <vk-compute> <driver dylib> <work dir> [case...]
  vk-deep-control-flow.py --list

A case is <shape>-<levels>[-<seed>]. Each of 64 invocations goes down a different number of levels.
Shapes: then, else, mixed (ifs inside ifs, on that side), return (an early return at every level),
loops (mixed, with some levels in loops that break, continue and return). Prints one line per case
and exits 1 if one failed, or 75 if the GPU tripwire stopped it.
"""
import random, struct, subprocess, sys, pathlib
from vk_guard import guard
sys.setrecursionlimit(100000)
M = 0xffffffff
DEFAULT = [f"{s}-{n}" for s in ("then", "else", "mixed", "return", "loops") for n in (40, 200, 260, 400)] + \
          ["then-700", "return-700"] + [f"loops-300-{s}" for s in range(2, 12)] + [f"mixed-300-{s}" for s in range(2, 8)]

class Break(Exception): pass
class Continue(Exception): pass
class Return(Exception): pass

# Statements: ("mix", a, c, s) ("if", cond, then, else) ("loop", id, n, body) ("break",) ("continue",) ("return",)
# Conditions: ("deep", level, inverted) ("bits", shift, value)
class Maker:
    def __init__(self, shape, levels, seed):
        self.r, self.shape, self.levels, self.loops = random.Random(f"{shape}{levels}{seed}"), shape, levels, 0
    def mix(self):
        return ("mix", self.r.randrange(1, 1 << 31) * 2 + 1, self.r.getrandbits(32), self.r.randrange(5, 17))
    def bits(self):
        return ("bits", self.r.randrange(0, 29), self.r.randrange(8))
    def small(self, in_loop):
        out = [self.mix()]
        if self.r.random() < .3:
            out.append(("if", self.bits(), [self.mix()], [self.mix()] if self.r.random() < .5 else []))
        if in_loop and self.r.random() < 6 / self.levels:
            out.append(("if", self.bits(), [self.mix(), (self.r.choice(["break", "continue"]),)], []))
        return out
    def level(self, i, in_loop):
        if i == self.levels: return [self.mix()]
        if self.shape == "return":
            return [self.mix(), ("if", ("deep", i, True), [self.mix(), ("return",)], [])] + self.level(i + 1, False)
        loop = self.shape == "loops" and self.loops < 6 and self.r.random() < 12 / self.levels
        self.loops += loop
        inner = [self.mix()] + self.level(i + 1, in_loop or loop) + self.small(in_loop or loop)
        if self.shape == "loops" and self.r.random() < .05:
            inner += [("if", self.bits(), [self.mix(), ("return",)], [])]
        if loop: inner = [("loop", i, 2, inner)]
        other = self.small(in_loop) if self.r.random() < .4 else []
        on_else = self.shape == "else" or self.shape in ("mixed", "loops") and self.r.random() < .5
        node = ("if", ("deep", i, True), other, inner) if on_else else ("if", ("deep", i, False), inner, other)
        return self.small(in_loop) + [node] + self.small(in_loop)

def glsl(body, out):
    for s in body:
        if s[0] == "mix": out.append(f"x = x * {s[1]}u + {s[2]}u; x ^= x >> {s[3]};")
        elif s[0] == "if":
            c = s[1]
            test = (f"d {'<=' if c[2] else '>'} data[{128 + c[1]}]" if c[0] == "deep" else f"((x >> {c[1]}) & 7u) == {c[2]}u")
            out.append(f"if ({test}) {{"); glsl(s[2], out)
            if s[3]: out.append("} else {"); glsl(s[3], out)
            out.append("}")
        elif s[0] == "loop":
            v = f"i{s[1]}"
            out.append(f"for (uint {v} = 0u; {v} < {s[2]}u; {v}++) {{ x += {v};"); glsl(s[3], out); out.append("}")
        elif s[0] == "return": out.append("return x;")
        else: out.append(s[0] + ";")

def run(body, st):
    for s in body:
        k = s[0]
        if k == "mix":
            x = (st["x"] * s[1] + s[2]) & M; st["x"] = x ^ x >> s[3]
        elif k == "if":
            c = s[1]
            t = (st["d"] > st["data"][128 + c[1]]) != c[2] if c[0] == "deep" else (st["x"] >> c[1] & 7) == c[2]
            run(s[2] if t else s[3], st)
        elif k == "loop":
            for i in range(s[2]):
                st["x"] = (st["x"] + i) & M
                try: run(s[3], st)
                except Continue: pass
                except Break: break
        else: raise {"break": Break, "continue": Continue, "return": Return}[k]

def case(name, tool, driver, work):
    shape, levels, *seed = name.split("-"); levels = int(levels)
    body = Maker(shape, levels, seed).level(0, False)
    src = ["#version 450", "layout(local_size_x = 64) in;", "layout(std430, binding = 0) buffer B { uint data[4096]; };",
           "uint f(uint x, uint d) {"]
    glsl(body, src)
    src += ["return x;", "}", "void main() {", "uint g = gl_LocalInvocationIndex;",
            "data[3072u + g] = f(data[g], data[64u + g]);", "}"]
    r = random.Random(name + "data")
    data = [r.getrandbits(32) for _ in range(64)] + [g * (levels + 1) // 63 for g in range(64)] + list(range(levels))
    want = []
    for g in range(64):
        st = {"x": data[g], "d": data[64 + g], "data": data}
        try: run(body, st)
        except Return: pass
        want.append(st["x"])
    base = work / name
    base.with_suffix(".comp").write_text("\n".join(src) + "\n")
    base.with_suffix(".bin").write_bytes(struct.pack(f"<{len(data)}I", *data))
    subprocess.run(["glslangValidator", "-V", "--target-env", "vulkan1.2", "--quiet", base.with_suffix(".comp"),
                    "-o", base.with_suffix(".spv")], check=True)
    p = subprocess.run([tool, driver, base.with_suffix(".spv"), base.with_suffix(".bin")], capture_output=True, text=True)
    base.with_suffix(".log").write_text(p.stdout + p.stderr)
    lines = p.stdout.splitlines()
    if p.returncode or len(lines) < 65:
        why = next((l for l in p.stderr.splitlines() if "error" in l), f"exit {p.returncode}")
        print(f"FAIL {name}: {lines[0] if lines else 'no output'}: {why[:150]}"); return False
    got = [int(w, 16) for w in lines[-64:][3072 // 64].split()]
    bad = [g for g in range(64) if got[g] != want[g]]
    print(f"{'FAIL' if bad else 'ok'} {name}: {lines[0]} ms" + (f", wrong in {len(bad)} of 64 invocations, first {bad[0]}" if bad else ""))
    return not bad

if sys.argv[1:] == ["--list"]: print("\n".join(DEFAULT)); sys.exit()
tool, driver, work = sys.argv[1:4]
work = pathlib.Path(work); work.mkdir(parents=True, exist_ok=True)
guard(work / "gpu-tripwire.log")
results = [case(n, tool, driver, work) for n in sys.argv[4:] or DEFAULT]
print(f"{sum(results)} of {len(results)} passed")
sys.exit(not all(results))
