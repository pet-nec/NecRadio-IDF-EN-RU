# Релиз NecRadio. Запускается из release.bat.
# Весь порядок здесь, а не в .bat: cmd с chcp 65001 читает строки .bat с русским
# текстом со сдвигом и выполняет их обрывки (вопрос о номере версии пропадал).
# Порядок: номер версии -> проверка -> публикация правок (publish.bat) -> номер в
# исходники -> push main -> тег. По тегу GitHub Actions сам собирает релиз.
# Токен GitHub этот файл не читает.
# Continue: каждый шаг проверяет код возврата сам. Со Stop PowerShell 5.1 считает
# исключением любой вывод git в stderr (например, прогресс git push).
$ErrorActionPreference = 'Continue'
$root = Split-Path -Parent $PSScriptRoot
$helper = Join-Path $PSScriptRoot 'publish_version.ps1'
Set-Location -LiteralPath $root

function Stop-Release([string]$text) {
    Write-Host ''
    Write-Host $text -ForegroundColor Red
    exit 1
}

function Temp-Dir {
    foreach ($name in @('TEMP', 'TMP', 'TMPDIR')) {
        $v = [Environment]::GetEnvironmentVariable($name)
        if (-not [string]::IsNullOrWhiteSpace($v)) { return $v }
    }
    return [IO.Path]::GetTempPath().TrimEnd('\', '/')
}

# publish_version.ps1 в отдельном процессе, как раньше из .bat; режим в NECRADIO_DO
function Invoke-Helper([string]$mode) {
    $env:NECRADIO_DO = $mode
    & powershell -NoProfile -ExecutionPolicy Bypass -File $helper | Out-Host
    return $LASTEXITCODE
}

function Read-TempLine([string]$name) {
    $path = Join-Path (Temp-Dir) $name
    if (-not (Test-Path -LiteralPath $path)) { return '' }
    return ([IO.File]::ReadAllText($path)).Trim()
}

# git с выводом на экран; функция возвращает только код возврата
function Invoke-Git {
    & git @args | Out-Host
    return $LASTEXITCODE
}

# Окно поверх всех окон, номер уже вписан и выделен: можно сразу набрать свой.
# Возвращает введённый текст, $null — «Отмена» или окно закрыто.
# Без рабочего стола (или NECRADIO_NO_GUI=1) — вопрос в консоли.
function Ask-Version([string]$proposed) {
    if ($env:NECRADIO_NO_GUI -ne '1' -and [Environment]::UserInteractive) {
        try {
            Add-Type -AssemblyName System.Windows.Forms, System.Drawing
            $f = New-Object Windows.Forms.Form
            $f.Text = 'NecRadio: номер версии'
            $f.StartPosition = 'CenterScreen'
            $f.TopMost = $true
            $f.FormBorderStyle = 'FixedDialog'
            $f.MaximizeBox = $false
            $f.MinimizeBox = $false
            $f.ClientSize = New-Object Drawing.Size 380, 150
            $f.Font = New-Object Drawing.Font 'Segoe UI', 10
            $l = New-Object Windows.Forms.Label
            $l.Text = "Предлагаю номер $proposed.`nНапишите свой (например 2.8.1) или оставьте этот."
            $l.Location = New-Object Drawing.Point 12, 12
            $l.Size = New-Object Drawing.Size 356, 44
            $f.Controls.Add($l)
            $t = New-Object Windows.Forms.TextBox
            $t.Text = $proposed
            $t.Location = New-Object Drawing.Point 12, 62
            $t.Size = New-Object Drawing.Size 356, 26
            $f.Controls.Add($t)
            $ok = New-Object Windows.Forms.Button
            $ok.Text = 'OK'
            $ok.DialogResult = 'OK'
            $ok.Location = New-Object Drawing.Point 186, 106
            $ok.Size = New-Object Drawing.Size 88, 32
            $f.Controls.Add($ok)
            $no = New-Object Windows.Forms.Button
            $no.Text = 'Отмена'
            $no.DialogResult = 'Cancel'
            $no.Location = New-Object Drawing.Point 280, 106
            $no.Size = New-Object Drawing.Size 88, 32
            $f.Controls.Add($no)
            $f.AcceptButton = $ok
            $f.CancelButton = $no
            $f.Add_Shown({ $f.Activate(); $t.Focus(); $t.SelectAll() })
            Write-Host ''
            Write-Host 'Открыто окно «NecRadio: номер версии» — впишите номер и нажмите OK.' -ForegroundColor Yellow
            $r = $f.ShowDialog()
            $text = $t.Text
            $f.Dispose()
            if ($r -ne [Windows.Forms.DialogResult]::OK) { return $null }
            return $text
        } catch {
            Write-Host 'Окно не открылось, спрашиваю здесь.'
        }
    }
    Write-Host ''
    Write-Host "Предлагаю номер $proposed." -ForegroundColor Yellow
    Write-Host 'Напишите свой номер (например 2.8.1) и нажмите Enter.' -ForegroundColor Yellow
    Write-Host "Чтобы взять $proposed, просто нажмите Enter." -ForegroundColor Yellow
    $typed = Read-Host 'Номер версии'
    if ($null -eq $typed) { return '' }
    return $typed
}

# 1. Git установлен и это репозиторий на ветке main.
if (-not (Get-Command git -ErrorAction SilentlyContinue)) {
    Stop-Release 'Git не найден. Установите Git для Windows и откройте этот файл снова.'
}
& git rev-parse --is-inside-work-tree *> $null
if ($LASTEXITCODE -ne 0) {
    Stop-Release 'Это не репозиторий Git. release.bat должен лежать в корне NecRadio-IDF-EN-RU.'
}
& git remote get-url origin *> $null
if ($LASTEXITCODE -ne 0) {
    Stop-Release 'Нет удалённого репозитория origin. Публиковать некуда.'
}
$branch = (& git branch --show-current | Out-String).Trim()
if ($branch -ne 'main') {
    Stop-Release 'Сейчас ветка не main. Релиз ставится только на main. Перейдите: git checkout main'
}

# 2. Сначала номер версии: последний тег сам подсказывает следующий. Enter его принимает.
Write-Host ''
Write-Host 'Узнаю у GitHub последнюю версию...'
if ((Invoke-Helper 'next') -ne 0) {
    Stop-Release 'Не удалось подобрать следующий номер версии.'
}
$proposed = Read-TempLine 'necradio-next.txt'
if (-not $proposed) {
    Stop-Release 'Не удалось прочитать предложенный номер.'
}
$typed = Ask-Version $proposed
if ($null -eq $typed) {
    Stop-Release 'Релиз отменён: номер версии не выбран. Ничего не отправлено.'
}
$typed = $typed.Trim()
$rel = if ($typed) { $typed } else { $proposed }
Write-Host "Выбран номер: $rel"

# 3. Проверить номер и что такого тега ещё нет.
$env:REL = $rel
if ((Invoke-Helper 'validate') -ne 0) {
    Stop-Release 'Номер версии не подходит. Нужно как 2.2 или 2.2.0, без букв.'
}
$ver = Read-TempLine 'necradio-ver.txt'
if (-not $ver) {
    Stop-Release 'Номер версии пустой.'
}
$tag = "v$ver"
if ((Invoke-Git show-ref --verify --quiet "refs/tags/$tag") -eq 0) {
    Stop-Release "Тег $tag уже есть на этом компьютере. Возьмите другой номер."
}
# Код 2 от ls-remote значит «такого тега нет». 0 — тег уже есть на GitHub.
& git ls-remote --exit-code --tags origin "refs/tags/$tag" *> $null
$rc = $LASTEXITCODE
if ($rc -eq 0) {
    Stop-Release "Тег $tag уже есть на GitHub. Возьмите другой номер."
}
if ($rc -ne 2) {
    Stop-Release 'Не удалось проверить теги на GitHub. Проверьте интернет.'
}
Write-Host ''
Write-Host "Версия $ver принята, тег будет $tag." -ForegroundColor Green

# 4. Если есть несохранённые правки — обычная публикация, без лишней паузы.
$dirty = (& git status --porcelain=v1 -uall | Out-String).Trim()
if ($LASTEXITCODE -ne 0) {
    Stop-Release 'Не удалось прочитать git status.'
}
if ($dirty) {
    Write-Host ''
    Write-Host 'Сначала публикую несохранённые правки...'
    & cmd /c "`"$(Join-Path $root 'publish.bat')`" nopause"
    if ($LASTEXITCODE -ne 0) {
        Stop-Release 'Публикация правок не прошла, релиз не поставлен.'
    }
}

# 5. Записать номер в исходники, отправить main и поставить тег.
#    По тегу v2.2 GitHub Actions сам соберёт релиз.
$env:NECRADIO_VER = $ver
if ((Invoke-Helper 'bump') -ne 0) {
    Stop-Release 'Не удалось записать номер версии в исходники.'
}
& git add -- CMakeLists.txt components/app/include/app_features.h
& git diff --cached --quiet
if ($LASTEXITCODE -ne 0) {
    & git commit -F (Join-Path (Temp-Dir) 'necradio-commit.txt')
    if ($LASTEXITCODE -ne 0) {
        Stop-Release 'Коммит с номером версии не создался.'
    }
}
Write-Host 'Отправляю main на GitHub...'
if ((Invoke-Git push origin main) -ne 0) {
    Stop-Release 'Номер версии записан, но main не отправился.'
}
if ((Invoke-Git tag $tag) -ne 0) {
    Stop-Release "Не удалось создать тег $tag."
}
Write-Host "Отправляю тег $tag — по нему GitHub соберёт релиз..."
if ((Invoke-Git push origin $tag) -ne 0) {
    Stop-Release "Тег $tag создан на компьютере, но не отправился. Повторите: git push origin $tag"
}

Write-Host ''
Write-Host 'Сборка:  https://github.com/pet-nec/NecRadio-IDF-EN-RU/actions'
Write-Host 'Страница: https://pet-nec.github.io/NecRadio-IDF-EN-RU/'
Write-Host "Релиз:   https://github.com/pet-nec/NecRadio-IDF-EN-RU/releases/tag/$tag"
Write-Host ''
Write-Host 'Готово. Релиз появится, когда сборка на GitHub закончится.' -ForegroundColor Green
exit 0
