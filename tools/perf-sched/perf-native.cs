// Shared native code of perf-info.ps1, perf-bench.ps1 and perf-preset.ps1.
// C# 5 (Windows PowerShell 5.1 compiles it).  SPDX-License-Identifier: GPL-2.0-only
using System;
using System.Collections.Generic;
using System.Runtime.CompilerServices;
using System.Runtime.InteropServices;
using System.Threading;
using System.Diagnostics;

public static unsafe class RkPerf
{
    // ---- topology and per-core counters ------------------------------------
    [DllImport("kernel32.dll")] static extern IntPtr GetCurrentThread();
    [DllImport("kernel32.dll")] static extern IntPtr GetCurrentProcess();
    [DllImport("kernel32.dll")] static extern int GetCurrentProcessorNumber();
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern UIntPtr SetThreadAffinityMask(IntPtr t, UIntPtr mask);
    [DllImport("kernel32.dll")] static extern bool SetThreadPriority(IntPtr t, int p);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool GetSystemCpuSetInformation(byte* buf, int len, out int ret, IntPtr proc, int flags);
    [DllImport("ntdll.dll")] static extern int NtQuerySystemInformation(int cls, byte* buf, int len, out int ret);
    [DllImport("powrprof.dll")] static extern int CallNtPowerInformation(int level, IntPtr i, int il, byte* o, int ol);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] static extern bool SetForegroundWindow(IntPtr h);

    public class Cpu { public int Index, Efficiency, Scheduling, Cache; public bool Parked; }

    public static Cpu[] Cpus()
    {
        int need;
        GetSystemCpuSetInformation(null, 0, out need, GetCurrentProcess(), 0);
        byte[] b = new byte[need];
        List<Cpu> l = new List<Cpu>();
        fixed (byte* p = b)
        {
            if (!GetSystemCpuSetInformation(p, need, out need, GetCurrentProcess(), 0)) return new Cpu[0];
            for (int o = 0; o < need; o += *(int*)(p + o))
            {
                Cpu c = new Cpu();
                c.Index = p[o + 14]; c.Cache = p[o + 16]; c.Efficiency = p[o + 18];
                c.Parked = (p[o + 19] & 1) != 0; c.Scheduling = p[o + 20];
                l.Add(c);
            }
        }
        l.Sort(delegate(Cpu x, Cpu y) { return x.Index.CompareTo(y.Index); });
        return l.ToArray();
    }

    // MaxMhz, CurrentMhz, MhzLimit as Windows reports them, per core
    public static int[][] Reported()
    {
        int n = Environment.ProcessorCount;
        byte[] b = new byte[n * 24];
        int[][] r = new int[n][];
        fixed (byte* p = b)
        {
            CallNtPowerInformation(11, IntPtr.Zero, 0, p, b.Length);
            for (int i = 0; i < n; i++)
            {
                int* q = (int*)(p + i * 24);
                r[i] = new int[] { q[1], q[2], q[3] };
            }
        }
        return r;
    }

    // Per core: idle, dpc, interrupt time (100 ns), interrupts, DPCs, context switches
    public static long[][] Snap()
    {
        int n = Environment.ProcessorCount, ret;
        byte[] a = new byte[n * 48], c = new byte[n * 24];
        long[][] r = new long[n][];
        fixed (byte* p = a) fixed (byte* q = c)
        {
            NtQuerySystemInformation(8, p, a.Length, out ret);
            NtQuerySystemInformation(23, q, c.Length, out ret);
            long now = Stopwatch.GetTimestamp();
            for (int i = 0; i < n; i++)
            {
                long* t = (long*)(p + i * 48);
                uint* u = (uint*)(q + i * 24);
                r[i] = new long[] { t[0], t[3], t[4], *(uint*)(p + i * 48 + 40), u[1], u[0], now };
            }
        }
        return r;
    }

    // Per core between two snaps: busy %, DPC %, interrupt %, interrupts/s, DPCs/s, switches/s
    public static double[][] Diff(long[][] a, long[][] b)
    {
        double[][] r = new double[a.Length][];
        for (int i = 0; i < a.Length; i++)
        {
            double s = (b[i][6] - a[i][6]) / (double)Stopwatch.Frequency, h = s * 1e7 / 100;
            r[i] = new double[] {
                Math.Max(0, 100 - (b[i][0] - a[i][0]) / h), (b[i][1] - a[i][1]) / h, (b[i][2] - a[i][2]) / h,
                (uint)(b[i][3] - a[i][3]) / s, (uint)(b[i][4] - a[i][4]) / s, (uint)(b[i][5] - a[i][5]) / s };
        }
        return r;
    }

    // ---- power plan --------------------------------------------------------
    [DllImport("powrprof.dll")] static extern uint PowerGetActiveScheme(IntPtr r, out IntPtr g);
    [DllImport("powrprof.dll")] static extern uint PowerSetActiveScheme(IntPtr r, ref Guid g);
    [DllImport("powrprof.dll")] static extern uint PowerReadACValueIndex(IntPtr r, ref Guid s, ref Guid sub, ref Guid set, out uint v);
    [DllImport("powrprof.dll")] static extern uint PowerWriteACValueIndex(IntPtr r, ref Guid s, ref Guid sub, ref Guid set, uint v);
    [DllImport("powrprof.dll", EntryPoint = "PowerGetEffectiveOverlayScheme")] static extern uint GetOverlay(out Guid g);
    [DllImport("kernel32.dll")] static extern IntPtr LocalFree(IntPtr p);
    static Guid SubProcessor = new Guid("54533251-82be-4824-96c1-47b60b740d00");

    public static Guid ActiveScheme()
    {
        IntPtr p;
        uint e = PowerGetActiveScheme(IntPtr.Zero, out p);
        if (e != 0) throw new System.ComponentModel.Win32Exception((int)e);
        Guid g = (Guid)Marshal.PtrToStructure(p, typeof(Guid));
        LocalFree(p);
        return g;
    }
    public static string Overlay()
    {
        try { Guid g; return GetOverlay(out g) == 0 ? g.ToString() : "?"; }
        catch (EntryPointNotFoundException) { return "none"; }
    }
    // -1: this Windows has no such setting
    public static long ReadCpuSetting(Guid scheme, Guid setting)
    {
        uint v;
        return PowerReadACValueIndex(IntPtr.Zero, ref scheme, ref SubProcessor, ref setting, out v) == 0 ? (long)v : -1;
    }
    public static uint WriteCpuSetting(Guid scheme, Guid setting, uint v)
    {
        return PowerWriteACValueIndex(IntPtr.Zero, ref scheme, ref SubProcessor, ref setting, v);
    }
    public static uint Activate(Guid scheme) { return PowerSetActiveScheme(IntPtr.Zero, ref scheme); }

    // ---- real clock: a chain of 1-cycle dependent operations ----------------
    const int ChainOps = 256;

    [MethodImpl(MethodImplOptions.NoInlining)]
    static ulong Chain(long n, ulong a, ulong b)
    {
        ulong x = a;
        for (; n > 0; n--)
        {
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
            x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;x^=a;x+=b;
        }
        return x;
    }

    static ulong sink;
    static double UsPerTick = 1e6 / Stopwatch.Frequency;

    // MHz over one run of n*256 cycles
    static double ChainMhz(long n)
    {
        long t = Stopwatch.GetTimestamp();
        sink += Chain(n, (ulong)t, 0x9E3779B97F4A7C15UL);
        return n * ChainOps / ((Stopwatch.GetTimestamp() - t) * UsPerTick);
    }

    static double Pct(List<double> l, double p)
    {
        if (l.Count == 0) return 0;
        List<double> s = new List<double>(l);
        s.Sort();
        return s[Math.Min(s.Count - 1, (int)(p * s.Count))];
    }

    static void Pin(int cpu) { SetThreadAffinityMask(GetCurrentThread(), (UIntPtr)(1UL << cpu)); }

    delegate void Work();
    static Exception failed;
    static Thread Go(int cpu, Work w)
    {
        Thread t = new Thread(delegate()
        {
            Thread.BeginThreadAffinity();
            if (cpu >= 0) Pin(cpu);
            try { w(); } catch (Exception e) { failed = e; }
        });
        t.IsBackground = true;
        t.Start();
        return t;
    }
    static void Run(int cpu, Work w)
    {
        Go(cpu, w).Join();
        if (failed != null) { Exception e = failed; failed = null; throw e; }
    }

    public static double CoreMhz(int cpu, int ms)
    {
        List<double> l = new List<double>();
        Run(cpu, delegate()
        {
            Stopwatch w = Stopwatch.StartNew();
            while (w.ElapsedMilliseconds < ms)
            {
                double m = ChainMhz(1000);
                if (w.ElapsedMilliseconds > ms / 2) l.Add(m);
            }
        });
        return Pct(l, 0.5);
    }

    // All cores loaded: [core][second] median MHz
    public static double[][] AllCore(int seconds)
    {
        int n = Environment.ProcessorCount;
        double[][] r = new double[n][];
        Thread[] t = new Thread[n];
        for (int i = 0; i < n; i++)
        {
            int c = i;
            r[c] = new double[seconds];
            t[c] = Go(c, delegate()
            {
                for (int s = 0; s < seconds; s++)
                {
                    List<double> l = new List<double>();
                    Stopwatch w = Stopwatch.StartNew();
                    while (w.ElapsedMilliseconds < 1000) l.Add(ChainMhz(1000));
                    r[c][s] = Pct(l, 0.5);
                }
            });
        }
        foreach (Thread x in t) x.Join();
        return r;
    }

    // After idleMs of sleep: MHz of the first 5 chunks, final MHz, ms to 95 % of final,
    // MHz Windows reports at the end
    public static double[] Ramp(int cpu, int idleMs, int runMs)
    {
        double[] r = new double[4];
        Run(cpu, delegate()
        {
            ChainMhz(10);
            List<double> m = new List<double>(100000), at = new List<double>(100000);
            Thread.Sleep(idleMs);
            long t0 = Stopwatch.GetTimestamp();
            for (; ; )
            {
                double ms = (Stopwatch.GetTimestamp() - t0) * UsPerTick / 1000;
                if (ms > runMs) break;
                at.Add(ms);
                m.Add(ChainMhz(400));
            }
            r[3] = Reported()[cpu][1];
            double fin = Pct(m.GetRange(m.Count * 3 / 4, m.Count - m.Count * 3 / 4), 0.5);
            r[0] = Pct(m.GetRange(0, 5), 0.5);
            r[1] = fin;
            r[2] = -1;
            for (int i = 0; i + 2 < m.Count; i++)
                if (m[i] >= .95 * fin && m[i + 1] >= .95 * fin && m[i + 2] >= .95 * fin) { r[2] = at[i]; break; }
        });
        return r;
    }

    // ---- where an unpinned thread runs --------------------------------------
    [StructLayout(LayoutKind.Sequential)] struct Throttle { public uint Version, Control, State; }
    [DllImport("kernel32.dll")] static extern bool SetThreadInformation(IntPtr t, int cls, ref Throttle v, int len);
    [DllImport("winmm.dll")] static extern uint timeBeginPeriod(uint ms);
    [DllImport("winmm.dll")] static extern uint timeEndPeriod(uint ms);

    public static volatile bool PlaceDone;

    // qos: 0 as Windows decides, 1 high, 2 eco.  burst: 5M cycles of work every ~16 ms,
    // like a UI thread; otherwise one thread that never sleeps.
    // Returns: % of run time on bigMask cores, core changes, median and 95th percentile
    // ms of a burst (0 when not burst).
    public static double[] Place(ulong bigMask, int seconds, bool burst, int qos)
    {
        double[] r = new double[4];
        PlaceDone = false;
        Run(-1, delegate()
        {
            if (qos != 0)
            {
                Throttle h = new Throttle();
                h.Version = 1; h.Control = 1; h.State = qos == 2 ? 1u : 0u;
                SetThreadInformation(GetCurrentThread(), 3, ref h, 12);
            }
            timeBeginPeriod(1);
            double big = 0, all = 0;
            int last = -1, moves = 0;
            List<double> len = new List<double>();
            Stopwatch w = Stopwatch.StartNew();
            while (w.ElapsedMilliseconds < seconds * 1000)
            {
                long b0 = Stopwatch.GetTimestamp();
                for (int i = 0; i < 50; i++)
                {
                    int c = GetCurrentProcessorNumber();
                    long t = Stopwatch.GetTimestamp();
                    sink += Chain(390, (ulong)t, 3);
                    double d = Stopwatch.GetTimestamp() - t;
                    all += d;
                    if ((bigMask >> c & 1) != 0) big += d;
                    if (last >= 0 && c != last) moves++;
                    last = c;
                }
                if (!burst) continue;
                double ms = (Stopwatch.GetTimestamp() - b0) * UsPerTick / 1000;
                len.Add(ms);
                Thread.Sleep(Math.Max(1, 16 - (int)ms));
            }
            timeEndPeriod(1);
            r[0] = 100 * big / all; r[1] = moves; r[2] = Pct(len, 0.5); r[3] = Pct(len, 0.95);
        });
        PlaceDone = true;
        return r;
    }

    // ---- memory --------------------------------------------------------------
    [DllImport("ucrtbase.dll", CallingConvention = CallingConvention.Cdecl)] static extern IntPtr memcpy(byte* d, byte* s, UIntPtr n);
    [DllImport("ucrtbase.dll", CallingConvention = CallingConvention.Cdecl)] static extern IntPtr memset(byte* d, int v, UIntPtr n);
    [DllImport("kernel32.dll", SetLastError = true)] static extern byte* VirtualAlloc(IntPtr a, UIntPtr n, uint t, uint p);
    [DllImport("kernel32.dll")] static extern bool VirtualFree(byte* a, UIntPtr n, uint t);
    static byte* Alloc(long n)
    {
        byte* p = VirtualAlloc(IntPtr.Zero, (UIntPtr)(ulong)n, 0x3000, 4);
        if (p == null) throw new OutOfMemoryException();
        memset(p, 1, (UIntPtr)(ulong)n);
        return p;
    }
    static void Free(byte* p) { VirtualFree(p, UIntPtr.Zero, 0x8000); }

    [MethodImpl(MethodImplOptions.NoInlining)]
    static ulong Sum(byte* p, long n)
    {
        ulong a = 0, b = 0, c = 0, d = 0;
        for (byte* e = p + n; p < e; p += 64)
        {
            ulong* q = (ulong*)p;
            a += q[0]; b += q[1]; c += q[2]; d += q[3];
            a += q[4]; b += q[5]; c += q[6]; d += q[7];
        }
        return a + b + c + d;
    }

    // GB/s (10^9 bytes of source read or destination written), all cores in the list
    // at once.  op: 0 read, 1 write (memset), 2 copy (memcpy)
    public static double Bandwidth(int[] cpus, int op, int ms)
    {
        const long N = 32 << 20;
        double[] g = new double[cpus.Length];
        Thread[] t = new Thread[cpus.Length];
        Barrier bar = new Barrier(cpus.Length);
        for (int i = 0; i < cpus.Length; i++)
        {
            int k = i;
            t[k] = Go(cpus[k], delegate()
            {
                byte* a = Alloc(N), b = Alloc(N);
                bar.SignalAndWait();
                Stopwatch w = Stopwatch.StartNew();
                long done = 0;
                while (w.ElapsedMilliseconds < ms)
                {
                    if (op == 0) sink += Sum(a, N);
                    else if (op == 1) memset(b, 2, (UIntPtr)(ulong)N);
                    else memcpy(b, a, (UIntPtr)(ulong)N);
                    done += N;
                }
                g[k] = done / w.Elapsed.TotalSeconds / 1e9;
                Free(a); Free(b);
            });
        }
        double s = 0;
        foreach (Thread x in t) x.Join();
        foreach (double x in g) s += x;
        return s;
    }

    [MethodImpl(MethodImplOptions.NoInlining)]
    static byte* Chase(byte* p, long n)
    {
        for (; n > 0; n -= 8)
        {
            p = *(byte**)p; p = *(byte**)p; p = *(byte**)p; p = *(byte**)p;
            p = *(byte**)p; p = *(byte**)p; p = *(byte**)p; p = *(byte**)p;
        }
        return p;
    }

    // ns per dependent load over a random cycle through every line of the buffer
    public static double Latency(int cpu, int bytes, int ms)
    {
        double r = 0;
        Run(cpu, delegate()
        {
            int n = bytes / 64;
            byte* a = Alloc(bytes);
            int[] o = new int[n];
            for (int i = 0; i < n; i++) o[i] = i;
            Random rnd = new Random(1);
            for (int i = n - 1; i > 0; i--) { int j = rnd.Next(i); int x = o[i]; o[i] = o[j]; o[j] = x; }
            for (int i = 0; i < n; i++) *(byte**)(a + 64L * i) = a + 64L * o[i];
            byte* p = Chase(a, n);
            Stopwatch w = Stopwatch.StartNew();
            long done = 0;
            while (w.ElapsedMilliseconds < ms) { p = Chase(p, 80000); done += 80000; }
            r = w.Elapsed.TotalMilliseconds * 1e6 / done;
            sink += (ulong)p;
            Free(a);
        });
        return r;
    }

    // ---- background load for the tests above ---------------------------------
    static volatile bool stop;
    static Thread load;
    public static void LoadStart(int cpu, bool burst)
    {
        stop = false;
        load = Go(cpu, delegate()
        {
            while (!stop)
            {
                sink += Chain(20000, 7, 3);
                if (burst) Thread.Sleep(15);
            }
        });
    }
    // ---- is the firmware's poll timer alive ------------------------------------
    // On the RK3588 the firmware answers Windows' clock requests from a timer
    // interrupt taken at EL3, every 500 us while requests come and every 2 ms
    // otherwise.  Each one is a short gap in a thread that only reads the time.
    // One such thread per core; the gaps of all cores are searched for pairs
    // exactly one period apart.  Returns pairs/s for 500 us, 1 ms and 2 ms, less
    // the pairs found at an unrelated distance; gaps/s; the number of cores with a
    // 2 ms train of their own (Windows' tick); and the share of 2 ms periods with a
    // gap at one phase once those are taken away.
    public static double[] Ticks(int ms)
    {
        int n = Environment.ProcessorCount;
        long f = Stopwatch.Frequency, start = Stopwatch.GetTimestamp() + f / 20, end = start + f * ms / 1000;
        long[][] at = new long[n][];
        int[] cnt = new int[n];
        Thread[] t = new Thread[n];
        for (int i = 0; i < n; i++)
        {
            int c = i;
            at[c] = new long[200000];
            t[c] = Go(c, delegate()
            {
                SetThreadPriority(GetCurrentThread(), 15);
                long[] a = at[c];
                int k = 0;
                long prev = Stopwatch.GetTimestamp(), min = f / 1000000;
                while (prev < end)
                {
                    long x = Stopwatch.GetTimestamp();
                    if (x - prev > min && prev > start && k < a.Length) a[k++] = x;
                    prev = x;
                }
                cnt[c] = k;
            });
        }
        foreach (Thread x in t) x.Join();
        List<long> l = new List<long>();
        for (int i = 0; i < n; i++) for (int k = 0; k < cnt[i]; k++) l.Add(at[i][k]);
        l.Sort();
        double[] r = new double[6];
        int[] us = new int[] { 500, 1000, 2000 };
        for (int i = 0; i < 3; i++) r[i] = Math.Max(0, Pairs(l, us[i]) - (Pairs(l, us[i] - 83) + Pairs(l, us[i] + 83)) / 2.0) * 1000 / ms;
        r[3] = l.Count * 1000.0 / ms;
        // Take each core's own strongest 2 ms train away (Windows' tick), then look
        // at what is left of all cores together
        List<long> rest = new List<long>();
        for (int i = 0; i < n; i++)
        {
            List<long> c = new List<long>();
            for (int k = 0; k < cnt[i]; k++) c.Add(at[i][k]);
            double share;
            int m = Train(c, ms, out share);
            if (share >= .6) r[4]++;
            foreach (long x in c)
            {
                int d = Math.Abs(Bin(x) - m);
                if (share < .6 || Math.Min(d, Bins - d) > 3) rest.Add(x);
            }
        }
        rest.Sort();
        Train(rest, ms, out r[5]);
        return r;
    }
    const int Bins = 100;                       // of 20 us in 2 ms
    static int Bin(long t) { long p = Stopwatch.Frequency / 500; return (int)(t % p * Bins / p); }
    // the phase within 2 ms with a gap in the most periods, and in what share of them
    static int Train(List<long> l, int ms, out double share)
    {
        int[] seen = new int[Bins];
        long[] last = new long[Bins];
        foreach (long x in l)
        {
            long period = x / (Stopwatch.Frequency / 500);
            for (int k = -1; k <= 1; k++)       // the neighbours too, for a train on an edge
            {
                int c = (Bin(x) + k + Bins) % Bins;
                if (last[c] != period) { last[c] = period; seen[c]++; }
            }
        }
        int m = 0;
        for (int i = 1; i < Bins; i++) if (seen[i] > seen[m]) m = i;
        share = seen[m] / (ms / 2.0);
        return m;
    }
    static int Pairs(List<long> l, int us)
    {
        long d = Stopwatch.Frequency * us / 1000000, tol = Stopwatch.Frequency * 3 / 1000000;
        int j = 0, n = 0;
        for (int i = 0; i < l.Count; i++)
        {
            while (j < l.Count && l[j] < l[i] + d - tol) j++;
            if (j < l.Count && l[j] <= l[i] + d + tol) n++;
        }
        return n;
    }

    // ---- a window in front, also when started from a task --------------------
    [DllImport("user32.dll")] static extern void keybd_event(byte k, byte s, uint f, UIntPtr x);
    public static void Front(IntPtr h)
    {
        // Windows lets a process that has just had input take the foreground
        keybd_event(0x12, 0, 0, UIntPtr.Zero); keybd_event(0x12, 0, 2, UIntPtr.Zero);
        SetForegroundWindow(h);
    }

    // One thread per core given, each with a load of its own that jumps to another
    // random share of the time every 60 to 300 ms: many different clock changes.
    public static void Vary(int[] cpus, int ms)
    {
        Thread[] t = new Thread[cpus.Length];
        timeBeginPeriod(1);
        for (int i = 0; i < cpus.Length; i++)
        {
            int k = i;
            t[k] = Go(cpus[k], delegate()
            {
                Random rnd = new Random(Environment.TickCount + k * 7919);
                Stopwatch all = Stopwatch.StartNew();
                while (all.ElapsedMilliseconds < ms)
                {
                    int busy = rnd.Next(11);            // of 10 ms
                    Stopwatch w = Stopwatch.StartNew();
                    int hold = rnd.Next(60, 300);
                    while (w.ElapsedMilliseconds < hold)
                    {
                        Stopwatch b = Stopwatch.StartNew();
                        while (b.ElapsedMilliseconds < busy) sink += Chain(100, 7, 3);
                        if (busy < 10) Thread.Sleep(10 - busy);
                    }
                }
            });
        }
        foreach (Thread x in t) x.Join();
        timeEndPeriod(1);
    }

    public static void LoadStop() { stop = true; if (load != null) load.Join(); load = null; }

    // ---- time taken away from a top-priority thread --------------------------
    // Interrupts, DPCs and EL3 firmware.  Returns longest gap (us), gaps over 100 us
    // per second, % of the time lost in gaps over 5 us.
    public static double[] Stall(int cpu, int ms)
    {
        double[] r = new double[3];
        Run(cpu, delegate()
        {
            SetThreadPriority(GetCurrentThread(), 15);
            long end = Stopwatch.GetTimestamp() + Stopwatch.Frequency * ms / 1000;
            long prev = Stopwatch.GetTimestamp(), max = 0, lost = 0;
            long big = Stopwatch.Frequency / 10000, small = Stopwatch.Frequency / 200000;
            int over = 0;
            while (prev < end)
            {
                long t = Stopwatch.GetTimestamp(), d = t - prev;
                prev = t;
                if (d < small) continue;
                lost += d;
                if (d > max) max = d;
                if (d > big) over++;
            }
            SetThreadPriority(GetCurrentThread(), 0);
            r[0] = max * UsPerTick; r[1] = over * 1000.0 / ms; r[2] = 100 * lost * UsPerTick / (ms * 1000.0);
        });
        return r;
    }

    // ---- disk, unbuffered -----------------------------------------------------
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateFileW(string n, uint a, uint s, IntPtr sa, uint c, uint f, IntPtr t);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool ReadFile(IntPtr h, byte* b, int n, out int d, NativeOverlapped* o);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool WriteFile(IntPtr h, byte* b, int n, out int d, NativeOverlapped* o);
    [DllImport("kernel32.dll")] static extern bool CloseHandle(IntPtr h);

    // block bytes per request, one request at a time per thread; returns MB/s and requests/s
    public static double[] Disk(string path, long size, int block, bool write, bool random, int threads, int ms)
    {
        long total = 0;
        Thread[] t = new Thread[threads];
        Stopwatch w = Stopwatch.StartNew();
        for (int i = 0; i < threads; i++)
        {
            int k = i;
            t[k] = Go(-1, delegate()
            {
                IntPtr h = CreateFileW(path, write ? 0x40000000u : 0x80000000u, 3, IntPtr.Zero, write ? 2u : 3u, 0xA0000000u, IntPtr.Zero);
                if (h == (IntPtr)(-1)) throw new System.ComponentModel.Win32Exception();
                byte* b = Alloc(Math.Max(block, 65536));
                try
                {
                    Random rnd = new Random(k + 1);
                    long blocks = size / block, n = 0;
                    // a write covers the whole file once, a read runs for ms
                    while (write ? n < blocks : w.ElapsedMilliseconds < ms)
                    {
                        long off = (random ? rnd.Next((int)blocks) : n % blocks) * block;
                        NativeOverlapped o = new NativeOverlapped();
                        o.OffsetLow = (int)off; o.OffsetHigh = (int)(off >> 32);
                        int d;
                        if (!(write ? WriteFile(h, b, block, out d, &o) : ReadFile(h, b, block, out d, &o)) || d != block)
                            throw new System.ComponentModel.Win32Exception();
                        n++;
                    }
                    Interlocked.Add(ref total, n);
                }
                finally { Free(b); CloseHandle(h); }
            });
        }
        foreach (Thread x in t) x.Join();
        if (failed != null) { Exception e = failed; failed = null; throw e; }
        double s = w.Elapsed.TotalSeconds;
        return new double[] { total * (double)block / 1e6 / s, total / s };
    }
}
