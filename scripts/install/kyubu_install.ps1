<#
.SYNOPSIS
  Kyubu installer for Cube World Alpha (v0.1.1). Same behaviour as kyubu_install.py.

.EXAMPLE
  powershell -ExecutionPolicy Bypass -File kyubu_install.ps1 -Action install -GameDir "C:\Games\Cube World"
  powershell -ExecutionPolicy Bypass -File kyubu_install.ps1 -Action uninstall -GameDir "C:\Games\Cube World" [-Purge]
  powershell -ExecutionPolicy Bypass -File kyubu_install.ps1 -Action status -GameDir "C:\Games\Cube World"
  powershell -ExecutionPolicy Bypass -File kyubu_install.ps1 -Action server -GameDir "C:\Games\Cube World" [-ServerDir "D:\My Server"]

.DESCRIPTION
  install   renames zlib1.dll to zlib1_vanilla.dll, copies the Kyubu proxy in as zlib1.dll, adds kyubu\
            (symbol maps, default config) and mods\, then downloads ModManager from the mod catalog into
            mods\mod_manager\: the newest version that fits this loader, the catalog's signature and the zip's
            SHA-256 checked. Without a connection Kyubu is still installed and ModManager is skipped with a
            warning. -NoModManager skips it. Running it again upgrades in place.
            Refuses when Cube.exe/Server.exe or zlib1.dll are not the known v0.1.1 files (-Force skips the
            executable check; Kyubu then stays inactive on that build).
            Then it offers the 4 GB option (recommended): the 32-bit game may use 2 GB of memory unless its
            executable is marked large-address-aware, which raises that to 4 GB on 64-bit Windows. It sets that one
            header flag in Cube.exe/Server.exe and keeps the originals in kyubu\backup\. -LargeAddress /
            -NoLargeAddress answer without asking; with neither and no console to ask on, they are left alone.
  uninstall deletes the proxy and renames zlib1_vanilla.dll back. -Purge also deletes kyubu\ (mods\ is kept).
            Executables the 4 GB option changed are put back.
  server    makes a separate folder for the dedicated server (Server_setup.cmd runs this): Server.exe, the data files it
            needs and the Kyubu proxy, with its own mods\, kyubu\ and Save\. Nothing is copied from the game folder's
            mods\, kyubu\ or Save\, so the server and the game keep different mods, options and worlds. Without
            -ServerDir it asks, and Enter takes the default (beside the game folder). Running it again on a server
            folder updates the proxy and symbols only.
  No other game file is written, renamed or deleted (the executables only by the 4 GB option).
#>
param(
    [Parameter(Mandatory = $true)][ValidateSet('install', 'uninstall', 'status', 'server')][string]$Action,
    [string]$GameDir,
    [string]$ServerDir,
    [switch]$Force,
    [switch]$Purge,
    [switch]$NoModManager,
    [switch]$LargeAddress,
    [switch]$NoLargeAddress
)
$ErrorActionPreference = 'Stop'

# ModManager comes from the mod catalog, not from the release (as in kyubu_install.py). The catalog's index.json is
# signed with this key; LoaderApi is KYUBU_API_VERSION of the proxy this release ships. KYUBU_INSTALL_CATALOG (a URL or a
# folder) and KYUBU_INSTALL_CATALOG_KEY (hex) replace the two for tests.
$CatalogUrl = 'https://kyubumods.github.io/catalog/'
$CatalogKey = 'e58fd9207ab9e11b754c87850bdb5f239138a485c7b9805444a7fb821572047e'
$LoaderApi = @(1, 10)

$KnownHosts = @{
    'Cube.exe'   = '84a7a132a84d4282338e7ea45a1940d32066d64e39cbafed8f2418d5a6dc30bf'   # the 2013-07-20 build
    'Server.exe' = '1ffbcbce251e1506a63c9ce18ab0009d5553fcbb9e6202be2bc3a7d870d34fb1'
}
$VanillaZlib = 'e96b397b499d9eaa3f52eaf496ca8941e80c0ad1544879ccadf02bf2c6a1ecfc'

# What a server folder takes from the game folder (as in kyubu_install.py).
$ServerFiles = @('msvcp110.dll', 'msvcr110.dll')
$ServerData = @('data1.db', 'data3.db', 'data4.db', 'db.dat', 'resource1.dat', 'resource2.dat')   # not data2.db (39 MB, the client's)
$ServerPayload = @('symbols', 'lua', 'config.default.toml')   # of the release's kyubu\: nothing of a player's own
$ServerDefaultName = 'Cube World Server'

function Get-Sha256([string]$Path) { (Get-FileHash -Algorithm SHA256 -LiteralPath $Path).Hash.ToLowerInvariant() }

# ---- The 4 GB option (as in kyubu_install.py) --------------------------------------------------------------------------
$LargeAddressAware = 0x20   # IMAGE_FILE_HEADER.Characteristics

