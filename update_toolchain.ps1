# Writes the pinned x64 toolchain links (with SHA256) into build_windows.bat.
# Run once, commit the result; run again only when you want to change versions.
#   powershell -ExecutionPolicy Bypass -File update_toolchain.ps1
# -Msvc '' picks the newest 14.x.
param([string]$Sdk = '10.0.26100', [string]$Msvc = '14.51', [string]$Llvm = '22.1.3')

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
[Net.ServicePointManager]::SecurityProtocol = 3072

$bat = Join-Path $PSScriptRoot 'build_windows.bat'
if (-not (Test-Path $bat)) { throw 'build_windows.bat not found next to this script' }
$tmp = Join-Path $env:TEMP 'cnm_toolchain_links'
New-Item -ItemType Directory -Path $tmp -Force | Out-Null

function Get-Json($url) {
  $f = Join-Path $tmp 'm.json'
  Invoke-WebRequest -Uri $url -OutFile $f -UseBasicParsing
  [IO.File]::ReadAllText($f) | ConvertFrom-Json
}

$channel = Get-Json 'https://aka.ms/vs/18/stable/channel'
$item = $channel.channelItems | Where-Object { $_.id -eq 'Microsoft.VisualStudio.Manifests.VisualStudio' }
$man = Get-Json $item.payloads[0].url

$pkgs = @{}
foreach ($p in $man.packages) {
  if ($null -eq $p.language -or @('neutral', 'en-US') -contains $p.language) { $pkgs[$p.id.ToLower()] = $p }
}

$found = foreach ($id in $pkgs.Keys) {
  if ($id -match '^microsoft\.vc\.(14\.[\d\.]+)\.tools\.hostx64\.targetx64\.base$') { $Matches[1] }
}
if ($Msvc) { $found = $found | Where-Object { $_ -eq $Msvc -or $_.StartsWith("$Msvc.") } }
$vc = $found | Sort-Object { [version]$_ } | Select-Object -Last 1
if (-not $vc) { throw "MSVC $Msvc x64 is not in the manifest" }
Write-Host "MSVC $vc, SDK $Sdk"

$lines = @()
$parts = 'tools.hostx64.targetx64.base', 'tools.hostx64.targetx64.res.base',
         'crt.headers.base', 'crt.x64.desktop.base', 'crt.x64.store.base'
foreach ($part in $parts) {
  $id = "microsoft.vc.$vc.$part"
  if (-not $pkgs.ContainsKey($id)) { throw "Missing package $id" }
  $pl = $pkgs[$id].payloads[0]
  $lines += "::DL|$part.zip|$($pl.url)|$($pl.sha256)"
}

# several packages can share this id, so take the files of all of them
$sdkPkgs = @($man.packages | Where-Object { $_.id -eq "win11sdk_$Sdk" })
if (-not $sdkPkgs) { throw "SDK win11sdk_$Sdk is not in the manifest" }
$map = @{}
foreach ($p in $sdkPkgs) {
  foreach ($pl in $p.payloads) { $map[($pl.fileName -split '[\\/]')[-1]] = $pl }
}

$msis = 'Windows SDK Desktop Headers x86-x86_en-us.msi',
        'Windows SDK Desktop Libs x64-x86_en-us.msi',
        'Windows SDK for Windows Store Apps Libs-x86_en-us.msi',
        'Windows SDK for Windows Store Apps Tools-x86_en-us.msi',
        'Universal CRT Headers Libraries and Sources-x86_en-us.msi',
        'Windows SDK for Windows Store Apps Headers-x86_en-us.msi',
        'Windows SDK OnecoreUap Headers x86-x86_en-us.msi',
        'Windows SDK for Windows Store Apps Headers OnecoreUap-x86_en-us.msi'
$cabs = New-Object System.Collections.Generic.HashSet[string]
foreach ($m in $msis) {
  if (-not $map.ContainsKey($m)) { throw "Missing SDK file $m" }
  $pl = $map[$m]
  $lines += "::DL|$m|$($pl.url)|$($pl.sha256)"
  # the .msi lists the .cab files it needs
  $f = Join-Path $tmp $m
  Invoke-WebRequest -Uri $pl.url -OutFile $f -UseBasicParsing
  $raw = [IO.File]::ReadAllText($f, [Text.Encoding]::GetEncoding(28591))
  foreach ($x in [regex]::Matches($raw, '[a-fA-F0-9]{32}\.cab')) { [void]$cabs.Add($x.Value) }
}
foreach ($c in ($cabs | Sort-Object)) {
  if ($map.ContainsKey($c)) { $lines += "::DL|$c|$($map[$c].url)|$($map[$c].sha256)" }
}

# official LLVM installer; GitHub publishes the SHA256 of each asset
$rel = Get-Json "https://api.github.com/repos/llvm/llvm-project/releases/tags/llvmorg-$Llvm"
$asset = $rel.assets | Where-Object { $_.name -eq "LLVM-$Llvm-win64.exe" }
if (-not $asset -or $asset.digest -notlike 'sha256:*') { throw "No LLVM $Llvm installer or SHA256 on GitHub" }
$lines += "::DL|llvm.exe|$($asset.browser_download_url)|$($asset.digest.Substring(7))"

$out = foreach ($l in [IO.File]::ReadAllLines($bat)) {
  if ($l.StartsWith('::DL|')) { continue }
  if ($l.StartsWith('set "MSVCVER=')) { "set `"MSVCVER=$vc`""; continue }
  if ($l.StartsWith('set "LLVMVER=')) { "set `"LLVMVER=$Llvm`""; continue }
  if ($l.StartsWith('set "SDKVER=')) { "set `"SDKVER=$Sdk.0`""; continue }
  $l
}
[IO.File]::WriteAllLines($bat, [string[]](@($out) + $lines), [Text.Encoding]::ASCII)
Remove-Item $tmp -Recurse -Force
Write-Host "build_windows.bat updated: $($lines.Count) download links"
