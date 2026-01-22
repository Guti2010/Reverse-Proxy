# ================== CONFIG ==================
$Namespace = "rp"
$Release   = "proyecto"

$StrictRedisKeys = $true   # habilita verificacion estricta de keys en Redis
$LfuHotKey = 2             # key "protegida" por frecuencia en LFU


# Las direcciones relativas al script son relativas a la terminal
$ChartDir   = (Resolve-Path "..\proyecto").Path
$ValuesYaml = (Resolve-Path "..\proyecto\values.yaml").Path

$BaseUrl    = "http://localhost:30080"
$HostHeader = "api.local"
$ApiKey     = "secret123"

$RedisPod = "redis-master-0"
$CacheMaxItems = 10
$LfuExtraHits  = 6
$Policies = @("LRU","MRU","LFU","FIFO","RANDOM")

$OutFile = Join-Path (Get-Location) "policy-audit.txt"

# ================== NO TOCAR ABAJO ==================
# Registro de resultados por política.
$PolicyResults = New-Object System.Collections.Generic.List[object]
$ErrorActionPreference = "Stop"
$CURL = "curl.exe"
$h = $HostHeader
$k = $ApiKey

# Archivo en UTF-8 sin BOM
$utf8NoBom = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText($OutFile, "", $utf8NoBom)

function Log([string]$s) {
  Write-Host $s
  [System.IO.File]::AppendAllText($OutFile, $s + "`r`n", $utf8NoBom)
}

function Section([string]$t) {
  Log ""
  Log ("=" * 80)
  Log $t
  Log ("=" * 80)
}

function Assert($c, [string]$m) { if (-not $c) { throw "ASSERT FAILED: $m" } }

function Wait-Health([int]$TimeoutSec = 30) {
  $deadline = (Get-Date).AddSeconds($TimeoutSec)
  while ((Get-Date) -lt $deadline) {
    try {
      Invoke-WebRequest -UseBasicParsing -Uri "$BaseUrl/_health" -TimeoutSec 2 | Out-Null
      return $true
    } catch { Start-Sleep -Seconds 1 }
  }
  return $false
}

function CurlUuid([string]$url) {
  $out = & $CURL -s -H "Host: $h" -H "x-api-key: $k" $url 2>&1
  if ($LASTEXITCODE -ne 0) { throw "curl.exe failed ($LASTEXITCODE) for $url`n$out" }
  return ($out -join "`n")
}

function GetUuid([string]$txt) {
  $m = [regex]::Match($txt, '"uuid"\s*:\s*"([^"]+)"')
  if (-not $m.Success) { throw "Could not extract uuid. Response:`n$txt" }
  return $m.Groups[1].Value
}

function RedisSh([string]$cmd) {
  $out = kubectl -n $Namespace exec -i $RedisPod -- sh -c $cmd 2>&1
  return ($out -join "`n")
}

function RedisListValues() { RedisSh 'redis-cli --scan --pattern "cache:v:k:*"' }
function RedisDelAll() {
  RedisSh 'redis-cli --scan --pattern "cache:*" | while read k; do [ -n "$k" ] && redis-cli del "$k" >/dev/null; done' | Out-Null
}


function HelmApply([string]$policy) {
  Section ("HELM_UPGRADE CACHE_POLICY=" + $policy)
  & helm upgrade --install $Release $ChartDir -n $Namespace -f $ValuesYaml --set-string config.CACHE_POLICY=$policy | Out-Null

  Section ("ROLLOUT_WAIT deploy/" + $Release + "-proxy")
  & kubectl -n $Namespace rollout status deploy/$Release-proxy | Out-String | ForEach-Object { Log $_.TrimEnd() }

  Section ("HEALTH_WAIT " + $BaseUrl + "/_health")
  if (-not (Wait-Health 30)) { throw "No /_health in 30s. Port-forward down?" }

  $envAll = kubectl -n $Namespace exec deploy/$Release-proxy -c proxy -- printenv 2>&1
  $line = ($envAll | Select-String "CACHE_POLICY=").ToString()
  Log ("ENV " + $line)
}

# -------- LISTA A (HTTP uuid) --------
function SnapshotUuids([int]$from, [int]$to) {
  $map = @{}
  for ($i = $from; $i -le $to; $i++) {
    $map[$i] = GetUuid (CurlUuid "$BaseUrl/uuid?i=$i")
  }
  return $map
}

