param([string]$Config = 'Release')
# Builds pak_to_glb (x64). Output: bin\<Config>\pak_to_glb.exe; intermediate files in obj\.
# Needs Visual Studio 2022 (or its Build Tools) with the C++ desktop workload; MSBuild is found through vswhere.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent

$msbuild = Get-Command msbuild.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source
if (-not $msbuild) {
  $vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio\Installer\vswhere.exe'
  if (Test-Path $vswhere) {
    $msbuild = & $vswhere -latest -products * -requires Microsoft.Component.MSBuild -find 'MSBuild\**\Bin\MSBuild.exe' | Select-Object -First 1
  }
}
if (-not $msbuild) { throw 'MSBuild not found: install Visual Studio 2022 or its Build Tools (C++ desktop workload).' }

$log = Join-Path $root 'obj\build.log'
New-Item -ItemType Directory -Force (Join-Path $root 'obj') | Out-Null
& $msbuild (Join-Path $root 'pak_to_glb.sln') /m /nr:false /nologo /v:m "/p:Configuration=$Config" "/p:Platform=x64" "/p:PreferredToolArchitecture=x64" |
  Tee-Object -FilePath $log | Where-Object { $_ -match ': (fatal )?error |warning C|Build succeeded|Build FAILED|LNK\d+:' } | Select-Object -Unique -First 60
$code = $LASTEXITCODE
"exit $code"
exit $code
