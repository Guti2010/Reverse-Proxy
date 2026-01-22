param(
  [string]$Namespace = "rp",
  [string]$Release   = "proyecto",

  [string]$BaseUrl = "http://localhost:30080",
  [string]$WebHost = "web.local",
  [string]$ApiHost = "api.local",

  [string]$DeployName = "proyecto-proxy",

  [string]$AuthConfigMap = "proyecto-proxy-auth"
)

$ErrorActionPreference = "Stop"

# Rutas absolutas para no depender del folder actual
$ChartPath = Join-Path $PSScriptRoot "..\proyecto"
$WebScript = Join-Path $PSScriptRoot "run-web-tests.ps1"
$ApiScript = Join-Path $PSScriptRoot "run-api-tests.ps1"
$runningImage = kubectl -n rp get deploy proyecto-proxy -o jsonpath="{.spec.template.spec.containers[0].image}"
# ejemplo: c-reverse-proxy:dev-20260108211515
$ProxyTag = ($runningImage -split ":")[-1]


function Section($t) {
  Write-Host ""
  Write-Host ("=" * 80)
  Write-Host $t
  Write-Host ("=" * 80)
}

function Pause-Enter($msg) {
  Write-Host ""
  Read-Host $msg | Out-Null
}

function Print-AuthJson {
  param(
    [string]$ConfigMapName = "proyecto-proxy-auth"
  )

  Write-Host ""
  Write-Host "----- auth.json desde ConfigMap/$ConfigMapName -----"
  $json = kubectl -n $Namespace get cm $ConfigMapName -o jsonpath="{.data.auth\.json}" 2>&1
  Write-Host $json
  Write-Host "---------------------------------------------------"
  Write-Host ""
}

function ShowAuthJsonSummary {
  Write-Host ""
  Write-Host "Auth.json (resumen):"
  $json = kubectl -n $Namespace get cm $AuthConfigMap -o jsonpath="{.data.auth\.json}" 2>$null
  if (-not $json) { Write-Host "  (no pude leer $AuthConfigMap)"; return }

  # imprime solo líneas con web.local/api.local y defaults para que sea legible
  ($json -split "`n" | Where-Object { $_ -match 'web\.local|api\.local|"defaults"' }) | ForEach-Object {
    Write-Host ("  " + $_.Trim())
  }
}

function Wait-Health {
  $deadline = (Get-Date).AddSeconds(30)
  while ((Get-Date) -lt $deadline) {
    try {
      Invoke-WebRequest -UseBasicParsing -Uri "$BaseUrl/_health" -TimeoutSec 2 | Out-Null
      return $true
    } catch { Start-Sleep -Seconds 1 }
  }
  return $false
}

function HelmSetMode($mode) {
  Section "APLICANDO MODO: $mode (web + api)"

  $webSet = "auth.hosts.web\.local.mode=$mode"
  $apiSet = "auth.hosts.api\.local.mode=$mode"

  & helm upgrade --install $Release $ChartPath -n $Namespace `
    --set proxy.tag=$ProxyTag `
    --set $webSet --set $apiSet | Out-Host

  Section "Esperando rollout: deploy/$DeployName"
  & kubectl -n $Namespace rollout status deploy/$DeployName | Out-Host

  Section "Esperando health por port-forward: $BaseUrl/_health"
  if (-not (Wait-Health)) { throw "No respondió /_health. ¿port-forward caído?" }

  # <-- AQUÍ: imprimir auth.json real
  Print-AuthJson -ConfigMapName "proyecto-proxy-auth"
}

function RunTests($mode) {
  Section "PRUEBAS WEB (modo=$mode)"
  & $WebScript -Mode $mode -BaseUrl $BaseUrl -WebHost $WebHost | Out-Host
  $webExit = $LASTEXITCODE

  Section "PRUEBAS API (modo=$mode)"
  & $ApiScript -Mode $mode -BaseUrl $BaseUrl -ApiHost $ApiHost | Out-Host
  $apiExit = $LASTEXITCODE

  if ($webExit -ne 0 -or $apiExit -ne 0) {
    Write-Host ""
    Write-Host ("[FAIL] Fallos en modo $mode (webExit=$webExit apiExit=$apiExit)")
    return $false
  }

  Write-Host ""
  Write-Host ("[PASS] Todo OK en modo $mode")
  return $true
}

# Chequeos
if (-not (Test-Path $ChartPath)) { throw "No existe ChartPath: $ChartPath" }
if (-not (Test-Path $WebScript)) { throw "No existe WebScript: $WebScript" }
if (-not (Test-Path $ApiScript)) { throw "No existe ApiScript: $ApiScript" }

$modes = @("none","key","pass")
$allOk = $true

Pause-Enter "Listo. Asegurate de tener el port-forward (o pf.ps1) corriendo. Enter para iniciar"

for ($i=0; $i -lt $modes.Count; $i++) {
  $m = $modes[$i]

  HelmSetMode $m
  $ok = RunTests $m
  if (-not $ok) { $allOk = $false }

  if ($i -lt ($modes.Count - 1)) {
    Pause-Enter "Fin de modo '$m'. Enter para continuar con '$($modes[$i+1])'"
  }
}

Section "RESUMEN FINAL"
if ($allOk) {
  Write-Host "[PASS] Los 3 modos (none, key, pass) pasaron en WEB y API."
  exit 0
} else {
  Write-Host "[FAIL] Al menos un modo falló."
  exit 1
}