function PrintUuidList([hashtable]$uuids, [string]$title) {
  Section $title
  Log ("i     uuid")
  Log ("---   ------------------------------------")
  foreach ($i in ($uuids.Keys | Sort-Object)) {
    Log ("{0,-5} {1}" -f $i, $uuids[$i])
  }
}

function CompareUuidLists([hashtable]$before, [hashtable]$after, [string]$title) {
  Section $title
  Log ("i     change   uuid_before -> uuid_after")
  Log ("---   ------   ----------------------------------------------")

  $changed = New-Object System.Collections.Generic.List[int]
  foreach ($i in ($before.Keys | Sort-Object)) {
    $b = $before[$i]
    $a = $after[$i]
    $isChanged = ($a -ne $b)
    if ($isChanged) { $changed.Add($i) | Out-Null }
    $flag = if ($isChanged) { "CHANGED" } else { "same" }
    Log ("{0,-5} {1,-7} {2} -> {3}" -f $i, $flag, $b, $a)
  }

  Log ""
  $changedStr = "(none)"
  if ($changed.Count -gt 0) { $changedStr = ($changed.ToArray() -join ", ") }
  Log ("Changed i: " + $changedStr)

  return ,$changed.ToArray()
}

# -------- LISTA B (Redis cache:v:k:*) --------
function SnapshotRedisValueKeys() {
  $txt = RedisListValues
  if ([string]::IsNullOrWhiteSpace($txt)) { return @() }
  return (($txt -split "`n") | ForEach-Object { $_.Trim().Trim('"') } | Where-Object { $_ -ne "" })
}

function PrintRedisKeys([string[]]$keys, [string]$title) {
  Section $title
  Log ("Count cache:v:k:* = " + $keys.Count)
  if ($keys.Count -eq 0) { Log "(empty)"; return }
  foreach ($k in ($keys | Sort-Object)) { Log $k }
}

function DiffRedisKeys([string[]]$before, [string[]]$after, [string]$title) {
  Section $title

  $setB = New-Object 'System.Collections.Generic.HashSet[string]'
  $setA = New-Object 'System.Collections.Generic.HashSet[string]'
  foreach ($x in $before) { [void]$setB.Add($x) }
  foreach ($x in $after)  { [void]$setA.Add($x) }

  $removed = @()
  foreach ($x in $before) { if (-not $setA.Contains($x)) { $removed += $x } }

  $added = @()
  foreach ($x in $after)  { if (-not $setB.Contains($x)) { $added += $x } }

  Log ("Before: " + $before.Count + " keys")
  Log ("After : " + $after.Count + " keys")
  Log ""

  Log "Removed keys:"
  if ($removed.Count -eq 0) { Log "  (none)" } else { foreach ($x in ($removed | Sort-Object)) { Log ("  " + $x) } }

  Log ""
  Log "Added keys:"
  if ($added.Count -eq 0) { Log "  (none)" } else { foreach ($x in ($added | Sort-Object)) { Log ("  " + $x) } }
}

function KeyDiff([string[]]$before, [string[]]$after) {
  $setB = New-Object 'System.Collections.Generic.HashSet[string]'
  $setA = New-Object 'System.Collections.Generic.HashSet[string]'
  foreach ($x in $before) { [void]$setB.Add($x) }
  foreach ($x in $after)  { [void]$setA.Add($x) }

  $removed = New-Object 'System.Collections.Generic.List[string]'
  foreach ($x in $before) { if (-not $setA.Contains($x)) { $removed.Add($x) | Out-Null } }

  $added = New-Object 'System.Collections.Generic.List[string]'
  foreach ($x in $after)  { if (-not $setB.Contains($x)) { $added.Add($x) | Out-Null } }

  return [pscustomobject]@{
    Removed = $removed.ToArray()
    Added   = $added.ToArray()
  }
}

function AssertRedisCapacity([string[]]$keys, [string]$context) {
  # Valida capacidad observada en Redis contra el parámetro de prueba.
  Assert ($keys.Count -eq $CacheMaxItems) ("${context}: Expected cache:v:k:* count == {0}, got {1}." -f $CacheMaxItems, $keys.Count)
}

