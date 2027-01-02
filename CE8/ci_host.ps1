$ErrorActionPreference = 'Stop'
$vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
$vs = & $vswhere -latest -products '*' -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Visual Studio 2022 x64 tools are required' }
$sdk = "${env:ProgramFiles(x86)}\Windows Kits\10"
$downloads = Join-Path $env:RUNNER_TEMP 'ce8'
$cache = New-Item -ItemType Directory -Path "$downloads\toolcache" -Force
$free = [math]::Floor($cache.PSDrive.Free / 1GB)
if ($env:CE8_TARGET -eq 'split' -and $free -lt 105) {
  throw "Split build requires at least 105 GiB free on every runner. Found $free GiB."
}
$full = $env:CE8_TARGET -eq 'split' -or $env:CE8_TARGET -eq 'dedicated' -or ($env:CE8_TARGET -eq 'auto' -and $free -ge 105)
"full=$full" >> $env:GITHUB_OUTPUT
"CE8_VS_ROOT=$vs" >> $env:GITHUB_ENV
"CE8_VCVARS=$vs\VC\Auxiliary\Build\vcvars64.bat" >> $env:GITHUB_ENV
"CE8_WINDOWS_SDK=$sdk" >> $env:GITHUB_ENV
"CE8_DOWNLOADS=$downloads" >> $env:GITHUB_ENV
"CE8_ABDM=$cache\ce8-abdm\win7" >> $env:GITHUB_ENV
"CE8_JAVA_HOME=$cache\ce8-abdm\win7\abdm\jre" >> $env:GITHUB_ENV
"Windows x64, $env:NUMBER_OF_PROCESSORS logical CPUs, $free GiB free. Full engine requested after preflight = $full." | Tee-Object -FilePath $env:GITHUB_STEP_SUMMARY -Append
if (!$full) {
  'Component build only. No browser DLL or offline installer will be produced.' | Tee-Object -FilePath $env:GITHUB_STEP_SUMMARY -Append
}
