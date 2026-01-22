param(
  [ValidateSet("none","key","pass","all")]
  [string]$Mode = "all",

  [string]$BaseUrl = "http://localhost:30080",
  [string]$WebHost = "web.local",

  [string]$ValidKey  = "secret123",
  [string]$ValidUser = "pamela",
  [string]$ValidPass = "ic7602"
)

$ErrorActionPreference = "Stop"
$CURL = "curl.exe"

function Section($t) {
  Write-Host ""
  Write-Host ("=" * 80)
  Write-Host $t
  Write-Host ("=" * 80)
}

function FirstStatusCode([string]$resp) {
  $m = [regex]::Match($resp, 'HTTP/\d\.\d\s+(\d{3})')
  if ($m.Success) { return [int]$m.Groups[1].Value }
  return -1
}

function RunCheck {
  param(
    [Parameter(Mandatory=$true)][string]$Title,
    [Parameter(Mandatory=$true)][int]$Expect,
    [Parameter(Mandatory=$true)][string[]]$Args
  )

  $out = & $CURL @Args 2>&1
  $resp = ($out -join "`n")
  $code = FirstStatusCode $resp
  $ok = ($code -eq $Expect)

  if ($ok) {
    Write-Host ("[PASS] {0} (esperado={1}, obtenido={2})" -f $Title, $Expect, $code)
  } else {
    Write-Host ("[FAIL] {0} (esperado={1}, obtenido={2})" -f $Title, $Expect, $code)
    Write-Host "------ response (primeras 15 líneas) ------"
    ($resp -split "`n" | Select-Object -First 15) -join "`n" | Write-Host
    Write-Host "------------------------------------------"
  }

  return $ok
}

$passCount = 0
$failCount = 0
function Count($ok) { if ($ok) { $script:passCount++ } else { $script:failCount++ } }

Section "PRE-CHECK (WEB)"
Count (RunCheck -Title "GET /_health" -Expect 200 -Args @("-sS","-i","$BaseUrl/_health"))

if ($Mode -eq "none" -or $Mode -eq "all") {
  Section "A) WEB - MODO NONE"

  # A1 (equivalente al manual, pero sin barra de progreso que rompe con ErrorActionPreference=Stop)
  # Manual: curl.exe -i -H "Host: web.local" http://localhost:30080/
  $respA1  = & curl.exe -sS -i -H "Host: $WebHost" "$BaseUrl/" 2>&1
  $respA1s = ($respA1 -join "`n")
  $codeA1  = FirstStatusCode $respA1s

  if ($codeA1 -eq 200) {
    Write-Host "[PASS] A1 GET / (esperado=200, obtenido=$codeA1)"
    $passCount++
  } else {
    Write-Host "[FAIL] A1 GET / (esperado=200, obtenido=$codeA1)"
    Write-Host "------ response (primeras 15 líneas) ------"
    ($respA1s -split "`n" | Select-Object -First 15) -join "`n" | Write-Host
    Write-Host "------------------------------------------"
    $failCount++
  }

  # A2 (info): en none puede ser 200 o 404
  Write-Host "[INFO] A2 GET /login (en none puede ser 200 o 404)"
  & curl.exe -sS -i -H "Host: $WebHost" "$BaseUrl/login" | Out-Host
}

if ($Mode -eq "key" -or $Mode -eq "all") {
  Section "B) WEB - MODO KEY"
  Count (RunCheck -Title "B1 GET / sin key" -Expect 401 -Args @("-sS","-i","-H","Host: $WebHost","$BaseUrl/"))
  Count (RunCheck -Title "B2 GET / key valida" -Expect 200 -Args @("-sS","-i","-H","Host: $WebHost","-H","x-api-key: $ValidKey","$BaseUrl/"))
  Count (RunCheck -Title "B3 GET / key invalida" -Expect 401 -Args @("-sS","-i","-H","Host: $WebHost","-H","x-api-key: nope","$BaseUrl/"))
}

if ($Mode -eq "pass" -or $Mode -eq "all") {
  Section "C) WEB - MODO PASS"
  $WebCookies = Join-Path $PSScriptRoot "cookies.txt"
  if (Test-Path $WebCookies) { Remove-Item $WebCookies -Force }

  Count (RunCheck -Title "C1 GET / sin cookie" -Expect 302 -Args @("-sS","-i","-H","Host: $WebHost","$BaseUrl/"))
  Count (RunCheck -Title "C2 GET /login" -Expect 200 -Args @("-sS","-i","-H","Host: $WebHost","$BaseUrl/login"))
  Count (RunCheck -Title "C3 POST /login invalido" -Expect 403 -Args @("-sS","-i","-H","Host: $WebHost","-X","POST","-d","username=bad&password=bad","$BaseUrl/login"))
  Count (RunCheck -Title "C4 POST /login valido (cookie)" -Expect 302 -Args @("-sS","-i","-c",$WebCookies,"-b",$WebCookies,"-H","Host: $WebHost","-X","POST","-d","username=$ValidUser&password=$ValidPass","$BaseUrl/login"))
  Count (RunCheck -Title "C5 GET / con cookie" -Expect 200 -Args @("-sS","-i","-b",$WebCookies,"-H","Host: $WebHost","$BaseUrl/"))
  Count (RunCheck -Title "C6 GET /logout" -Expect 302 -Args @("-sS","-i","-b",$WebCookies,"-H","Host: $WebHost","$BaseUrl/logout"))
  Count (RunCheck -Title "C7 GET / luego logout" -Expect 302 -Args @("-sS","-i","-b",$WebCookies,"-H","Host: $WebHost","$BaseUrl/"))
}

Write-Host ""
Write-Host ("RESULTADO FINAL: PASS={0} FAIL={1}" -f $passCount, $failCount)
if ($failCount -gt 0) { exit 1 } else { exit 0 }
