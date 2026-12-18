<#
.SYNOPSIS
  Windows installer for holywisp CLI & MCP server (PowerShell 5.1+ / 7+).
.EXAMPLE
  irm https://raw.githubusercontent.com/Fracital/holyWisp/master/install.ps1 | iex
#>
param(
  [string]$HomeDir = $(if ($env:HOLYWISP_HOME) { $env:HOLYWISP_HOME } else { Join-Path $HOME ".holywisp" }),
  [string]$BinDir = $(if ($env:HOLYWISP_BIN_DIR) { $env:HOLYWISP_BIN_DIR } else { "" }),
  [string]$Repo = $(if ($env:HOLYWISP_REPO_SLUG) { $env:HOLYWISP_REPO_SLUG } else { "Fracital/holyWisp" }),
  [string]$Branch = $(if ($env:HOLYWISP_BRANCH) { $env:HOLYWISP_BRANCH } else { "master" }),
  [string]$Source = "",
  [switch]$NoPath
)

$ErrorActionPreference = "Stop"

if (-not $BinDir) {
  $BinDir = Join-Path $HomeDir "bin"
}
if ($env:HOLYWISP_NO_MODIFY_PATH -eq "1") {
  $NoPath = $true
}

function Find-NodeBinary {
  if ($env:HOLYWISP_NODE_BIN -and (Test-Path $env:HOLYWISP_NODE_BIN)) {
    return $env:HOLYWISP_NODE_BIN
  }
  $cmd = Get-Command node -ErrorAction SilentlyContinue
  if ($cmd) {
    $ver = (& $cmd.Source -p "parseInt(process.versions.node.split('.')[0], 10)" 2>$null)
    if ([int]$ver -ge 20) {
      return $cmd.Source
    }
  }
  throw "Node.js >= 20 is required. Install it via 'winget install OpenJS.NodeJS.LTS' and re-run."
}

$NodeBin = Find-NodeBinary
$RawBase = if ($env:HOLYWISP_GITHUB_RAW) { $env:HOLYWISP_GITHUB_RAW.TrimEnd("/") } else { "https://raw.githubusercontent.com" }

$TempInstaller = $null
try {
  if ($Source -and (Test-Path (Join-Path $Source "install.mjs"))) {
    $InstallerScript = Join-Path $Source "install.mjs"
  } else {
    $TempInstaller = Join-Path ([System.IO.Path]::GetTempPath()) ("holywisp-install-" + [System.Guid]::NewGuid().ToString("N") + ".mjs")
    $InstallUrl = "$RawBase/$Repo/$Branch/install.mjs"
    Invoke-WebRequest -Uri $InstallUrl -OutFile $TempInstaller -UseBasicParsing
    $InstallerScript = $TempInstaller
  }

  $nodeArgs = @($InstallerScript, "--home", $HomeDir, "--bin-dir", $BinDir, "--repo", $Repo, "--branch", $Branch)
  if ($Source) {
    $nodeArgs += @("--source", $Source)
  }
  if ($NoPath) {
    $nodeArgs += "--no-path"
  }

  $env:HOLYWISP_NODE_BIN = $NodeBin
  & $NodeBin @nodeArgs
  if ($LASTEXITCODE -ne 0) {
    exit $LASTEXITCODE
  }

  if (-not $NoPath) {
    $resolvedBin = [System.IO.Path]::GetFullPath($BinDir)
    $userPath = [Environment]::GetEnvironmentVariable("Path", "User")
    $parts = @()
    if ($userPath) {
      $parts = $userPath -split ";" | Where-Object { $_ -and $_.Trim() -ne "" }
    }
    $alreadyInUserPath = $parts | Where-Object { [System.IO.Path]::GetFullPath($_).TrimEnd("\") -ieq $resolvedBin.TrimEnd("\") }
    if (-not $alreadyInUserPath) {
      $newUserPath = if ($parts.Count -gt 0) { ($parts + $resolvedBin) -join ";" } else { $resolvedBin }
      [Environment]::SetEnvironmentVariable("Path", $newUserPath, "User")
      Write-Output "Added $resolvedBin to User PATH."
    }
    if (-not (($env:Path -split ";") | Where-Object { $_.Trim() -and ([System.IO.Path]::GetFullPath($_).TrimEnd("\") -ieq $resolvedBin.TrimEnd("\")) })) {
      $env:Path = "$resolvedBin;$env:Path"
    }
  }
} finally {
  if ($TempInstaller -and (Test-Path $TempInstaller)) {
    Remove-Item -Force $TempInstaller -ErrorAction SilentlyContinue
  }
}
