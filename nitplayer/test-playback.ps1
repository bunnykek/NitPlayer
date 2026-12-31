# Play a file in the built player for a few seconds and report what happened:
# whether the Dolby Vision effect was loaded, late or lost pictures, crashes.
# With -Capture, also save what the video window shows (that window only).
param(
    [Parameter(Mandatory)][string]$File,
    [string]$OutDir = $env:TEMP,
    [string]$Name = 'test',
    [int]$Seconds = 8,
    [double]$Start = 0,
    [string[]]$Options = @(),
    [string]$Interface = 'dummy',
    [switch]$Capture,
    [string]$Player = "$PSScriptRoot\dist\vlc.exe"
)
$log = Join-Path $OutDir "$Name.log"
Remove-Item $log -ErrorAction SilentlyContinue
$vlcArgs = @('-I', $Interface, '--no-one-instance', '--ignore-config', '--no-qt-privacy-ask', '--no-qt-updates-notif', '--no-video-title-show',
             '-vv', '--file-logging', "--logfile=`"$log`"", "--start-time=$Start", "--run-time=$Seconds",
             '--no-audio', '--play-and-exit') + $Options + @("`"$File`"", 'vlc://quit')
$p = Start-Process -FilePath $Player -ArgumentList $vlcArgs -PassThru -WindowStyle $(if ($Interface -eq 'dummy') { 'Hidden' } else { 'Normal' })
$null = $p.Handle   # keeps the exit code readable
$loaded = $false
$deadline = (Get-Date).AddSeconds($Seconds + 20)
$shotAt = (Get-Date).AddSeconds([math]::Min($Seconds - 2, 5))
$shot = $null
while (-not $p.HasExited -and (Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 400
    $p.Refresh()
    if (-not $loaded) {
        try { $loaded = [bool]($p.Modules | Where-Object ModuleName -eq 'DolbyVisionPlugin.dll') } catch {}
    }
    if ($Capture -and -not $shot -and (Get-Date) -gt $shotAt) {
        if (-not ('PlayerWin' -as [type])) {
            Add-Type -AssemblyName System.Drawing
            Add-Type @'
using System; using System.Text; using System.Runtime.InteropServices;
public static class PlayerWin {
  public struct R { public int L, T, Ri, B; }
  delegate bool Cb(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumWindows(Cb c, IntPtr l);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref System.Drawing.Point p);
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
  [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern uint GetDpiForSystem();
  public static IntPtr Find(uint pid) { IntPtr best = IntPtr.Zero; long area = 0;
    EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); R r;
      if (p == pid && IsWindowVisible(h) && GetClientRect(h, out r)) { long a = (long)r.Ri * r.B; if (a > area) { area = a; best = h; } } return true; }, IntPtr.Zero);
    return best; } }
'@ -ReferencedAssemblies System.Drawing
        }
        [void][PlayerWin]::SetProcessDPIAware()
        $h = [PlayerWin]::Find([uint32]$p.Id)
        if ($h -ne [IntPtr]::Zero) {
            $r = New-Object PlayerWin+R; [void][PlayerWin]::GetClientRect($h, [ref]$r)
            # windows that Windows scales up are captured at their own size
            $scale = [PlayerWin]::GetDpiForWindow($h) / [PlayerWin]::GetDpiForSystem()
            $bmp = New-Object System.Drawing.Bitmap ([int]($r.Ri * $scale)), ([int]($r.B * $scale))
            # 3 = client area only, including Direct3D content; reads this window and nothing else
            $g = [System.Drawing.Graphics]::FromImage($bmp); $dc = $g.GetHdc()
            [void][PlayerWin]::PrintWindow($h, $dc, 3); $g.ReleaseHdc($dc); $g.Dispose()
            $shot = Join-Path $OutDir "$Name.png"; $bmp.Save($shot); $bmp.Dispose()
        } else { $shot = 'no window' }
    }
}
if (-not $p.HasExited) { $p.Kill(); $state = 'HUNG (stopped)' } else { $state = 'exit 0x{0:X}' -f $p.ExitCode }
$text = if (Test-Path $log) { Get-Content $log } else { @() }
"[$Name] $state | Dolby plugin loaded: $loaded | capture: $shot"
$text | Select-String -Pattern 'Dolby Vision|using video decoder|using vout display|lost|too late|late by|picture is too|Direct3D11 could not|HDR|swapchain|color ?space' |
    ForEach-Object { $_.Line.Trim() } | Group-Object { $_ -replace '[0-9a-f]{8,}|\d+', '#' } |
    ForEach-Object { '  {0,4}x {1}' -f $_.Count, $_.Group[0].Substring(0, [math]::Min(170, $_.Group[0].Length)) } | Select-Object -First 25
