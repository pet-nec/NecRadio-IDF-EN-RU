# Publishes bin\NecRadio-update.bin as a new GitHub release ("latest"), so radios set to
#   https://github.com/<user>/<repo>/releases/latest/download/NecRadio-update.bin
# find it and offer the update on their web page.
#
# First run asks for the repository (user/repo, must be public) and a GitHub token
# (fine-grained, access to that repository only, permission "Contents: Read and write").
# The repository name is kept next to this script in github_repo.txt, the token in
# %USERPROFILE%\.necradio_github_token (outside the project, so it is never committed).
param(
    [string]$File = '',
    [string]$Notes = ''
)
$ErrorActionPreference = 'Stop'
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12

$root = Split-Path -Parent (Split-Path -Parent $PSScriptRoot)
if (-not $File) { $File = Join-Path $root 'bin\NecRadio-update.bin' }
$repoFile = Join-Path $PSScriptRoot 'github_repo.txt'
$tokenFile = Join-Path $env:USERPROFILE '.necradio_github_token'

if (-not (Test-Path -LiteralPath $File)) {
    Write-Host "Нет файла $File" -ForegroundColor Red
    Write-Host 'Сначала соберите прошивку и сделайте файл для веб-обновления (flash.ps1).' -ForegroundColor Yellow
    exit 1
}

if (Test-Path -LiteralPath $repoFile) {
    $repo = (Get-Content -LiteralPath $repoFile -Raw).Trim()
} else {
    $repo = (Read-Host 'Репозиторий GitHub (вида user/repo)').Trim()
    if ($repo -notmatch '^[\w.-]+/[\w.-]+$') { Write-Host 'Неверный формат.' -ForegroundColor Red; exit 1 }
    Set-Content -LiteralPath $repoFile -Value $repo -Encoding ascii
}
if (Test-Path -LiteralPath $tokenFile) {
    $token = (Get-Content -LiteralPath $tokenFile -Raw).Trim()
} else {
    $sec = Read-Host 'GitHub token (Contents: Read and write)' -AsSecureString
    $token = [Runtime.InteropServices.Marshal]::PtrToStringAuto(
        [Runtime.InteropServices.Marshal]::SecureStringToBSTR($sec)).Trim()
    if (-not $token) { exit 1 }
    Set-Content -LiteralPath $tokenFile -Value $token -Encoding ascii
}

$hdr = @{
    Authorization          = "Bearer $token"
    Accept                 = 'application/vnd.github+json'
    'X-GitHub-Api-Version' = '2022-11-28'
    'User-Agent'           = 'NecRadio-publisher'
}

$item = Get-Item -LiteralPath $File
$stamp = $item.LastWriteTime.ToString('yyyyMMdd-HHmm')
$tag = "fw-$stamp"
if (-not $Notes) { $Notes = "NecRadio firmware, build $($item.LastWriteTime.ToString('yyyy-MM-dd HH:mm'))" }

Write-Host "Репозиторий: $repo"
Write-Host "Файл:        $File ($([math]::Round($item.Length / 1KB)) KB)"
Write-Host "Релиз:       $tag"

try {
    $body = @{ tag_name = $tag; name = $tag; body = $Notes; draft = $false; prerelease = $false; make_latest = 'true' } |
        ConvertTo-Json
    $rel = Invoke-RestMethod -Method Post -Uri "https://api.github.com/repos/$repo/releases" -Headers $hdr `
        -Body ([Text.Encoding]::UTF8.GetBytes($body)) -ContentType 'application/json; charset=utf-8'
} catch {
    $msg = $_.ErrorDetails.Message
    if ($msg -match 'already_exists') {
        Write-Host "Релиз $tag уже есть (этот файл уже опубликован)." -ForegroundColor Yellow
        exit 0
    }
    Write-Host "Не удалось создать релиз: $($_.Exception.Message) $msg" -ForegroundColor Red
    if ($_.Exception.Message -match '401|403') { Write-Host "Проверьте токен в $tokenFile" -ForegroundColor Yellow }
    if ($_.Exception.Message -match '404') { Write-Host "Проверьте имя репозитория в $repoFile" -ForegroundColor Yellow }
    exit 1
}

# The image holds both voices. The -en copy is for English radios on 2.8.7 and older,
# which still request NecRadio-update-en.bin.
try {
    foreach ($assetName in @('NecRadio-update.bin', 'NecRadio-update-en.bin')) {
        $up = "https://uploads.github.com/repos/$repo/releases/$($rel.id)/assets?name=$assetName"
        Invoke-RestMethod -Method Post -Uri $up -Headers $hdr -InFile $File -ContentType 'application/octet-stream' | Out-Null
    }
} catch {
    Write-Host "Релиз создан, но файл не загрузился: $($_.Exception.Message) $($_.ErrorDetails.Message)" -ForegroundColor Red
    Write-Host "Удаляю пустой релиз $tag..."
    try { Invoke-RestMethod -Method Delete -Uri "https://api.github.com/repos/$repo/releases/$($rel.id)" -Headers $hdr | Out-Null } catch {}
    exit 1
}

Write-Host ''
Write-Host 'Опубликовано.' -ForegroundColor Green
Write-Host 'Адрес для веб-страницы радио (Settings -> Обновление по сети / из интернета):' -ForegroundColor Green
Write-Host "  https://github.com/$repo/releases/latest/download/NecRadio-update.bin"
