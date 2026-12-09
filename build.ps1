# NecRadio: сборка прошивки без прошивки платы.
# Работает из любой папки и с любого диска: путь к проекту берётся из места, где лежит скрипт.
# Запуск:  powershell -NoProfile -ExecutionPolicy Bypass -File build.ps1 [-Clean] [-Log путь]
# Плата берётся из components\board\include\board_select.h (его выставляет flash.ps1).
param(
    [switch]$Clean,                 # удалить build перед сборкой
    [string]$Log = ''               # куда писать лог (по умолчанию build\build.log)
)
$ErrorActionPreference = 'Continue'
$Root = $PSScriptRoot
Set-Location -LiteralPath $Root

if ($Root -match '[^\x00-\x7F]| ') {
    Write-Host 'Путь к проекту с кириллицей, пробелом или спецсимволом. ESP-IDF так не собирает.' -ForegroundColor Red
    Write-Host ("Сейчас: {0}" -f $Root) -ForegroundColor Yellow
    Write-Host 'Перенеси папку, например в C:\NecRadio-IDF (только латиница). Папку build не копируй.' -ForegroundColor Yellow
    exit 1
}

# --- ESP-IDF 5.5.x: ищем установку, никаких жёстко прописанных путей к проекту ---
if (-not $env:IDF_TOOLS_PATH) {
    foreach ($t in @('C:\Espressif\tools', (Join-Path $env:USERPROFILE '.espressif'))) {
        if (Test-Path -LiteralPath $t) { $env:IDF_TOOLS_PATH = $t; break }
    }
}

function Resolve-IdfPath {
    $cands = @(
        $env:IDF_PATH
        (Join-Path $env:USERPROFILE 'esp\v5.5.6\esp-idf')
        'C:\Espressif\frameworks\esp-idf-v5.5.6'
        'C:\Espressif\frameworks\esp-idf-v5.5'
    )
    foreach ($base in @((Join-Path $env:USERPROFILE 'esp'), 'C:\Espressif\frameworks', 'C:\esp')) {
        if (Test-Path -LiteralPath $base) {
            $cands += Get-ChildItem -LiteralPath $base -Directory -ErrorAction SilentlyContinue |
                Where-Object { $_.Name -like '*5.5*' } | Sort-Object Name -Descending |
                ForEach-Object { $_.FullName; (Join-Path $_.FullName 'esp-idf') }
        }
    }
    foreach ($p in $cands) {
        if ($p -and (Test-Path -LiteralPath (Join-Path $p 'export.ps1'))) { return $p }
    }
    return $null
}

# Установщик EIM кладёт профиль окружения в папку tools: он самый надёжный, если есть.
$profileScript = $null
foreach ($dir in @($env:IDF_TOOLS_PATH, 'C:\Espressif\tools')) {
    if ($dir -and (Test-Path -LiteralPath $dir)) {
        $profileScript = Get-ChildItem -LiteralPath $dir -Filter 'Microsoft.v5.5*.PowerShell_profile.ps1' -ErrorAction SilentlyContinue |
            Sort-Object Name -Descending | Select-Object -First 1
        if ($profileScript) { break }
    }
}
if ($profileScript) {
    . $profileScript.FullName *> $null
}
if (-not (Get-Command idf.py -ErrorAction SilentlyContinue)) {
    $IdfPath = Resolve-IdfPath
    if (-not $IdfPath) {
        Write-Host 'ESP-IDF 5.5 не найден. Поставь Espressif Installer (ESP-IDF v5.5.6, chip ESP32-S3) или задай IDF_PATH.' -ForegroundColor Red
        exit 1
    }
    $env:IDF_PATH = $IdfPath
    . (Join-Path $IdfPath 'export.ps1') *> $null
}
if (-not (Get-Command idf.py -ErrorAction SilentlyContinue)) {
    Write-Host 'Окружение ESP-IDF не поднялось (idf.py не найден). Запусти Прошить.bat — он умеет доустанавливать Python IDF.' -ForegroundColor Red
    exit 1
}
Write-Host ("IDF: {0}" -f $env:IDF_PATH) -ForegroundColor DarkGray

# --- папка build от другой копии проекта (другой диск/папка) или другой IDF: удалить ---
$build = Join-Path $Root 'build'
$stale = $false
$cache = Join-Path $build 'CMakeCache.txt'
if (Test-Path -LiteralPath $cache) {
    $txt = [IO.File]::ReadAllText($cache)
    $here = $Root.Replace('\', '/').TrimEnd('/')
    if ($txt -match '(?m)^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$') {
        $got = $Matches[1].Trim().Replace('\', '/').TrimEnd('/')
        if ($got -and [string]::Compare($got, $here, $true) -ne 0) { $stale = $true }
    }
    if ($env:IDF_PATH -and $txt -match '(?m)^IDF_PATH[^=]*=(.*)$') {
        $got = $Matches[1].Trim().Replace('\', '/').TrimEnd('/')
        $idf = $env:IDF_PATH.Replace('\', '/').TrimEnd('/')
        if ($got -and [string]::Compare($got, $idf, $true) -ne 0) { $stale = $true }
    }
}
if (($Clean -or $stale) -and (Test-Path -LiteralPath $build)) {
    Write-Host 'Удаляю папку build (чистая сборка / кэш от другой копии проекта)...' -ForegroundColor Yellow
    Remove-Item -LiteralPath $build -Recurse -Force -ErrorAction SilentlyContinue
    if (Test-Path -LiteralPath $build) {
        Write-Host 'Не смог удалить build. Закрой программы, которые держат файлы в этой папке, и удали build вручную.' -ForegroundColor Red
        exit 1
    }
}

# --- сборка ---
if (-not $Log) {
    $Log = Join-Path $build 'build.log'
}
$logDir = Split-Path -Parent $Log
if ($logDir -and -not (Test-Path -LiteralPath $logDir)) {
    New-Item -ItemType Directory -Force -Path $logDir | Out-Null
}
idf.py build 2>&1 | ForEach-Object { "$_" } | Tee-Object -Variable buildOut
$code = $LASTEXITCODE
$buildOut | Out-File -Encoding utf8 -FilePath $Log
if ($code -eq 0) {
    Write-Host ("Готово: {0}" -f (Join-Path $build 'NecRadio.bin')) -ForegroundColor Green
} else {
    Write-Host ("Сборка не удалась (код {0}). Лог: {1}" -f $code, $Log) -ForegroundColor Red
}
"EXIT $code"
exit $code
