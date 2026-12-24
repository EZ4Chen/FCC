# Run with no switches to inspect a local distribution, without credentials or network access.
param([ValidatePattern('^[a-zA-Z0-9][a-zA-Z0-9_-]*$')][string]$Preset = 'win-x64', [switch]$Publish)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Net.Http
Add-Type -AssemblyName System.IO.Compression

function Read-FccZipText($Zip, [string]$Path) {
    $entry = $Zip.GetEntry($Path)
    if (-not $entry) { throw "Missing Mod file: $Path" }
    $reader = [IO.StreamReader]::new($entry.Open())
    try { $reader.ReadToEnd() } finally { $reader.Dispose() }
}

function Get-FccDistribution([string]$BuildDir) {
    $source = Get-Content -LiteralPath 'mods/factorycc/info.json' -Raw -Encoding UTF8 | ConvertFrom-Json
    $id = Get-Content -LiteralPath "$BuildDir/generated/build.json" -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($source.name -cne 'factorycc' -or $id.release -cne $source.version -or
        $id.version -cnotmatch '^[0-9]+\.[0-9]+\.[0-9]+(-[0-9a-f]{6})?$') { throw 'Rebuild the current release first.' }
    $folder = "$BuildDir/dist/Release/FactoryCC-$($id.version)"
    $manifest = Get-Content -LiteralPath "$folder/manifest.json" -Raw -Encoding UTF8 | ConvertFrom-Json
    if ($id.api -ne $manifest.api -or $id.version -cne $manifest.version -or $id.build -cne $manifest.build -or $id.commit -cne $manifest.commit) {
        throw 'Backend manifest and build identity differ.'
    }
    $name = $manifest.backend.name
    if (-not $name -or $name -cnotmatch '^(?:[A-Za-z0-9_-][A-Za-z0-9_.-]*/)*[A-Za-z0-9_-][A-Za-z0-9_.-]*$' -or
        (Get-FileHash -LiteralPath "$folder/$name").Hash -ine $manifest.backend.sha256) {
        throw 'Backend does not match the distribution manifest.'
    }
    $root = "factorycc_$($id.release)"
    $path = (Get-Item -LiteralPath "$folder/$root.zip").FullName
    $bytes = [IO.File]::ReadAllBytes($path)
    $stream = [IO.MemoryStream]::new($bytes, $false)
    $zip = [IO.Compression.ZipArchive]::new($stream, [IO.Compression.ZipArchiveMode]::Read)
    try {
        $info = Read-FccZipText $zip "$root/info.json" | ConvertFrom-Json
        $lua = (Read-FccZipText $zip "$root/scripts/build.lua").Trim()
        $expected = 'return {version="' + $id.version + '",release="' + $id.release + '",build="' + $id.build + '",commit="' + $id.commit + '",api=' + $id.api + '}'
        if ($info.name -cne $source.name -or $info.version -cne $id.release -or $lua -cne $expected) {
            throw 'Mod and backend identities differ.'
        }
    } finally { $zip.Dispose() }
    $sha = [Security.Cryptography.SHA256]::Create()
    try { $hash = [BitConverter]::ToString($sha.ComputeHash($bytes)).Replace('-', '') } finally { $sha.Dispose() }
    if ($manifest.mod.name -cne "$root.zip" -or $hash -ine $manifest.mod.sha256) { throw 'Mod does not match the distribution manifest.' }
    if ($hash -cne (Get-FileHash -LiteralPath "$BuildDir/mod/$root.zip").Hash) { throw 'Distribution differs from the built Mod.' }
    [pscustomobject]@{ Identity=$id; Path=$path; Bytes=$bytes; Hash=$hash }
}

function Test-FccRelease($Identity) {
    if ($Identity.version -cne $Identity.release -or -not $Identity.commit) { return $false }
    $commit = git rev-parse HEAD
    if ($LASTEXITCODE -or $commit -cne $Identity.commit) { return $false }
    if ($Identity.build -cne "$($Identity.release)-$($commit.Substring(0,16))") { return $false }
    $tags = git tag --points-at HEAD
    if ($LASTEXITCODE -or $tags -cnotcontains "v$($Identity.release)") { return $false }
    $changes = git status --porcelain --untracked-files=normal
    return ($LASTEXITCODE -eq 0 -and -not $changes)
}

