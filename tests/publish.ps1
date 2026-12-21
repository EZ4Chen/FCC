# Offline contract test. Neither the script entry point nor a network client
# is used. A fresh dummy credential must appear on the first request only.
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot '../cmake/Publish-Mod.ps1')
$dummy = [guid]::NewGuid().ToString('N')
$package = [pscustomobject]@{ Path='factorycc_1.2.3.zip'; Bytes=[byte[]](80,75,0,255,10) }
$fake = [pscustomobject]@{ Requests=@(); Mode='ok' }
$fake | Add-Member -MemberType ScriptMethod -Name SendAsync -Value {
    param($Request)
    $body = $Request.Content.ReadAsStringAsync().GetAwaiter().GetResult()
    $this.Requests += [pscustomobject]@{
        Url=$Request.RequestUri.AbsoluteUri
        Method=$Request.Method.Method
        Auth=[string]$Request.Headers.Authorization
        Body=$body
        Zip=[Convert]::ToBase64String($Request.Content.ReadAsByteArrayAsync().GetAwaiter().GetResult())
    }
    $response = [Net.Http.HttpResponseMessage]::new([Net.HttpStatusCode]::OK)
    if ($this.Requests.Length -eq 1) {
        $data = @{upload_url='https://upload.invalid/temporary-ticket'}
        if ($this.Mode -eq 'insecure') { $data.upload_url='http://upload.invalid/temporary-ticket' }
        if ($this.Mode -eq 'denied') {
            $response.StatusCode = [Net.HttpStatusCode]::Unauthorized
            $data = @{error='InvalidApiKey';message=$dummy}
        }
    } else {
        $data = @{success=$true}
        if ($this.Mode -eq 'unconfirmed') { $data = @{success='false';message=$dummy} }
        if ($this.Mode -eq 'timeout') { throw "temporary-ticket $dummy" }
    }
    $response.Content = [Net.Http.StringContent]::new(($data | ConvertTo-Json -Compress))
    $task = [Threading.Tasks.TaskCompletionSource[Net.Http.HttpResponseMessage]]::new()
    $task.SetResult($response)
    return $task.Task
}
Send-FccMod $fake $package $dummy
$a,$b = $fake.Requests
if ($fake.Requests.Length -ne 2 -or $a.Method -ne 'POST' -or $b.Method -ne 'POST' -or
    $a.Url -cne 'https://mods.factorio.com/api/v2/mods/releases/init_upload' -or
    $a.Auth -cne "Bearer $dummy" -or $a.Body -notmatch 'name="?mod"?' -or $a.Body -notmatch 'factorycc' -or
    $b.Url -cne 'https://upload.invalid/temporary-ticket' -or $b.Auth -or
    $b.Body -notmatch 'name="?file"?' -or $b.Body -notmatch 'factorycc_1\.2\.3\.zip' -or
    $a.Body.Contains($dummy) -or $b.Body.Contains($dummy)) { throw 'Incorrect upload contract.' }
$binary = [Text.Encoding]::GetEncoding(28591)
if (-not $binary.GetString([Convert]::FromBase64String($b.Zip)).Contains($binary.GetString($package.Bytes))) {
    throw 'The test ZIP was changed in transit.'
}
foreach ($mode in 'denied','insecure','unconfirmed','timeout') {
    $fake.Requests=@()
    $fake.Mode=$mode
    $errorMessage=''
    try { Send-FccMod $fake $package $dummy } catch { $errorMessage=$_.Exception.Message }
    $expected = if ($mode -in 'denied','insecure') { 1 } else { 2 }
    if ($fake.Requests.Length -ne $expected -or $errorMessage -notlike 'Mod Portal did not confirm*' -or
        $errorMessage.Contains($dummy) -or $errorMessage.Contains('temporary-ticket')) {
        throw "Unexpected failure handling for $mode."
    }
}
if ((Test-FccRelease ([pscustomobject]@{version='1.2.3-test';release='1.2.3';commit='test'})) -or
    (Test-FccRelease ([pscustomobject]@{version='1.2.3';release='1.2.3';commit=''}))) {
    throw 'A development or unversioned build was eligible for publication.'
}
