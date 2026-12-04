# tools.ps1 -- portable tool/SDK resolution. Dot-sourced by build scripts.
# No machine-specific paths: everything resolves from env vars, PATH, or repo files.
# Caller must set $GumRoot (repo root) before dot-sourcing.
#
#   ANDROID_NDK_ROOT / ANDROID_NDK_HOME  -> NDK
#   ANDROID_HOME / ANDROID_SDK_ROOT      -> SDK (d8, android.jar)
#   JAVA_HOME                            -> JDK
#   FRIDA_GUM_DEVKIT                     -> frida-gum devkit dir (or -GumDir)
#   PATH                                 -> cmake, ninja (fallback: repo tools\)

function Resolve-Ndk {
    param([string]$Explicit = '')
    foreach ($c in @($Explicit, $env:ANDROID_NDK_ROOT, $env:ANDROID_NDK_HOME)) {
        if ($c -and (Test-Path (Join-Path $c 'build\cmake\android.toolchain.cmake'))) {
            return (Resolve-Path $c).Path
        }
    }
    $sdk = Resolve-AndroidSdk
    if ($sdk -and (Test-Path "$sdk\ndk")) {
        $d = Get-ChildItem "$sdk\ndk" -Directory | Sort-Object Name -Descending | Select-Object -First 1
        if ($d -and (Test-Path "$($d.FullName)\build\cmake\android.toolchain.cmake")) { return $d.FullName }
    }
    throw "Android NDK not found. Set ANDROID_NDK_ROOT to your NDK directory (see README)."
}

function Resolve-AndroidSdk {
    foreach ($c in @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT)) {
        if ($c -and (Test-Path $c)) { return (Resolve-Path $c).Path }
    }
    return $null
}

function Resolve-Jdk {
    param([string]$Exe)
    if ($env:JAVA_HOME) {
        $p = Join-Path $env:JAVA_HOME "bin\$Exe.exe"
        if (Test-Path $p) { return $p }
    }
    $c = Get-Command "$Exe.exe" -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    throw "JDK not found ($Exe.exe). Set JAVA_HOME (see README)."
}

function Resolve-D8 {
    $sdk = Resolve-AndroidSdk
    if ($sdk -and (Test-Path "$sdk\build-tools")) {
        $d8 = Get-ChildItem "$sdk\build-tools" -Directory | Sort-Object Name -Descending |
            ForEach-Object { Join-Path $_.FullName 'd8.bat' } |
            Where-Object { Test-Path $_ } | Select-Object -First 1
        if ($d8) { return $d8 }
    }
    throw "d8.bat not found in <SDK>\build-tools. Install Android SDK Build-Tools (see README)."
}

# apksigner from the SDK build-tools, and the JDK root its .bat needs as
# JAVA_HOME (the .bat looks for %JAVA_HOME%\bin\java.exe).
function Resolve-ApkSigner {
    $sdk = Resolve-AndroidSdk
    if ($sdk -and (Test-Path "$sdk\build-tools")) {
        $a = Get-ChildItem "$sdk\build-tools" -Directory | Sort-Object Name -Descending |
            ForEach-Object { Join-Path $_.FullName 'apksigner.bat' } |
            Where-Object { Test-Path $_ } | Select-Object -First 1
        if ($a) { return $a }
    }
    throw "apksigner.bat not found in <SDK>\build-tools. Install Android SDK build-tools (see README)."
}

function Resolve-JdkHome {
    if ($env:JAVA_HOME -and (Test-Path (Join-Path $env:JAVA_HOME 'bin\java.exe'))) {
        return (Resolve-Path $env:JAVA_HOME).Path
    }
    $java = Get-Command java.exe -ErrorAction SilentlyContinue
    if ($java -and ($java.Source -match '^(.*)\\bin\\java\.exe$')) {
        return (Resolve-Path $Matches[1]).Path
    }
    return $null
}

function Resolve-AndroidJar {
    $sdk = Resolve-AndroidSdk
    if ($sdk -and (Test-Path "$sdk\platforms")) {
        $jar = Get-ChildItem "$sdk\platforms" -Directory | Sort-Object Name -Descending |
            ForEach-Object { Join-Path $_.FullName 'android.jar' } |
            Where-Object { Test-Path $_ } | Select-Object -First 1
        if ($jar) { return $jar }
    }
    throw "android.jar not found in <SDK>\platforms (see README)."
}

function Resolve-Cmake {
    $c = Get-Command cmake -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    $v = Join-Path $GumRoot 'tools\cmake\bin\cmake.exe'
    if (Test-Path $v) { return $v }
    throw "cmake not found: install it on PATH or use the bundled tools\cmake (see README)."
}

function Resolve-Ninja {
    $c = Get-Command ninja -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    $v = Join-Path $GumRoot 'tools\ninja\ninja.exe'
    if (Test-Path $v) { return $v }
    throw "ninja not found: install it on PATH or use the bundled tools\ninja (see README)."
}

function Resolve-RepoJar {
    param([string]$Pattern)
    $f = Get-ChildItem (Join-Path $GumRoot 'helper\libs') -Filter $Pattern -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($f) { return $f.FullName }
    throw "helper jar missing: helper\libs\$Pattern (see README)."
}