# The upload URL is a temporary credential too. Never print responses,
# request objects, exceptions from HTTP, or the URL supplied by the portal.
function Send-FccMod($Client, $Package, [string]$Key) {
    $step = 'init_upload'
    $init = $reply = $upload = $result = $null
    try {
        $init = [Net.Http.HttpRequestMessage]::new([Net.Http.HttpMethod]::Post,
            'https://mods.factorio.com/api/v2/mods/releases/init_upload')
        $init.Headers.Authorization = [Net.Http.Headers.AuthenticationHeaderValue]::new('Bearer', $Key)
        $init.Content = [Net.Http.MultipartFormDataContent]::new()
        $init.Content.Add([Net.Http.StringContent]::new('factorycc'), 'mod')
        $reply = $Client.SendAsync($init).GetAwaiter().GetResult()
        if (-not $reply.IsSuccessStatusCode) { throw 'Initialization failed' }
        $data = $reply.Content.ReadAsStringAsync().GetAwaiter().GetResult() | ConvertFrom-Json
        $uri = [Uri]::new($data.upload_url, [UriKind]::Absolute)
        if ($data.error -or $uri.Scheme -ne 'https' -or $uri.UserInfo -or -not $uri.Host) { throw 'Invalid upload URL' }
        $step = 'finish_upload'
        $upload = [Net.Http.HttpRequestMessage]::new([Net.Http.HttpMethod]::Post, $uri)
        $upload.Content = [Net.Http.MultipartFormDataContent]::new()
        $file = [Net.Http.ByteArrayContent]::new($Package.Bytes)
        $file.Headers.ContentType = [Net.Http.Headers.MediaTypeHeaderValue]::new('application/zip')
        $upload.Content.Add($file, 'file', [IO.Path]::GetFileName($Package.Path))
        $result = $Client.SendAsync($upload).GetAwaiter().GetResult()
        if (-not $result.IsSuccessStatusCode) { throw 'Upload failed' }
        $status = $result.Content.ReadAsStringAsync().GetAwaiter().GetResult() | ConvertFrom-Json
        if ($status.error -or $status.success -isnot [bool] -or -not $status.success) { throw 'No confirmation' }
    } catch {
        throw "Mod Portal did not confirm $step. Check the portal before retrying."
    } finally {
        foreach ($object in $init,$reply,$upload,$result) { if ($null -ne $object) { $object.Dispose() } }
    }
}

if ($MyInvocation.InvocationName -eq '.') { return }
Push-Location -LiteralPath (Split-Path -Parent $PSScriptRoot)
try {
    $dir = "build/$Preset"
    $cache = Get-Content -LiteralPath "$dir/CMakeCache.txt"
    $cmake = ($cache -match '^CMAKE_COMMAND:INTERNAL=' -replace '^.*?=', '')[0]
    $ctest = ($cache -match '^CMAKE_CTEST_COMMAND:INTERNAL=' -replace '^.*?=', '')[0]
    & $cmake "-DROOT=$($PWD.Path)" "-DVERIFY=$dir/generated/build.json" -P cmake/BuildIdentity.cmake
    if ($LASTEXITCODE) { throw 'Rebuild the current working tree before publishing.' }
    & $ctest --test-dir $dir -C Release --no-tests=error -R '^(app\.identity|mod\.package)$'
    if ($LASTEXITCODE) { throw 'Release artifact checks failed.' }
    $pair = Get-FccDistribution $dir
    $ready = Test-FccRelease $pair.Identity
    Write-Output "FactoryCC $($pair.Identity.version) | $($pair.Path) | SHA256 $($pair.Hash)"
    if (-not $Publish) { Write-Output "Preview only. Tagged release: $ready"; return }
    if (-not $ready) { throw 'Publishing requires a clean release built from the matching vX.Y.Z tag.' }

    # Verify both the tag and the exact artifact again before accessing credentials.
    if (-not (Test-FccRelease $pair.Identity) -or (Get-FccDistribution $dir).Hash -cne $pair.Hash) {
        throw 'Release verification failed.'
    }

    $handler = [Net.Http.HttpClientHandler]::new()
    $handler.AllowAutoRedirect = $false
    $handler.UseCookies = $false
    $client = [Net.Http.HttpClient]::new($handler)
    try {
        $desktop = [Environment]::GetFolderPath('DesktopDirectory')
        if (-not $desktop) { throw 'Desktop folder unavailable.' }
        $key = [IO.File]::ReadAllText((Join-Path $desktop 'factorio api.txt')).Trim()
        if ($key -cnotmatch '^[!-~]+$') { throw 'Expected a single API key in the desktop file.' }
        Send-FccMod $client $pair $key
        Write-Output "Published factorycc $($pair.Identity.release) on the Factorio Mod Portal."
    } finally { $key = $null; $client.Dispose() }
} finally { Pop-Location }
