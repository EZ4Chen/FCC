param([string]$App, [string]$Identity, [string]$Distribution)
$ErrorActionPreference = 'Stop'
$info = Get-Content -LiteralPath $Identity -Raw | ConvertFrom-Json
$output = Join-Path $Distribution ("FactoryCC-" + $info.version)
function Get-FccDigest($path) {
    $sha = [Security.Cryptography.SHA256]::Create()
    try { [Convert]::ToBase64String($sha.ComputeHash([IO.File]::ReadAllBytes($path))) }
    finally { $sha.Dispose() }
}
foreach ($file in 'FactoryCC.exe','factorycc.dll') {
    $binary = Get-Item -LiteralPath (Join-Path $output $file)
    $source = Join-Path (Split-Path $App) $file
    if ($binary.VersionInfo.ProductVersion -cne $info.build -or
        $binary.VersionInfo.Comments -cne $info.commit -or
        (Get-FccDigest $source) -cne (Get-FccDigest $binary.FullName)) {
        throw "Stale binary in distribution: $file"
    }
}
$mod = "factorycc_$($info.release).zip"
$staged = Join-Path (Split-Path (Split-Path $Identity)) "mod/$mod"
if ((Get-FccDigest (Join-Path $output $mod)) -cne (Get-FccDigest $staged)) {
    throw 'Distribution does not contain the tested Mod'
}
$lines = & $App --version | Out-String
if (-not $lines.Contains("Build $($info.build)") -or -not $lines.Contains("Commit $($info.commit)")) {
    throw 'Unexpected CLI build'
}

# Launch the packaged service on a private port and keep diagnostics in the test tree.
$listener = [Net.Sockets.TcpListener]::new([Net.IPAddress]::Loopback,0)
$listener.Start()
$port = $listener.LocalEndpoint.Port
$listener.Stop()
$url = "http://127.0.0.1:$port"
$server = [Diagnostics.Process]::new()
$server.StartInfo.FileName = Join-Path $output 'FactoryCC.exe'
$server.StartInfo.Arguments = "--quiet --web --http $port"
$server.StartInfo.UseShellExecute = $false
$server.StartInfo.CreateNoWindow = $true
$server.StartInfo.RedirectStandardOutput = $true
$server.StartInfo.RedirectStandardError = $true
$server.StartInfo.EnvironmentVariables['LOCALAPPDATA'] = Join-Path $PWD.Path 'profile'
function Request-FccApi($body) {
    $payload = @{ v=1; player=1; session=''; request=[guid]::NewGuid().ToString(); body=$body }
    Invoke-RestMethod "$url/api" -Method Post -ContentType 'application/json' -Body (ConvertTo-Json $payload -Compress)
}
[void]$server.Start()
try {
    $banner = $server.StandardOutput.ReadLine()
    if (-not $banner -or -not $banner.Contains("FactoryCC $($info.version) ")) {
        throw "Unexpected startup: $banner"
    }
    $web = (Invoke-WebRequest "$url/app.js" -UseBasicParsing).Content
    if (-not $web.Contains("build:'$($info.build)'")) { throw 'Stale web client' }
    foreach ($wrong in @(@{op='hello'}, @{op='hello';web_version=$info.release},
                         @{op='hello';web_version="$($info.release)-1-g0000000"},
                         @{op='hello';mod_version=$info.build})) {
        $refused = Request-FccApi $wrong
        if ($refused.ok -or $refused.session -or $refused.diagnostic.compiler.build -cne $info.build) {
            throw 'A missing, stale or wrong-transport client was admitted or misdiagnosed'
        }
    }
    $hello = Request-FccApi @{op='hello';web_version=$info.build}
    $health = Request-FccApi @{op='health'}
    if (-not $hello.ok -or -not $hello.session -or $hello.build -cne $info.build -or
        $health.build -cne $info.build -or $health.commit -cne $info.commit) {
        throw 'Matching client and service did not agree'
    }
} finally {
    if (-not $server.HasExited) { $server.Kill() }
    $server.WaitForExit()
    $server.Dispose()
}
