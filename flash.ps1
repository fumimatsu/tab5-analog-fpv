[CmdletBinding()]
param(
    [string]$Port,
    [ValidateSet('List','Check','Verify','Write','Initialize','Restore')]
    [string]$Action = 'Check',
    [string]$Backup,
    [string]$Python
)
$ErrorActionPreference = 'Stop'
if (-not $Python) {
    $candidates = @(
        "$env:IDF_PYTHON_ENV_PATH\Scripts\python.exe",
        "$HOME\.espressif\python_env\idf5.4_py3.11_env\Scripts\python.exe",
        "$HOME\.espressif\python_env\idf5.4_py3.13_env\Scripts\python.exe"
    )
    foreach ($item in $candidates) {
        if ((Test-Path -LiteralPath $item -PathType Leaf)) {
            $Python = $item
            break
        }
    }
    if (-not $Python) { $Python = (Get-Command python -ErrorAction Stop).Source }
}
$arguments = @((Join-Path $PSScriptRoot 'tools\flash.py'), $Action.ToLowerInvariant())
if ($Action -ne 'List') {
    if (-not $Port) { throw 'Specify -Port COMx. Use -Action List to list ports.' }
    $arguments += @('--port', $Port)
}
if ($Action -eq 'Restore') {
    if (-not $Backup) { throw 'Specify -Backup <backup directory>.' }
    $arguments += @('--backup', $Backup)
}
& $Python @arguments
if ($LASTEXITCODE -ne 0) { throw "Tab5 operation failed (exit $LASTEXITCODE)." }
