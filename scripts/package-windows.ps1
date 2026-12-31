# Build the Windows x64 release archives.
# Usage: pwsh scripts/package-windows.ps1 -Build build -Toolchain llvm-mingw -Out dist
# Output: <Out>/nz-windows-x64.zip and <Out>/nzc-compiler-windows-x64.zip
param(
  [Parameter(Mandatory=$true)][string]$Build,
  [Parameter(Mandatory=$true)][string]$Toolchain,   # llvm-mingw root (clang, llvm-ar)
  [string]$Out = "dist"
)
$ErrorActionPreference = "Stop"

# Invoke native tools through .NET ArgumentList. This preserves each argument as
# one token (notably "-O2") and avoids PowerShell native-argument re-parsing.
function Invoke-NativeTool {
  param(
    [Parameter(Mandatory=$true)][string]$FilePath,
    [Parameter(Mandatory=$true)][AllowEmptyCollection()][string[]]$Arguments,
    [Parameter(Mandatory=$true)][string]$Label
  )

  $startInfo = [System.Diagnostics.ProcessStartInfo]::new()
  $startInfo.FileName = $FilePath
  $startInfo.UseShellExecute = $false
  $startInfo.RedirectStandardOutput = $true
  $startInfo.RedirectStandardError = $true
  foreach ($argument in $Arguments) {
    [void]$startInfo.ArgumentList.Add([string]$argument)
  }

  $process = [System.Diagnostics.Process]::new()
  $process.StartInfo = $startInfo
  if (-not $process.Start()) { throw "Could not start $Label ($FilePath)" }

  # Drain both streams asynchronously to avoid blocking if either pipe fills.
  $stdoutTask = $process.StandardOutput.ReadToEndAsync()
  $stderrTask = $process.StandardError.ReadToEndAsync()
  $process.WaitForExit()
  $stdout = $stdoutTask.GetAwaiter().GetResult()
  $stderr = $stderrTask.GetAwaiter().GetResult()

  if ($stdout) { Write-Host $stdout.TrimEnd() }
  if ($stderr) { Write-Host $stderr.TrimEnd() }
  if ($process.ExitCode -ne 0) {
    throw "$Label failed with exit code $($process.ExitCode)"
  }
}

$root = Resolve-Path (Join-Path $PSScriptRoot "..")
$Build = Resolve-Path $Build
$Toolchain = Resolve-Path $Toolchain
New-Item -ItemType Directory -Force -Path $Out | Out-Null
$Out = Resolve-Path $Out

$verMatch = Select-String -Path "$root\CMakeLists.txt" -Pattern 'VERSION (\d+\.\d+\.\d+)' | Select-Object -First 1
if (-not $verMatch) { throw "Could not determine version from CMakeLists.txt" }
$version = $verMatch.Matches[0].Groups[1].Value

$name = "nz-windows-x64"
$tmp = Join-Path ([IO.Path]::GetTempPath()) ("nz-pkg-" + [guid]::NewGuid().ToString())
$stage = Join-Path $tmp $name

