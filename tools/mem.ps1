# Private memory of a windowed program, started on a hidden desktop so nothing
# appears on screen:  mem.ps1 -Exe path [-Map]
param([Parameter(Mandatory)][string]$Exe, [string]$Style = 'arne167', [int]$Wait = 8, [string]$Arg, [switch]$Map)
$ErrorActionPreference = 'Stop'
Add-Type @'
using System; using System.Runtime.InteropServices; using System.Text; using System.Collections.Generic;
public static class M {
  [StructLayout(LayoutKind.Sequential, CharSet=CharSet.Unicode)] public struct SI { public int cb; public string r1, desktop, title; public int x,y,cx,cy,xc,yc,fill,flags; public short show, r2; public IntPtr r3, i, o, e; }
  [StructLayout(LayoutKind.Sequential)] public struct PI { public IntPtr process, thread; public int pid, tid; }
  [StructLayout(LayoutKind.Sequential)] public struct MBI { public IntPtr Base, AllocBase; public uint AllocProtect; public uint pad; public IntPtr Size; public uint State, Protect, Type; }
  [DllImport("user32.dll", CharSet=CharSet.Unicode)] public static extern IntPtr CreateDesktop(string n, IntPtr d, IntPtr m, int f, uint access, IntPtr sa);
  [DllImport("kernel32.dll", CharSet=CharSet.Unicode)] public static extern bool CreateProcess(string app, string cmd, IntPtr pa, IntPtr ta, bool inherit, uint flags, IntPtr env, string dir, ref SI si, out PI pi);
  [DllImport("kernel32.dll")] static extern IntPtr VirtualQueryEx(IntPtr p, IntPtr a, out MBI m, IntPtr len);
  [DllImport("psapi.dll", CharSet=CharSet.Unicode)] static extern int GetMappedFileName(IntPtr p, IntPtr a, StringBuilder s, int n);
  public static List<string> Walk(IntPtr p) {
    var sum = new Dictionary<string,long>(); var kind = new Dictionary<string,string>(); var guard = new HashSet<string>(); long at = 0; MBI m;
    while (VirtualQueryEx(p, (IntPtr)at, out m, (IntPtr)Marshal.SizeOf(typeof(MBI))) != IntPtr.Zero) {
      // committed private pages, and image pages a module may write (charged as commit)
      bool priv = m.State == 0x1000 && m.Type == 0x20000;
      bool img = m.State == 0x1000 && m.Type == 0x1000000 && (m.Protect & 0xCC) != 0;
      if (priv || img) {
        string key;
        if (img) { var s = new StringBuilder(512); GetMappedFileName(p, m.Base, s, 512); key = "image " + System.IO.Path.GetFileName(s.ToString()); }
        else key = "private " + m.AllocBase.ToInt64().ToString("x");
        if (priv && (m.Protect & 0x100) != 0) guard.Add(key);
        if (priv) { if (!kind.ContainsKey(key)) kind[key] = ""; kind[key] += " " + ((long)m.Size/1024) + "@" + m.Protect.ToString("x"); }
        long v; sum.TryGetValue(key, out v); sum[key] = v + (long)m.Size;
      }
      at = (long)m.Base + (long)m.Size;
    }
    var list = new List<KeyValuePair<string,long>>(sum); list.Sort((a, b) => b.Value.CompareTo(a.Value));
    var o = new List<string>(); foreach (var k in list) o.Add(string.Format("{0,8} KB  {1}{2}{3}", k.Value / 1024, k.Key, guard.Contains(k.Key) ? " STACK" : "", kind.ContainsKey(k.Key) ? "  [" + kind[k.Key].Trim() + "]" : "")); return o;
  }
}
'@
$dir = "$env:TEMP\bpx-mem"; New-Item -ItemType Directory -Force "$dir\appdata\bpx" | Out-Null
Copy-Item $Exe "$dir\t.exe" -Force
[IO.File]::WriteAllText("$dir\appdata\bpx\clock.ini", "style=$Style`nzoom=140`nseconds=1`ndate=1`nx=32848`ny=32848`n")
if ([M]::CreateDesktop('bpxmem', 0, 0, 0, 0x10000000, 0) -eq [IntPtr]::Zero) { throw 'no hidden desktop' }
$env:APPDATA = "$dir\appdata"   # the real settings stay untouched
$si = New-Object M+SI; $si.cb = [Runtime.InteropServices.Marshal]::SizeOf([type][M+SI]); $si.desktop = 'bpxmem'
$pi = New-Object M+PI
if (-not [M]::CreateProcess("$dir\t.exe", $(if ($Arg) { "t `"$Arg`"" } else { $null }), 0, 0, $false, 0, 0, $dir, [ref]$si, [ref]$pi)) { throw 'start failed' }
$p = Get-Process -Id $pi.pid; $null = $p.Handle
try {
    Start-Sleep $Wait; $p.Refresh()
    "{0}: commit {1:n2} MB, CPU {4:n0} ms, threads {2}, modules {3}" -f $Style, ($p.PrivateMemorySize64/1MB), $p.Threads.Count, $p.Modules.Count, $p.TotalProcessorTime.TotalMilliseconds
    "settings after start: " + ((Get-Content "$dir\appdata\bpx\clock.ini") -join ' ')
    $log = Get-Content "$dir\appdata\bpx\bpx.log" -ea 0; if ($log) { "log: $log" }
    if ($Map) { [M]::Walk($p.Handle) | Select-Object -First 30; "modules: " + (($p.Modules | % ModuleName) -join ' ') }
    $c = Get-Process ClocX -ea 0 | Select-Object -First 1
    if ($c) { "ClocX (running): commit {0:n2} MB, threads {1}, modules {2}" -f ($c.PrivateMemorySize64/1MB), $c.Threads.Count, $c.Modules.Count }
} finally { if (-not $p.HasExited) { $p.Kill() } }
