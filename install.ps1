# Install BloodClock from the latest GitHub release, for the current user.
# No admin rights needed. Windows PowerShell 5.1 and later.
#
#   irm https://raw.githubusercontent.com/devinscodex/bloodpixel/main/install.ps1 | iex
#
# Remove (settings, alarms and faces stay in %APPDATA%\bpx):
#
#   & ([scriptblock]::Create((irm https://raw.githubusercontent.com/devinscodex/bloodpixel/main/install.ps1))) -Uninstall
param([switch]$Uninstall)

# Its own scope: run through iex, nothing may leak into the caller's session.
& {
    $ErrorActionPreference = 'Stop'
    $ProgressPreference = 'SilentlyContinue'   # 5.1 downloads are very slow with the bar on
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

    $dir = Join-Path $env:LOCALAPPDATA 'Programs\BloodClock'
    $link = Join-Path $env:APPDATA 'Microsoft\Windows\Start Menu\Programs\BloodClock.lnk'
    # bloodpc.exe shipped until 0.2.0: still stopped and removed here.
    $exes = 'bloodclock.exe', 'bloodpc.exe'
    $run = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'

    # A running program can be renamed but not overwritten or deleted.
    function Stop-Installed {
        Get-Process bloodclock, bloodpc -ErrorAction SilentlyContinue |
            Where-Object { $_.Path -and $_.Path.StartsWith("$dir\", [StringComparison]::OrdinalIgnoreCase) } |
            ForEach-Object { $_.Kill(); $_.WaitForExit() }
    }

    if ($Uninstall) {
        Stop-Installed
        $auto = (Get-ItemProperty $run -ErrorAction SilentlyContinue).BloodClock
        if ($auto -and $auto.IndexOf("$dir\", [StringComparison]::OrdinalIgnoreCase) -ge 0) {
            Remove-ItemProperty $run BloodClock
        }
        foreach ($f in @($link) + ($exes | ForEach-Object { Join-Path $dir $_ })) {
            if (Test-Path $f) { Remove-Item $f -Force }
        }
        if ((Test-Path $dir) -and -not (Get-ChildItem $dir -Force)) { Remove-Item $dir -Force }
        Write-Host 'BloodClock removed.'
        return
    }

    $tmp = Join-Path ([IO.Path]::GetTempPath()) ('bloodclock-' + [Guid]::NewGuid())
    New-Item -ItemType Directory $tmp | Out-Null
    try {
        $zip = Join-Path $tmp 'bloodclock.zip'
        Invoke-WebRequest -UseBasicParsing 'https://github.com/devinscodex/bloodpixel/releases/latest/download/bloodclock-windows.zip' -OutFile $zip
        Add-Type -AssemblyName System.IO.Compression.FileSystem   # Expand-Archive is unreliable on some 5.1 setups
        [IO.Compression.ZipFile]::ExtractToDirectory($zip, $tmp)

        Stop-Installed
        $faces = Join-Path $env:APPDATA 'bpx\styles'
        New-Item -ItemType Directory -Force $dir, $faces, (Split-Path $link) | Out-Null
        foreach ($e in $exes) {
            $new = Join-Path $tmp $e
            $old = Join-Path $dir $e
            if (Test-Path $new) { Copy-Item $new $old -Force } elseif (Test-Path $old) { Remove-Item $old -Force }
        }
        Copy-Item (Join-Path $tmp 'styles\*') $faces -Force

        $s = (New-Object -ComObject WScript.Shell).CreateShortcut($link)
        $s.TargetPath = Join-Path $dir 'bloodclock.exe'
        $s.WorkingDirectory = $dir
        $s.Save()
    } finally {
        Remove-Item $tmp -Recurse -Force -ErrorAction SilentlyContinue
    }

    Write-Host "BloodClock installed in $dir. Start it from the Start menu (BloodClock)."
}
