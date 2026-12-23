# rank.ps1 - in which order Windows would take the drivers for an NVMe
# controller: SetupAPI's own list for a made-up device with the IDs of one.
# Nothing is installed on a device. Prints one line per driver, best first:
#   <rank> <inf>\<section> <driver date>
# Another device: -Class <class GUID> -Hw <hardware IDs> -Compat <compatible
# IDs>, the IDs separated by ';'.
#
# Copyright (c) 2026 Ga Hing Woo <gahing@gahingwoo.com>
# SPDX-License-Identifier: GPL-2.0-only
param([string]$Vendor = '1E95', [string]$Device = '9100',
      [string]$Class = '4d36e97b-e325-11ce-bfc1-08002be10318', [string]$Hw = '', [string]$Compat = '')
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @'
using System; using System.Collections.Generic; using System.ComponentModel; using System.Runtime.InteropServices; using System.Text;
public static class Rank {
  [StructLayout(LayoutKind.Sequential)] struct DevInfo { public int cb; public Guid cls; public uint inst; public IntPtr r; }
  [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] struct DrvInfo { public int cb; public uint type; public UIntPtr r;
    [MarshalAs(UnmanagedType.ByValTStr, SizeConst=256)] public string desc, mfg, prov; public long date; public ulong ver; }
  [StructLayout(LayoutKind.Sequential)] struct DrvParams { public int cb; public uint rank, flags; public UIntPtr priv; public uint r; }
  [DllImport("setupapi", SetLastError=true)] static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid c, IntPtr w);
  [DllImport("setupapi", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetupDiCreateDeviceInfoW(IntPtr s, string n, ref Guid c, string d, IntPtr w, uint f, ref DevInfo i);
  [DllImport("setupapi", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetupDiSetDeviceRegistryPropertyW(IntPtr s, ref DevInfo i, uint p, byte[] b, int n);
  [DllImport("setupapi", SetLastError=true)] static extern bool SetupDiBuildDriverInfoList(IntPtr s, ref DevInfo i, uint t);
  [DllImport("setupapi", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetupDiEnumDriverInfoW(IntPtr s, ref DevInfo i, uint t, uint n, ref DrvInfo d);
  [DllImport("setupapi", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetupDiGetDriverInstallParamsW(IntPtr s, ref DevInfo i, ref DrvInfo d, ref DrvParams p);
  [DllImport("setupapi", SetLastError=true, CharSet=CharSet.Unicode)] static extern bool SetupDiGetDriverInfoDetailW(IntPtr s, ref DevInfo i, ref DrvInfo d, IntPtr b, int n, out int need);
  [DllImport("setupapi")] static extern bool SetupDiDestroyDeviceInfoList(IntPtr s);
  static void Need(bool ok, string w) { if (!ok) throw new Win32Exception(Marshal.GetLastWin32Error(), w + ": " + new Win32Exception(Marshal.GetLastWin32Error()).Message); }
  public static string[] List(string cls, string[] hw, string[] compat) {
    Guid g = new Guid(cls);
    IntPtr s = SetupDiCreateDeviceInfoList(ref g, IntPtr.Zero); Need(s != new IntPtr(-1), "list");
    try {
      DevInfo i = new DevInfo(); i.cb = Marshal.SizeOf(typeof(DevInfo));
      Need(SetupDiCreateDeviceInfoW(s, "RKNVMERANK", ref g, null, IntPtr.Zero, 1, ref i), "device");
      byte[] b = Encoding.Unicode.GetBytes(string.Join("\0", hw) + "\0\0"); Need(SetupDiSetDeviceRegistryPropertyW(s, ref i, 1, b, b.Length), "hardware ids");
      b = Encoding.Unicode.GetBytes(string.Join("\0", compat) + "\0\0"); Need(SetupDiSetDeviceRegistryPropertyW(s, ref i, 2, b, b.Length), "compatible ids");
      Need(SetupDiBuildDriverInfoList(s, ref i, 2), "drivers");
      List<string> o = new List<string>();
      for (uint n = 0; ; n++) {
        DrvInfo d = new DrvInfo(); d.cb = Marshal.SizeOf(typeof(DrvInfo));
        if (!SetupDiEnumDriverInfoW(s, ref i, 2, n, ref d)) { int e = Marshal.GetLastWin32Error(); if (e == 259) break; throw new Win32Exception(e); }
        DrvParams p = new DrvParams(); p.cb = Marshal.SizeOf(typeof(DrvParams)); Need(SetupDiGetDriverInstallParamsW(s, ref i, ref d, ref p), "rank");
        // SP_DRVINFO_DETAIL_DATA_W, 64-bit: cbSize 1584, SectionName at 32, InfFileName at 544
        IntPtr m = Marshal.AllocHGlobal(16384); int need; Marshal.WriteInt32(m, 1584);
        Need(SetupDiGetDriverInfoDetailW(s, ref i, ref d, m, 16384, out need), "detail");
        string inf = System.IO.Path.GetFileName(Marshal.PtrToStringUni(IntPtr.Add(m, 544))), sec = Marshal.PtrToStringUni(IntPtr.Add(m, 32));
        Marshal.FreeHGlobal(m);
        o.Add(string.Format("{0:X8} {1}\\{2} {3:yyyy-MM-dd}", p.rank, inf, sec, DateTime.FromFileTimeUtc(d.date)));
      }
      return o.ToArray();
    } finally { SetupDiDestroyDeviceInfoList(s); }
  }
}
'@
if ($Hw) { [Rank]::List($Class, ($Hw -split ';'), ($Compat -split ';')) | Sort-Object; return }
$v = "PCI\VEN_$Vendor"
# As Windows lists them for the drive of the board (rank 2005 for PCI\CC_010802).
[Rank]::List($Class, @("$v&DEV_$Device&SUBSYS_2263126F&REV_03", "$v&DEV_$Device&SUBSYS_2263126F", "$v&DEV_$Device&CC_010802", "$v&DEV_$Device&CC_0108"),
             @("$v&DEV_$Device&REV_03", "$v&DEV_$Device", "$v&CC_010802", "$v&CC_0108", $v, 'PCI\CC_010802', 'PCI\CC_0108')) | Sort-Object
