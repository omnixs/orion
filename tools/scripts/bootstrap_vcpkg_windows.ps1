param(
    [Parameter(Mandatory = $true)]
    [string]$VcpkgRoot
)

$ErrorActionPreference = 'Stop'
& (Join-Path $VcpkgRoot 'bootstrap-vcpkg.bat')
if ($LASTEXITCODE -ne 0) {
    throw "vcpkg bootstrap failed with exit code $LASTEXITCODE."
}