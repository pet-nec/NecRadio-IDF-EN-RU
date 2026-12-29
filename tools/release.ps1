# Релиз NecRadio. Запускается из release.bat.
# Весь порядок здесь, а не в .bat: cmd с chcp 65001 читает строки .bat с русским
# текстом со сдвигом и выполняет их обрывки (вопрос о номере версии пропадал).
# Там же галочка «нужна перепрошивка по USB»: текст уходит в components/web/usb_notice.json,
# радио показывают его вместо кнопки «Установить» (netupd.c, tools/ci/release_assets.py).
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

# Правки, которые веб-обновление на радио не запишет: загрузчик и разметка памяти.
function Get-UsbChanges {
    $paths = @('bootloader_components', 'partitions.csv')
    $last = (& git describe --tags --abbrev=0 --match 'v*' 2>$null | Out-String).Trim()
    $list = @()
    if ($last) { $list += @(& git diff --name-only $last -- $paths 2>$null) }
    $list += @(& git ls-files --others --exclude-standard -- $paths 2>$null)
    return @($list | Where-Object { $_ } | Select-Object -Unique)
}

# Ответ о перепрошивке по USB: заполняет Ask-Version
$script:usb = $false
$script:usbRu = 'Для корректной работы новой версии радио нужно один раз прошить по USB-кабелю.'
$script:usbEn = 'The new version needs one USB cable flash to work correctly.'

# Окно поверх всех окон, номер уже вписан и выделен: можно сразу набрать свой.
# Возвращает введённый текст, $null — «Отмена» или окно закрыто.
# Без рабочего стола (или NECRADIO_NO_GUI=1) — вопрос в консоли.
function Ask-Version([string]$proposed, [string[]]$usbFiles) {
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
            $f.ClientSize = New-Object Drawing.Size 520, 392
            $f.Font = New-Object Drawing.Font 'Segoe UI', 10
            $l = New-Object Windows.Forms.Label
            $l.Text = "Предлагаю номер $proposed.`nНапишите свой (например 2.8.1) или оставьте этот."
            $l.Location = New-Object Drawing.Point 12, 12
            $l.Size = New-Object Drawing.Size 496, 44
            $f.Controls.Add($l)
            $t = New-Object Windows.Forms.TextBox
            $t.Text = $proposed
            $t.Location = New-Object Drawing.Point 12, 62
            $t.Size = New-Object Drawing.Size 496, 26
            $f.Controls.Add($t)
            $c = New-Object Windows.Forms.CheckBox
            $c.Text = 'Нужна перепрошивка по USB (веб-обновление не предлагать)'
            $c.Location = New-Object Drawing.Point 12, 100
            $c.Size = New-Object Drawing.Size 496, 26
            $f.Controls.Add($c)
            $h = New-Object Windows.Forms.Label
            $h.Location = New-Object Drawing.Point 12, 128
            $h.Size = New-Object Drawing.Size 496, 40
            $h.ForeColor = [Drawing.Color]::DimGray
            $h.Text = if ($usbFiles.Count) {
                'Отмечено само: после прошлой версии менялось то, что веб-обновление не записывает (' + (($usbFiles | ForEach-Object { ($_ -split '/')[0] } | Select-Object -Unique) -join ', ') + ').'
            } else { 'Загрузчик и разметка памяти с прошлой версии не менялись.' }
            $f.Controls.Add($h)
            $boxes = @()
            $top = 172
            foreach ($row in @(@('Сообщение на русском:', $script:usbRu), @('Сообщение на английском:', $script:usbEn))) {
                $rl = New-Object Windows.Forms.Label
                $rl.Text = $row[0]
                $rl.Location = New-Object Drawing.Point 12, $top
                $rl.Size = New-Object Drawing.Size 496, 20
                $f.Controls.Add($rl)
                $rb = New-Object Windows.Forms.TextBox
                $rb.Multiline = $true
                $rb.ScrollBars = 'Vertical'
                $rb.MaxLength = 300
                $rb.Text = $row[1]
                $rb.Location = New-Object Drawing.Point 12, ($top + 21)
                $rb.Size = New-Object Drawing.Size 496, 56
                $rb.Enabled = $false
                $f.Controls.Add($rb)
                $boxes += $rb
                $top += 84
            }
            $c.Add_CheckedChanged({ foreach ($b in $boxes) { $b.Enabled = $c.Checked } })
            $c.Checked = $usbFiles.Count -gt 0
            $ok = New-Object Windows.Forms.Button
            $ok.Text = 'OK'
            $ok.DialogResult = 'OK'
            $ok.Location = New-Object Drawing.Point 326, 348
            $ok.Size = New-Object Drawing.Size 88, 32
            $f.Controls.Add($ok)
            $no = New-Object Windows.Forms.Button
            $no.Text = 'Отмена'
            $no.DialogResult = 'Cancel'
            $no.Location = New-Object Drawing.Point 420, 348
            $no.Size = New-Object Drawing.Size 88, 32
            $f.Controls.Add($no)
            $f.AcceptButton = $ok
            $f.CancelButton = $no
            $f.Add_Shown({ $f.Activate(); $t.Focus(); $t.SelectAll() })
            Write-Host ''
            Write-Host 'Открыто окно «NecRadio: номер версии» — впишите номер и нажмите OK.' -ForegroundColor Yellow
            $r = $f.ShowDialog()
            $text = $t.Text
            $script:usb = $c.Checked
            $script:usbRu = $boxes[0].Text
            $script:usbEn = $boxes[1].Text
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
    if ($null -eq $typed) { $typed = '' }
    $def = if ($usbFiles.Count) { 'д' } else { 'н' }
    $a = Read-Host "Нужна перепрошивка по USB? д/н, Enter = $def"
    if (-not $a) { $a = $def }
    $script:usb = $a -match '^[дДyY]'
    if ($script:usb) {
        Write-Host "Сообщение: $script:usbRu"
        $a = Read-Host 'Свой текст на русском или Enter'
        if ($a) { $script:usbRu = $a }
        Write-Host "Сообщение: $script:usbEn"
        $a = Read-Host 'Свой текст на английском или Enter'
        if ($a) { $script:usbEn = $a }
    }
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
$typed = Ask-Version $proposed @(Get-UsbChanges)
if ($null -eq $typed) {
    Stop-Release 'Релиз отменён: номер версии не выбран. Ничего не отправлено.'
}
$typed = $typed.Trim()
$rel = if ($typed) { $typed } else { $proposed }
Write-Host "Выбран номер: $rel"
$usbRu = ($script:usbRu -replace '\s+', ' ').Trim()
$usbEn = ($script:usbEn -replace '\s+', ' ').Trim()
if ($script:usb) {
    if (-not $usbRu -or -not $usbEn) {
        Stop-Release 'Отмечена перепрошивка по USB, но текст сообщения пустой. Ничего не отправлено.'
    }
    Write-Host 'Релиз с перепрошивкой по USB. Радио покажет сообщение:' -ForegroundColor Yellow
    Write-Host "  $usbRu"
    Write-Host "  $usbEn"
} else {
    Write-Host 'Обычный релиз: радио предложит веб-обновление.'
}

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
$env:NECRADIO_USB = if ($script:usb) { '1' } else { '0' }
$env:NECRADIO_USB_RU = $usbRu
$env:NECRADIO_USB_EN = $usbEn
if ((Invoke-Helper 'bump') -ne 0) {
    Stop-Release 'Не удалось записать номер версии в исходники.'
}
& git add -- CMakeLists.txt components/app/include/app_features.h components/web/usb_notice.json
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
