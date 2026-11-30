# ViewTouch ILSA price book sync (Windows 7 / PowerShell 2.0 / 32-bit Access driver).
# Reads the ILSA database READ-ONLY (safe while ILSA is open) and writes the price book tables to
# C:\ViewTouchSync\out as CSV. Only when something changed since the last run, it copies them to
# Dropbox\POS project\ilsa-pricebook\ for the Raspberry Pi. Log: C:\ViewTouchSync\sync.log
# Settings: C:\ViewTouchSync\settings.txt  (line: MDB=C:\path\to\ilsa.mdb ; DROPBOX=C:\path\to\folder)
param([switch]$Force)

if ([IntPtr]::Size -eq 8) {   # the Access (Jet) driver is 32-bit only
    $ps32 = "$env:SystemRoot\SysWOW64\WindowsPowerShell\v1.0\powershell.exe"
    $a = "-NoProfile -ExecutionPolicy Bypass -File `"$($MyInvocation.MyCommand.Path)`""
    if ($Force) { $a += " -Force" }
    $p = Start-Process -FilePath $ps32 -ArgumentList $a -WindowStyle Hidden -Wait -PassThru
    exit $p.ExitCode
}

$Root = "C:\ViewTouchSync"
$Out = Join-Path $Root "out"
$Log = Join-Path $Root "sync.log"
New-Item -ItemType Directory -Force -Path $Out | Out-Null
function Log($m) { $line = (Get-Date -Format "yyyy-MM-dd HH:mm:ss") + "  " + $m; Add-Content -Path $Log -Value $line; Write-Host $line }

# --- settings ---------------------------------------------------------------------------------
$settings = @{}
$sf = Join-Path $Root "settings.txt"
if (Test-Path $sf) { foreach ($l in Get-Content $sf) { if ($l -match '^\s*(\w+)\s*=\s*(.+?)\s*$') { $settings[$matches[1].ToUpper()] = $matches[2] } } }

$mdb = $settings["MDB"]
if (-not $mdb -or -not (Test-Path $mdb)) {
    $desk = [Environment]::GetFolderPath("Desktop")
    $cands = @("C:\ilsa\data\ilsacorp.mdb", "C:\ilsa\ilsa.mdb", "C:\ILSA\ilsa.mdb", "C:\ilsa_\ilsa.mdb", "D:\ilsa\ilsa.mdb", (Join-Path $desk "ilsa.mdb"))
    $mdb = $cands | Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $mdb) { Log "ERROR: ILSA database not found. Put MDB=C:\path\to\ilsa.mdb in $sf"; exit 2 }

$dbx = $settings["DROPBOX"]
if (-not $dbx) {
    foreach ($c in @((Join-Path $env:USERPROFILE "Dropbox\POS project"), (Join-Path $env:USERPROFILE "Dropbox\Ale House\POS project"), "C:\Dropbox\POS project")) {
        if (Test-Path $c) { $dbx = $c; break }
    }
}

# --- read the tables (read-only) --------------------------------------------------------------
# PRC_ADJ, PRCNAMEADJ: the buydowns and their items (2026-11-30: every store follows ILSA's buydowns).
$tables = @("PLU", "PRC_DATA", "PRC_NAME", "Inv_Info", "Dept", "Dept_Grp", "Pos_Flag", "PRC_ADJ", "PRCNAMEADJ")
$conn = New-Object System.Data.OleDb.OleDbConnection("Provider=Microsoft.Jet.OLEDB.4.0;Data Source=$mdb;Mode=Share Deny None;")
try { $conn.Open() } catch { Log "ERROR: can't open $mdb : $_"; exit 3 }

$tmp = Join-Path $Root "tmp"
if (Test-Path $tmp) { Remove-Item (Join-Path $tmp "*") -Force -ErrorAction SilentlyContinue }
New-Item -ItemType Directory -Force -Path $tmp | Out-Null
$counts = @()
foreach ($t in $tables) {
    # Fast: the Access driver writes the CSV itself (seconds, not minutes).
    $cmd = $conn.CreateCommand()
    $cmd.CommandText = "SELECT * INTO [Text;HDR=Yes;DATABASE=$tmp].[$t#csv] FROM [$t]"
    try {
        $n = $cmd.ExecuteNonQuery()
        $counts += "$t=$n"
        continue
    } catch {
        Log "note: fast export of $t failed ($_); using the slow way"
        Remove-Item (Join-Path $tmp "$t.csv") -Force -ErrorAction SilentlyContinue
    }
    # Slow way (only if the fast one isn't available): row by row.
    $cmd = $conn.CreateCommand(); $cmd.CommandText = "SELECT * FROM [$t]"
    try { $rd = $cmd.ExecuteReader() } catch { Log "note: table $t not readable ($_)"; continue }
    $w = New-Object System.IO.StreamWriter((Join-Path $tmp "$t.csv"), $false, (New-Object System.Text.UTF8Encoding($false)))
    $fc = $rd.FieldCount
    $names = New-Object 'string[]' $fc
    for ($i = 0; $i -lt $fc; $i++) { $names[$i] = '"' + $rd.GetName($i) + '"' }
    $w.WriteLine([string]::Join(",", $names))
    $vals = New-Object 'object[]' $fc
    $cells = New-Object 'string[]' $fc
    $n = 0
    while ($rd.Read()) {
        [void]$rd.GetValues($vals)
        for ($i = 0; $i -lt $fc; $i++) {
            $v = $vals[$i]
            if ($v -is [System.DBNull]) { $cells[$i] = '""' }
            elseif ($v -is [DateTime]) { $cells[$i] = '"' + $v.ToString("yyyy-MM-dd HH:mm:ss") + '"' }
            else { $cells[$i] = '"' + $v.ToString().Replace('"', '""') + '"' }
        }
        $w.WriteLine([string]::Join(",", $cells)); $n++
    }
    $rd.Close(); $w.Close()
    $counts += "$t=$n"
}
$conn.Close()

# --- changed since last time? ------------------------------------------------------------------
$md5 = [System.Security.Cryptography.MD5]::Create()
$sb = New-Object System.Text.StringBuilder
foreach ($f in Get-ChildItem $tmp -Filter *.csv | Sort-Object Name) {
    $h = $md5.ComputeHash([System.IO.File]::ReadAllBytes($f.FullName))
    [void]$sb.Append($f.Name + ":" + [BitConverter]::ToString($h) + ";")
}
$hash = [BitConverter]::ToString($md5.ComputeHash([System.Text.Encoding]::UTF8.GetBytes($sb.ToString())))
$hf = Join-Path $Root "last_hash.txt"
$last = ""; if (Test-Path $hf) { $last = (Get-Content $hf | Select-Object -First 1) }
Set-Content -Path (Join-Path $Root "last_check.txt") -Value (Get-Date -Format "yyyy-MM-dd HH:mm:ss")
if (($hash -eq $last) -and -not $Force) { exit 0 }   # nothing changed: quiet (last_check.txt shows it ran)

foreach ($f in Get-ChildItem $tmp -Filter *.csv) { Copy-Item $f.FullName (Join-Path $Out $f.Name) -Force }
$stamp = Get-Date -Format "yyyy-MM-dd HH:mm:ss"
$manifest = @("exported=$stamp", "database=$mdb", "computer=$env:COMPUTERNAME") + $counts
Set-Content -Path (Join-Path $Out "manifest.txt") -Value $manifest

if ($dbx) {
    $dest = Join-Path $dbx "ilsa-pricebook"
    New-Item -ItemType Directory -Force -Path $dest | Out-Null
    foreach ($f in Get-ChildItem $Out) { Copy-Item $f.FullName (Join-Path $dest $f.Name) -Force }
    Set-Content -Path $hf -Value $hash
    Log ("Changed: sent to " + $dest + " (" + [string]::Join(", ", $counts) + ")")
} else {
    Log "ERROR: Dropbox folder not found. Put DROPBOX=C:\path\to\Dropbox\POS project in $sf"
    exit 4
}
exit 0
