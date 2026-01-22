param(
  [string]$Namespace = "rp",
  [string]$Service   = "proyecto-proxy",
  [int]$LocalPort    = 30080,
  [int]$RemotePort   = 8080
)

$ErrorActionPreference = "Continue"

$mapping = "${LocalPort}:$RemotePort"

Write-Host "Port-forward auto-reconnect: svc/$Service $mapping (ns=$Namespace)"
Write-Host "Dejalo corriendo. Si el pod/servicio cambia por upgrade, se reconecta solo."
Write-Host ""

while ($true) {
  $ts = Get-Date -Format "HH:mm:ss"
  Write-Host "[$ts] Starting port-forward..."
  kubectl -n $Namespace port-forward "svc/$Service" $mapping
  $ts2 = Get-Date -Format "HH:mm:ss"
  Write-Host "[$ts2] port-forward terminó (upgrade/restart). Reintentando en 1s..."
  Start-Sleep -Seconds 1
}
