param(
    [Parameter(Mandatory = $true)]
    [string]$Path
)

$ErrorActionPreference = 'Stop'
$bytes = (Get-Item -LiteralPath $Path).Length
# Budget separately for the visual refresh, IP history, and window placement with one-time import.
$limit = 640512 + 25000 + 24KB + 3KB
if ($bytes -ge $limit) {
    throw "Release DLL is $bytes bytes; it must be strictly smaller than $limit bytes."
}
Write-Output "Release DLL size: $bytes / $limit bytes (strict limit)."
