param(
    [Parameter(Mandatory = $true)]
    [string]$Path
)

$ErrorActionPreference = 'Stop'
$bytes = (Get-Item -LiteralPath $Path).Length
# Separate budgets for the UI, IP history, placement import, tunnel filter, and widget background preview.
$limit = 640512 + 25000 + 24KB + 3KB + 3KB + 10KB
if ($bytes -ge $limit) {
    throw "Release DLL is $bytes bytes; it must be strictly smaller than $limit bytes."
}
Write-Output "Release DLL size: $bytes / $limit bytes (strict limit)."