function AssertRedisOneEviction([string[]]$before, [string[]]$after, [string]$context) {
  # Valida que el estado posterior respete la capacidad y que exista evidencia de reemplazo.
  AssertRedisCapacity $after $context

  $d = KeyDiff $before $after

  if ($StrictRedisKeys) {
    # En modo estricto se exige exactamente un agregado y un removido.
    Assert ($d.Added.Count   -eq 1) ("${context}: Expected exactly 1 added key, got {0}." -f $d.Added.Count)
    Assert ($d.Removed.Count -eq 1) ("${context}: Expected exactly 1 removed key, got {0}." -f $d.Removed.Count)
  } else {
    # En modo no estricto se exige al menos un agregado y al menos un removido.
    Assert ($d.Added.Count   -ge 1) ("${context}: Expected at least 1 added key.")
    Assert ($d.Removed.Count -ge 1) ("${context}: Expected at least 1 removed key.")
  }

  return $d
}

# -------- One policy run --------
function RunOnePolicy([string]$policy) {
  Section ("POLICY_START " + $policy)

  HelmApply $policy
  Start-Sleep -Seconds 2

  Section "REDIS_CLEAR cache:*"
  RedisDelAll
  Start-Sleep -Seconds 1

  # 1) LISTA A (HTTP) antes (warm-up)
  $uu0 = SnapshotUuids 1 $CacheMaxItems
  PrintUuidList $uu0 ("LIST_A_HTTP_BEFORE i=1.." + $CacheMaxItems)

  # 2) LISTA B (Redis keys) antes (estado post warm-up)
  $rk0 = SnapshotRedisValueKeys
  PrintRedisKeys $rk0 "LIST_B_REDIS_BEFORE cache:v:k:* (post warm-up)"
  AssertRedisCapacity $rk0 "WARMUP_REDIS_CAPACITY"

  # 3) Acción de política (solo accesos) + insertar i=11 para forzar expulsión
  Section ("APPLY_POLICY_ACTION_AND_INSERT i=" + ($CacheMaxItems + 1))
  switch ($policy) {
    "LRU" {
      Log "Policy action (LRU): touch i=1. Expect i=1 SAME and i=2 CHANGES after inserting i=11."
      CurlUuid "$BaseUrl/uuid?i=1" | Out-Null
    }
    "MRU" {
      Log "Policy action (MRU): touch i=1. Expect i=1 CHANGES after inserting i=11."
      CurlUuid "$BaseUrl/uuid?i=1" | Out-Null
    }
    "LFU" {
      Log ("Policy action (LFU): make i=$LfuHotKey high-frequency, then make it least-recent. " +
           "Hit i=$LfuHotKey $LfuExtraHits times, then hit i=1 once, then hit i=3..$CacheMaxItems once. " +
           "Expect LFU keeps i=$LfuHotKey.")
      for ($j = 0; $j -lt $LfuExtraHits; $j++) { CurlUuid "$BaseUrl/uuid?i=$LfuHotKey" | Out-Null }
      CurlUuid "$BaseUrl/uuid?i=1" | Out-Null
      for ($t = 3; $t -le $CacheMaxItems; $t++) { CurlUuid "$BaseUrl/uuid?i=$t" | Out-Null }
    }
    "FIFO" {
      Log "Policy action (FIFO): none. Expect i=1 CHANGES after inserting i=11."
    }
    "RANDOM" {
      Log "Policy action (RANDOM): none. Expect at least 1 CHANGED i after inserting i=11."
    }
  }

  Log ("Insert i=" + ($CacheMaxItems + 1) + " to force eviction")
  CurlUuid "$BaseUrl/uuid?i=$($CacheMaxItems+1)" | Out-Null

  # 3.1) Evidencia Redis inmediata del evento de expulsión (antes de contaminar con lecturas post)
  $rkIns = SnapshotRedisValueKeys
  PrintRedisKeys $rkIns "LIST_B_REDIS_AFTER_INSERT cache:v:k:* (immediate)"
  DiffRedisKeys $rk0 $rkIns "COMPARE_B_REDIS_KEYS_BEFORE_AFTER_INSERT (immediate)"
  $diffIns = AssertRedisOneEviction $rk0 $rkIns "REDIS_EVICTION_CHECK"

  # 4) LISTA A después + comparar
  $uu1 = SnapshotUuids 1 $CacheMaxItems
  $changedI = CompareUuidLists $uu0 $uu1 "COMPARE_A_HTTP_BEFORE_AFTER"

  # 5) (Opcional) Redis después de las lecturas post 
  $rk1 = SnapshotRedisValueKeys
  PrintRedisKeys $rk1 "LIST_B_REDIS_AFTER_POST_READS cache:v:k:* (post reads)"
  DiffRedisKeys $rkIns $rk1 "COMPARE_B_REDIS_KEYS_AFTER_INSERT_vs_AFTER_POST_READS"

  # 6) Veredicto (LISTA A)
  Section "VERDICT"
  $before1 = $uu0[1]; $after1 = $uu1[1]
  $before2 = $uu0[2]; $after2 = $uu1[2]
  $beforeHot = $uu0[$LfuHotKey]; $afterHot = $uu1[$LfuHotKey]

  $changedStr2 = "(none)"
  if ($changedI.Count -gt 0) { $changedStr2 = ($changedI -join ", ") }

  Log ("Policy: " + $policy)
  Log ("i=1 before: " + $before1)
  Log ("i=1 after : " + $after1)
  Log ("i=2 before: " + $before2)
  Log ("i=2 after : " + $after2)
  Log ("Changed i : " + $changedStr2)

  Assert ($changedI.Count -ge 1) "Expected at least 1 changed i after inserting i=$($CacheMaxItems+1)."

  switch ($policy) {
    "LRU" {
      Assert ($after1 -eq $before1) "LRU expected i=1 SAME but it CHANGED."
      Assert ($after2 -ne $before2) "LRU expected i=2 CHANGED (evicted) but it stayed SAME."
      Log "OK: LRU kept i=1 and evicted i=2."
    }
    "MRU" {
      Assert ($after1 -ne $before1) "MRU expected i=1 CHANGED (evicted) but it stayed SAME."
      Log "OK: MRU evicted i=1."
    }
    "LFU" {
      Assert ($afterHot -eq $beforeHot) "LFU expected i=$LfuHotKey SAME (protected by freq) but it CHANGED."
      Log ("OK: LFU kept i=" + $LfuHotKey + " under high-frequency, least-recent pattern.")
    }
    "FIFO" {
      Assert ($after1 -ne $before1) "FIFO expected i=1 CHANGED (evicted) but it stayed SAME."
      Log "OK: FIFO evicted i=1."
    }
    "RANDOM" {
      Log "OK: RANDOM changed at least 1 i (non-deterministic)."
    }
  }

  Section ("POLICY_END " + $policy)

  # cleanup
  RedisDelAll
  Start-Sleep -Seconds 1
}


