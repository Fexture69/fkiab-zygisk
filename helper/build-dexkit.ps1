# build-dexkit.ps1 -- d8 DexKit 2.3.0 AAR classes + kotlin-stdlib + flatbuffers -> dexkit_dex.h
$ErrorActionPreference = 'Stop'

$ROOT   = Split-Path -Parent $MyInvocation.MyCommand.Path
$GumRoot = Split-Path -Parent $ROOT
. "$GumRoot\tools.ps1"
$LIBS   = "$ROOT\libs"
$CL_DK  = "$ROOT\classes-dexkit"
$OUT    = "$ROOT\out-dexkit"
$JNI_OUT = "$ROOT\..\jni"

$JAVAC = Resolve-Jdk javac
$D8    = Resolve-D8
$ANDROID_JAR = Resolve-AndroidJar
$KT_STDLIB = Resolve-RepoJar 'kotlin-stdlib-*.jar'
$FLATBUFFERS = Resolve-RepoJar 'flatbuffers-java-*.jar'

foreach ($f in @("$LIBS\aar_extract\classes.jar", $KT_STDLIB, $FLATBUFFERS)) {
    if (-not (Test-Path $f)) { throw "missing input: $f" }
}

Remove-Item -Recurse -Force $CL_DK, $OUT -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $CL_DK, $OUT | Out-Null

# Unpack the three jars so we can sanity-check for overlapping class names
$all = @()
foreach ($j in @("$LIBS\aar_extract\classes.jar", $KT_STDLIB, $FLATBUFFERS)) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction SilentlyContinue
    $z = [IO.Compression.ZipFile]::OpenRead($j)
    $all += $z.Entries | Where-Object { $_.FullName -like '*.class' -and $_.FullName -notlike 'META-INF/*' } |
             ForEach-Object { $_.FullName }
    $z.Dispose()
}
$dupes = $all | Group-Object | Where-Object { $_.Count -gt 1 }
if ($dupes) { throw "duplicate classes: $(($dupes | ForEach-Object Name) -join ', ')" }
Write-Host "class files: $($all.Count) (no overlap)"

& cmd /c "`"$D8`" --min-api 26 --output `"$OUT`" `"$LIBS\aar_extract\classes.jar`" `"$KT_STDLIB`" `"$FLATBUFFERS`""
if ($LASTEXITCODE -ne 0) { throw "d8 failed" }
Move-Item "$OUT\classes.dex" "$OUT\dexkit.dex" -Force
$len = (Get-Item "$OUT\dexkit.dex").Length
Write-Host "dexkit.dex: $len bytes"

$bytes = [System.IO.File]::ReadAllBytes("$OUT\dexkit.dex")
$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine('#pragma once')
[void]$sb.AppendLine('#include <cstddef>')
[void]$sb.AppendLine('static const unsigned char kDexkitDex[] = {')
$line = New-Object System.Text.StringBuilder
for ($i = 0; $i -lt $bytes.Length; $i++) {
    [void]$line.Append("$($bytes[$i]),")
    if ((($i + 1) % 20) -eq 0) { [void]$sb.AppendLine($line.ToString()); $line = New-Object System.Text.StringBuilder }
}
if ($line.Length -gt 0) { [void]$sb.AppendLine($line.ToString()) }
[void]$sb.AppendLine('};')
[void]$sb.AppendLine("static const size_t kDexkitDexLen = $($bytes.Length);")
[System.IO.File]::WriteAllText("$JNI_OUT\dexkit_dex.h", $sb.ToString())
Write-Host "dexkit_dex.h generated ($len bytes)"