try {
  foreach ($d in "bin","include","runtime","lib","examples","docs","tests") {
    New-Item -ItemType Directory -Force -Path "$stage\$d" | Out-Null
  }
  foreach ($c in "release","debug") {
    foreach ($k in "static","shared") {
      New-Item -ItemType Directory -Force -Path "$stage\libs\$c\$k" | Out-Null
    }
  }

  # compiler (+ app-local VC++ runtime) and sources
  Copy-Item "$Build\nzc.exe" "$stage\bin\"
  # NZNative: nzc looks for the DLL (and its import library) next to itself, the loader in ..\runtime
  Copy-Item "$Build\nznative\nz_native.dll","$Build\nznative\nz_native.lib" "$stage\bin\"
  Copy-Item "$root\runtime\nz_nznative_loader.c" "$stage\runtime\"
  # media libraries + import libraries; FFmpeg DLLs when nz.video was built with FFMPEG_ROOT
  foreach ($m in "nzaudio","nzsqlite","nzvideo","nzsecurity","nzzip") {
    Copy-Item "$Build\$m.dll","$Build\$m.lib" "$stage\bin\"
  }
  if ($env:FFMPEG_ROOT) {
    Copy-Item "$env:FFMPEG_ROOT\bin\*.dll" "$stage\bin\"
    Copy-Item "$env:FFMPEG_ROOT\LICENSE*" "$stage\docs\" -ErrorAction SilentlyContinue
  }
  foreach ($dll in "vcruntime140.dll","vcruntime140_1.dll","msvcp140.dll") {
    Copy-Item "$env:WINDIR\System32\$dll" "$stage\bin\" -ErrorAction SilentlyContinue
  }
  Copy-Item "$root\runtime\nz_runtime.c","$root\runtime\nz_runtime.h" "$stage\runtime\"
  Copy-Item "$root\runtime\nz_runtime.h" "$stage\include\"
  Copy-Item -Recurse "$root\lib\*" "$stage\lib\"
  Copy-Item -Recurse "$root\third_party" "$stage\"
  $gcFlags = @("-DNZ_GC", "-DLARGE_CONFIG", "-DGC_THREADS", "-DGC_BUILTIN_ATOMIC", "-DGC_NOT_DLL", "-DDONT_USE_USER32_DLL", "-I$root\third_party\bdwgc\include")
  Copy-Item -Recurse "$root\examples\*" "$stage\examples\"
  Copy-Item "$root\README.md","$root\CHANGELOG_AUDIT.md" "$stage\docs\" -ErrorAction SilentlyContinue
  if (Test-Path "$root\docs") { Copy-Item -Recurse "$root\docs\*" "$stage\docs\" }
  Copy-Item "$root\nzc.json" "$stage\"

  # libraries built with the SAME toolchain nzc uses (llvm-mingw, x86_64-w64-windows-gnu)
  $clang = "$Toolchain\bin\clang.exe"
  $ar = "$Toolchain\bin\llvm-ar.exe"
  $target = "x86_64-w64-windows-gnu"

  foreach ($cfg in "release","debug") {
    $flags = if ($cfg -eq "release") { @("-O2") } else { @("-O0","-g") }
    $obj = Join-Path $tmp "nz_runtime_$cfg.o"
    $compileArgs = @("--target=$target") + $flags + $gcFlags + @(
      "-I$root\runtime", "-c", "$root\runtime\nz_runtime.c", "-o", $obj
    )
    $gcObj = Join-Path $tmp "gc_$cfg.o"
    $gcArgs = @("--target=$target", "-w") + $flags + $gcFlags + @("-c", "$root\third_party\bdwgc\extra\gc.c", "-o", $gcObj)
    Invoke-NativeTool -FilePath $clang -Arguments $gcArgs -Label "compile collector ($cfg)"
    Invoke-NativeTool -FilePath $clang -Arguments $compileArgs -Label "compile runtime ($cfg)"

    $staticLibrary = "$stage\libs\$cfg\static\libnz_runtime.a"
    Invoke-NativeTool -FilePath $ar -Arguments @("rcs", $staticLibrary, $obj, $gcObj) -Label "archive runtime ($cfg)"

    $sharedLibrary = "$stage\libs\$cfg\shared\nz_runtime.dll"
    $importLibrary = "$stage\libs\$cfg\shared\libnz_runtime.dll.a"
    $sharedArgs = @("--target=$target", "-shared") + $flags + @(
      "-I$root\runtime", "$root\runtime\nz_runtime.c",
      "-o", $sharedLibrary, "-Wl,--out-implib,$importLibrary", "-lws2_32", "-lwinhttp"
    )
    Invoke-NativeTool -FilePath $clang -Arguments $sharedArgs -Label "shared runtime ($cfg)"
  }

  # nz_libstd.dll: the runtime + collector that NZ programs link to (lives next to nzc.exe)
  $stdArgs = @("--target=$target", "-shared", "-O2", "-w") + $gcFlags + @(
    "-I$root\runtime", "$root\runtime\nz_runtime.c", "$root\third_party\bdwgc\extra\gc.c",
    "-o", "$stage\bin\nz_libstd.dll", "-Wl,--export-all-symbols", "-Wl,--out-implib,$stage\bin\libnz_libstd.dll.a", "-lws2_32", "-lwinhttp"
  )
  Invoke-NativeTool -FilePath $clang -Arguments $stdArgs -Label "nz_libstd.dll"

  # library test: build + run against the release static library BEFORE packaging
  Copy-Item "$root\tests\test_runtime.c" "$stage\tests\"
  $t = Join-Path $tmp "test_runtime.exe"
  $testArgs = @(
    "--target=$target", "-O1", "-UNDEBUG", "-I$root\runtime",
    "$stage\tests\test_runtime.c", "$root\runtime\nz_runtime.c",
    "-lws2_32", "-lwinhttp",
    "-o", $t
  )
  Invoke-NativeTool -FilePath $clang -Arguments $testArgs -Label "test_runtime build"
  Invoke-NativeTool -FilePath $t -Arguments @() -Label "test_runtime"

  @'
param([string]$Prefix = "$env:LOCALAPPDATA\NZ")
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
New-Item -ItemType Directory -Force -Path $Prefix | Out-Null
Copy-Item -Recurse -Force "$here\*" $Prefix

$binDir = Join-Path $Prefix "bin"
$userPath = [Environment]::GetEnvironmentVariable("PATH", "User")
$parts = @()
if ($userPath) { $parts = $userPath.Split(";", [StringSplitOptions]::RemoveEmptyEntries) }
if ($parts -notcontains $binDir) {
  $newPath = if ($userPath) { "$binDir;$userPath" } else { $binDir }
  [Environment]::SetEnvironmentVariable("PATH", $newPath, "User")
  Write-Host "Added $binDir to User PATH (restart terminal to apply)"
}
Write-Host "Installed to $Prefix"
'@ | Set-Content "$stage\install.ps1" -Encoding UTF8

  @'
param([string]$Prefix = "$env:LOCALAPPDATA\NZ")
if (-not (Test-Path "$Prefix\manifest.json")) { Write-Error "No NZ installation found in $Prefix"; exit 1 }

$binDir = Join-Path $Prefix "bin"
$userPath = [Environment]::GetEnvironmentVariable("PATH", "User")
if ($userPath) {
  $filtered = $userPath.Split(";", [StringSplitOptions]::RemoveEmptyEntries) | Where-Object { $_ -ne $binDir }
  [Environment]::SetEnvironmentVariable("PATH", ($filtered -join ";"), "User")
}

Remove-Item -Recurse -Force $Prefix
Write-Host "Removed $Prefix"
'@ | Set-Content "$stage\uninstall.ps1" -Encoding UTF8

  $manifest = [ordered]@{
    name = "nz"
    version = $version
    os = "windows"
    arch = "x64"
    llvm = "18"
    components = [ordered]@{
      compiler = "bin/nzc.exe"
      runtimeSource = "runtime/nz_runtime.c"
      libraries = @(
        "libs/release/static/libnz_runtime.a",
        "libs/release/shared/nz_runtime.dll",
        "libs/debug/static/libnz_runtime.a",
        "libs/debug/shared/nz_runtime.dll"
      )
    }
    dependencies = [ordered]@{
      runtime = @("toolchain (llvm-mingw, separate archive nz-toolchain-windows-x64.zip)")
      packageManager = "not included in this release"
    }
  }
  $manifest | ConvertTo-Json -Depth 5 | Set-Content "$stage\manifest.json" -Encoding UTF8

  Compress-Archive -Path "$stage\*" -DestinationPath "$Out\$name.zip" -Force
  Write-Host "Created $Out\$name.zip"

  # compiler-only archive
  $cname = "nzc-compiler-windows-x64"
  $cstage = Join-Path $tmp $cname
  foreach ($d in "bin","runtime","lib","libs") {
    New-Item -ItemType Directory -Force -Path "$cstage\$d" | Out-Null
  }
  Copy-Item -Recurse "$stage\third_party" "$cstage\"
  Copy-Item "$stage\bin\*" "$cstage\bin\"
  Copy-Item "$stage\runtime\*" "$cstage\runtime\"
  Copy-Item -Recurse "$stage\lib\*" "$cstage\lib\"
  Copy-Item -Recurse "$stage\libs\*" "$cstage\libs\"
  Copy-Item "$stage\nzc.json","$stage\manifest.json","$stage\install.ps1","$stage\uninstall.ps1" $cstage

  Compress-Archive -Path "$cstage\*" -DestinationPath "$Out\$cname.zip" -Force
  Write-Host "Created $Out\$cname.zip"
}
finally {
  if (Test-Path $tmp) {
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
  }
}