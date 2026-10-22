# check.ps1 -- tail the per-app debug log of a target package on a device.
# Usage: .\check.ps1 -Package <package.name> [-Device <serial>]
param(
    [Parameter(Mandatory = $true)][string]$Package,
    [string]$Device = ''
)
$ErrorActionPreference = 'Stop'
$adbArgs = @()
if ($Device) { $adbArgs = @('-s', $Device) }
& adb @adbArgs shell "su -c 'cat /data/user/0/$Package/files/fkiab.log'"
if ($LASTEXITCODE -ne 0) { throw "no fkiab.log for $Package (debug builds only; app must have run once)" }
