# SPDX-License-Identifier: MIT
# Verify the exact zip on a private runner desktop. No screenshots, process
# names, tool output or runner settings are added to the upload.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $Bundle,
    [Parameter(Mandatory)] [string] $SourceCommit,
    [switch] $Installed
)
$ErrorActionPreference = 'Stop'
$zip = Join-Path $Bundle "systeminformer-zh-x64-$SourceCommit.zip"
$hash = (Get-FileHash -LiteralPath $zip -Algorithm SHA256).Hash.ToLowerInvariant()
if ((Get-Content -LiteralPath "$zip.sha256" -Raw).Trim() -cne "$hash  $([IO.Path]::GetFileName($zip))") {
    throw 'Archive checksum mismatch'
}
$mode = if ($Installed) { 'installed' } else { 'portable' }
$test = Join-Path $env:RUNNER_TEMP "desktop-smoke-$mode"
Expand-Archive -LiteralPath $zip -DestinationPath $test
$directory = Join-Path $test 'SystemInformer-zh-x64'
if ((Get-Content -LiteralPath (Join-Path $directory 'SOURCE_COMMIT.txt') -Raw).Trim() -cne $SourceCommit) {
    throw 'Unexpected commit in archive'
}
$settingsPath = Join-Path $directory 'SystemInformer.exe.settings.json'
if ($Installed) {
    # A Program Files installation has no writable profile alongside the EXE.
    Rename-Item -LiteralPath $settingsPath -NewName 'portable-template.json'
    $settingsPath = Join-Path $env:APPDATA 'SystemInformer-ZH\settings.json'
    $official = Join-Path $env:APPDATA 'SystemInformer\settings.json'
    if ((Test-Path -LiteralPath $settingsPath) -or (Test-Path -LiteralPath $official)) {
        throw 'The installation check needs a clean runner profile.'
    }
}

Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class WindowCheck
{
    public delegate bool Visit(IntPtr window, IntPtr context);
    [DllImport("user32.dll")] static extern bool EnumWindows(Visit visit, IntPtr context);
    [DllImport("user32.dll")] static extern uint GetWindowThreadProcessId(IntPtr window, out uint process);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetClassName(IntPtr window, StringBuilder name, int max);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr FindWindowEx(IntPtr parent, IntPtr after, string cls, string title);
    [DllImport("user32.dll")] static extern IntPtr GetDlgItem(IntPtr parent, int id);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr window, StringBuilder text, int max);
    [DllImport("user32.dll", CharSet=CharSet.Unicode)] static extern IntPtr SendMessageTimeout(IntPtr window, uint msg, UIntPtr wp, IntPtr lp, uint flags, uint ms, out UIntPtr result);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint msg, IntPtr wp, IntPtr lp);

    public static string Summary(uint id)
    {
        int dialogs = 0, original = 0, dashboards = 0, hosts = 0;
        EnumWindows((w,p) => {
            uint owner;
            GetWindowThreadProcessId(w, out owner);
            if (owner != id) return true;
            var name = new StringBuilder(128);
            GetClassName(w,name,128);
            if (name.ToString() == "#32770") dialogs++;
            if (name.ToString() == "MainWindowClassName") original++;
            if (name.ToString() == "SiMonitorDashboardHost") hosts++;
            if (FindWindowEx(w,IntPtr.Zero,"SiMonitorDashboard",null) != IntPtr.Zero) dashboards++;
            return true;
        },IntPtr.Zero);
        return $"portable hosts: {hosts}, stock: {original}, dialogs: {dialogs}, panels: {dashboards}";
    }

    public static IntPtr Find(uint id)
    {
        IntPtr found = IntPtr.Zero;
        EnumWindows((w,p) => {
            uint owner;
            GetWindowThreadProcessId(w, out owner);
            if (owner != id) return true;
            var cls = new StringBuilder(128);
            GetClassName(w,cls,128);
            if (cls.ToString() != "SiMonitorDashboardHost") return true;
            found = w;
            return false;
        },IntPtr.Zero);
        return found;
    }

    public static bool Ready(IntPtr parent)
    {
        if (parent == IntPtr.Zero) return false;
        var page = FindWindowEx(parent,IntPtr.Zero,"SiMonitorDashboard",null);
        if (page == IntPtr.Zero || GetDlgItem(page,1) == IntPtr.Zero) return false;
        UIntPtr unused;
        if (SendMessageTimeout(page,0,UIntPtr.Zero,IntPtr.Zero,2,1000,out unused) == IntPtr.Zero) return false;
        var caption = new StringBuilder(128);
        GetWindowText(page,caption,128);
        return caption.ToString().Contains("CPU");
    }
}
'@

# Use the same no-argument launch as opening the executable from Explorer.
$process = Start-Process -FilePath (Join-Path $directory 'SystemInformer.exe') -WorkingDirectory $directory -PassThru -WindowStyle Hidden
$main = [IntPtr]::Zero
try {
    $until = [DateTime]::UtcNow.AddSeconds(50)
    do {
        Start-Sleep -Milliseconds 400
        if ($process.HasExited) { throw "Early exit: $($process.ExitCode)" }
        $main = [WindowCheck]::Find($process.Id)
        if ([WindowCheck]::Ready($main)) { break }
    } while ([DateTime]::UtcNow -lt $until)
    if (![WindowCheck]::Ready($main)) { throw "Dashboard did not receive a live frame. $([WindowCheck]::Summary($process.Id))" }
    Start-Sleep -Seconds 3
    if ($process.HasExited -or ![WindowCheck]::Ready($main)) { throw 'Dashboard stopped responding' }
    if (![WindowCheck]::PostMessage($main,0x10,[IntPtr]::Zero,[IntPtr]::Zero)) { throw 'Close request failed' }
    if (!$process.WaitForExit(20000)) { throw 'Timed out waiting for normal shutdown' }
    if ($process.ExitCode -ne 0) { throw "Unexpected exit code: $($process.ExitCode)" }
    $settings = Get-Content -Raw -LiteralPath $settingsPath | ConvertFrom-Json
    if (!$settings.PSObject.Properties['DashboardSplit']) { throw 'Did not save dashboard preferences' }
    if ($Installed -and ((Test-Path -LiteralPath $official) -or $settings.AllowOnlyOneInstance -ne '1')) {
        throw 'The installed profile was not isolated or single-instance.'
    }
    Write-Host "Verified $mode profile, default page, live sample, responsive UI and clean exit."
}
finally {
    if (!$process.HasExited) { $process.Kill() }
    $process.Dispose()
}
