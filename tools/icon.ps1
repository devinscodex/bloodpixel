# Put an .ico into an .exe as icon resource 1:
#   icon.ps1 bloodclock.exe bloodclock.ico
param([Parameter(Mandatory)][string]$Exe, [Parameter(Mandatory)][string]$Ico)
$ErrorActionPreference = 'Stop'
$Exe = (Resolve-Path $Exe).ProviderPath
$bytes = [IO.File]::ReadAllBytes((Resolve-Path $Ico).ProviderPath)

Add-Type @'
using System; using System.Runtime.InteropServices;
public static class Res {
  [DllImport("kernel32", CharSet=CharSet.Unicode, SetLastError=true)] public static extern IntPtr BeginUpdateResource(string file, bool wipe);
  [DllImport("kernel32", SetLastError=true)] public static extern bool UpdateResource(IntPtr h, IntPtr type, IntPtr name, ushort language, byte[] data, int size);
  [DllImport("kernel32", SetLastError=true)] public static extern bool EndUpdateResource(IntPtr h, bool discard);
}
'@

$h = [Res]::BeginUpdateResource($Exe, $false)
if ($h -eq [IntPtr]::Zero) { throw "cannot open $Exe" }
function Add-Resource([int]$type, [int]$id, [byte[]]$data) {
    if (-not [Res]::UpdateResource($h, [IntPtr]$type, [IntPtr]$id, 0, $data, $data.Length)) { throw 'cannot add the icon' }
}
# The .ico directory's entries are 16 bytes; in the group resource the offset
# becomes a 2-byte id, making them 14.
$count = [BitConverter]::ToUInt16($bytes, 4)
$group = New-Object Collections.Generic.List[byte]
$group.AddRange([byte[]]$bytes[0..5])
for ($i = 0; $i -lt $count; $i++) {
    $at = 6 + 16 * $i
    $size = [BitConverter]::ToInt32($bytes, $at + 8)
    $from = [BitConverter]::ToInt32($bytes, $at + 12)
    Add-Resource 3 ($i + 1) ([byte[]]$bytes[$from..($from + $size - 1)])
    $group.AddRange([byte[]]$bytes[$at..($at + 11)])
    $group.AddRange([BitConverter]::GetBytes([uint16]($i + 1)))
}
Add-Resource 14 1 $group.ToArray()
if (-not [Res]::EndUpdateResource($h, $false)) { throw "cannot write $Exe" }
