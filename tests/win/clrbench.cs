// clrbench: small .NET workloads of the kinds a game's frame runs, timed with Stopwatch.
// Built once per platform (x86, x64, anycpu) with Wine Mono's mcs; writes one line per test
// to the file named by its first argument.
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.IO;

struct Vec2 { public float X, Y; public Vec2(float x, float y) { X = x; Y = y; }
    public static Vec2 operator +(Vec2 a, Vec2 b) { return new Vec2(a.X + b.X, a.Y + b.Y); }
    public static Vec2 operator *(Vec2 a, float s) { return new Vec2(a.X * s, a.Y * s); } }

abstract class Ent { public abstract int Step(int v); }
class EntA : Ent { public override int Step(int v) { return v * 3 + 1; } }
class EntB : Ent { public override int Step(int v) { return v ^ (v >> 3); } }
class Obj { public int A, B; public Obj Next; }

static class P
{
    static long IntLoop(int n) { uint x = 2463534242u; long h = 0;
        for (int i = 0; i < n; i++) { x ^= x << 13; x ^= x >> 17; x ^= x << 5; h += x & 0xffff; } return h; }

    static double DoubleLoop(int n) { double x = 0.5, y = 0.25, s = 0;
        for (int i = 0; i < n; i++) { double d = x * x + y * y + 0.01; s += 1.0 / Math.Sqrt(d); x = x * 0.999 + 0.001; y = y * 0.998 + 0.002; } return s; }

    static float FloatVec(int n) { var p = new Vec2[1024]; var v = new Vec2[1024];
        for (int i = 0; i < 1024; i++) { p[i] = new Vec2(i, i * 0.5f); v[i] = new Vec2(0.1f, -0.2f); }
        for (int k = 0; k < n / 1024; k++) for (int i = 0; i < 1024; i++) { p[i] = p[i] + v[i] * 0.016f; if (p[i].Y < 0) v[i].Y = -v[i].Y; }
        float s = 0; for (int i = 0; i < 1024; i++) s += p[i].X + p[i].Y; return s; }

    static float FloatMath(int n) { float s = 0, a = 0.1f;
        for (int i = 0; i < n; i++) { s += (float)Math.Sin(a) * (float)Math.Cos(a * 0.5f); a += 0.0001f; } return s; }

    static long Tiles(int n) { int w = 4200, hgt = 1200; var t = new ushort[w * hgt]; var r = new Random(1);
        for (int i = 0; i < t.Length; i += 7) t[i] = (ushort)r.Next(500); long s = 0;
        for (int k = 0; k < n / (w * hgt / 16); k++) for (int y = 1; y < hgt - 1; y += 4) for (int x = 1; x < w - 1; x += 4)
            s += t[y * w + x] + t[(y - 1) * w + x] + t[(y + 1) * w + x] + t[y * w + x - 1] + t[y * w + x + 1];
        return s; }

    static long Tiles2D(int n) { int w = 4200, hgt = 1200; var t = new ushort[w, hgt]; long s = 0;
        for (int k = 0; k < n / (w * hgt / 16); k++) for (int x = 1; x < w - 1; x += 4) for (int y = 1; y < hgt - 1; y += 4)
            s += t[x, y] + t[x - 1, y] + t[x + 1, y] + t[x, y - 1] + t[x, y + 1];
        return s; }

    static long Virt(int n) { var e = new Ent[256]; for (int i = 0; i < 256; i++) e[i] = (i & 1) != 0 ? (Ent)new EntA() : new EntB();
        long s = 0; int v = 1; for (int i = 0; i < n; i++) { v = e[i & 255].Step(v); s += v; } return s; }

    static long Alloc(int n) { long s = 0; Obj head = null;
        for (int i = 0; i < n; i++) { var o = new Obj { A = i, B = i * 2, Next = (i & 63) != 0 ? head : null }; head = o; s += o.A; } return s; }

    static long Dict(int n) { var d = new Dictionary<int, int>(); for (int i = 0; i < 4096; i++) d[i * 7] = i;
        long s = 0; for (int i = 0; i < n; i++) { int v; if (d.TryGetValue((i & 4095) * 7, out v)) s += v; } return s; }

    static long Lists(int n) { var l = new List<int>(); long s = 0;
        for (int k = 0; k < n / 10000; k++) { l.Clear(); for (int i = 0; i < 10000; i++) l.Add(i); foreach (var x in l) s += x; } return s; }

    static void Main(string[] args)
    {
        var o = new StreamWriter(args[0]);
        o.WriteLine("ptr " + IntPtr.Size * 8 + " bit, " + Environment.Version);
        var tests = new KeyValuePair<string, Func<int, double>>[] {
            new KeyValuePair<string, Func<int, double>>("int", n => IntLoop(n)),
            new KeyValuePair<string, Func<int, double>>("double", n => DoubleLoop(n)),
            new KeyValuePair<string, Func<int, double>>("vec2", n => FloatVec(n)),
            new KeyValuePair<string, Func<int, double>>("sincos", n => FloatMath(n)),
            new KeyValuePair<string, Func<int, double>>("tiles1d", n => Tiles(n)),
            new KeyValuePair<string, Func<int, double>>("tiles2d", n => Tiles2D(n)),
            new KeyValuePair<string, Func<int, double>>("virtual", n => Virt(n)),
            new KeyValuePair<string, Func<int, double>>("alloc", n => Alloc(n)),
            new KeyValuePair<string, Func<int, double>>("dict", n => Dict(n)),
            new KeyValuePair<string, Func<int, double>>("list", n => Lists(n)),
        };
        foreach (var t in tests)
        {
            t.Value(100000); // JIT and warm
            double best = 1e9, r = 0;
            for (int rep = 0; rep < 3; rep++) { var sw = Stopwatch.StartNew(); r = t.Value(20000000); best = Math.Min(best, sw.Elapsed.TotalMilliseconds); }
            o.WriteLine(string.Format("{0,-8} {1,8:F1} ms  ({2})", t.Key, best, r));
            o.Flush();
        }
        o.Close();
    }
}