function Get-PeHeader([byte[]]$Data) {
    if ($Data.Length -lt 0x40 -or $Data[0] -ne 0x4D -or $Data[1] -ne 0x5A) { return -1 }
    $pe = [BitConverter]::ToInt32($Data, 0x3c)
    if ($pe -lt 0 -or $pe + 92 -gt $Data.Length -or [BitConverter]::ToUInt32($Data, $pe) -ne 0x4550) { return -1 }
    return $pe
}

function Test-LargeAddress([string]$Path) {
    $data = [System.IO.File]::ReadAllBytes($Path)
    $pe = Get-PeHeader $data
    return ($pe -ge 0) -and (($data[$pe + 22] -band $LargeAddressAware) -ne 0)
}

# The file's SHA-256 with the large-address flag and the header checksum (0 in the game's files) cleared, so an
# executable unlocked by this installer or by another 4 GB tool is still recognised.
function Get-StockSha256([string]$Path) {
    $data = [System.IO.File]::ReadAllBytes($Path)
    $pe = Get-PeHeader $data
    if ($pe -ge 0 -and ($data[$pe + 22] -band $LargeAddressAware)) {
        $data[$pe + 22] = [byte]($data[$pe + 22] -band (0xFF -bxor $LargeAddressAware))
        for ($i = 0; $i -lt 4; $i++) { $data[$pe + 88 + $i] = 0 }
    }
    $sha = [System.Security.Cryptography.SHA256]::Create()
    return ([BitConverter]::ToString($sha.ComputeHash($data)) -replace '-', '').ToLowerInvariant()
}

# Sets the flag in $Game\$Name, keeping the original in kyubu\backup\.
function Set-LargeAddress([string]$Game, [string]$Name) {
    $path = Join-Path $Game $Name
    $backup = Join-Path $Game "kyubu\backup\$Name"
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $backup) | Out-Null
    Copy-Item -LiteralPath $path -Destination $backup -Force
    $data = [System.IO.File]::ReadAllBytes($path)
    $pe = Get-PeHeader $data
    $data[$pe + 22] = [byte]($data[$pe + 22] -bor $LargeAddressAware)
    [System.IO.File]::WriteAllBytes("$path.new", $data)
    Move-Item -LiteralPath "$path.new" -Destination $path -Force
}

# The player's answer, or $null when there is nobody to ask. Enter means yes.
function Read-LargeAddressChoice {
    if ([Console]::IsInputRedirected) { return $null }
    Write-Host ''
    Write-Host 'Recommended: unlock 4 GB of memory for the game.' -ForegroundColor Cyan
    Write-Host 'The 32-bit game can only use 2 GB; with this it can use 4 GB (on 64-bit Windows), which helps against'
    Write-Host 'out-of-memory crashes with mods. It changes one flag in the executable; uninstalling puts it back.'
    try { $answer = Read-Host 'Unlock 4 GB? [Y/n]' } catch { return $null }
    if ($null -eq $answer) { return $null }
    return @('', 'y', 'yes') -contains $answer.Trim().ToLowerInvariant()
}

function Unlock-4GB([string]$Game) {
    $locked = @()
    foreach ($name in $KnownHosts.Keys) {
        $path = Join-Path $Game $name
        # absent, or a build this installer does not know: never written
        if (-not (Test-Path -LiteralPath $path -PathType Leaf) -or (Get-StockSha256 $path) -ne $KnownHosts[$name]) { continue }
        if (Test-LargeAddress $path) { Write-Host "4 GB: $name is already unlocked" } else { $locked += $name }
    }
    if ($locked.Count -eq 0) { return }
    $choice = $null
    if ($LargeAddress) { $choice = $true }
    elseif ($NoLargeAddress) { $choice = $false }
    else { $choice = Read-LargeAddressChoice }
    if ($null -eq $choice) {
        Write-Host '4 GB option not applied; run the installer with -LargeAddress to unlock it (recommended)'
        return
    }
    if (-not $choice) { Write-Host '4 GB option skipped'; return }
    foreach ($name in $locked) {
        try {
            Set-LargeAddress $Game $name
            Write-Host "4 GB: unlocked $name (the original is kept in kyubu\backup\)"
        } catch {
            Write-Warning "could not unlock 4 GB for $name ($($_.Exception.Message)); close the game and run the installer again"
        }
    }
}

# Puts back the executables the 4 GB option changed.
function Restore-Executables([string]$Game) {
    foreach ($name in $KnownHosts.Keys) {
        $path = Join-Path $Game $name
        $backup = Join-Path $Game "kyubu\backup\$name"
        if (-not (Test-Path -LiteralPath $backup -PathType Leaf)) { continue }
        if ((Test-Path -LiteralPath $path -PathType Leaf) -and (Get-Sha256 $path) -ne (Get-Sha256 $backup)) {
            if (-not (Test-LargeAddress $path) -or (Get-StockSha256 $path) -ne (Get-StockSha256 $backup)) {
                Write-Warning "$name was changed by something else and is left as it is; the original is in kyubu\backup\$name"
                continue
            }
            Copy-Item -LiteralPath $backup -Destination "$path.new" -Force
            Move-Item -LiteralPath "$path.new" -Destination $path -Force
            Write-Host "restored the original $name"
        }
        Remove-Item -LiteralPath $backup
    }
}

