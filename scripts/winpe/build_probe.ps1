# SPDX-License-Identifier: BSD-2-Clause
# Build only the diagnostic application. No media or device operations.
param(
    [Parameter(Mandatory=$true)][string]$Output,
    [Parameter(Mandatory=$true)][string]$VcInclude,
    [string]$SdkRoot = (Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) "Windows Kits\10"),
    [string]$SdkVersion = "10.0.19041.0"
)
$ErrorActionPreference = "Stop"
$inc = Join-Path $SdkRoot "Include\$SdkVersion"
$lib = Join-Path $SdkRoot "Lib\$SdkVersion\um\arm64"
foreach ($path in @("$inc\um\Windows.h", "$lib\kernel32.lib", "$VcInclude\vcruntime.h")) {
    if (!(Test-Path -LiteralPath $path -PathType Leaf)) { throw "Missing $path" }
}
$dest = (New-Item -Path $Output -ItemType Directory -Force).FullName
$obj = Join-Path $dest "OppoPe43.obj"
$exe = Join-Path $dest "OppoPe43.exe"
# The process starts directly in ProbeEntry. It uses only Win32 libraries.
& clang-cl --target=aarch64-pc-windows-msvc /nologo /TC /O2 /Zl /GS- /W4 /WX /utf-8 /Brepro /X `
    /D_WIN32_WINNT=0x0A00 /DUNICODE /D_UNICODE /imsvc"$VcInclude" /imsvc"$inc\ucrt" /imsvc"$inc\shared" /imsvc"$inc\um" `
    /c "$PSScriptRoot\Probe.c" /Fo"$obj"
if ($LASTEXITCODE) { throw "Probe compilation failed" }
& lld-link /machine:arm64 /subsystem:console /entry:ProbeEntry /nodefaultlib /Brepro /dynamicbase /nxcompat `
    /opt:ref /opt:icf /out:"$exe" "$obj" "$lib\kernel32.lib" "$lib\user32.lib" "$lib\gdi32.lib"
if ($LASTEXITCODE) { throw "Probe link failed" }
Get-FileHash -LiteralPath $exe -Algorithm SHA256 | Select-Object -ExpandProperty Hash
