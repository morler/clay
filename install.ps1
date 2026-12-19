param(
    [switch]$AllUsers
)

$ErrorActionPreference = "Stop"

$repository = "sammwyy/clay"
$assetName = "clay-win-x86_64.exe"
$headers = @{ "User-Agent" = "clay-installer" }

if (-not $AllUsers) {
    $choice = Read-Host "Install for the current user or all users? [U/a]"
    $AllUsers = $choice -match "^(a|all)$"
}

$isAdministrator = ([Security.Principal.WindowsPrincipal] [Security.Principal.WindowsIdentity]::GetCurrent()).IsInRole(
    [Security.Principal.WindowsBuiltInRole]::Administrator
)

if ($AllUsers -and -not $isAdministrator) {
    Write-Host "Requesting administrator permission..."
    $scriptPath = $PSCommandPath
    if (-not $scriptPath) {
        throw "For all-user installation, save install.ps1 to a file and run it with -AllUsers."
    }
    $arguments = @(
        "-NoProfile"
        "-ExecutionPolicy"
        "Bypass"
        "-File"
        ('"{0}"' -f $scriptPath)
        "-AllUsers"
    )
    $process = Start-Process powershell.exe -Verb RunAs -ArgumentList $arguments -Wait -PassThru
    exit $process.ExitCode
}

$gh = (Get-Command gh -CommandType Application -ErrorAction SilentlyContinue | Select-Object -First 1).Source
if (-not $gh) {
    throw "GitHub CLI (gh) is required to verify Clay release provenance."
}

$release = Invoke-RestMethod `
    -Uri "https://api.github.com/repos/$repository/releases/latest" `
    -Headers $headers
$version = $release.tag_name
if ($version -cnotmatch '\Av[0-9]+\.[0-9]+\.[0-9]+([-+][A-Za-z0-9.+-]+)?\z') {
    throw "Could not determine the latest Clay release."
}
$downloadUrl = "https://github.com/$repository/releases/download/$version/$assetName"

if ($AllUsers) {
    $installDirectory = Join-Path $env:ProgramFiles "Clay"
    $pathScope = [EnvironmentVariableTarget]::Machine
} else {
    $installDirectory = Join-Path $HOME ".clay\bin"
    $pathScope = [EnvironmentVariableTarget]::User
}

$installPath = Join-Path $installDirectory "clay.exe"
$temporaryDirectory = Join-Path ([IO.Path]::GetTempPath()) ("clay-{0}" -f ([guid]::NewGuid()))
New-Item -ItemType Directory -Path $temporaryDirectory | Out-Null
$temporaryPath = Join-Path $temporaryDirectory $assetName
$bundle = "$temporaryPath.sigstore.json"

try {
    Write-Host "Downloading latest release ($version)..."
    Invoke-WebRequest -UseBasicParsing -Uri $downloadUrl -Headers $headers -OutFile $temporaryPath
    Invoke-WebRequest -UseBasicParsing -Uri "$downloadUrl.sigstore.json" -Headers $headers -OutFile $bundle

    $verifyArgs = @(
        'attestation', 'verify', $temporaryPath, '--bundle', $bundle,
        '--hostname', 'github.com', '--repo', $repository, '--source-ref', "refs/tags/$version",
        '--cert-identity', "https://github.com/$repository/.github/workflows/release.yml@refs/tags/$version",
        '--deny-self-hosted-runners', '--format', 'json'
    )
    $result = & $gh @verifyArgs
    if ($LASTEXITCODE -ne 0) {
        throw "Could not verify Clay release provenance; nothing was installed."
    }

    # A single subject binds the name to the digest verified by gh.
    $verifiedProofs = ConvertFrom-Json -InputObject ($result -join "`n")
    $matchingProof = $verifiedProofs | Where-Object {
        $subjects = $_.verificationResult.statement.subject
        $subjects.Count -eq 1 -and $subjects[0].name -ceq $assetName
    }
    if (-not $matchingProof) {
        throw "The Clay release proof does not match $assetName; nothing was installed."
    }

    New-Item -ItemType Directory -Force -Path $installDirectory | Out-Null
    Move-Item -Force -Path $temporaryPath -Destination $installPath

    $currentPath = [Environment]::GetEnvironmentVariable("Path", $pathScope)
    $pathEntries = @($currentPath -split ";" | Where-Object { $_ -and $_.Trim() })
    if ($pathEntries -notcontains $installDirectory) {
        $newPath = (($pathEntries + $installDirectory) -join ";")
        [Environment]::SetEnvironmentVariable("Path", $newPath, $pathScope)
    }
    if (($env:Path -split ";") -notcontains $installDirectory) {
        $env:Path = "$installDirectory;$env:Path"
    }

    Write-Host "Installed under $installPath"
    Write-Host "PATH updated for this session."
} finally {
    Remove-Item -LiteralPath $temporaryDirectory -Recurse -Force
}
