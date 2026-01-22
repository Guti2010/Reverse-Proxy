param(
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

function Get-CacheTtlSecondsFromValuesYaml([string]$path) {
  $txt = Get-Content -Raw -Path $path
  # Match: CACHE_TTL_SECONDS: "60"  o  CACHE_TTL_SECONDS: 60  (permite comentario)
  $m = [regex]::Match($txt, '(?m)^\s*CACHE_TTL_SECONDS\s*:\s*"?(\d+)"?\s*(#.*)?$')
  if (-not $m.Success) {
    throw "No pude encontrar CACHE_TTL_SECONDS en $path. Esperaba una linea como: CACHE_TTL_SECONDS: `"60`""
  }
  return [int]$m.Groups[1].Value
}

$ttl = Get-CacheTtlSecondsFromValuesYaml $ValuesYamlPath
$ttlPlus5 = $ttl + 5

function Section($t) {
  Write-Host ""
  Write-Host ("=" * 80)
  Write-Host $t
  Write-Host ("=" * 80)
}

function Assert($cond, $msg) {
  if (-not $cond) { throw "ASSERT FAILED: $msg" }
}

function GetUuidFromJsonText([string]$txt) {
  $m = [regex]::Match($txt, '"uuid"\s*:\s*"([^"]+)"')
  if (-not $m.Success) {
    throw "No pude extraer uuid. Respuesta:`n$txt"
  }
  return $m.Groups[1].Value
}

function CurlUuid([string]$url) {
  $out = & $CURL -s -H "Host: $h" -H "x-api-key: $k" $url 2>&1
  if ($LASTEXITCODE -ne 0) {
    throw "curl.exe falló ($LASTEXITCODE) para $url`n$out"
  }
  return ($out -join "`n")
}

Section "TTL desde values.yaml = $ttl segundos (values.yaml: $ValuesYamlPath)"

# --- EXACTAMENTE lo que pediste, pero con TTL dinamico ---

Section "TTL dentro (sleep 10) -> UUID igual (HIT)"
$u  = "$BaseUrl/uuid?i=2"
$r1 = CurlUuid $u
Write-Host "`$u = `"$u`""
Write-Host "`$r1"
$r1
Write-Host "Esperando 10 segundos..."
Start-Sleep -Seconds 10
$r2 = CurlUuid $u

Write-Host "`$u = `"$u`""
Write-Host "`$r1"
$r1
Write-Host "`$r2"
$r2

$uuid1 = GetUuidFromJsonText $r1
$uuid2 = GetUuidFromJsonText $r2
Assert ($uuid1 -eq $uuid2) "Se esperaba HIT dentro del TTL: uuid distinto ($uuid1 vs $uuid2)"
Write-Host "OK: Dentro de 10s se mantuvo el mismo uuid ($uuid1)"

Section "TTL expira (sleep TTL+5 = $ttlPlus5) -> UUID cambia (MISS)"
$u  = "$BaseUrl/uuid?i=3"
$r1 = CurlUuid $u
Write-Host "`$u = `"$u`""
Write-Host "`$r1"
$r1
Write-Host "Esperando $ttlPlus5 segundos..."
Start-Sleep -Seconds $ttlPlus5
$r2 = CurlUuid $u

Write-Host "`$u = `"$u`""
Write-Host "`$r2"
$r2

$uuid1 = GetUuidFromJsonText $r1
$uuid2 = GetUuidFromJsonText $r2
Assert ($uuid1 -ne $uuid2) "Se esperaba MISS después del TTL: uuid igual ($uuid1)"
Write-Host "OK: Despues de $ttlPlus5 s cambio el uuid ($uuid1 -> $uuid2)"

Write-Host ""
Write-Host "PASS: pruebas TTL cache (TTL=$ttl, espera2=$ttlPlus5)"