function Test-KyubuProxy([string]$Path) {
    # Latin-1 maps every byte to one char, so an ordinal IndexOf is a fast byte search.
    $text = [System.Text.Encoding]::GetEncoding(28591).GetString([System.IO.File]::ReadAllBytes($Path))
    return $text.IndexOf('Kyubu crash report', [System.StringComparison]::Ordinal) -ge 0
}

function Get-PayloadDir {
    foreach ($d in @($PSScriptRoot, (Split-Path -Parent $PSScriptRoot), (Split-Path -Parent (Split-Path -Parent $PSScriptRoot)))) {
        if ((Test-Path -LiteralPath (Join-Path $d 'zlib1.dll') -PathType Leaf) -and
            (Test-Path -LiteralPath (Join-Path $d 'kyubu') -PathType Container)) { return $d }
    }
    throw 'cannot find the Kyubu files (zlib1.dll and kyubu\) next to this script'
}

function Get-InstallState([string]$Game) {
    $hosts = [ordered]@{}
    foreach ($name in $KnownHosts.Keys) {
        $p = Join-Path $Game $name
        if (Test-Path -LiteralPath $p -PathType Leaf) { $hosts[$name] = Get-Sha256 $p }
    }
    $zlib = Join-Path $Game 'zlib1.dll'
    $van = Join-Path $Game 'zlib1_vanilla.dll'
    $s = [ordered]@{
        hosts          = $hosts
        zlib1          = $(if (Test-Path -LiteralPath $zlib) { Get-Sha256 $zlib } else { $null })
        zlib1_is_proxy = $((Test-Path -LiteralPath $zlib) -and (Test-KyubuProxy $zlib))
        zlib1_vanilla  = $(if (Test-Path -LiteralPath $van) { Get-Sha256 $van } else { $null })
        state          = 'unknown'
        large_address  = [ordered]@{}
    }
    foreach ($name in $hosts.Keys) { $s.large_address[$name] = Test-LargeAddress (Join-Path $Game $name) }
    if ($s.zlib1 -eq $VanillaZlib -and $null -eq $s.zlib1_vanilla) { $s.state = 'vanilla' }
    elseif ($s.zlib1_is_proxy -and $s.zlib1_vanilla -eq $VanillaZlib) { $s.state = 'installed' }
    return $s
}

function Copy-Tree([string]$Src, [string]$Dst, [scriptblock]$Overwrite, [string[]]$Only = $null) {
    $count = 0
    Get-ChildItem -LiteralPath $Src -Recurse -File | ForEach-Object {
        $rel = $_.FullName.Substring($Src.Length).TrimStart('\', '/')
        if ($null -ne $Only -and (($rel -split '[\\/]')[0] -notin $Only)) { return }
        $target = Join-Path $Dst $rel
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $target) | Out-Null
        if ((Test-Path -LiteralPath $target) -and -not (& $Overwrite $rel)) { return }
        Copy-Item -LiteralPath $_.FullName -Destination $target -Force
        $count++
    }
    return $count
}

# ---- Ed25519 signature check (RFC 8032), only what verifying the catalog's index.json needs ----------------------------
Add-Type -AssemblyName System.Numerics
$EdP = [bigint]::Pow(2, 255) - 19
$EdQ = [bigint]::Pow(2, 252) + [bigint]::Parse('27742317777372353535851937790883648493')
function EdMod([bigint]$a) { $r = [bigint]::Remainder($a, $EdP); if ($r.Sign -lt 0) { $r += $EdP }; return $r }
function EdInv([bigint]$a) { return [bigint]::ModPow((EdMod $a), $EdP - 2, $EdP) }
$EdD = EdMod ([bigint](-121665) * (EdInv 121666))
$EdI = [bigint]::ModPow(2, ($EdP - 1) / 4, $EdP)

function EdX([bigint]$y, [int]$sign) {
    $xx = EdMod (($y * $y - 1) * (EdInv ($EdD * $y * $y + 1)))
    $x = [bigint]::ModPow($xx, ($EdP + 3) / 8, $EdP)
    if ((EdMod ($x * $x - $xx)) -ne 0) { $x = EdMod ($x * $EdI) }
    if ((EdMod ($x * $x - $xx)) -ne 0) { return $null }
    if ([int]($x % 2) -ne $sign) { $x = $EdP - $x }
    return $x
}

function EdAdd($a, $b) {
    $pa = EdMod (($a[1] - $a[0]) * ($b[1] - $b[0])); $pb = EdMod (($a[1] + $a[0]) * ($b[1] + $b[0]))
    $pc = EdMod ($a[3] * 2 * $EdD * $b[3]); $pd = EdMod ($a[2] * 2 * $b[2])
    $e = $pb - $pa; $f = $pd - $pc; $g = $pd + $pc; $h = $pb + $pa
    return , @((EdMod ($e * $f)), (EdMod ($g * $h)), (EdMod ($f * $g)), (EdMod ($e * $h)))
}

