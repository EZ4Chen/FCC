param([string]$Identity, [string]$Distribution)
$ErrorActionPreference = 'Stop'
$info = Get-Content -LiteralPath $Identity -Raw | ConvertFrom-Json
$output = Join-Path $Distribution ("FactoryCC-" + $info.version)
$binary = Get-Item -LiteralPath (Join-Path $output 'FactoryCC.exe')
if ($binary.VersionInfo.ProductVersion -cne $info.version -or $binary.VersionInfo.FileVersion -cne $info.version -or
    $binary.VersionInfo.Comments -cne $info.commit) {
    throw 'Windows file metadata differs from the build identity'
}
if (Test-Path -LiteralPath (Join-Path $output 'factorycc.dll')) {
    throw 'Unexpected separate engine in distribution'
}
