param(
  [string]$Namespace = "rp",
  [string]$Release   = "proyecto",
  [int]   $LocalPort  = 30080,
  [int]   $RemotePort = 8080,
  [string]$BaseUrl    = "",          # si lo dejas vacío, se arma con LocalPort
  [string]$ApiKey     = "secret123"
)

$ErrorActionPreference = "Stop"

$KUBECTL = "kubectl"
$CURL    = "curl.exe"

if (-not $BaseUrl -or $BaseUrl.Trim() -eq "") {
  $BaseUrl = "http://localhost:$LocalPort"
}

function Section($t) {
  Write-Host ""
  Write-Host ("=" * 80)
  Write-Host $t
  Write-Host ("=" * 80)
}

function Assert($cond, $msg) {
  if (-not $cond) { throw "ASSERT FAILED: $msg" }
}

function CurlExe {
  param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]] $CurlArgs
  )

  $out = & $CURL -sS -i @CurlArgs 2>&1
  if ($LASTEXITCODE -ne 0) {
    throw "curl.exe failed: $($CurlArgs -join ' ')`n$out"
  }
  return ($out -join "`n")
}

function Status($resp) {
  $m = [regex]::Match($resp, "HTTP\/\d\.\d\s+(\d{3})")
  if (-not $m.Success) { return -1 }
  [int]$m.Groups[1].Value
}

function Body($resp) {
  $parts = $resp -split "\r?\n\r?\n", 2
  if ($parts.Count -lt 2) { "" } else { $parts[1] }
}

function Expect($name, $resp, [int[]]$codes) {
  $c = Status $resp
  Assert ($codes -contains $c) "$name expected [$($codes -join ',')], got $c.`n$resp"
  Write-Host "PASS: $name ($c)"
}

function K {
  param(
    [Parameter(ValueFromRemainingArguments = $true)]
    [string[]] $KubectlArgs
  )
  & $KUBECTL @KubectlArgs | Out-Host
  if ($LASTEXITCODE -ne 0) {
    throw "kubectl failed: $($KubectlArgs -join ' ')"
  }
}

function Start-PortForward {
  param(
    [string]$Ns,
    [string]$SvcName,
    [int]$LPort,
    [int]$RPort
  )

  Section "Starting port-forward: svc/$SvcName $LPort`:$RPort (ns=$Ns)"

  # Inicia port-forward en background
  $psi = New-Object System.Diagnostics.ProcessStartInfo
  $psi.FileName = $KUBECTL
  $psi.Arguments = "-n $Ns port-forward svc/$SvcName $LPort`:$RPort"
  $psi.RedirectStandardOutput = $true
  $psi.RedirectStandardError  = $true
  $psi.UseShellExecute = $false
  $psi.CreateNoWindow  = $true

  $p = New-Object System.Diagnostics.Process
  $p.StartInfo = $psi
  [void]$p.Start()

  # Esperar a que el puerto responda con /_health
  $ok = $false
  for ($i=0; $i -lt 40; $i++) {
    Start-Sleep -Milliseconds 250
    try {
      $r = CurlExe "-H" "Host: api.local" "$BaseUrl/_health"
      if ((Status $r) -eq 200) { $ok = $true; break }
    } catch {
      # sigue intentando
    }

    if ($p.HasExited) {
      $stdout = $p.StandardOutput.ReadToEnd()
      $stderr = $p.StandardError.ReadToEnd()
      throw "port-forward process exited early.`nSTDOUT:`n$stdout`nSTDERR:`n$stderr"
    }
  }

  Assert $ok "port-forward did not become ready on $BaseUrl"

  Write-Host "port-forward READY on $BaseUrl"
  return $p
}

function Stop-PortForward {
  param($Proc)
  if ($Proc -and -not $Proc.HasExited) {
    Section "Stopping port-forward (pid=$($Proc.Id))"
    try { $Proc.Kill() } catch {}
  }
}

# ---------------------------------------------------------------------
# MAIN
# ---------------------------------------------------------------------

$pf = $null
try {
  # Pre-checks
  Section "Pre-checks: objects in namespace '$Namespace'"
  K get pods -n $Namespace
  K get services -n $Namespace

  # Start port-forward
  $svc = "$Release-proxy"
  $pf = Start-PortForward -Ns $Namespace -SvcName $svc -LPort $LocalPort -RPort $RemotePort

  # ---------------- Tests ----------------

  Section "PR-01 Health endpoint"
  $r = CurlExe "-H" "Host: api.local" "$BaseUrl/_health"
  Expect "Health" $r @(200)
  Assert ((Body $r).Trim() -match "ok") "Health must return ok"

  Section "PR-02 WEB auth missing -> redirect"
  $r = CurlExe "-H" "Host: web.local" "$BaseUrl/"
  Expect "Web redirect" $r @(302)
  Assert ($r -match "Location:\s*/login") "Expected redirect to /login"

  Section "PR-03 WEB login page"
  $r = CurlExe "-H" "Host: web.local" "$BaseUrl/login"
  Expect "Login page" $r @(200)
  Assert ($r -match "<form") "Expected login form HTML"

  Section "PR-04 WEB login invalid creds"
  $r = CurlExe `
    "-H" "Host: web.local" `
    "-X" "POST" `
    "-d" "username=bad&password=wrong" `
    "$BaseUrl/login"
  Expect "Invalid login" $r @(403)
  Assert ($r -match "incorrectos|Invalid") "Expected nice error message"

  Section "PR-05 WEB login valid creds"
  $r = CurlExe `
    "-c" "cookies.txt" `
    "-H" "Host: web.local" `
    "-X" "POST" `
    "-d" "username=pamela&password=ic7602" `
    "$BaseUrl/login"
  Expect "Login success" $r @(302)

  Section "PR-06 WEB access with session"
  $r = CurlExe "-b" "cookies.txt" "-H" "Host: web.local" "$BaseUrl/"
  Expect "Web with session" $r @(200)

  Section "PR-07 API missing key"
  $r = CurlExe "-H" "Host: api.local" "$BaseUrl/get"
  Expect "API missing key" $r @(401)

  Section "PR-08 API valid key"
  $r = CurlExe "-H" "Host: api.local" "-H" "x-api-key: $ApiKey" "$BaseUrl/get"
  Expect "API ok" $r @(200)

  Write-Host ""
  Write-Host "ALL TESTS COMPLETED SUCCESSFULLY."
}
finally {
  Stop-PortForward $pf
}
