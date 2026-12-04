# install-debug.ps1 -- adb installer for DEBUG builds (staging-dir flow).
# Clears <device_base> (except the allowlist + the whole scripts\user dir
# + the companion-app stamp), pushes
# out\module as the staging tree to <device_base>\data and runs the baked
# install.sh on the device. All device paths come from config\project.conf
# (parsed below) -- nothing is hardcoded.
param(
    [string]$Device = '',
    [switch]$Reboot
)
$ErrorActionPreference = 'Stop'

$ROOT = Split-Path -Parent $MyInvocation.MyCommand.Path

# ---- config/project.conf (build-time config, source of truth) ----
$conf = @{}
foreach ($line in Get-Content "$ROOT\config\project.conf") {
    $l = $line.Trim()
    if ($l -and -not $l.StartsWith('#')) {
        $i = $l.IndexOf('=')
        if ($i -gt 0) { $conf[$l.Substring(0, $i).Trim()] = $l.Substring($i + 1).Trim() }
    }
}
$devBase = $conf['device_base']; if (-not $devBase) { throw "config/project.conf: missing device_base" }
$allowlist = $conf['allowlist']; if (-not $allowlist) { throw "config/project.conf: missing allowlist" }
$scriptsBundled = $conf['scripts_bundled']; if (-not $scriptsBundled) { throw "config/project.conf: missing scripts_bundled" }
$scriptsUser = $conf['scripts_user']; if (-not $scriptsUser) { throw "config/project.conf: missing scripts_user" }
$disabled = $conf['disabled']; if (-not $disabled) { throw "config/project.conf: missing disabled" }
$companionStamp = $conf['companion_stamp']; if (-not $companionStamp) { throw "config/project.conf: missing companion_stamp" }
$debugLog = $conf['debug_log']; if (-not $debugLog) { throw "config/project.conf: missing debug_log" }
$tagNative = $conf['tag_native']; if (-not $tagNative) { throw "config/project.conf: missing tag_native" }
$tagJs = $conf['tag_js']; if (-not $tagJs) { throw "config/project.conf: missing tag_js" }

# ---- device selection ----
$adbArgs = @()
if ($Device) { $adbArgs = @('-s', $Device) } else {
    $list = @(adb devices | Select-String -Pattern "^[A-Za-z0-9_]+\s+device$" | ForEach-Object { ($_ -split "\s+")[0] })
    if ($list.Count -eq 0) { throw "no adb device connected" }
    if ($list.Count -gt 1) { throw "multiple devices connected -- pass -Device <serial>. Found: $($list -join ', ')" }
    $adbArgs = @('-s', $list[0])
}
function Invoke-Adb([string[]]$Rest) { & adb @adbArgs @Rest; if ($LASTEXITCODE -ne 0) { throw "adb failed: $($Rest -join ' ')" } }
$abi = (& adb @adbArgs shell "getprop ro.product.cpu.abi").Trim()
Write-Host "device: $($adbArgs[1])  abi: $abi"

# ---- artifacts ----
$OUTM = "$ROOT\out\module"
foreach ($req in @("$OUTM\module.prop", "$OUTM\install.sh", "$OUTM\zygisk\arm64-v8a.so",
        "$OUTM\zygisk\armeabi-v7a.so", "$OUTM\scripts\$scriptsBundled\global.js",
        "$OUTM\libs\$abi\libdexkit.so", "$OUTM\libs\dexkit.dex")) {
    if (-not (Test-Path $req)) { throw "missing artifact: $req -- run build.ps1 first" }
}

# ---- 1. clear <device_base> except allowlist + scripts\user + app stamp ----
# Generated as a script file (single-quoted template: only config values are
# substituted; device-side shell vars never touch PS parsing).
# Guards refuse to run if the base path ever came out empty or at root.
$clearTemplate = @'
BASE="__DEVBASE__"
KEEP="__ALLOWLIST__"
STAMP="__COMPANION_STAMP__"
USER="__SCRIPTS_USER__"
case "$BASE" in ""|"/"|"/data"|"/data/local"|"/data/local/tmp") echo "REFUSE clear base=[$BASE]" >&2; exit 9 ;; esac
mkdir -p "$BASE/scripts" || exit 6
# Survivors at the top level: the runtime allowlist, the whole scripts dir
# (handled below) and the companion-app stamp. Everything else (old layouts,
# stale payloads) is swept.
for e in "$BASE"/* "$BASE"/.[!.]*; do
    [ -e "$e" ] || continue
    b=${e##*/}
    [ "$b" = "$KEEP" ] && continue
    [ "$b" = "$STAMP" ] && continue
    [ "$b" = "scripts" ] && continue
    rm -rf "$e" || exit 7
done
# Inside scripts/ only the user dir survives (their scripts + their disabled
# file); the bundled dir is replaced wholesale by install.sh. A user_script.js
# left at the scripts root by the pre-split layout is swept: the live catch-all
# script lives inside user/, and keeping a dead copy would only confuse.
for e in "$BASE"/scripts/* "$BASE"/scripts/.[!.]*; do
    [ -e "$e" ] || continue
    b=${e##*/}
    [ "$b" = "$USER" ] && continue
    rm -rf "$e" || exit 7
done
echo "clear-ok base=$BASE"
exit 0
'@
$clearLocal = "$ROOT\out\clear.sh"
$clearRemote = '/data/local/tmp/fkiab.clear.sh'
# strip CR: install-debug.ps1 is checked out CRLF (*.ps1 eol=crlf) so the
# here-string carries CRLF -- Android sh rejects CR at EOL.
$clearText = ($clearTemplate.Replace('__DEVBASE__', $devBase).Replace('__ALLOWLIST__', $allowlist).Replace('__COMPANION_STAMP__', $companionStamp).Replace('__SCRIPTS_USER__', $scriptsUser)) -replace "`r", ''
[System.IO.File]::WriteAllText($clearLocal, $clearText)
Write-Host "clearing $devBase (keeping $allowlist + scripts\$scriptsUser + $companionStamp)"
Invoke-Adb @('shell', "su -c 'mkdir -p $devBase && chown shell:shell $devBase && chcon -R u:object_r:shell_data_file:s0 $devBase'")
Invoke-Adb @('push', $clearLocal, $clearRemote)
Invoke-Adb @('shell', "su -c 'sh $clearRemote'")
Invoke-Adb @('shell', "su -c 'rm -f $clearRemote'")

# ---- 2. push staging tree ----
Write-Host "pushing out\module -> $devBase\data"
Invoke-Adb @('shell', "su -c 'mkdir -p $devBase'")
Invoke-Adb @('push', $OUTM, "$devBase/data")
Invoke-Adb @('shell', "su -c 'chmod 755 $devBase $devBase/data'")

# ---- 3. run the baked installer on the device ----
Write-Host "running install.sh"
Invoke-Adb @('shell', "su -c 'sh $devBase/data/install.sh'")

# ---- done ----
if ($Reboot) {
    Write-Host "rebooting..."
    Invoke-Adb @('reboot')
} else {
    Write-Host ""
    Write-Host "installed. Zygisk loads the module at boot: reboot to activate"
    Write-Host "  adb reboot     (or pass -Reboot)"
    Write-Host "log (debug build): logcat -v tag -s ${tagNative}:V ${tagJs}:V  /  <app>/files/$debugLog"
    Write-Host "  (native module lines under $tagNative; script console output under $tagJs)"
}
