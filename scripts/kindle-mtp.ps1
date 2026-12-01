#Requires -Version 5.1
<#
.SYNOPSIS
    Lanzador de kindle-mtp para Windows.

.DESCRIPTION
    Busca kindle-mtp.exe (KINDLE_MTP_BIN, junto al script, build\ o PATH),
    avisa si el dispositivo no aparece en PnP y ejecuta el binario con los
    mismos argumentos. El reintento/espera real lo hace el propio ejecutable.

.EXAMPLE
    .\kindle-mtp.ps1 info
    .\kindle-mtp.ps1 send .\plugin.koplugin /koreader/plugins/plugin.koplugin
#>
[CmdletBinding()]
param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]] $Arguments
)

$ErrorActionPreference = 'Stop'
$here = Split-Path -Parent $MyInvocation.MyCommand.Path

function Find-KindleMtp {
    if ($env:KINDLE_MTP_BIN) { return $env:KINDLE_MTP_BIN }
    $candidates = @(
        (Join-Path $here '..\kindle-mtp.exe'),
        (Join-Path $here '..\build\kindle-mtp.exe'),
        (Join-Path $here 'kindle-mtp.exe')
    )
    foreach ($c in $candidates) {
        if (Test-Path -LiteralPath $c) { return (Resolve-Path -LiteralPath $c).Path }
    }
    $cmd = Get-Command kindle-mtp.exe -ErrorAction SilentlyContinue
    if ($cmd) { return $cmd.Source }
    return $null
}

$bin = Find-KindleMtp
if (-not $bin) {
    Write-Host "kindle-mtp.exe no encontrado." -ForegroundColor Red
    Write-Host "Compílalo (docs/windows.md) o define KINDLE_MTP_BIN."
    exit 2
}

# Aviso temprano: ¿hay algún equipo con el VID de Amazon (1949)?
$pnp = Get-PnpDevice -PresentOnly -ErrorAction SilentlyContinue |
       Where-Object { $_.InstanceId -match 'VID_1949' }
if (-not $pnp) {
    Write-Host "Aviso: no se ve ningún dispositivo Amazon/Kindle en USB." -ForegroundColor Yellow
    Write-Host "       (seguiré esperando; desbloquea la pantalla y revisa el cable)"
}

& $bin @Arguments
exit $LASTEXITCODE
