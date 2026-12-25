<#
.SYNOPSIS
  Pure PowerShell installer for the native C11 holywisp CLI and MCP server on Windows.
  Requires no Node.js or JavaScript runtime.
.EXAMPLE
  irm https://raw.githubusercontent.com/Fracital/holyWisp/master/install.ps1 | iex
#>
param(
  [string]$HomeDir = $(if ($env:HOLYWISP_HOME) { $env:HOLYWISP_HOME } else { Join-Path $HOME ".holywisp" }),
  [string]$BinDir = $(if ($env:HOLYWISP_BIN_DIR) { $env:HOLYWISP_BIN_DIR } else { "" }),
  [string]$Repo = $(if ($env:HOLYWISP_REPO_SLUG) { $env:HOLYWISP_REPO_SLUG } else { "Fracital/holyWisp" }),
  [string]$ReleaseBase = $(if ($env:HOLYWISP_GITHUB_RELEASE_BASE) { $env:HOLYWISP_GITHUB_RELEASE_BASE } else { "https://github.com" }),
  [string]$ReleaseTag = $(if ($env:HOLYWISP_RELEASE_TAG) { $env:HOLYWISP_RELEASE_TAG } else { "latest" }),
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

$Arch = switch ([System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture) {
  "X64"   { "x64" }
  "Arm64" { "arm64" }
  default { throw "Unsupported Windows architecture: $([System.Runtime.InteropServices.RuntimeInformation]::OSArchitecture)" }
}
$Target = "win32-$Arch"

$NativeDir = Join-Path $HomeDir "bin"
$NativeBin = Join-Path $NativeDir "holywisp-bin.exe"
New-Item -ItemType Directory -Force -Path $NativeDir | Out-Null
New-Item -ItemType Directory -Force -Path $BinDir | Out-Null

$TempDir = Join-Path ([System.IO.Path]::GetTempPath()) ("holywisp-install-" + [System.Guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force -Path $TempDir | Out-Null

try {
  $AssetDesc = ""
  $AssetSha = ""
  $StagedBin = Join-Path $TempDir "holywisp-bin.exe"

  if ($Source) {
    $Candidates = @(
      (Join-Path $Source "holywisp.exe"),
      (Join-Path $Source "build\release\holywisp.exe"),
      (Join-Path $Source "build\holywisp.exe")
    )
    $Found = $Candidates | Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $Found) {
      throw "No native binary found in '$Source' (checked holywisp.exe, build\release\holywisp.exe, build\holywisp.exe)"
    }
    Copy-Item -Force $Found $StagedBin
    $AssetSha = (Get-FileHash -Algorithm SHA256 $StagedBin).Hash.ToLowerInvariant()
    $AssetDesc = $Found
  } else {
    $BaseTrim = $ReleaseBase.TrimEnd("/")
    if ($ReleaseTag -eq "latest") {
      $ReleaseUrl = "$BaseTrim/$Repo/releases/latest/download"
    } else {
      $ReleaseUrl = "$BaseTrim/$Repo/releases/download/$ReleaseTag"
    }
    $SumsPath = Join-Path $TempDir "SHA256SUMS"
    Invoke-WebRequest -Uri "$ReleaseUrl/SHA256SUMS" -OutFile $SumsPath -UseBasicParsing

    $AssetName = "holywisp-$Target.zip"
    $ZipPat = "^[0-9a-fA-F]{64}\s+\*?(?:\./)?$([regex]::Escape($AssetName))$"
    $MatchLine = Get-Content $SumsPath | Where-Object { $_ -match $ZipPat } | Select-Object -First 1
    if (-not $MatchLine) {
      throw "No release archive '$AssetName' found in $ReleaseUrl/SHA256SUMS. The native release for $Target is not published yet."
    }
    $Parts = $MatchLine.Trim() -split "\s+"
    $ExpectedSha = $Parts[0].ToLowerInvariant()
    $MatchedName = $Parts[1].TrimStart("*") -replace "^\./", ""
    if ($MatchedName -ne $AssetName -or $MatchedName -match "[/\\]" -or $MatchedName -eq "." -or $MatchedName -eq "..") {
      throw "Unsafe asset name '$MatchedName' in SHA256SUMS"
    }

    $ArchivePath = Join-Path $TempDir $AssetName
    Invoke-WebRequest -Uri "$ReleaseUrl/$AssetName" -OutFile $ArchivePath -UseBasicParsing
    $ActualSha = (Get-FileHash -Algorithm SHA256 $ArchivePath).Hash.ToLowerInvariant()
    if ($ActualSha -ne $ExpectedSha) {
      throw "SHA-256 mismatch for $AssetName (expected $ExpectedSha, got $ActualSha)"
    }

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $Zip = [System.IO.Compression.ZipFile]::OpenRead($ArchivePath)
    try {
      $Canonical = "holywisp-$Target/holywisp.exe"
      $BestEntry = $null
      $BestRank = 4
      foreach ($EntryObj in $Zip.Entries) {
        $Raw = $EntryObj.FullName
        if (-not $Raw -or $Raw.EndsWith("/") -or $Raw.EndsWith("\")) { continue }
        $Norm = ($Raw -replace "\\", "/") -replace "^(\./)+", ""
        if (-not $Norm -or $Norm.StartsWith("/") -or $Norm -match "^[a-zA-Z]:" -or $Norm -match "(^|/)\.\.(/|$)") { continue }
        $Leaf = ($Norm -split "/")[-1]
        if ($Leaf -ne "holywisp.exe") { continue }
        $Rank = if ($Norm -eq $Canonical) { 1 } elseif ($Norm -eq "holywisp.exe") { 2 } else { 3 }
        if ($Rank -lt $BestRank) {
          $BestRank = $Rank
          $BestEntry = $EntryObj
          if ($BestRank -eq 1) { break }
        }
      }
      if (-not $BestEntry) {
        $Sample = ($Zip.Entries | Select-Object -First 10 -ExpandProperty FullName) -join ", "
        throw "Archive $AssetName contains no valid 'holywisp.exe' binary (entries: $Sample)"
      }
      [System.IO.Compression.ZipFileExtensions]::ExtractToFile($BestEntry, $StagedBin, $true)
      $AssetSha = $ExpectedSha
      $AssetDesc = "$AssetName ($($BestEntry.FullName))"
    } finally {
      $Zip.Dispose()
    }
  }

  Move-Item -Force $StagedBin $NativeBin

  function Write-Shims([string]$Name, [string]$ExtraArg) {
    $CmdPath = Join-Path $BinDir "$Name.cmd"
    $Ps1Path = Join-Path $BinDir "$Name.ps1"
    $ArgPrefix = if ($ExtraArg) { "$ExtraArg " } else { "" }
    $CmdContent = @(
      "@echo off",
      "setlocal",
      "if not defined HOLYWISP_HOME set `"HOLYWISP_HOME=$HomeDir`"",
      "if not defined HOLYWISP_BIN_DIR set `"HOLYWISP_BIN_DIR=$BinDir`"",
      "`"$NativeBin`" ${ArgPrefix}%*",
      "exit /b %ERRORLEVEL%",
      ""
    ) -join "`r`n"
    $HomeEsc = $HomeDir.Replace("'", "''")
    $BinEsc = $BinDir.Replace("'", "''")
    $NatEsc = $NativeBin.Replace("'", "''")
    $Ps1Call = if ($ExtraArg) { "& '$NatEsc' '$ExtraArg' @args" } else { "& '$NatEsc' @args" }
    $Ps1Content = @(
      "if (-not `$env:HOLYWISP_HOME) { `$env:HOLYWISP_HOME = '$HomeEsc' }",
      "if (-not `$env:HOLYWISP_BIN_DIR) { `$env:HOLYWISP_BIN_DIR = '$BinEsc' }",
      $Ps1Call,
      "exit `$LASTEXITCODE",
      ""
    ) -join "`r`n"
    Set-Content -Path $CmdPath -Value $CmdContent -Encoding Ascii -NoNewline
    Set-Content -Path $Ps1Path -Value $Ps1Content -Encoding Utf8 -NoNewline
  }

  Write-Shims -Name "holywisp" -ExtraArg ""
  Write-Shims -Name "holywisp-mcp" -ExtraArg "mcp"

  $InstalledVer = (& $NativeBin --version 2>$null)
  if (-not $InstalledVer) { $InstalledVer = "unknown" }

  $State = @{
    repo = $Repo
    releaseTag = $ReleaseTag
    target = $Target
    version = "$InstalledVer"
    binaryAsset = $AssetDesc
    binarySha256 = $AssetSha
    binaryPath = $NativeBin
  } | ConvertTo-Json -Depth 4
  Set-Content -Path (Join-Path $HomeDir "version.json") -Value $State -Encoding Utf8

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

  Write-Output "Installed $InstalledVer ($Target)"
  Write-Output "  Home:   $HomeDir"
  Write-Output "  Bin:    $BinDir"
  Write-Output "  Shims:  holywisp, holywisp-mcp"
  Write-Output "  Native: $NativeBin ($AssetDesc)"
} finally {
  if (Test-Path $TempDir) {
    Remove-Item -Recurse -Force $TempDir -ErrorAction SilentlyContinue
  }
}
