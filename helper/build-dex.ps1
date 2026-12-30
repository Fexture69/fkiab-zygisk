# build-dex.ps1 — compiles helper Java classes → helper.dex → helper_dex.h
$ErrorActionPreference = 'Stop'

$ROOT = Split-Path -Parent $MyInvocation.MyCommand.Path
$GumRoot = Split-Path -Parent $ROOT
. "$GumRoot\tools.ps1"
$JAVA_SRC = "$ROOT\src"
$CLASSES = "$ROOT\classes"
$OUT = "$ROOT\out"
$JNI_OUT = "$ROOT\..\jni"

$JAVAC = Resolve-Jdk javac
$JAVA  = Resolve-Jdk java
$D8    = Resolve-D8
$ANDROID_JAR = Resolve-AndroidJar
# DexKit / kotlin-stdlib / flatbuffers API surface (compile-time only; the
# runtime classes ship in dexkit.dex, loaded by the dexkit InMemory loader).
$DEXKIT_JAR  = "$ROOT\libs\aar_extract\classes.jar"
$KT_STDLIB   = Resolve-RepoJar 'kotlin-stdlib-*.jar'
$FLATBUFFERS = Resolve-RepoJar 'flatbuffers-java-*.jar'

Remove-Item -Recurse -Force $CLASSES, $OUT -ErrorAction SilentlyContinue
New-Item -ItemType Directory -Force -Path $CLASSES, $OUT | Out-Null

# Compile
$javaFiles = Get-ChildItem "$JAVA_SRC" -Recurse -Filter *.java | ForEach-Object { "`"$($_.FullName)`"" }
$cpParts = @($ANDROID_JAR)
foreach ($j in @($DEXKIT_JAR, $KT_STDLIB, $FLATBUFFERS)) {
    if (Test-Path $j) { $cpParts += $j } else { Write-Warning "compile classpath missing: $j" }
}
$cp = $cpParts -join ';'
# Compile. javac warns on stderr ("-source 8" bootstrap notice), so route it
# through cmd: PS5.1 turns redirected native stderr into an error under
# $ErrorActionPreference=Stop (same trick as the git and d8 calls in build.ps1).
$javacOut = cmd /c "`"$JAVAC`" -source 8 -target 8 -cp `"$cp`" -d `"$CLASSES`" $($javaFiles -join ' ') 2>&1"
if ($LASTEXITCODE -ne 0) { throw "javac failed: $javacOut" }
Write-Host "javac OK: $($javaFiles.Count) files"

# DEX
$classFiles = Get-ChildItem $CLASSES -Recurse -Filter *.class | ForEach-Object { "`"$($_.FullName)`"" }
# d8.bat is a wrapper — call it via cmd
& cmd /c "`"$D8`" --min-api 26 --output `"$OUT`" $($classFiles -join ' ')"
if ($LASTEXITCODE -ne 0) { throw "d8 failed" }
Move-Item "$OUT\classes.dex" "$OUT\helper.dex" -Force
Write-Host "helper.dex: $((Get-Item "$OUT\helper.dex").Length) bytes"

# Generate C header
$bytes = [System.IO.File]::ReadAllBytes("$OUT\helper.dex")
$sb = New-Object System.Text.StringBuilder
[void]$sb.AppendLine('#pragma once')
[void]$sb.AppendLine('#include <cstddef>')
[void]$sb.AppendLine('static const unsigned char kHelperDex[] = {')
$line = New-Object System.Text.StringBuilder
for ($i = 0; $i -lt $bytes.Length; $i++) {
    [void]$line.Append("$($bytes[$i]),")
    if (($i + 1) % 20 -eq 0) { [void]$sb.AppendLine($line.ToString()); $line = New-Object System.Text.StringBuilder }
}
if ($line.Length -gt 0) { [void]$sb.AppendLine($line.ToString()) }
[void]$sb.AppendLine('};')
[void]$sb.AppendLine("static const size_t kHelperDexLen = $($bytes.Length);")
[System.IO.File]::WriteAllText("$JNI_OUT\helper_dex.h", $sb.ToString())
Write-Host "helper_dex.h generated ($($bytes.Length) bytes)"
