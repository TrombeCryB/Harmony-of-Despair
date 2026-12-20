[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$SdkRoot,
    [Parameter(Mandatory)][string]$NdkRoot,
    [Parameter(Mandatory)][string]$OriginalApk,
    [Parameter(Mandatory)][string]$BuildTools,
    [Parameter(Mandatory)][string]$AndroidJar,
    [Parameter(Mandatory)][string]$Keys,
    [Parameter(Mandatory)][string]$BuildDir,
    [int]$Jobs = 8
)
$ErrorActionPreference = 'Stop'
$SdkRoot = (Resolve-Path -LiteralPath $SdkRoot).Path
$NdkRoot = (Resolve-Path -LiteralPath $NdkRoot).Path
$BuildDir = (Resolve-Path -LiteralPath $BuildDir).Path
$patch = (Resolve-Path "$PSScriptRoot/../../../thirdparty/patches/rexglue-android-canvas.patch").Path
git -C $SdkRoot apply --reverse --check $patch
if ($LASTEXITCODE) { throw 'Apply the matching ReX SDK patch first. See docs/ANDROID-CANVAS.md.' }
$hash = (Get-FileHash -LiteralPath $OriginalApk -Algorithm SHA256).Hash
if ($hash -ne '6d636daef2516b06190f05cfc388fd53f797319336f98686a09c95a7feabb8b8') {
    throw 'Expected the 0.43-zh.1 archive.'
}
$libs = Join-Path $BuildDir 'prebuilt-43/lib/arm64-v8a'
$oldPath = $env:Path
try {
    $env:Path = "$NdkRoot/toolchains/llvm/prebuilt/windows-x86_64/bin;$oldPath"
    python -m zipfile -e $OriginalApk "$BuildDir/prebuilt-43"
    if ($LASTEXITCODE) { throw 'Archive extraction failed.' }
    cmake -S $SdkRoot -B "$SdkRoot/out/hod" -G Ninja "-DHOD_ANDROID_LIBS:PATH=$libs" `
        "-DCMAKE_TOOLCHAIN_FILE=$NdkRoot/build/cmake/android.toolchain.cmake" `
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_shared `
        -DCMAKE_BUILD_TYPE=Release -DREXGLUE_ENABLE_TRACY=OFF
    if ($LASTEXITCODE) { throw 'CMake failed.' }
    cmake --build "$SdkRoot/out/hod" --target rexgpu-xenos --parallel $Jobs
    if ($LASTEXITCODE) { throw 'Native build failed.' }
    # The client embeds a second CMake build of the SDK. Keep its libraries
    # out of the standalone GPU build used for packaging.
    $entry = Join-Path $BuildDir 'entry'
    cmake -S "$PSScriptRoot/../../.." -B $entry -G Ninja "-DHOD_ANDROID_LIBS:PATH=$libs" `
        "-DREXSDK_DIR:PATH=$SdkRoot" "-DREXGLUE_OUTPUT_DIR:PATH=$entry/rex-output" "-DCMAKE_TOOLCHAIN_FILE=$NdkRoot/build/cmake/android.toolchain.cmake" `
        -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-29 -DANDROID_STL=c++_shared `
        -DCMAKE_BUILD_TYPE=Release -DREXGLUE_ENABLE_TRACY=OFF -DREXGLUE_USE_PREGENERATED=ON -DREXGLUE_RECOMP_DEBUG_INFO=none
    if ($LASTEXITCODE) { throw 'Entry configuration failed.' }
    cmake --build $entry --target hod_main --parallel $Jobs
    if ($LASTEXITCODE) { throw 'Main build failed.' }
    python "$PSScriptRoot/build.py" $BuildDir $OriginalApk $BuildTools $AndroidJar $Keys `
        "$SdkRoot/out/linux-arm64/librexgpu-xenos.so" "$entry/hod/libmain.so"
    if ($LASTEXITCODE) { throw 'Packaging failed.' }
} finally {
    $env:Path = $oldPath
}