function EdMul([bigint]$s, $pt) {
    $out = @([bigint]0, [bigint]1, [bigint]1, [bigint]0)
    while ($s -gt 0) {
        if (-not $s.IsEven) { $out = EdAdd $out $pt }
        $pt = EdAdd $pt $pt
        $s = $s / 2
    }
    return , $out
}

function EdNumber([byte[]]$b) { return [bigint]::new([byte[]]($b + [byte]0)) }   # little-endian, never negative

function EdDecode([byte[]]$b) {
    $y = EdNumber $b
    $sign = [int](($b[31] -shr 7) -band 1)
    $y = $y - [bigint]$sign * [bigint]::Pow(2, 255)
    if ($y -ge $EdP) { return $null }
    $x = EdX $y $sign
    if ($null -eq $x -or ($x -eq 0 -and $sign -eq 1)) { return $null }
    return , @($x, $y, [bigint]1, (EdMod ($x * $y)))
}

function Test-Ed25519([byte[]]$Public, [byte[]]$Message, [byte[]]$Signature) {
    if ($Public.Length -ne 32 -or $Signature.Length -ne 64) { return $false }
    $a = EdDecode $Public
    $r = EdDecode $Signature[0..31]
    $s = EdNumber $Signature[32..63]
    if ($null -eq $a -or $null -eq $r -or $s -ge $EdQ) { return $false }
    $sha = [System.Security.Cryptography.SHA512]::Create()
    $h = [bigint]::Remainder((EdNumber $sha.ComputeHash([byte[]]($Signature[0..31] + $Public + $Message))), $EdQ)
    $by = EdMod (4 * (EdInv 5))
    $bx = EdX $by 0
    $base = @($bx, $by, [bigint]1, (EdMod ($bx * $by)))
    $left = EdMul $s $base
    $right = EdAdd $r (EdMul $h $a)
    return ((EdMod ($left[0] * $right[2] - $right[0] * $left[2])) -eq 0) -and ((EdMod ($left[1] * $right[2] - $right[1] * $left[2])) -eq 0)
}

# ---- ModManager from the catalog -----------------------------------------------------------------------------------------
function Get-ReleaseVersion([string]$Text) {
    if ($Text -match '^(\d+)\.(\d+)\.(\d+)$') { return , @([int]$Matches[1], [int]$Matches[2], [int]$Matches[3]) }
    return $null
}

function Test-FitsLoader([string]$Req) {
    if ($Req -eq '*' -or $Req -eq '') { return $true }
    if ($Req -notmatch '^\^(\d+)(?:\.(\d+))?(?:\.(\d+))?$') { return $false }
    $minor = $(if ($Matches[2]) { [int]$Matches[2] } else { 0 })
    return ($LoaderApi[0] -eq [int]$Matches[1]) -and ($LoaderApi[1] -ge $minor)
}

