param(
  [ValidateSet("none","key","pass","all")]
  [string]$Mode = "all",

  [string]$BaseUrl  = "http://localhost:30080",
  [string]$ApiHost  = "api.local",
  [string]$Endpoint = "/get",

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

Section "PRE-CHECK (API)"
Count (RunCheck -Title "GET /_health" -Expect 200 -Args @("-sS","-i","$BaseUrl/_health"))

if ($Mode -eq "none" -or $Mode -eq "all") {
  Section "A) API - MODO NONE"
  Count (RunCheck -Title "A3 GET $Endpoint sin x-api-key" -Expect 200 -Args @("-sS","-i","-H","Host: $ApiHost","$BaseUrl$Endpoint"))
  Count (RunCheck -Title "A4 GET $Endpoint con x-api-key: nope" -Expect 200 -Args @("-sS","-i","-H","Host: $ApiHost","-H","x-api-key: nope","$BaseUrl$Endpoint"))
}

if ($Mode -eq "key" -or $Mode -eq "all") {
  Section "B) API - MODO KEY"
  Count (RunCheck -Title "B4 GET $Endpoint sin key" -Expect 401 -Args @("-sS","-i","-H","Host: $ApiHost","$BaseUrl$Endpoint"))
  Count (RunCheck -Title "B5 GET $Endpoint key valida" -Expect 200 -Args @("-sS","-i","-H","Host: $ApiHost","-H","x-api-key: $ValidKey","$BaseUrl$Endpoint"))
  Count (RunCheck -Title "B6 GET $Endpoint key invalida" -Expect 401 -Args @("-sS","-i","-H","Host: $ApiHost","-H","x-api-key: nope","$BaseUrl$Endpoint"))
}

if ($Mode -eq "pass" -or $Mode -eq "all") {
  Section "C) API - MODO PASS"
  $ApiCookies = Join-Path $PSScriptRoot "api_cookies.txt"
  if (Test-Path $ApiCookies) { Remove-Item $ApiCookies -Force }

  Count (RunCheck -Title "C8 GET $Endpoint sin cookie" -Expect 302 -Args @("-sS","-i","-H","Host: $ApiHost","$BaseUrl$Endpoint"))
  Count (RunCheck -Title "C9 POST /login valido (cookie)" -Expect 302 -Args @("-sS","-i","-c",$ApiCookies,"-b",$ApiCookies,"-H","Host: $ApiHost","-X","POST","-d","username=$ValidUser&password=$ValidPass","$BaseUrl/login"))
  Count (RunCheck -Title "C10 GET $Endpoint con cookie" -Expect 200 -Args @("-sS","-i","-b",$ApiCookies,"-H","Host: $ApiHost","$BaseUrl$Endpoint"))
  Count (RunCheck -Title "C11 GET /logout" -Expect 302 -Args @("-sS","-i","-b",$ApiCookies,"-H","Host: $ApiHost","$BaseUrl/logout"))
  Count (RunCheck -Title "C12 GET $Endpoint luego logout" -Expect 302 -Args @("-sS","-i","-b",$ApiCookies,"-H","Host: $ApiHost","$BaseUrl$Endpoint"))
}

Write-Host ""
Write-Host ("RESULTADO FINAL: PASS={0} FAIL={1}" -f $passCount, $failCount)
if ($failCount -gt 0) { exit 1 } else { exit 0 }
