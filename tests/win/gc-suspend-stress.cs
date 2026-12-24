// gc-suspend-stress: threads that allocate (so the garbage collector stops the world often) while they change
// memory protection and allocate and free memory through the system, as a game loading content does.
// Prints "ok" with step counts, or "HANG" when a thread makes no progress for ten seconds; a hang
// can stop the watchdog too, so run it with a time limit (docs/findings.md #143).
// Build with Wine Mono's mcs: mcs -platform:x86 -out:gc-suspend-stress.exe gc-suspend-stress.cs
// Usage: gc-suspend-stress.exe [seconds=20] [threads=4]; set MONO_GC_PARAMS=nursery-size=64k in the
// prefix's HKCU\Environment for frequent collections.
using System;
using System.Runtime.InteropServices;
using System.Threading;

static class P
{
    [DllImport("kernel32")] static extern IntPtr VirtualAlloc(IntPtr a, UIntPtr s, uint t, uint p);
    [DllImport("kernel32")] static extern bool VirtualProtect(IntPtr a, UIntPtr s, uint p, out uint o);
    [DllImport("kernel32")] static extern bool VirtualFree(IntPtr a, UIntPtr s, uint t);
    static long[] steps;
    static volatile bool stop;

    static void Work(object o)
    {
        int i = (int)o; uint old; var r = new Random(i);
        object[] keep = new object[64];
        while (!stop)
        {
            IntPtr p = VirtualAlloc(IntPtr.Zero, (UIntPtr)65536, 0x3000, 0x20);
            VirtualProtect(p, (UIntPtr)65536, 0x04, out old);
            Marshal.WriteByte(p, 1);
            VirtualProtect(p, (UIntPtr)65536, 0x20, out old);
            VirtualFree(p, UIntPtr.Zero, 0x8000);
            for (int k = 0; k < 16; k++) keep[r.Next(64)] = new byte[r.Next(16, 4096)];
            Interlocked.Increment(ref steps[i]);
        }
    }

    static int Main(string[] a)
    {
        int seconds = a.Length > 0 ? int.Parse(a[0]) : 20, n = a.Length > 1 ? int.Parse(a[1]) : 4;
        steps = new long[n];
        for (int i = 0; i < n; i++) new Thread(Work) { IsBackground = true }.Start(i);
        long[] last = new long[n]; int still = 0;
        for (int t = 0; t < seconds; t++)
        {
            Thread.Sleep(1000);
            bool moved = true;
            for (int i = 0; i < n; i++) { if (steps[i] == last[i]) moved = false; last[i] = steps[i]; }
            still = moved ? 0 : still + 1;
            if (still >= 10) { Console.WriteLine("HANG " + string.Join(" ", last)); Console.Out.Flush(); return 3; }
        }
        stop = true;
        Console.WriteLine("ok " + string.Join(" ", last) + " gcs=" + GC.CollectionCount(0));
        return 0;
    }
}
