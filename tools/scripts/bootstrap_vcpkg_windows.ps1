param(
    [Parameter(Mandatory = $true)]
    [string]$VcpkgRoot
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $false
& (Join-Path $VcpkgRoot 'bootstrap-vcpkg.bat')
if ($LASTEXITCODE -eq 0) {
    exit 0
}

$metadata = ConvertFrom-StringData (Get-Content -Raw (Join-Path $VcpkgRoot 'scripts/vcpkg-tool-metadata.txt'))
$tag = $metadata.VCPKG_TOOL_RELEASE_TAG
if ([string]::IsNullOrWhiteSpace($tag) -or $tag -notmatch '^\d{4}-\d{2}-\d{2}$') {
    throw 'Invalid vcpkg tool release tag in the pinned checkout.'
}

$destination = Join-Path $VcpkgRoot 'vcpkg.exe'
$temporary = Join-Path $VcpkgRoot 'vcpkg-download.exe'
for ($attempt = 1; $attempt -le 3; $attempt++) {
    try {
        $nonce = [guid]::NewGuid().ToString('N')
        $url = "https://github.com/microsoft/vcpkg-tool/releases/download/$tag/vcpkg.exe?orion_retry=$nonce"
        Invoke-WebRequest -Uri $url -OutFile $temporary
        & $temporary version --disable-metrics
        if ($LASTEXITCODE -ne 0) { throw 'Downloaded vcpkg executable failed its version check.' }
        Move-Item -Force $temporary $destination
        exit 0
    }
    catch {
        Write-Warning "vcpkg tool download attempt $attempt failed: $_"
        if ($attempt -eq 3) { throw }
    }
}