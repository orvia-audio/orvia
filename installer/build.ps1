# Run from an x64 Native Tools shell. The lab build also needs a test-signed driver.
[CmdletBinding()]
param([switch]$WithTestDriver)
$ErrorActionPreference = 'Stop'
Import-Module "$PSHOME/Modules/Microsoft.PowerShell.Security/Microsoft.PowerShell.Security.psd1"
Import-Module "$PSHOME/Modules/Microsoft.PowerShell.Utility/Microsoft.PowerShell.Utility.psd1"
$root = Split-Path $PSScriptRoot
$work = New-Item -Type Directory -Force "$root/target/installer"
$destination = if ($WithTestDriver) { "$root/dist/lab" } else { "$root/dist" }
$dist = New-Item -Type Directory -Force $destination
$driver = "$root/target/driver/package"
$cer = "$root/target/driver/Orvia-Test.cer"
function Run([string]$Tool, [string[]]$Arguments) {
    & $Tool @Arguments
    if ($LASTEXITCODE -ne 0) { throw "$Tool exited with $LASTEXITCODE" }
}
Push-Location $root
try {
    $driverFlags = @()
    if ($WithTestDriver) {
        $cert = New-Object System.Security.Cryptography.X509Certificates.X509Certificate2 $cer
        foreach ($file in 'OrviaAudio.sys','OrviaAudio.cat') {
            $signature = Get-AuthenticodeSignature -LiteralPath "$driver/$file"
            if ($signature.SignerCertificate.Thumbprint -ne $cert.Thumbprint) {
                throw "Build the SYS and CAT with driver/build.ps1 -TestSign before packaging."
            }
        }
        $driverFlags = @('-d','LabDriver=1','-d',"Driver=$driver")
        Run cl.exe @('/nologo','/std:c++17','/O2','/EHsc','/MT','/DUNICODE','/D_UNICODE',
            "/Fo$work/device.obj","/Fe$work/orvia-device.exe","$PSScriptRoot/device.cpp",
            '/link','setupapi.lib','newdev.lib','cfgmgr32.lib')
    }
    $metadata = @("$PSScriptRoot/distribution.py", '--notices', "$dist/THIRD-PARTY-NOTICES.txt")
    if ($WithTestDriver) { $metadata += '--lab' }
    $version = & python @metadata
    if ($LASTEXITCODE -ne 0) { throw 'Failed to read distribution metadata' }
    # Each stable release and its preceding snapshots share an installer series.
    $productVersion = & "$PSScriptRoot/product-version.ps1" -Version $version -Series '0.10'
    $icon = "$work/orvia.ico"
    $bin = New-Item -Type Directory -Force "$root/target/release"
    Run python @('tools/prepare.py')
    Run blood @('--frozen','build','engine.main','--opt','3','-o',"$bin/orvia-engine.exe")
    Run blood @('--frozen','build','orvia.main','--opt','3','-o',"$bin/orvia.exe")
    Run python @('installer/icon.py',$icon,"$bin/orvia-engine.exe","$bin/orvia.exe")
    $suffix = if ($WithTestDriver) { '-test' } else { '' }
    $name = "Orvia-$version-windows-x64$suffix.msi"
    $runtime = Get-Item "$env:VCToolsRedistDir/x64/Microsoft.VC*.CRT/vcruntime140.dll" | Select-Object -First 1
    Run wix (@('build','-arch','x64','-d',"Runtime=$($runtime.FullName)",'-d',"AppVersion=$version",'-d',"ProductVersion=$productVersion",'-d',"Work=$work",'-d',"Dist=$dist",
        '-d',"Bin=$root/target/release",'-d',"Icon=$icon",'-intermediateFolder',"$work/wix$suffix",
        '-pdbtype','none','-out',"$dist/$name","$PSScriptRoot/Orvia.wxs") + $driverFlags)
    $files = @($name,'THIRD-PARTY-NOTICES.txt')
    if ($WithTestDriver) {
        Copy-Item -LiteralPath $cer -Destination "$dist/Orvia-Test.cer" -Force
        $files += 'Orvia-Test.cer'
    }
    $lines = foreach ($item in $files) {
        (Get-FileHash "$dist/$item" -Algorithm SHA256).Hash.ToLowerInvariant() + '  ' + $item
    }
    [IO.File]::WriteAllLines("$dist/SHA256SUMS.txt", [string[]]$lines)
} finally { Pop-Location }
