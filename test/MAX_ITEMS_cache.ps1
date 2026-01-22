param(
  [string]$Namespace = "rp",
  [string]$RedisPod = "redis-master-0",

  [string]$BaseUrl = "http://localhost:30080",
  [string]$HostHeader = "api.local",
  [string]$ApiKey = "secret123"
)

$ErrorActionPreference = "Stop"
$CURL = "curl.exe"

$h = $HostHeader
$k = $ApiKey

# values.yaml (asume que este script esta en ...\test\ y proyecto esta al lado)
$ValuesYamlPath = Join-Path $PSScriptRoot "..\proyecto\values.yaml"
if (-not (Test-Path $ValuesYamlPath)) {
  throw "No existe values.yaml en: $ValuesYamlPath"
}

function Get-CacheMaxItemsFromValuesYaml([string]$path) {
  $txt = Get-Content -Raw -Path $path

  # Match: CACHE_MAX_ITEMS: "10"   o   CACHE_MAX_ITEMS: 10
  # Permite espacios y comentario al final
  $m = [regex]::Match($txt, '(?m)^\s*CACHE_MAX_ITEMS\s*:\s*"?(\d+)"?\s*(#.*)?$')
  if (-not $m.Success) {
    throw "No pude encontrar CACHE_MAX_ITEMS en $path. Esperaba una linea como: CACHE_MAX_ITEMS: `"10`""
  }
  return [int]$m.Groups[1].Value
}


$CacheMaxItems = Get-CacheMaxItemsFromValuesYaml $ValuesYamlPath

function Section($t) {
  Write-Host ""
  Write-Host ("=" * 80)
  Write-Host $t
  Write-Host ("=" * 80)
}

function Assert($cond, $msg) { if (-not $cond) { throw "ASSERT FAILED: $msg" } }

function CurlUuid([string]$url) {
  $out = & $CURL -s -H "Host: $h" -H "x-api-key: $k" $url 2>&1
  if ($LASTEXITCODE -ne 0) { throw "curl.exe falló ($LASTEXITCODE) para $url`n$out" }
  return ($out -join "`n")
}

function Redis([string]$cmd) {
  $out = kubectl -n $Namespace exec -it $RedisPod -- sh -c $cmd 2>&1
  return ($out -join "`n")
}

function CountCacheValues() {
  $txt = Redis 'redis-cli --scan --pattern "cache:v:k:*" | wc -l'
  $n = [int]($txt -replace '[^\d]','')
  return $n
}

function FlushCache() {
  Section "Limpiando cache:* en Redis"
  Redis 'redis-cli --scan --pattern "cache:*" | xargs -r redis-cli del >/dev/null'
  $left = Redis 'redis-cli --scan --pattern "cache:*" | wc -l'
  Write-Host "Llaves cache:* restantes: $left"
}

Section "Prueba MAX_ITEMS=$CacheMaxItems (leido desde values.yaml) usando Redis como fuente de verdad"
Write-Host "values.yaml => $ValuesYamlPath"

FlushCache

Section "Llenando cache con i=1..$CacheMaxItems"
for ($i=1; $i -le $CacheMaxItems; $i++) {
  $u = "$BaseUrl/uuid?i=$i"
  CurlUuid $u | Out-Null
  Write-Host "GET $u"
}

$before = CountCacheValues
Write-Host ""
Write-Host "Entradas (cache:v:k:*) despues de llenar: $before"
Assert ($before -eq $CacheMaxItems) "Se esperaba $CacheMaxItems entradas, pero hay $before (¿key no incluye querystring? ¿duplica llaves?)"

Section "Forzando eviction con i=$($CacheMaxItems+1)"
CurlUuid "$BaseUrl/uuid?i=$($CacheMaxItems+1)" | Out-Null

$after = CountCacheValues
Write-Host ""
Write-Host "Entradas (cache:v:k:*) despues de insertar #$($CacheMaxItems+1): $after"
Assert ($after -eq $CacheMaxItems) "Se esperaba mantener $CacheMaxItems entradas tras eviction, pero hay $after"

Write-Host ""
Write-Host "PASS: MAX_ITEMS respetado (Redis mantiene exactamente $CacheMaxItems entradas)."
