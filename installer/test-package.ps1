# Inspect the exact MSI payload without installing a driver or changing a user's setup.
[CmdletBinding()]
param([Parameter(Mandatory)][string]$Msi)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$work = New-Item -ItemType Directory -Path "$root/target/package-$([guid]::NewGuid().ToString('N'))"
& wix msi decompile -x "$work/unpacked" -o "$work/package.wxs" $Msi
if ($LASTEXITCODE -ne 0) { throw 'Cannot unpack the Windows installer' }
[xml]$source = Get-Content -Raw -Encoding UTF8 "$work/package.wxs"
$version = & python "$PSScriptRoot/distribution.py"
if ($LASTEXITCODE) { throw 'Cannot read the distribution version' }
$expected = & "$PSScriptRoot/product-version.ps1" -Version $version
$package = $source.SelectSingleNode("//*[local-name()='Package']")
if ($package.GetAttribute('Name') -ne "Orvia $version" -or $package.GetAttribute('Version') -ne $expected) {
    throw 'The MSI does not match the application version or installer series'
}
$files = $source.SelectNodes("//*[local-name()='File']")
foreach ($name in 'orvia.exe','orvia-engine.exe','vcruntime140.dll','THIRD-PARTY-NOTICES.txt') {
    $file = @($files | Where-Object { $_.GetAttribute('Name') -eq $name })
    if ($file.Count -ne 1) { throw "Expected one copy of $name in the package" }
    $id = $file[0].GetAttribute('Id')
    Copy-Item -LiteralPath "$work/unpacked/File/$id" -Destination "$work/$name"
}
if (!(Test-Path -LiteralPath "$work/unpacked/Icon/Orvia.ico")) { throw 'Missing app icon' }
& python "$root/tests/launch.py" "$work/orvia.exe"
if ($LASTEXITCODE -ne 0) { throw 'The packaged Windows app failed its launch test' }
