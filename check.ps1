# check.ps1 -- tail the per-app debug log of a target package on a device.
# The file name and logcat tags come from config/project.conf, the same values
# build.ps1 bakes into the module, so this helper can never read the fkiab
# Xposed module's own fkiab.log or mix in its logcat lines.
# Usage: .\check.ps1 -Package <package.name> [-Device <serial>] [-Log]
#   -Log  : instead of the file, dump the module's own logcat tags (works for
#           release builds too, where no per-app file exists)
param(
    [Parameter(Mandatory = $true)][string]$Package,
    [string]$Device = '',
    [switch]$Log
)
$ErrorActionPreference = 'Stop'

$ROOT = Split-Path -Parent $MyInvocation.MyCommand.Path
$conf = @{}
foreach ($line in Get-Content "$ROOT\config\project.conf") {
    $l = $line.Trim()
    if ($l -and -not $l.StartsWith('#')) {
        $i = $l.IndexOf('=')
        if ($i -gt 0) { $conf[$l.Substring(0, $i).Trim()] = $l.Substring($i + 1).Trim() }
    }
}
$debugLog = $conf['debug_log']
if (-not $debugLog) { throw "config/project.conf: missing debug_log" }
$tagNative = $conf['tag_native']
$tagJs = $conf['tag_js']
if (-not $tagNative -or -not $tagJs) { throw "config/project.conf: missing tag_native/tag_js" }

$adbArgs = @()
if ($Device) { $adbArgs = @('-s', $Device) }

if ($Log) {
    & adb @adbArgs shell "logcat -d -v tag -s ${tagNative}:V ${tagJs}:V"
    if ($LASTEXITCODE -ne 0) { throw "logcat failed" }
    return
}

& adb @adbArgs shell "su -c 'cat /data/user/0/$Package/files/$debugLog'"
if ($LASTEXITCODE -ne 0) { throw "no $debugLog for $Package (debug builds only; app must have run once)" }
