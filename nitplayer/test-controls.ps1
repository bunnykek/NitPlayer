# Drive the built player while Dolby Vision plays, and capture its window at
# chosen moments. Each step is a command of the rc interface, or one of:
#   wait SECONDS, shot NAME, resize WIDTH HEIGHT
# The default steps go through seek, pause, fullscreen, speed and subtitles.
param(
    [Parameter(Mandatory)][string]$File,
    [string]$OutDir = $env:TEMP,
    [string]$Player = "$PSScriptRoot\dist\NitPlayer.exe",
    [string[]]$Options = @(),
    [int]$Port = 42123,
    [string[]]$Steps = @(
        'wait 2', 'shot start', 'seek 40', 'wait 1.5', 'shot seek_fwd', 'seek 5', 'wait 1.5', 'shot seek_back',
        'pause', 'wait 1', 'shot paused', 'resize 1000 900', 'wait 1', 'shot paused_resized', 'pause', 'wait 1',
        'fullscreen on', 'wait 2', 'shot fullscreen', 'fullscreen off', 'rate 2', 'wait 2', 'shot rate2',
        'seek 7', 'wait 0.15', 'seek 14', 'wait 0.15', 'seek 21', 'wait 0.15', 'seek 28', 'wait 0.15',
        'seek 35', 'wait 0.15', 'seek 42', 'wait 0.15', 'seek 49', 'wait 0.15', 'seek 56', 'wait 1', 'shot seek_burst',
        'stop', 'wait 1', 'play', 'wait 2', 'shot replay')
)
$srt = Join-Path $OutDir 'controls.srt'
"1`r`n00:00:00,000 --> 00:10:00,000`r`nSubtitle test`r`n" | Set-Content $srt -Encoding ascii
$log = Join-Path $OutDir 'controls.log'
Remove-Item $log -ErrorAction SilentlyContinue
Add-Type -AssemblyName System.Drawing
if (-not ('CtlWin' -as [type])) {
Add-Type @'
using System; using System.Runtime.InteropServices;
public static class CtlWin {
  public struct R { public int L, T, Ri, B; }
  delegate bool Cb(IntPtr h, IntPtr l);
  [DllImport("user32.dll")] static extern bool EnumWindows(Cb c, IntPtr l);
  [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr h, out uint p);
  [DllImport("user32.dll")] static extern bool IsWindowVisible(IntPtr h);
  [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out R r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint f);
  [DllImport("user32.dll")] public static extern uint GetDpiForWindow(IntPtr h);
  [DllImport("user32.dll")] public static extern uint GetDpiForSystem();
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr h, IntPtr a, int x, int y, int w, int t, uint f);
  public static IntPtr Find(uint pid) { IntPtr best = IntPtr.Zero; long area = 0;
    EnumWindows((h, l) => { uint p; GetWindowThreadProcessId(h, out p); R r;
      if (p == pid && IsWindowVisible(h) && GetClientRect(h, out r)) { long a = (long)r.Ri * r.B; if (a > area) { area = a; best = h; } } return true; }, IntPtr.Zero);
    return best; } }
'@ }
[void][CtlWin]::SetProcessDPIAware()
$vlcArgs = @('-I', 'rc', '--rc-host', "127.0.0.1:$Port", '--rc-quiet', '--no-one-instance', '--ignore-config', '--no-audio', '-vv',
             '--file-logging', "--logfile=`"$log`"", '--no-video-title-show', "--sub-file=`"$srt`"") + $Options + "`"$File`""
$p = Start-Process $Player -ArgumentList $vlcArgs -PassThru; $null = $p.Handle
$tcp = $null
for ($i = 0; $i -lt 30 -and -not $tcp; $i++) { Start-Sleep -Milliseconds 300; try { $tcp = New-Object Net.Sockets.TcpClient '127.0.0.1', $Port } catch {} }
if (-not $tcp) { "no control connection, exited: $($p.HasExited)"; if (-not $p.HasExited) { $p.Kill() }; return }
$w = New-Object IO.StreamWriter $tcp.GetStream(); $w.AutoFlush = $true
function Save-Step([string]$name) {
    if ($p.HasExited) { "  ${name}: PLAYER EXITED 0x{0:X}" -f $p.ExitCode; return }
    $h = [CtlWin]::Find([uint32]$p.Id); $r = New-Object CtlWin+R; [void][CtlWin]::GetClientRect($h, [ref]$r)
    $s = [CtlWin]::GetDpiForWindow($h) / [CtlWin]::GetDpiForSystem()
    $b = New-Object Drawing.Bitmap ([int]($r.Ri * $s)), ([int]($r.B * $s)); $g = [Drawing.Graphics]::FromImage($b); $dc = $g.GetHdc()
    [void][CtlWin]::PrintWindow($h, $dc, 3); $g.ReleaseHdc($dc); $g.Dispose(); $b.Save((Join-Path $OutDir "ctl_$name.png")); "  ${name}: $($b.Width)x$($b.Height)"; $b.Dispose()
}
foreach ($step in $Steps) {
    $word, $rest = $step -split ' ', 2
    switch ($word) {
        'wait'   { Start-Sleep -Milliseconds ([int]([double]$rest * 1000)) }
        'shot'   { Save-Step $rest }
        'resize' { $size = $rest -split ' '
                   [void][CtlWin]::SetWindowPos([CtlWin]::Find([uint32]$p.Id), [IntPtr]::Zero, 0, 0, $size[0], $size[1], 0x16) }
        default  { $w.WriteLine($step) }
    }
}
$w.WriteLine('shutdown'); if (-not $p.WaitForExit(10000)) { $p.Kill(); 'HUNG on exit (stopped)' } else { 'exit 0x{0:X}' -f $p.ExitCode }
Get-Content $log | Select-String 'Dolby Vision (profile|proc|can)|updating the output|using colorspace|failed to set up|too late|could not create|error:' |
    ForEach-Object { $_.Line } | Group-Object { $_ -replace '\d+', '#' } | ForEach-Object { "  $($_.Count)x $($_.Group[0])" }