# ---------------- MAIN ----------------
Section "RUNNER"
Log ("Namespace=" + $Namespace + " Release=" + $Release)
Log ("ChartDir=" + $ChartDir)
Log ("Values=" + $ValuesYaml)
Log ("BaseUrl=" + $BaseUrl + " Host=" + $HostHeader + " RedisPod=" + $RedisPod)
Log ("Policies=" + ($Policies -join ", "))
Log ("Evidence=" + $OutFile)

foreach ($p in $Policies) {
  try {
    RunOnePolicy $p

    # Registra ejecución exitosa.
    $PolicyResults.Add([pscustomobject]@{
      Policy = $p
      Status = "PASS"
      Error  = ""
    }) | Out-Null
  } catch {
    # Registra fallo sin detener la ejecución global.
    $msg = $_.Exception.Message

    Section ("POLICY_FAILED " + $p)
    Log $msg

    $PolicyResults.Add([pscustomobject]@{
      Policy = $p
      Status = "FAIL"
      Error  = $msg
    }) | Out-Null

    # Continúa con la siguiente política.
    continue
  }
}

Section "SUMMARY"
foreach ($r in $PolicyResults) {
  if ($r.Status -eq "PASS") {
    Log ("{0,-6} {1}" -f $r.Policy, $r.Status)
  } else {
    Log ("{0,-6} {1} - {2}" -f $r.Policy, $r.Status, $r.Error)
  }
}

Section "DONE"
if (($PolicyResults | Where-Object { $_.Status -eq "FAIL" }).Count -gt 0) {
  Log "DONE (WITH FAILURES)"
  Log ("Output saved to: " + $OutFile)

  # Código de salida no-cero para CI, pero al final de todo.
  exit 1
} else {
  Log "PASS"
  Log ("Output saved to: " + $OutFile)
  exit 0
}


Section "DONE"
Log "PASS"
Log ("Output saved to: " + $OutFile)
