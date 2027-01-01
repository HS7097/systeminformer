# SPDX-License-Identifier: MIT
# Stage from the runner's Release directory, never from an installed profile.
[CmdletBinding()]
param(
    [Parameter(Mandatory)] [string] $SourceCommit,
    [Parameter(Mandatory)] [string] $Output
)
$ErrorActionPreference = 'Stop'
if ($SourceCommit -cnotmatch '^[0-9a-f]{40}$') { throw 'Expected a full Git commit.' }
$root = Join-Path $PSScriptRoot '..'
$bin = Join-Path $root 'bin-cmake\Release64'
$stage = Join-Path $Output 'SystemInformer-zh-x64'
if (Test-Path -LiteralPath $stage) { throw "Staging directory already exists: $stage" }
[void](New-Item -ItemType Directory -Path (Join-Path $stage 'plugins'))

function Copy-Payload([string]$RelativePath) {
    $source = Join-Path $bin $RelativePath
    $file = Get-Item -LiteralPath $source
    if ($file.Length -eq 0) { throw "Empty output: $RelativePath" }
    $dest = Join-Path $stage $RelativePath
    Copy-Item -LiteralPath $source -Destination $dest
    if ((Get-FileHash -LiteralPath $source).Hash -ne (Get-FileHash -LiteralPath $dest).Hash) {
        throw "File copy verification failed: $RelativePath"
    }
}
Copy-Payload 'SystemInformer.exe'
# Omit the stock updater and automatic online file submission in the portable fork.
foreach ($plugin in 'DotNetTools','ExtendedNotifications','ExtendedServices','ExtendedTools',
    'HardwareDevices','NetworkTools','ToolStatus','UserNotes','WindowExplorer') {
    Copy-Payload "plugins\$plugin.dll"
}

Copy-Item -LiteralPath (Join-Path $root 'LICENSE.txt') -Destination $stage
Copy-Item -LiteralPath (Join-Path $root 'docs\dashboard.zh-CN.md') -Destination (Join-Path $stage 'README.zh-CN.md')
$SourceCommit | Set-Content -LiteralPath (Join-Path $stage 'SOURCE_COMMIT.txt') -Encoding utf8NoBOM
# Use a fresh, portable profile, independent of an installed official copy.
# Integer settings in System Informer are strings in hexadecimal.
[ordered]@{
    # The native loader iterates a fixed list, including omitted DLLs. Skip
    # only these two; keep error reporting on for every shipped plugin.
    DisabledPlugins = 'OnlineChecks.dll|Updater.dll'
    AllowOnlyOneInstance = '0'
    MainWindowClassName = 'SiMonitorDashboardHost'
    MainWindowSize = '@96|1250,860'
    EnableThemeSupport = '1'
    ThemeMode = '2'
    ThemeWindowBackgroundColor = '0'
    ThemeWindowBackground2Color = '0'
    ThemeWindowForegroundColor = '0'
    MainWindowTabRestoreEnabled = '0'
    KsiEnable = '0'
    'ToolStatus.Config' = '38'
} | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $stage 'SystemInformer.exe.settings.json') -Encoding utf8NoBOM

$name = "systeminformer-zh-x64-$SourceCommit.zip"
$archive = Join-Path $Output $name
Compress-Archive -LiteralPath $stage -DestinationPath $archive -CompressionLevel Optimal
$hash = (Get-FileHash -LiteralPath $archive -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  $name" | Set-Content -LiteralPath "$archive.sha256" -Encoding ascii
"Windows x64 · $SourceCommit · SHA-256: $hash" | Add-Content -LiteralPath $env:GITHUB_STEP_SUMMARY
