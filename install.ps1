# Installs the Versus mod for HITMAN World of Assassination on Windows.
# Run it again at any time to update. Options (all optional):
#   -GameDir "D:\Games\HITMAN 3"   if the game is not found by itself
#   -SkipNetwork                   do not offer to set up Tailscale
param([string]$GameDir = $env:HATMEN_GAMEDIR, [switch]$SkipNetwork)

& { # keeps these settings out of the caller's window
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue' # the progress bar makes downloads very slow in Windows PowerShell
[Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

$Repo = 'xerneas3318/hatmen'
$GameVersion = '3.300.1'
$SdkVersion = '4.2.1'
$SdkUrl = "https://github.com/OrfeasZ/ZHMModSDK/releases/download/v$SdkVersion/ZHMModSDK-Release.zip"
$SdkSha256 = '3837c5e241532276173b2beff1e13cfa77e473b11afbe70bb826fcb442a6358c'
$Server = '100.64.0.21'
$LoginServer = 'https://headscale.dream-canvas.ai'

function Step($Text) { Write-Host "==> $Text" -ForegroundColor Cyan }

# The folder with HITMAN3.exe, given the game's folder or Retail itself.
function Get-Retail($Dir) {
    if (-not $Dir) { return $null }
    foreach ($d in @($Dir, (Join-Path $Dir 'Retail'))) {
        if (Test-Path -LiteralPath (Join-Path $d 'HITMAN3.exe')) { return $d }
    }
    return $null
}

function Find-Game {
    $steam = (Get-ItemProperty 'HKCU:\Software\Valve\Steam' -ErrorAction SilentlyContinue).SteamPath
    if ($steam) {
        $libraries = @($steam)
        $vdf = Join-Path $steam 'steamapps\libraryfolders.vdf'
        if (Test-Path -LiteralPath $vdf) {
            foreach ($m in [regex]::Matches((Get-Content -LiteralPath $vdf -Raw), '"path"\s+"([^"]+)"')) {
                $libraries += $m.Groups[1].Value.Replace('\\', '\')
            }
        }
        foreach ($l in $libraries) {
            $r = Get-Retail (Join-Path $l 'steamapps\common\HITMAN 3')
            if ($r) { return $r }
        }
    }
    $epic = Join-Path $env:ProgramData 'Epic\EpicGamesLauncher\Data\Manifests'
    foreach ($item in @(Get-ChildItem -Path $epic -Filter '*.item' -ErrorAction SilentlyContinue)) {
        $r = Get-Retail ((Get-Content -LiteralPath $item.FullName -Raw | ConvertFrom-Json).InstallLocation)
        if ($r) { return $r }
    }
    return $null
}

function Find-Tool($Name, $Path) {
    $c = Get-Command $Name -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    if (Test-Path -LiteralPath $Path) { return $Path }
    return $null
}

function Install-Versus {
    Step 'Looking for HITMAN'
    $retail = if ($GameDir) { Get-Retail $GameDir } else { Find-Game }
    if (-not $retail -and -not $GameDir) {
        $retail = Get-Retail ((Read-Host 'Not found. Paste the folder of the game (the one with Retail in it)').Trim('" '))
    }
    if (-not $retail) { throw 'HITMAN3.exe is not in that folder. Is the game installed?' }
    Write-Host "    $retail"

    $version = (Get-Item -LiteralPath (Join-Path $retail 'HITMAN3.exe')).VersionInfo.FileVersion
    if ("$version" -notlike "$GameVersion*") {
        Write-Warning "Your game is version '$version', but the mod is made for $GameVersion. It may not work."
    }
    if (Get-Process -Name 'HITMAN3' -ErrorAction SilentlyContinue) { throw 'HITMAN is running. Close it and run this again.' }

    $temp = Join-Path ([IO.Path]::GetTempPath()) ('hatmen-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $temp | Out-Null
    try {
        # Everything is downloaded and checked before the game's folder is touched.
        Step "Downloading the mod loader (ZHMModSDK $SdkVersion, 51 MB)"
        $sdk = Join-Path $temp 'sdk.zip'
        Invoke-WebRequest -Uri $SdkUrl -OutFile $sdk -UseBasicParsing
        if ((Get-FileHash -LiteralPath $sdk -Algorithm SHA256).Hash -ne $SdkSha256) { throw 'The mod loader download is damaged. Try again.' }

        Step 'Getting Versus'
        $local = if ($PSScriptRoot) { Join-Path $PSScriptRoot 'mods' } else { $null }
        if ($local -and (Test-Path -LiteralPath (Join-Path $local 'Versus.dll'))) {
            $mod = $local # next to this script: the zip was used
        }
        else {
            $gh = Find-Tool 'gh' (Join-Path $env:ProgramFiles 'GitHub CLI\gh.exe')
            if (-not $gh) { throw 'GitHub CLI is missing. Use the command from the README, or the zip.' }
            & $gh release download --repo $Repo --pattern 'hatmen.zip' --dir $temp
            if ($LASTEXITCODE -ne 0) { throw "Could not download the mod. Were you invited to github.com/$Repo, and did you accept?" }
            Expand-Archive -LiteralPath (Join-Path $temp 'hatmen.zip') -DestinationPath (Join-Path $temp 'hatmen')
            $mod = Join-Path $temp 'hatmen\mods'
        }

        Step 'Installing'
        Expand-Archive -LiteralPath $sdk -DestinationPath $retail -Force
        $mods = Join-Path $retail 'mods'
        Copy-Item -LiteralPath (Join-Path $mod 'Versus.dll') -Destination $mods -Force
        if (-not (Test-Path -LiteralPath (Join-Path $mods 'versus.ini'))) { # keep settings when updating
            Copy-Item -LiteralPath (Join-Path $mod 'versus.ini') -Destination $mods
        }
        $ini = Join-Path $retail 'mods.ini'
        $enabled = (Test-Path -LiteralPath $ini) -and (Select-String -LiteralPath $ini -Pattern '^\s*\[versus\]' -Quiet)
        if (-not $enabled) { Add-Content -LiteralPath $ini -Value "`r`n[versus]" -Encoding Ascii }
    }
    finally { Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue }
}

# Tailscale is how players reach the shared match server. Not needed to host or to join someone at home.
function Join-Network {
    $ErrorActionPreference = 'Continue' # Windows PowerShell treats any message from a program as an error otherwise
    $exe = Join-Path $env:ProgramFiles 'Tailscale\tailscale.exe'
    $ts = Find-Tool 'tailscale' $exe
    if ($ts) {
        & $ts ip -4 $Server 2>$null | Out-Null
        if ($LASTEXITCODE -eq 0) { Write-Host '    Already on the match server''s network.'; return }
    }
    Write-Host ''
    Write-Host "The shared match server is on a private Tailscale network ($LoginServer)."
    if ($ts) { Write-Host 'You already have Tailscale: saying yes switches it to this network.' }
    if ((Read-Host 'Set that up now? The owner has to approve you. (y/N)') -notmatch '^\s*y') { return }
    if (-not $ts) {
        winget install -e --id Tailscale.Tailscale --accept-source-agreements --accept-package-agreements
        $ts = Find-Tool 'tailscale' $exe
        if (-not $ts) { throw 'Tailscale did not install. Get it from https://tailscale.com/download and run this again.' }
    }
    Write-Host 'Send the link or code that appears next to the owner, and wait here.'
    & $ts login --login-server $LoginServer
    if ($LASTEXITCODE -ne 0) { Write-Warning 'Joining the network did not finish. Run this again to retry.' }
}

Install-Versus
if (-not $SkipNetwork -and -not $env:HATMEN_NO_NETWORK) { Join-Network }
Write-Host ''
Write-Host 'Done. Start HITMAN and press F5.' -ForegroundColor Green
}