function Read-CatalogFile([string]$Base, [string]$Rel) {
    if ($Base -match '^https?://') {
        [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
        $wc = New-Object System.Net.WebClient
        $wc.Headers.Add('User-Agent', 'kyubu-installer')
        return , $wc.DownloadData($Base.TrimEnd('/') + '/' + $Rel)
    }
    return , [System.IO.File]::ReadAllBytes((Join-Path $Base ($Rel -replace '/', '\')))
}

function Get-InstalledVersion([string]$Folder) {
    $p = Join-Path $Folder 'mod.toml'
    if (-not (Test-Path -LiteralPath $p)) { return $null }
    $m = [regex]::Match([System.IO.File]::ReadAllText($p), '(?m)^version\s*=\s*"([^"]*)"')
    if ($m.Success) { return $m.Groups[1].Value }
    return $null
}

function Install-ModManager([string]$Game) {
    $catalog = $(if ($env:KYUBU_INSTALL_CATALOG) { $env:KYUBU_INSTALL_CATALOG } else { $CatalogUrl })
    $keyHex = $(if ($env:KYUBU_INSTALL_CATALOG_KEY) { $env:KYUBU_INSTALL_CATALOG_KEY } else { $CatalogKey })
    $key = [byte[]]@(for ($i = 0; $i -lt $keyHex.Length; $i += 2) { [Convert]::ToByte($keyHex.Substring($i, 2), 16) })
    try {
        $index = Read-CatalogFile $catalog 'index.json'
        $sig = Read-CatalogFile $catalog 'index.json.sig'
    } catch {
        throw "cannot read the mod catalog at $catalog ($($_.Exception.Message))"
    }
    if (-not (Test-Ed25519 $key $index $sig)) { throw 'the mod catalog is not signed with the Kyubu catalog key' }
    $doc = [System.Text.Encoding]::UTF8.GetString($index) | ConvertFrom-Json
    $best = $null
    foreach ($m in @($doc.mods | Where-Object { $_.id -eq 'mod_manager' })) {
        foreach ($v in @($m.versions)) {
            $ver = Get-ReleaseVersion $v.version
            if ($null -eq $ver -or -not (Test-FitsLoader $v.kyubu)) { continue }
            if ($null -eq $best) { $best = $v; continue }
            $old = Get-ReleaseVersion $best.version
            for ($i = 0; $i -lt 3; $i++) {
                if ($ver[$i] -gt $old[$i]) { $best = $v; break }
                if ($ver[$i] -lt $old[$i]) { break }
            }
        }
    }
    if ($null -eq $best) { throw "the mod catalog has no ModManager for loader API $($LoaderApi[0]).$($LoaderApi[1])" }
    $dst = Join-Path $Game 'mods\mod_manager'
    $have = Get-InstalledVersion $dst
    if ($have -eq $best.version -and (Test-Path -LiteralPath (Join-Path $dst 'bin'))) {
        Write-Host "ModManager $have is up to date"
        return
    }
    try { $data = Read-CatalogFile $catalog $best.url } catch { throw "cannot download ModManager $($best.version) ($($_.Exception.Message))" }
    $sha = [System.Security.Cryptography.SHA256]::Create()
    $got = ([BitConverter]::ToString($sha.ComputeHash($data)) -replace '-', '').ToLowerInvariant()
    if ($got -ne $best.sha256) { throw "the ModManager $($best.version) download does not match the catalog (sha256)" }
    Add-Type -AssemblyName System.IO.Compression
    $zip = New-Object System.IO.Compression.ZipArchive((New-Object System.IO.MemoryStream(, $data)), [System.IO.Compression.ZipArchiveMode]::Read)
    $tmp = "$dst.new"
    try {
        foreach ($e in $zip.Entries) {
            $parts = $e.FullName -split '[\\/]'
            if ($e.FullName.StartsWith('/') -or $parts -contains '..' -or $e.FullName.Contains(':')) {
                throw "the ModManager zip holds an unsafe path: $($e.FullName)"
            }
        }
        if (Test-Path -LiteralPath $tmp) { Remove-Item -LiteralPath $tmp -Recurse -Force }
        foreach ($e in $zip.Entries) {
            if ($e.FullName.EndsWith('/')) { continue }
            $out = Join-Path $tmp ($e.FullName -replace '/', '\')
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $out) | Out-Null
            $in = $e.Open(); $fs = [System.IO.File]::Create($out)
            try { $in.CopyTo($fs) } finally { $fs.Dispose(); $in.Dispose() }
        }
    } finally { $zip.Dispose() }
    if (Test-Path -LiteralPath $dst) { Remove-Item -LiteralPath $dst -Recurse -Force }
    Move-Item -LiteralPath $tmp -Destination $dst
    $was = $(if ($have) { " (was $have)" } else { '' })
    Write-Host "installed ModManager $($best.version) into mods\mod_manager\$was"
}

# Puts the installer scripts in <game>\kyubu\install\ and Server_setup.cmd beside Server.exe, so a player who finds
# Server.exe also finds the way to make a separate server folder.
function Install-Helpers([string]$Game) {
    if (-not (Test-Path -LiteralPath (Join-Path $Game 'Server.exe') -PathType Leaf)) { return }
    $keep = Join-Path $Game 'kyubu\install'
    New-Item -ItemType Directory -Force -Path $keep | Out-Null
    foreach ($name in @('kyubu_install.py', 'kyubu_install.ps1', 'KyubuServer.exe')) {
        $from = Join-Path $PSScriptRoot $name
        if ((Test-Path -LiteralPath $from) -and ($PSScriptRoot.TrimEnd('\') -ne $keep.TrimEnd('\'))) { Copy-Item -LiteralPath $from -Destination (Join-Path $keep $name) -Force }
    }
    $setup = Join-Path $PSScriptRoot 'Server_setup.cmd'
    if (Test-Path -LiteralPath $setup) {
        Copy-Item -LiteralPath $setup -Destination (Join-Path $Game 'Server_setup.cmd') -Force
        Write-Host 'added Server_setup.cmd: run it to make a separate folder for a dedicated server'
    }
}

function Install-Kyubu([string]$Game, [switch]$ServerFolder) {
    $src = Get-PayloadDir
    $s = Get-InstallState $Game
    if ($s.hosts.Count -eq 0) { throw "$Game contains neither Cube.exe nor Server.exe" }
    foreach ($name in $s.hosts.Keys) {
        if ($s.hosts[$name] -ne $KnownHosts[$name] -and (Get-StockSha256 (Join-Path $Game $name)) -ne $KnownHosts[$name]) {
            $msg = "$name is not the Cube World Alpha v0.1.1 file Kyubu supports (sha256 $($s.hosts[$name].Substring(0, 16))...)"
            if (-not $Force) { throw "$msg; use -Force to install anyway (Kyubu will stay inactive on that build)" }
            Write-Warning $msg
        }
    }
    $zlib = Join-Path $Game 'zlib1.dll'
    $van = Join-Path $Game 'zlib1_vanilla.dll'
    if ($s.state -eq 'vanilla') {
        $backup = Join-Path $Game 'kyubu\backup'
        New-Item -ItemType Directory -Force -Path $backup | Out-Null
        Copy-Item -LiteralPath $zlib -Destination (Join-Path $backup 'zlib1.dll') -Force
        Move-Item -LiteralPath $zlib -Destination $van
        Write-Host 'renamed zlib1.dll -> zlib1_vanilla.dll (a copy is kept in kyubu\backup\)'
    } elseif ($s.state -eq 'installed') {
        Write-Host 'Kyubu is already installed; upgrading'
    } else {
        throw 'zlib1.dll is neither the original Cube World file nor a Kyubu proxy (another tool may have replaced it); restore the original zlib1.dll first'
    }
    Copy-Item -LiteralPath (Join-Path $src 'zlib1.dll') -Destination $zlib -Force
    Write-Host 'installed the Kyubu proxy as zlib1.dll'
    $n = Copy-Tree (Join-Path $src 'kyubu') (Join-Path $Game 'kyubu') { param($rel) ($rel -split '[\\/]')[0] -in @('symbols', 'lua') } $(if ($ServerFolder) { $ServerPayload } else { $null })
    $cfg = Join-Path $Game 'kyubu\config.toml'
    $def = Join-Path $Game 'kyubu\config.default.toml'
    if (-not (Test-Path -LiteralPath $cfg) -and (Test-Path -LiteralPath $def)) { Copy-Item -LiteralPath $def -Destination $cfg }
    New-Item -ItemType Directory -Force -Path (Join-Path $Game 'mods') | Out-Null
    Write-Host "copied $n file(s) into kyubu\, created mods\"
    $missing = $null
    if (-not $NoModManager) {
        try { Install-ModManager $Game } catch { $missing = $_.Exception.Message }
    }

    if (-not $ServerFolder) { Unlock-4GB $Game }

    $after = Get-InstallState $Game
    if ($after.state -ne 'installed') { throw "verification failed after install: $($after | ConvertTo-Json -Compress)" }
    [ordered]@{
        installed_at         = (Get-Date).ToString('s')
        proxy_sha256         = $after.zlib1
        zlib1_vanilla_sha256 = $after.zlib1_vanilla
        hosts                = $after.hosts
    } | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $Game 'kyubu\install.json') -Encoding UTF8
    if ($ServerFolder) {
        Write-Host 'Kyubu installed in the server folder.'
    } else {
        Install-Helpers $Game
        Write-Host 'Kyubu installed. Start Cube.exe as usual; hold Shift while it starts for safe mode.'
        if (Test-Path -LiteralPath (Join-Path $Game 'Server.exe') -PathType Leaf) {
            Write-Host 'To host a server, do not start Server.exe from this folder: run Server_setup.cmd, which makes a separate server folder with its own mods and settings.'
        }
    }
    if ($missing) {
        Write-Warning "ModManager was not installed: $missing. Kyubu works without it; run the installer again when online to add it."
    }
}

$ServerLauncher = 'KyubuServer.exe'   # runs Server.exe in a sandbox; beside these scripts in a release
$StartServerCmd = "@echo off`r`ncd /d `"%~dp0`"`r`n.\KyubuServer.exe`r`npause`r`n"
$StartServerPlainCmd = "@echo off`r`ncd /d `"%~dp0`"`r`nServer.exe`r`npause`r`n"   # without the launcher

$ServerReadme = @'
Your Kyubu server folder
========================

This folder is a separate copy of the Cube World server. Its mods, settings and worlds are its own: nothing here is
shared with the game you play.

Start the server:  double-click "Start Server.cmd".
Stop the server:   type stop (or q) and press Enter in its window. Closing the window stops it too.
Commands:          type them in the server window and press Enter. help lists them. The useful ones:
                     config <mod> <key> <value>   a mod's option or a world option, e.g. config ascent difficulty hard
                                                  (a world option applies when the world next loads: type restart)
                     kyubu <key> <value>          Kyubu's own settings, e.g. kyubu log_level debug
                     mods enable <id>             turn a mod on or off (disable <id>); applies after restart
                     restart                      stop the server and start it again

Players:   players lists who is joined; kick <number> disconnects one; ban <number> bans their address;
           bans lists the bans and unban <number> lifts one.
Password:  to let in only players who know it, write password = "..." under [server] in kyubu\config.toml and type
           restart. They need Kyubu and a mod that enters it. It keeps strangers out and no more.
Guard:     the server checks what clients send and drops harmful connections (kyubu guard false turns it off).
           No more than 3 players behind one public address can be connected while it is on.

Mods:      put the mods the server should run in the "mods" folder (zip files or folders), then start the server.
           A mod that changes the rules (such as Ascent) must be installed in your game as well, in the same version.
Settings:  kyubu\config.toml is the loader's file; kyubu\config\<mod>.toml holds each mod's options.
World:     the world's seed is the number in server.cfg. The world is kept in Save\.
Log:       kyubu\logs\latest.log

Sandbox:   "Start Server.cmd" runs the server in a Windows sandbox (KyubuServer.exe). The server, and every mod in it,
           can change only this folder's world, settings and logs. It cannot read your other files, see your screen or
           connect out. Starting Server.exe yourself runs it with your own rights: the server says so.
           When it stops, files it left that opening could run are renamed to end in .blocked, and files are marked as
           from the internet. Open nothing in Save or kyubu while it runs.
           KyubuServer.exe holds the port: the first time, Windows may ask to let it through the firewall.
           To have it ask your router to open the port (UPnP), add --router after KyubuServer.exe in
           "Start Server.cmd"; otherwise forward TCP port 12345 yourself.
           KyubuServer.exe --remove takes back the permissions it gave the sandbox on this folder.
Update Kyubu here: run Server_setup.cmd in your game folder again and give it this folder. Your mods, settings and
worlds are not touched.
'@

function Test-ServerFolder([string]$Folder) { Test-Path -LiteralPath (Join-Path $Folder 'kyubu\server-folder.json') -PathType Leaf }

function Get-DefaultServerDir([string]$Game) { Join-Path (Split-Path -Parent $Game) $ServerDefaultName }

# The player's folder for the server, or $null when there is nobody to ask. Enter takes the default.
function Read-ServerDir([string]$Game) {
    $default = Get-DefaultServerDir $Game
    if ([Console]::IsInputRedirected) { return $null }
    Write-Host ''
    Write-Host 'Where should the server live? Enter a folder, or press Enter for:' -ForegroundColor Cyan
    Write-Host "  $default"
    try { $answer = Read-Host '>' } catch { return $null }
    if ($null -eq $answer) { return $null }
    $answer = $answer.Trim().Trim('"')
    if ($answer) { return [System.IO.Path]::GetFullPath($answer) }
    return $default
}

# The vanilla zlib1.dll of a game folder, whether or not Kyubu is installed there.
function Get-SourceZlib([string]$Game) {
    $s = Get-InstallState $Game
    if ($s.state -eq 'vanilla') { return (Join-Path $Game 'zlib1.dll') }
    if ($s.state -eq 'installed') { return (Join-Path $Game 'zlib1_vanilla.dll') }
    throw 'zlib1.dll in the game folder is neither the original file nor a Kyubu proxy; restore it first'
}

# The launcher, "Start Server.cmd" and the folder's README. On an update a Start Server.cmd the operator changed stays.
function Write-StartFiles([string]$Dest, [bool]$Updating) {
    $launcher = Join-Path $PSScriptRoot $ServerLauncher
    $there = Join-Path $Dest $ServerLauncher
    if (Test-Path -LiteralPath $launcher -PathType Leaf) { Copy-Item -LiteralPath $launcher -Destination $there -Force }
    $sandboxed = Test-Path -LiteralPath $there -PathType Leaf
    $start = Join-Path $Dest 'Start Server.cmd'
    $old = $(if (Test-Path -LiteralPath $start -PathType Leaf) { [System.IO.File]::ReadAllText($start) } else { $null })
    if ($null -eq $old -or ($old -ceq $StartServerPlainCmd -and $sandboxed)) {
        $text = $(if ($sandboxed) { $StartServerCmd } else { $StartServerPlainCmd })
        [System.IO.File]::WriteAllText($start, $text, [System.Text.Encoding]::ASCII)
        if ($Updating) { Write-Host '"Start Server.cmd" now starts the server in the sandbox' }
    } elseif ($sandboxed -and -not $old.Contains($ServerLauncher)) {
        Write-Host '"Start Server.cmd" was changed here and is kept: run KyubuServer.exe instead of Server.exe to sandbox the server'
    }
    [System.IO.File]::WriteAllText((Join-Path $Dest 'README-SERVER.txt'), ($ServerReadme -replace "`r?`n", "`r`n"), [System.Text.Encoding]::ASCII)
}

function Install-Server([string]$Game, [string]$Dest) {
    if (-not $Dest) { $Dest = Read-ServerDir $Game }
    if (-not $Dest) { $Dest = Get-DefaultServerDir $Game }
    $Dest = [System.IO.Path]::GetFullPath($Dest).TrimEnd('\')
    if ($Dest -ieq $Game.TrimEnd('\')) { throw 'the server folder must be another folder than the game folder' }
    $exe = Join-Path $Game 'Server.exe'
    $zipped = Join-Path $Game 'Server.zip'
    if (-not (Test-Path -LiteralPath $exe -PathType Leaf) -and -not (Test-Path -LiteralPath $zipped -PathType Leaf)) {
        throw "$Game has no Server.exe; this is not a Cube World Alpha folder with the dedicated server"
    }
    $updating = Test-ServerFolder $Dest
    if ((Test-Path -LiteralPath $Dest) -and -not $updating -and (Get-ChildItem -LiteralPath $Dest -Force | Measure-Object).Count -gt 0) {
        throw "$Dest already holds files and is not a Kyubu server folder; choose an empty or new folder"
    }
    New-Item -ItemType Directory -Force -Path $Dest | Out-Null
    if ($updating) {
        Write-Host "$Dest is a server folder: updating the Kyubu proxy and symbols; mods, settings and worlds stay"
    } else {
        Write-Host "making the server folder $Dest"
        if (Test-Path -LiteralPath $exe -PathType Leaf) {
            Copy-Item -LiteralPath $exe -Destination (Join-Path $Dest 'Server.exe') -Force
        } else {
            Add-Type -AssemblyName System.IO.Compression.FileSystem
            $z = [System.IO.Compression.ZipFile]::OpenRead($zipped)
            try {
                $entry = $z.Entries | Where-Object { $_.Name -eq 'Server.exe' } | Select-Object -First 1
                if (-not $entry) { throw 'Server.zip has no Server.exe' }
                [System.IO.Compression.ZipFileExtensions]::ExtractToFile($entry, (Join-Path $Dest 'Server.exe'), $true)
            } finally { $z.Dispose() }
        }
        foreach ($name in ($ServerFiles + $ServerData)) {
            $from = Join-Path $Game $name
            if (Test-Path -LiteralPath $from -PathType Leaf) { Copy-Item -LiteralPath $from -Destination (Join-Path $Dest $name) -Force }
            elseif ($ServerFiles -contains $name) { throw "$name is missing from $Game" }
        }
        Copy-Item -LiteralPath (Get-SourceZlib $Game) -Destination (Join-Path $Dest 'zlib1.dll') -Force
        New-Item -ItemType Directory -Force -Path (Join-Path $Dest 'Save') | Out-Null
    }
    $script:NoModManager = $true
    $script:NoLargeAddress = $true
    Install-Kyubu $Dest -ServerFolder
    [ordered]@{ role = 'server'; made_by = 'Server_setup'; from = $Game } | ConvertTo-Json |
        Set-Content -LiteralPath (Join-Path $Dest 'kyubu\server-folder.json') -Encoding UTF8
    Write-StartFiles $Dest $updating
    Write-Host ''
    Write-Host "Your server folder is ready: $Dest"
    Write-Host 'Put the server''s mods in its "mods" folder, then run "Start Server.cmd". README-SERVER.txt there explains the rest.'
}

function Uninstall-Kyubu([string]$Game) {
    $s = Get-InstallState $Game
    $zlib = Join-Path $Game 'zlib1.dll'
    $van = Join-Path $Game 'zlib1_vanilla.dll'
    if ($s.state -eq 'vanilla') {
        Write-Host 'Kyubu is not installed (zlib1.dll is the original file)'
    } elseif ($s.state -eq 'installed' -or ($Force -and $null -ne $s.zlib1_vanilla)) {
        if ($s.state -ne 'installed') { Write-Warning 'forcing uninstall of a folder in an unknown state' }
        Remove-Item -LiteralPath $zlib
        Move-Item -LiteralPath $van -Destination $zlib
        Write-Host 'removed the proxy and renamed zlib1_vanilla.dll -> zlib1.dll'
    } else {
        $backup = Join-Path $Game 'kyubu\backup\zlib1.dll'
        $hint = $(if (Test-Path -LiteralPath $backup) { " A copy of the original is in $backup." } else { '' })
        throw "cannot uninstall: zlib1.dll / zlib1_vanilla.dll are not in the state Kyubu left them.$hint"
    }
    Restore-Executables $Game
    if ($Purge -and (Test-Path -LiteralPath (Join-Path $Game 'kyubu'))) {
        Remove-Item -LiteralPath (Join-Path $Game 'kyubu') -Recurse -Force
        Write-Host 'deleted kyubu\ (mods\ was kept)'
    }
    $after = Get-InstallState $Game
    if ($after.state -ne 'vanilla') { throw "verification failed after uninstall: $($after | ConvertTo-Json -Compress)" }
    Write-Host 'Cube World is back to vanilla.'
}

try {
    if ($LargeAddress -and $NoLargeAddress) { throw 'use -LargeAddress or -NoLargeAddress, not both' }
    if (-not $GameDir) {
        $guess = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
        if (Test-Path -LiteralPath (Join-Path $guess 'Cube.exe')) { $GameDir = $guess }
        else { $GameDir = Read-Host 'Cube World folder (the one containing Cube.exe)' }
    }
    $GameDir = (Resolve-Path -LiteralPath $GameDir).Path
    switch ($Action) {
        'install' { Install-Kyubu $GameDir }
        'uninstall' { Uninstall-Kyubu $GameDir }
        'server' { Install-Server $GameDir $ServerDir }
        'status' { Get-InstallState $GameDir | ConvertTo-Json -Depth 3 }
    }
    exit 0
} catch {
    Write-Host "error: $($_.Exception.Message)" -ForegroundColor Red
    exit 1
}
