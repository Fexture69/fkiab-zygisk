# install-debug.ps1 -- adb installer for DEBUG builds (staging-dir flow).
# Clears <device_base> (except the allowlist + user_script.js), pushes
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
        "$OUTM\zygisk\armeabi-v7a.so", "$OUTM\scripts\global.js",
        "$OUTM\libs\$abi\libdexkit.so", "$OUTM\libs\dexkit.dex")) {
    if (-not (Test-Path $req)) { throw "missing artifact: $req -- run build.ps1 first" }
}

# ---- 1. clear <device_base> except allowlist + user_script.js ----
# Generated as a script file (single-quoted template: the ONLY substituted
# text is the config value; device-side shell vars never touch PS parsing).
# Guards refuse to run if the base path ever came out empty or at root.
$clearTemplate = @'
BASE="__DEVBASE__"
KEEP="$BASE.user_script.keep"
case "$BASE" in ""|"/"|"/data"|"/data/local"|"/data/local/tmp") echo "REFUSE clear base=[$BASE]" >&2; exit 9 ;; esac
if [ -f "$BASE/scripts/user_script.js" ]; then
    cp "$BASE/scripts/user_script.js" "$KEEP" || exit 8
fi
for e in "$BASE"/* "$BASE"/.[!.]*; do
    [ -e "$e" ] || continue
    b=${e##*/}
    case "$b" in target_packages.txt|user_script.js) continue ;; esac
    rm -rf "$e" || exit 7
done
if [ -f "$KEEP" ]; then
    mkdir -p "$BASE/scripts" || exit 6
    mv "$KEEP" "$BASE/scripts/user_script.js" || exit 5
fi
echo "clear-ok base=$BASE"
exit 0
'@
$clearLocal = "$ROOT\out\clear.sh"
$clearRemote = '/data/local/tmp/fkiab.clear.sh'
# strip CR: install-debug.ps1 is checked out CRLF (*.ps1 eol=crlf) so the
# here-string carries CRLF -- Android sh rejects CR at EOL.
$clearText = ($clearTemplate.Replace('__DEVBASE__', $devBase)) -replace "`r", ''
[System.IO.File]::WriteAllText($clearLocal, $clearText)
Write-Host "clearing $devBase (keeping $allowlist + user_script.js)"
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
    Write-Host "log (debug build): logcat -s Fkiab  /  <app>/files/fkiab.log"
}
