#Requires -RunAsAdministrator
param(
    [string] $Port = 'COM1',
    [string] $DriverPath = (Join-Path $PSScriptRoot 'HyperPlatform.sys')
)

$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $DriverPath -PathType Leaf)) {
    throw "Driver file is missing: $DriverPath"
}
& sc.exe config HyperPlatform binPath= $DriverPath
if ($LASTEXITCODE -ne 0) {
    throw "HyperPlatform configuration failed: $LASTEXITCODE"
}
$p = [IO.Ports.SerialPort]::new($Port)
$p.Open()
& (Join-Path $PSScriptRoot 'serial-agent.ps1')
