# NecRadio flasher window. Started by Прошить.bat.
$ErrorActionPreference = 'Continue'
Set-Location -Path $PSScriptRoot

# Interface language of the firmware (display + web page) and of this window: 'ru' or 'en'.
# $DefaultLang is used until the choice is saved in flash_settings.json (key Lang).
$DefaultLang = 'en'
$script:LangEn = ($DefaultLang -eq 'en')
try {
    $j0 = Get-Content -LiteralPath (Join-Path $PSScriptRoot 'flash_settings.json') -Raw -Encoding UTF8 -ErrorAction Stop | ConvertFrom-Json
    if ($j0.Lang -eq 'en') { $script:LangEn = $true }
    elseif ($j0.Lang -eq 'ru') { $script:LangEn = $false }
} catch {}
function T([string]$ru, [string]$en) { if ($script:LangEn) { return $en } else { return $ru } }
function YN([bool]$v) { if ($v) { return (T 'да' 'yes') } else { return (T 'нет' 'no') } }

if ($PSScriptRoot -match '[^\x00-\x7F]| ') {
    Write-Host (T 'Путь к проекту с кириллицей, пробелом или спецсимволом. ESP-IDF/kconfig так не собирает.' 'The project path contains Cyrillic, a space or a special character. ESP-IDF/kconfig cannot build there.') -ForegroundColor Red
    Write-Host ((T 'Сейчас: {0}' 'Now: {0}') -f $PSScriptRoot) -ForegroundColor Yellow
    Write-Host (T 'Перенеси папку, например в C:\NecRadio-IDF (только латиница). Папку build не копируй.' 'Move the folder, e.g. to C:\NecRadio-IDF (Latin letters only). Do not copy the build folder.') -ForegroundColor Yellow
    exit 1
}

function Resolve-IdfPath {
    $cands = @(
        $env:IDF_PATH
        (Join-Path $env:USERPROFILE 'esp\v5.5.6\esp-idf')
        'C:\Espressif\frameworks\esp-idf-v5.5.6'
        'C:\Espressif\frameworks\esp-idf-v5.5'
    )
    foreach ($p in $cands) {
        if ($p -and (Test-Path -LiteralPath (Join-Path $p 'export.ps1'))) {
            return $p
        }
    }
    return $null
}

if (-not $env:IDF_TOOLS_PATH) {
    $env:IDF_TOOLS_PATH = 'C:\Espressif\tools'
}
$IdfPath = Resolve-IdfPath
if (-not $IdfPath) {
    Write-Host (T 'ESP-IDF 5.5.6 не найден. Поставь Espressif Installer (IDF 5.5.6). Скрипт ищет %IDF_PATH%, %USERPROFILE%\esp\v5.5.6\esp-idf и C:\Espressif\frameworks\esp-idf-v5.5.6' 'ESP-IDF 5.5.6 not found. Install it with the Espressif Installer (IDF 5.5.6). The script looks in %IDF_PATH%, %USERPROFILE%\esp\v5.5.6\esp-idf and C:\Espressif\frameworks\esp-idf-v5.5.6') -ForegroundColor Red
    exit 1
}
$env:IDF_PATH = $IdfPath
Write-Host ("IDF: {0}" -f $IdfPath) -ForegroundColor DarkGray

$Displays = @(
    @{ Id = 'DISP_ILI9341';       Title = 'ILI9341   2.4" 240x320' },
    @{ Id = 'DISP_ILI9342';       Title = 'ILI9342' },
    @{ Id = 'DISP_ST7789_240x320'; Title = 'ST7789   240x320' },
    @{ Id = 'DISP_ST7789_240x240'; Title = 'ST7789   240x240' },
    @{ Id = 'DISP_ST7735';        Title = 'ST7735' },
    @{ Id = 'DISP_ST7796';        Title = 'ST7796   480x320' },
    @{ Id = 'DISP_ILI9488';       Title = 'ILI9488  480x320' },
    @{ Id = 'DISP_ILI9486';       Title = 'ILI9486  480x320' },
    @{ Id = 'DISP_GC9A01';        Title = 'GC9A01   240x240 round' }
)

# DevKit pins the flasher can change (defaults = board_s3devkit.h)
$PinDefs = @(
    @{ Key = 'TFT_DC';       Title = 'Экран DC';       Def = 9;  Grp = '' },
    @{ Key = 'TFT_CS';       Title = 'Экран CS';       Def = 10; Grp = '' },
    @{ Key = 'TFT_RST';      Title = 'Экран RST';      Def = 8;  Grp = ''; None = 'RST-EN' },
    @{ Key = 'TFT_MOSI';     Title = 'Экран MOSI';     Def = 11; Grp = '' },
    @{ Key = 'TFT_SCK';      Title = 'Экран SCK';      Def = 12; Grp = '' },
    @{ Key = 'TFT_MISO';     Title = 'Экран MISO';     Def = 13; Grp = '' },
    @{ Key = 'BL_PIN';       Title = 'Подсветка';      Def = 1;  Grp = '' },
    @{ Key = 'ENC_A';        Title = 'Энкодер A';      Def = 4;  Grp = 'enc' },
    @{ Key = 'ENC_B';        Title = 'Энкодер B';      Def = 5;  Grp = 'enc' },
    @{ Key = 'ENC_BTN';      Title = 'Энкодер SW';     Def = 6;  Grp = 'enc' },
    @{ Key = 'I2S_BCLK_INT'; Title = 'ЦАП BCK';        Def = 41; Grp = '' },
    @{ Key = 'I2S_LRC_INT';  Title = 'ЦАП LCK';        Def = 42; Grp = '' },
    @{ Key = 'I2S_DOUT_INT'; Title = 'ЦАП DIN';        Def = 40; Grp = '' },
    @{ Key = 'FM_SDA';       Title = 'FM SDA';         Def = 2;  Grp = 'fm' },
    @{ Key = 'FM_SCL';       Title = 'FM SCL';         Def = 21; Grp = 'fm' },
    @{ Key = 'FM_I2S_DIN';   Title = 'FM I2S SD (FP)'; Def = 39; Grp = 'fmi2s' },
    @{ Key = 'BT_UART_TX';   Title = 'BT TX (пин TX)'; Def = 43; Grp = 'bt' },
    @{ Key = 'BT_UART_RX';   Title = 'BT RX (пин RX)'; Def = 44; Grp = 'bt' },
    @{ Key = 'HW_BTN1';      Title = 'Кнопка 1';       Def = 16; Grp = 'b1' },
    @{ Key = 'HW_BTN2';      Title = 'Кнопка 2';       Def = 17; Grp = 'b2' },
    @{ Key = 'HW_BTN3';      Title = 'Кнопка 3';       Def = 48; Grp = 'b3' },
    @{ Key = 'IR_PIN';       Title = 'ИК-приёмник';    Def = 14; Grp = 'ir' },
    @{ Key = 'T_CS';         Title = 'Тач CS';         Def = 7;  Grp = 'touch' },
    @{ Key = 'T_IRQ';        Title = 'Тач IRQ';        Def = 3;  Grp = 'touch' },
    @{ Key = 'SD_CS';        Title = 'SD CS';          Def = 15; Grp = 'sd' },
    @{ Key = 'SD_SCK';       Title = 'SD SCK';         Def = 38; Grp = 'sdbus' },
    @{ Key = 'SD_MOSI';      Title = 'SD MOSI';        Def = 47; Grp = 'sdbus' },
    @{ Key = 'SD_MISO';      Title = 'SD MISO';        Def = 18; Grp = 'sdbus' }
)
$PinTitleEn = @{
    TFT_DC = 'Display DC'; TFT_CS = 'Display CS'; TFT_RST = 'Display RST'; TFT_MOSI = 'Display MOSI'
    TFT_SCK = 'Display SCK'; TFT_MISO = 'Display MISO'; BL_PIN = 'Backlight'
    ENC_A = 'Encoder A'; ENC_B = 'Encoder B'; ENC_BTN = 'Encoder SW'
    I2S_BCLK_INT = 'DAC BCK'; I2S_LRC_INT = 'DAC LCK'; I2S_DOUT_INT = 'DAC DIN'
    HW_BTN1 = 'Button 1'; HW_BTN2 = 'Button 2'; HW_BTN3 = 'Button 3'
    IR_PIN = 'IR receiver'; T_CS = 'Touch CS'; T_IRQ = 'Touch IRQ'
    BT_UART_TX = 'BT TX (TX pin)'; BT_UART_RX = 'BT RX (RX pin)'
}
function Get-PinTitle($d) {
    if ($script:LangEn -and $d.En) { return $d.En }
    if ($script:LangEn -and $PinTitleEn.ContainsKey($d.Key)) { return $PinTitleEn[$d.Key] }
    return $d.Title
}
# JC3248 header pins the flasher can change (defaults = board_jc3248.h). The panel, touch,
# SD slot, backlight and the onboard speaker are wired on the board and stay put.
# GPIO0 is the BOOT key on the board: a ready-made button 1.
$JcPinDefs = @(
    @{ Key = 'ENC_A';        Title = 'Энкодер A';        En = 'Encoder A';     Def = 5;  Grp = 'enc' },
    @{ Key = 'ENC_B';        Title = 'Энкодер B';        En = 'Encoder B';     Def = 6;  Grp = 'enc' },
    @{ Key = 'ENC_BTN';      Title = 'Энкодер SW';       En = 'Encoder SW';    Def = 7;  Grp = 'enc' },
    @{ Key = 'I2S_BCLK_EXT'; Title = 'Внешн. ЦАП BCK';   En = 'Ext. DAC BCK';  Def = 9;  Grp = 'dac' },
    @{ Key = 'I2S_LRC_EXT';  Title = 'Внешн. ЦАП LCK';   En = 'Ext. DAC LCK';  Def = 46; Grp = 'dac' },
    @{ Key = 'I2S_DOUT_EXT'; Title = 'Внешн. ЦАП DIN';   En = 'Ext. DAC DIN';  Def = 14; Grp = 'dac' },
    @{ Key = 'FM_SDA';       Title = 'FM SDA';           En = 'FM SDA';        Def = 15; Grp = 'fm' },
    @{ Key = 'FM_SCL';       Title = 'FM SCL';           En = 'FM SCL';        Def = 16; Grp = 'fm' },
    @{ Key = 'BT_UART_TX';   Title = 'BT TX';            En = 'BT TX';         Def = 17; Grp = 'bt' },
    @{ Key = 'BT_UART_RX';   Title = 'BT RX';            En = 'BT RX';         Def = 18; Grp = 'bt' },
    @{ Key = 'HW_BTN1';      Title = 'Кнопка 1';         En = 'Button 1';      Def = 0;  Grp = 'b1' },
    @{ Key = 'HW_BTN2';      Title = 'Кнопка 2';         En = 'Button 2';      Def = 43; Grp = 'b2' },
    @{ Key = 'HW_BTN3';      Title = 'Кнопка 3';         En = 'Button 3';      Def = 38; Grp = 'b3' },
    @{ Key = 'IR_PIN';       Title = 'ИК-приёмник';      En = 'IR receiver';   Def = 44; Grp = 'ir' }
)
# GPIOs the JC3248 uses on the board, plus the ones the S3 module does not have
$JcPinReserved = @{}
foreach ($e in @(
        @(1, 'подсветка', 'backlight'), @(2, 'динамик', 'speaker'), @(41, 'динамик', 'speaker'), @(42, 'динамик', 'speaker'),
        @(3, 'тач', 'touch'), @(4, 'тач', 'touch'), @(8, 'тач', 'touch'),
        @(10, 'SD', 'SD'), @(11, 'SD', 'SD'), @(12, 'SD', 'SD'), @(13, 'SD', 'SD'),
        @(21, 'экран', 'display'), @(39, 'экран', 'display'), @(40, 'экран', 'display'), @(45, 'экран', 'display'),
        @(47, 'экран', 'display'), @(48, 'экран', 'display'), @(19, 'USB D-', 'USB D-'), @(20, 'USB D+', 'USB D+'))) {
    $JcPinReserved[[int]$e[0]] = @($e[1], $e[2])
}
foreach ($g in 22..25) { $JcPinReserved[$g] = @('нет на S3', 'not on S3') }
foreach ($g in 26..32) { $JcPinReserved[$g] = @('флеш/PSRAM', 'flash/PSRAM') }
foreach ($g in 33..37) { $JcPinReserved[$g] = @('PSRAM', 'PSRAM') }
# actions for the extra buttons (Id = ui_remote_t name in components/ui/include/ui.h)
$BtnActs = @(
    @{ Id = 'UI_RC_PREV';       Text = 'пред. станция' },
    @{ Id = 'UI_RC_PLAYPAUSE';  Text = 'play / pause' },
    @{ Id = 'UI_RC_NEXT';       Text = 'след. станция' },
    @{ Id = 'UI_RC_VOLUP';      Text = 'громкость +' },
    @{ Id = 'UI_RC_VOLDOWN';    Text = 'громкость -' },
    @{ Id = 'UI_RC_MUTE';       Text = 'без звука' },
    @{ Id = 'UI_RC_PLAY';       Text = 'play' },
    @{ Id = 'UI_RC_STOP';       Text = 'stop' },
    @{ Id = 'UI_RC_ENC_LEFT';   Text = 'энкодер влево' },
    @{ Id = 'UI_RC_ENC_RIGHT';  Text = 'энкодер вправо' },
    @{ Id = 'UI_RC_ENC_CLICK';  Text = 'энкодер клик (удерж. = меню)' },
    @{ Id = 'UI_RC_MENU';       Text = 'меню' },
    @{ Id = 'UI_RC_HOME';       Text = 'главный экран' },
    @{ Id = 'UI_RC_BRIGHTUP';   Text = 'яркость +' },
    @{ Id = 'UI_RC_BRIGHTDOWN'; Text = 'яркость -' }
)
$BtnActEn = @{
    UI_RC_PREV = 'prev. station'; UI_RC_PLAYPAUSE = 'play / pause'; UI_RC_NEXT = 'next station'
    UI_RC_VOLUP = 'volume +'; UI_RC_VOLDOWN = 'volume -'; UI_RC_MUTE = 'mute'
    UI_RC_PLAY = 'play'; UI_RC_STOP = 'stop'; UI_RC_ENC_LEFT = 'encoder left'; UI_RC_ENC_RIGHT = 'encoder right'
    UI_RC_ENC_CLICK = 'encoder click (hold = menu)'; UI_RC_MENU = 'menu'; UI_RC_HOME = 'home screen'
    UI_RC_BRIGHTUP = 'brightness +'; UI_RC_BRIGHTDOWN = 'brightness -'
}
function Get-ActText($a) { if ($script:LangEn) { return $BtnActEn[$a.Id] } else { return $a.Text } }
$BtnActDef = @('UI_RC_PREV', 'UI_RC_PLAYPAUSE', 'UI_RC_NEXT')
# DevKit header pins marked TX / RX (UART0; the console is on USB or off, so they are free)
$DvBtTx = 43
$DvBtRx = 44
$JcIrPin = 44  # JC3248: U0RXD pad next to the USB connector (UART console is off)
# fixed on DevKit / not usable on ESP32-S3 (N16R8: octal PSRAM 33-37, flash 26-32)
$PinReserved = @{
    19 = 'USB D-'; 20 = 'USB D+'
    22 = 'нет на S3'; 23 = 'нет на S3'; 24 = 'нет на S3'; 25 = 'нет на S3'
    26 = 'флеш/PSRAM'; 27 = 'флеш/PSRAM'; 28 = 'флеш/PSRAM'; 29 = 'флеш/PSRAM'; 30 = 'флеш/PSRAM'
    31 = 'флеш/PSRAM'; 32 = 'флеш/PSRAM'; 33 = 'PSRAM'; 34 = 'PSRAM'; 35 = 'PSRAM'; 36 = 'PSRAM'; 37 = 'PSRAM'
    46 = 'S3 только вход / strapping'
}
$PinReservedEn = @{
    22 = 'not on S3'; 23 = 'not on S3'; 24 = 'not on S3'; 25 = 'not on S3'
    26 = 'flash/PSRAM'; 27 = 'flash/PSRAM'; 28 = 'flash/PSRAM'; 29 = 'flash/PSRAM'; 30 = 'flash/PSRAM'
    31 = 'flash/PSRAM'; 32 = 'flash/PSRAM'
    46 = 'S3 input only / strapping'
}
function Get-PinReserved([int]$g) {
    if ($script:LangEn -and $PinReservedEn.ContainsKey($g)) { return $PinReservedEn[$g] }
    return $PinReserved[$g]
}
$SettingsFile = Join-Path $PSScriptRoot 'flash_settings.json'

function Load-FlashSettings {
    $s = @{ Fm = $true; Bt = $true; Usb = $false; Sd = $true; SdBus = $false; Touch = $true; Invert = $false; Pins = @{}; Btns = 0; Acts = @($BtnActDef); Ir = $false; FmI2s = $false }
    foreach ($d in $PinDefs) { $s.Pins[$d.Key] = $d.Def }
    $s.JcPins = @{}
    foreach ($d in $JcPinDefs) { $s.JcPins[$d.Key] = $d.Def }
    if (Test-Path -LiteralPath $SettingsFile) {
        try {
            $j = Get-Content -LiteralPath $SettingsFile -Raw -Encoding UTF8 | ConvertFrom-Json
            if ($null -ne $j.Fm) { $s.Fm = [bool]$j.Fm }
            if ($null -ne $j.Bt) { $s.Bt = [bool]$j.Bt }
            if ($null -ne $j.Btns) { $s.Btns = [Math]::Max(0, [Math]::Min(3, [int]$j.Btns)) }
            if ($null -ne $j.Ir) { $s.Ir = [bool]$j.Ir }
            if ($null -ne $j.FmI2s) { $s.FmI2s = [bool]$j.FmI2s }
            if ($null -ne $j.Usb) { $s.Usb = [bool]$j.Usb }
            if ($null -ne $j.Sd) { $s.Sd = [bool]$j.Sd }
            if ($null -ne $j.SdBus) { $s.SdBus = [bool]$j.SdBus }
            if ($null -ne $j.Touch) { $s.Touch = [bool]$j.Touch }
            if ($null -ne $j.Invert) { $s.Invert = [bool]$j.Invert }
            if ($null -ne $j.Acts) {
                for ($i = 0; $i -lt 3 -and $i -lt @($j.Acts).Count; $i++) {
                    $a = [string]@($j.Acts)[$i]
                    if ($BtnActs | Where-Object { $_.Id -eq $a }) { $s.Acts[$i] = $a }
                }
            }
            foreach ($d in $PinDefs) {
                $v = $j.Pins.($d.Key)
                if ($null -ne $v) { $s.Pins[$d.Key] = [int]$v }
            }
            if ($null -ne $j.JcPins) {
                foreach ($d in $JcPinDefs) {
                    $v = $j.JcPins.($d.Key)
                    if ($null -ne $v) { $s.JcPins[$d.Key] = [int]$v }
                }
            }
        } catch {
            Write-Host (T 'flash_settings.json не прочитался, беру значения по умолчанию.' 'Could not read flash_settings.json, using defaults.') -ForegroundColor Yellow
        }
    }
    return $s
}

function Save-FlashSettings($fm, $bt, $pins, $hw) {
    $o = [ordered]@{ Lang = $(if ($script:LangEn) { 'en' } else { 'ru' }); Fm = $fm; Bt = $bt; Usb = [bool]$hw.Usb; Sd = [bool]$hw.Sd; SdBus = [bool]$hw.SdBus; Touch = [bool]$hw.Touch; Invert = [bool]$hw.Invert; Btns = [int]$hw.Btns; Acts = @($hw.Acts); Ir = [bool]$hw.Ir; FmI2s = [bool]$hw.FmI2s; Pins = [ordered]@{} }
    foreach ($d in $PinDefs) { $o.Pins[$d.Key] = [int]$pins[$d.Key] }
    $o.JcPins = [ordered]@{}
    foreach ($d in $JcPinDefs) {
        $v = $d.Def
        if ($hw.JcPins -and $null -ne $hw.JcPins[$d.Key]) { $v = $hw.JcPins[$d.Key] }
        $o.JcPins[$d.Key] = [int]$v
    }
    $utf8 = New-Object System.Text.UTF8Encoding $false
    [IO.File]::WriteAllText($SettingsFile, ($o | ConvertTo-Json -Depth 4), $utf8)
}

# returns '' or a message describing the first pin problem
# $groups: Grp -> fitted (Grp '' = always). Unfitted groups are not checked.
function Test-DevkitPins($pins, $groups) {
    $used = @{}
    foreach ($d in $PinDefs) {
        if ($d.Grp -ne '' -and -not $groups[$d.Grp]) { continue }
        $g = [int]$pins[$d.Key]
        if ($d.None -and $g -eq -1) { continue }  # wired to the board EN pin, no GPIO
        $ttl = Get-PinTitle $d
        if ($g -lt 0 -or $g -gt 48) { return ((T '{0}: GPIO{1} вне диапазона 0..48' '{0}: GPIO{1} is outside 0..48') -f $ttl, $g) }
        if ($PinReserved.ContainsKey($g)) { return ((T '{0}: GPIO{1} занят ({2})' '{0}: GPIO{1} is taken ({2})') -f $ttl, $g, (Get-PinReserved $g)) }
        if ($used.ContainsKey($g)) { return ((T 'GPIO{0} выбран дважды: {1} и {2}' 'GPIO{0} is used twice: {1} and {2}') -f $g, $used[$g], $ttl) }
        $used[$g] = $ttl
    }
    return ''
}

function Test-JcPins($pins, $groups) {
    $used = @{}
    foreach ($d in $JcPinDefs) {
        if ($d.Grp -ne '' -and -not $groups[$d.Grp]) { continue }
        $g = [int]$pins[$d.Key]
        $ttl = Get-PinTitle $d
        if ($g -lt 0 -or $g -gt 48) { return ((T '{0}: GPIO{1} вне диапазона 0..48' '{0}: GPIO{1} is outside 0..48') -f $ttl, $g) }
        if ($JcPinReserved.ContainsKey($g)) {
            $why = $JcPinReserved[$g][$(if ($script:LangEn) { 1 } else { 0 })]
            return ((T '{0}: GPIO{1} занят на плате ({2})' '{0}: GPIO{1} is used on the board ({2})') -f $ttl, $g, $why)
        }
        if ($used.ContainsKey($g)) { return ((T 'GPIO{0} выбран дважды: {1} и {2}' 'GPIO{0} is used twice: {1} and {2}') -f $g, $used[$g], $ttl) }
        $used[$g] = $ttl
    }
    return ''
}

function Get-Ports {
    @(Get-CimInstance Win32_PnPEntity |
        Where-Object { $_.Name -match '\(COM\d+\)' } |
        ForEach-Object {
            $name = $_.Name
            if ($name -notmatch '\((COM\d+)\)') { return }
            $com = $Matches[1]
            $kind = 'unknown'
            if ($name -match 'JTAG|Espressif') { $kind = 'JC3248' }
            elseif ($name -match 'CH343|CH340|CP210|Silicon Labs') { $kind = 'DevKit' }
            [pscustomobject]@{ Com = $com; Kind = $kind; Name = $name }
        } | Sort-Object Com -Unique)
}

function Get-PortLabel($p) {
    $k = $p.Kind
    if ($k -eq 'unknown') { $k = (T 'неизвестно' 'unknown') }
    return ('{0}   {1}' -f $p.Com, $k)
}

function Write-KitFiles([string]$board, [string]$disp, [bool]$dac, [bool]$enc, [bool]$fm, [bool]$bt, $pins, $hw, [bool]$universal = $false) {
    $select = Join-Path $PSScriptRoot 'components\board\include\board_select.h'
    $raw = [System.IO.File]::ReadAllText($select)
    $mark = '#if defined(NEC_BOARD_JC3248)'
    $tailAt = $raw.IndexOf($mark)
    if ($tailAt -lt 0) { throw 'board_select.h: board block missing' }
    $tail = $raw.Substring($tailAt)

    $jc = '/* #define NEC_BOARD_JC3248 */'
    $dv = '/* #define NEC_BOARD_S3DEVKIT */'
    $cu = '/* #define NEC_BOARD_CUSTOM */'
    if ($board -eq 'JC3248') { $jc = '#define NEC_BOARD_JC3248' }
    else { $dv = '#define NEC_BOARD_S3DEVKIT' }

    $dispBlock = New-Object System.Collections.Generic.List[string]
    if ($board -eq 'JC3248') {
        [void]$dispBlock.Add('/* JC3248: panel is on the board. Do not pick a DISP_ line. */')
        [void]$dispBlock.Add('/*')
        foreach ($d in $Displays) { [void]$dispBlock.Add("#define $($d.Id)") }
        [void]$dispBlock.Add('*/')
    } else {
        [void]$dispBlock.Add("#define $disp")
        [void]$dispBlock.Add('/*')
        foreach ($d in $Displays) {
            if ($d.Id -ne $disp) { [void]$dispBlock.Add("#define $($d.Id)") }
        }
        [void]$dispBlock.Add('*/')
    }

    $touchOn = $true
    if ($board -eq 'DevKit') {
        $touchOn = (-not $hw) -or ($null -eq $hw.Touch) -or [bool]$hw.Touch
    }

    $head = @"
#pragma once

/* Board and panel are chosen in flash.ps1. */

$jc
$dv
$cu

$(if ($bt) { '#define BT_ENABLED' } else { '/* #define BT_ENABLED */  /* no companion */' })
$(if ($fm) { '#define FM_ENABLED' } else { '/* #define FM_ENABLED */  /* no RDA5807M */' })
$(if ($touchOn) { '#define TOUCH_ENABLED' } else { '/* #define TOUCH_ENABLED */  /* no touch panel */' })
$(if ($touchOn) { '#define SHOW_BUTTONS' } else { '/* #define SHOW_BUTTONS */' })

/* DevKit: exactly one display. JC3248: leave this block commented. */
$($dispBlock -join "`r`n")

/* flasher options (pins, fitted parts) must be seen before the board header */
#include "kit_config.h"

"@
    $utf8 = New-Object System.Text.UTF8Encoding $false
    [System.IO.File]::WriteAllText($select, ($head + $tail).Replace("`n", "`r`n").Replace("`r`r`n", "`r`n"), $utf8)

    $kit = Join-Path $PSScriptRoot 'components\board\include\kit_config.h'
    $dacN = if ($dac) { '1' } else { '0' }
    $encN = if ($enc) { '1' } else { '0' }
    $kitText = @"
#pragma once
/* Written by the flasher. 1 = fitted, 0 = not in this kit. */
#define KIT_EXT_DAC $dacN
#define KIT_ENCODER $encN
#define KIT_TOUCH $(if ($touchOn) { '1' } else { '0' })
/* interface language (display + web): 0 = Russian, 1 = English */
#define NR_LANG_EN $(if ($script:LangEn) { '1' } else { '0' })
/* 1 = universal web-update image: pins, display, parts and language come from the NVS
 * copy saved by the last full flash, the values here are only a fallback (kit_cfg.h) */
#define KIT_UNIVERSAL $(if ($universal) { '1' } else { '0' })
"@
    if ($board -eq 'DevKit' -and $pins) {
        $kitText += "`n/* DevKit pins chosen in the flasher (defaults in board_s3devkit.h) */`n"
        foreach ($d in $PinDefs) {
            if ($d.Key -like 'SD_*' -or $d.Key -like 'T_*') { continue }
            $kitText += ("#define {0} {1}`n" -f $d.Key, [int]$pins[$d.Key])
        }
        $fmI2sN = if ($fm -and $hw -and $hw.FmI2s) { '1' } else { '0' }
        $kitText += ("/* 1 = RDA5807FP sound as I2S into the DAC (SD on FM_I2S_DIN); 0 = analog RDA5807M */`n#define KIT_FM_I2S {0}`n" -f $fmI2sN)
        if ($touchOn) {
            $kitText += ("#define T_CS {0}`n#define T_IRQ {1}`n" -f [int]$pins['T_CS'], [int]$pins['T_IRQ'])
        } else {
            $kitText += "#define T_CS -1  /* no touch panel */`n#define T_IRQ -1`n"
        }
        $sdOn = (-not $hw) -or ($null -eq $hw.Sd) -or [bool]$hw.Sd
        if (-not $sdOn) {
            $kitText += "#define SD_CS -1  /* no SD card */`n"
        } else {
            $kitText += ("#define SD_CS {0}`n" -f [int]$pins['SD_CS'])
            if ($hw -and $hw.SdBus) {
                $kitText += "/* SD on its own SPI bus (SPI3) */`n"
                foreach ($k in 'SD_SCK', 'SD_MOSI', 'SD_MISO') { $kitText += ("#define {0} {1}`n" -f $k, [int]$pins[$k]) }
            }
        }
    }
    if ($board -eq 'JC3248' -and $hw -and $hw.JcPins) {
        $kitText += "`n/* JC3248 header pins chosen in the flasher (defaults in board_jc3248.h) */`n"
        foreach ($d in $JcPinDefs) {
            if ($d.Key -eq 'IR_PIN') { continue }
            $kitText += ("#define {0} {1}`n" -f $d.Key, [int]$hw.JcPins[$d.Key])
        }
    }
    $invN = if ($hw -and $hw.Invert -and $board -eq 'DevKit') { '1' } else { '0' }
    $kitText += ("`n/* 1 = invert colours of the SPI panel (flasher checkbox) */`n#define KIT_INVERT {0}`n" -f $invN)
    $kitText += "/* picture and touch rotation are set from the web, not the flasher */`n#define KIT_ROTATE180 0`n"
    $kitText += "#define KIT_TOUCH180 0`n"
    $btns = 0
    if ($hw -and ($board -eq 'DevKit' -or $board -eq 'JC3248')) { $btns = [Math]::Max(0, [Math]::Min(3, [int]$hw.Btns)) }
    $kitText += "`n/* extra buttons to GND (0..3) and NEC IR remote, see components/hwextra */`n"
    $kitText += ("#define HW_BTN_COUNT {0}`n" -f $btns)
    for ($i = 0; $i -lt 3; $i++) {
        $a = $BtnActDef[$i]
        if ($hw -and $hw.Acts -and $hw.Acts[$i]) { $a = [string]$hw.Acts[$i] }
        $kitText += ("#define HW_BTN{0}_ACT {1}`n" -f ($i + 1), $a)
    }
    $usbN = if ($hw -and $hw.Usb) { '1' } else { '0' }
    $kitText += "`n/* 1 = USB connector is a host for a flash drive (PC port gone: flash with BOOT+RST) */`n"
    $kitText += ("#define USB_HOST_ENABLED {0}`n" -f $usbN)
    if ($hw -and $hw.Ir) {
        $kitText += "#define IR_ENABLED`n"
        if ($board -eq 'JC3248') {
            $irPin = $JcIrPin
            if ($hw.JcPins -and $null -ne $hw.JcPins['IR_PIN']) { $irPin = [int]$hw.JcPins['IR_PIN'] }
            $kitText += ("#define IR_PIN {0}`n" -f $irPin)
        }
    } else {
        $kitText += "/* #define IR_ENABLED */`n"
    }
    [System.IO.File]::WriteAllText($kit, $kitText.Replace("`r`n", "`n").Replace("`n", "`r`n"), $utf8)
}

# USB host on: the USB-Serial-JTAG port dies at runtime, so no console there (logs would
# only stall). USB host off: console on USB, the log is readable on the same COM port.
function Set-SdkConsole([bool]$usbHost) {
    $jtag = -not $usbHost
    foreach ($name in 'sdkconfig', 'sdkconfig.defaults') {
        $f = Join-Path $PSScriptRoot $name
        if (-not (Test-Path -LiteralPath $f)) { continue }
        $txt = [IO.File]::ReadAllText($f)
        $new = $txt
        $set = @{
            'CONFIG_ESP_CONSOLE_USB_SERIAL_JTAG' = $jtag
            'CONFIG_ESP_CONSOLE_NONE'            = -not $jtag
            'CONFIG_CONSOLE_UART_NONE'           = -not $jtag
            'CONFIG_ESP_CONSOLE_UART_NONE'       = -not $jtag
        }
        foreach ($k in $set.Keys) {
            $line = if ($set[$k]) { "$k=y" } else { "# $k is not set" }
            $new = [regex]::Replace($new, "(?m)^(# )?$k( is not set|=[yn])(?=\r?$)", $line)
        }
        if ($new -ne $txt) {
            [IO.File]::WriteAllText($f, $new, (New-Object System.Text.UTF8Encoding $false))
        }
    }
}

function Get-IdfPython {
    $cands = @()
    if ($env:IDF_PYTHON_ENV_PATH) {
        $cands += (Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts\python.exe')
        $cands += (Join-Path $env:IDF_PYTHON_ENV_PATH 'python.exe')
    }
    $roots = @(
        'C:\Espressif\tools\python_env'
        'C:\Espressif\python_env'
        'C:\Espressif\tools\idf-python'
        (Join-Path $env:USERPROFILE '.espressif\python_env')
        (Join-Path $env:USERPROFILE '.espressif\tools\python_env')
        (Join-Path $env:USERPROFILE 'esp\python_env')
    )
    if ($env:IDF_TOOLS_PATH) {
        $roots += (Join-Path $env:IDF_TOOLS_PATH 'python_env')
        $roots += (Join-Path $env:IDF_TOOLS_PATH 'idf-python')
    }
    foreach ($root in $roots) {
        if (-not $root -or -not (Test-Path -LiteralPath $root)) { continue }
        $cands += Get-ChildItem -LiteralPath $root -Filter python.exe -Recurse -ErrorAction SilentlyContinue |
            Select-Object -First 8 | ForEach-Object { $_.FullName }
        $cands += Get-ChildItem -LiteralPath $root -Directory -ErrorAction SilentlyContinue |
            ForEach-Object { Join-Path $_.FullName 'Scripts\python.exe' }
    }
    $cands += 'C:\Espressif\tools\python_env\idf5.5_py3.11_env\Scripts\python.exe'
    $cands += 'C:\Espressif\tools\python_env\idf5.5_py3.12_env\Scripts\python.exe'
    $cands += 'C:\Espressif\python\python.exe'
    foreach ($p in $cands) {
        if ($p -and (Test-Path -LiteralPath $p)) { return $p }
    }
    return $null
}

function Find-BootstrapPython {
    $hits = @()
    foreach ($n in @('py', 'python', 'python3')) {
        $cmd = Get-Command $n -ErrorAction SilentlyContinue
        if ($cmd -and $cmd.Source -and (Test-Path -LiteralPath $cmd.Source)) {
            $hits += $cmd.Source
        }
    }
    $hits += @(
        'C:\Espressif\python\python.exe'
        'C:\Espressif\tools\idf-python\python.exe'
        'C:\Python311\python.exe'
        'C:\Python312\python.exe'
        "$env:LOCALAPPDATA\Programs\Python\Python311\python.exe"
        "$env:LOCALAPPDATA\Programs\Python\Python312\python.exe"
    )
    if (Test-Path -LiteralPath 'C:\Espressif\tools\idf-python') {
        $hits += Get-ChildItem -LiteralPath 'C:\Espressif\tools\idf-python' -Filter python.exe -Recurse -ErrorAction SilentlyContinue |
            Select-Object -First 4 | ForEach-Object { $_.FullName }
    }
    foreach ($p in $hits) {
        if ($p -and (Test-Path -LiteralPath $p)) { return $p }
    }
    return $null
}

function Install-IdfPythonEnv {
    $toolsPy = Join-Path $IdfPath 'tools\idf_tools.py'
    if (-not (Test-Path -LiteralPath $toolsPy)) { return $null }
    $boot = Find-BootstrapPython
    if (-not $boot) { return $null }
    Write-Host ((T 'Ставлю Python IDF через {0} ...' 'Installing IDF Python with {0} ...') -f $boot) -ForegroundColor Yellow
    if (-not $env:IDF_TOOLS_PATH) { $env:IDF_TOOLS_PATH = 'C:\Espressif\tools' }
    & $boot $toolsPy install-python-env
    if ($LASTEXITCODE -ne 0) { return $null }
    return (Get-IdfPython)
}

function Add-PathDir([string]$dir) {
    if (-not $dir -or -not (Test-Path -LiteralPath $dir)) { return }
    if ($env:PATH -like "*$dir*") { return }
    $env:PATH = "$dir;$env:PATH"
}

function Find-ToolDir([string]$root, [string]$exe) {
    if (-not $root -or -not (Test-Path -LiteralPath $root)) { return $null }
    $name = [IO.Path]::GetFileNameWithoutExtension($exe)
    foreach ($s in @((Join-Path $root "tools\$name"), (Join-Path $root $name), (Join-Path $root 'tools'))) {
        if (-not (Test-Path -LiteralPath $s)) { continue }
        $hit = Get-ChildItem -LiteralPath $s -Filter $exe -Recurse -ErrorAction SilentlyContinue |
            Select-Object -First 1
        if ($hit) { return $hit.DirectoryName }
    }
    return $null
}

function Import-IdfExport([string]$py, [string]$idfPath) {
    $toolsPy = Join-Path $idfPath 'tools\idf_tools.py'
    if (-not (Test-Path -LiteralPath $toolsPy)) { return }
    $lines = & $py $toolsPy export --format key-value 2>$null
    foreach ($line in $lines) {
        if ($line -notmatch '^([A-Za-z0-9_]+): (.*)$') { continue }
        $k = $Matches[1]
        $v = $Matches[2]
        if ($k -eq 'PATH') {
            $dirs = @($v -split ';' | Where-Object { $_ })
            for ($i = $dirs.Count - 1; $i -ge 0; $i--) {
                Add-PathDir $dirs[$i]
            }
        } elseif ($k) {
            Set-Item -Path "Env:$k" -Value $v
        }
    }
}

function Use-IdfTools([string]$py, [string]$idfPath) {
    if ($py) {
        $env:IDF_PYTHON_ENV_PATH = Split-Path (Split-Path $py)
        Add-PathDir (Join-Path $env:IDF_PYTHON_ENV_PATH 'Scripts')
        Add-PathDir (Split-Path $py)
    }
    if ($idfPath) {
        Import-IdfExport $py $idfPath
    }
    $roots = @($env:IDF_TOOLS_PATH, 'C:\Espressif\tools', 'C:\Espressif')
    foreach ($root in $roots) {
        Add-PathDir (Find-ToolDir $root 'cmake.exe')
        Add-PathDir (Find-ToolDir $root 'ninja.exe')
        Add-PathDir (Find-ToolDir $root 'xtensa-esp32s3-elf-gcc.exe')
        Add-PathDir (Find-ToolDir $root 'ccache.exe')
    }
    Add-PathDir 'C:\Program Files\Git\cmd'
    Add-PathDir 'C:\Program Files\Git\bin'
}

function Test-StaleBuild([string]$idfPath) {
    $build = Join-Path $PSScriptRoot 'build'
    if (-not (Test-Path -LiteralPath $build)) { return $false }
    $idf = $idfPath.Replace('\', '/').TrimEnd('/')
    $here = $PSScriptRoot.Replace('\', '/').TrimEnd('/')
    $caches = Get-ChildItem -LiteralPath $build -Filter 'CMakeCache.txt' -Recurse -ErrorAction SilentlyContinue
    foreach ($f in $caches) {
        $txt = [IO.File]::ReadAllText($f.FullName)
        if ($txt -match '(?m)^IDF_PATH[^=]*=(.*)$') {
            $got = $Matches[1].Trim().Replace('\', '/').TrimEnd('/')
            if ($got -and [string]::Compare($got, $idf, $true) -ne 0) { return $true }
        }
        $hits = [regex]::Matches($txt, '(?i)([A-Z]:/(?:Users|Espressif)[^ \r\n"]*?esp-idf)')
        foreach ($m in $hits) {
            $p = $m.Groups[1].Value.Replace('\', '/').TrimEnd('/')
            if ($p -match '^(.*?esp-idf)') { $p = $Matches[1] }
            if ($p -and -not $p.StartsWith($idf, [StringComparison]::OrdinalIgnoreCase)) { return $true }
        }
    }
    $top = Join-Path $build 'CMakeCache.txt'
    if (Test-Path -LiteralPath $top) {
        $txt = [IO.File]::ReadAllText($top)
        if ($txt -match '(?m)^CMAKE_HOME_DIRECTORY:INTERNAL=(.*)$') {
            $got = $Matches[1].Trim().Replace('\', '/').TrimEnd('/')
            if ($got -and [string]::Compare($got, $here, $true) -ne 0) { return $true }
        }
    }
    return $false
}

function Clear-BuildDir {
    $b = Join-Path $PSScriptRoot 'build'
    if (-not (Test-Path -LiteralPath $b)) { return }
    Write-Host (T 'Удаляю папку build (чужой кэш CMake)...' 'Deleting the build folder (CMake cache from another place)...') -ForegroundColor Yellow
    Remove-Item -LiteralPath $b -Recurse -Force -ErrorAction SilentlyContinue
    if (Test-Path -LiteralPath $b) {
        Start-Sleep -Milliseconds 500
        Remove-Item -LiteralPath $b -Recurse -Force -ErrorAction SilentlyContinue
    }
    if (Test-Path -LiteralPath $b) {
        Write-Host (T 'Не смог удалить build. Закрой проводник в этой папке и удали build вручную.' 'Could not delete build. Close Explorer windows in this folder and delete build by hand.') -ForegroundColor Red
        exit 1
    }
}

# The firmware turns the S3 USB connector into a USB host (flash drive), so while it runs
# the PC sees COM as "device not functioning". Only the ROM loader (BOOT held at reset)
# brings the port back.
function Wait-BootMode([string]$com) {
    Write-Host ''
    Write-Host ((T '{0} не отвечает: прошивка на плате держит разъём USB как хост для флешки.' '{0} does not answer: the firmware on the board uses the USB connector as a flash-drive host.') -f $com) -ForegroundColor Yellow
    Write-Host (T 'Переведи плату в режим загрузчика:' 'Put the board into bootloader mode:') -ForegroundColor Yellow
    Write-Host (T '  1) зажми BOOT;  2) нажми и отпусти RST (или переподключи USB);  3) отпусти BOOT.' '  1) hold BOOT;  2) press and release RST (or replug USB);  3) release BOOT.') -ForegroundColor Yellow
    Write-Host (T 'Потом нажми Enter здесь.' 'Then press Enter here.') -ForegroundColor Yellow
    [void](Read-Host)
    Start-Sleep -Milliseconds 1500
}

function Stop-Monitor([string]$com) {
    Write-Host ((T 'Освобождаю {0}...' 'Freeing {0}...') -f $com) -ForegroundColor Yellow
    Get-CimInstance Win32_Process -ErrorAction SilentlyContinue | Where-Object {
        $cl = $_.CommandLine
        if (-not $cl) { return $false }
        $isPy = $_.Name -match '^(python|pythonw)\.exe$'
        $holds = $cl -match [regex]::Escape($com)
        $mon = $cl -match 'idf_monitor|serial_monitor|miniterm|pyserial'
        return ($isPy -and ($holds -or $mon)) -or ($holds -and $_.Name -match '^(putty|teraterm)\.exe$')
    } | ForEach-Object {
        Write-Host ((T 'закрыл PID {0} {1}' 'closed PID {0} {1}') -f $_.ProcessId, $_.Name) -ForegroundColor DarkGray
        Stop-Process -Id $_.ProcessId -Force -ErrorAction SilentlyContinue
    }
}

Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing
[System.Windows.Forms.Application]::EnableVisualStyles()

$form = New-Object System.Windows.Forms.Form
$form.Text = 'NecRadio'
$form.ClientSize = New-Object System.Drawing.Size 420, 780
$form.StartPosition = 'CenterScreen'
$form.FormBorderStyle = 'FixedDialog'
$form.MaximizeBox = $false
$form.Font = New-Object System.Drawing.Font 'Segoe UI', 10

$y = 12
$lbl1 = New-Object System.Windows.Forms.Label
$lbl1.Text = '1. Плата'
$lbl1.Location = New-Object System.Drawing.Point 16, $y
$lbl1.AutoSize = $true
$form.Controls.Add($lbl1)

$langBox = New-Object System.Windows.Forms.Panel
$langBox.Location = New-Object System.Drawing.Point 196, 6
$langBox.Size = New-Object System.Drawing.Size 208, 26
$rbRu = New-Object System.Windows.Forms.RadioButton
$rbRu.Text = 'Русский'
$rbRu.Location = New-Object System.Drawing.Point 8, 2
$rbRu.AutoSize = $true
$rbEn = New-Object System.Windows.Forms.RadioButton
$rbEn.Text = 'English'
$rbEn.Location = New-Object System.Drawing.Point 108, 2
$rbEn.AutoSize = $true
$rbEn.Checked = $script:LangEn
$rbRu.Checked = -not $script:LangEn
$langBox.Controls.Add($rbRu)
$langBox.Controls.Add($rbEn)
$form.Controls.Add($langBox)
$tipLang = New-Object System.Windows.Forms.ToolTip

$boardBox = New-Object System.Windows.Forms.Panel
$boardBox.Location = New-Object System.Drawing.Point 16, 32
$boardBox.Size = New-Object System.Drawing.Size 388, 28
$rbJc = New-Object System.Windows.Forms.RadioButton
$rbJc.Text = 'JC3248'
$rbJc.Location = New-Object System.Drawing.Point 16, 2
$rbJc.AutoSize = $true
$rbDv = New-Object System.Windows.Forms.RadioButton
$rbDv.Text = 'S3 DevKit'
$rbDv.Location = New-Object System.Drawing.Point 112, 2
$rbDv.AutoSize = $true
$rbBt = New-Object System.Windows.Forms.RadioButton
$rbBt.Text = 'BT-компаньон'
$rbBt.Location = New-Object System.Drawing.Point 228, 2
$rbBt.AutoSize = $true
$rbJc.Checked = $true
$boardBox.Controls.Add($rbJc)
$boardBox.Controls.Add($rbDv)
$boardBox.Controls.Add($rbBt)
$form.Controls.Add($boardBox)

$lbl2 = New-Object System.Windows.Forms.Label
$lbl2.Text = '2. Дисплей'
$lbl2.Location = New-Object System.Drawing.Point 16, 68
$lbl2.AutoSize = $true
$form.Controls.Add($lbl2)
$cbInvert = New-Object System.Windows.Forms.CheckBox
$cbInvert.Text = 'Инверсия цветов'
$cbInvert.Location = New-Object System.Drawing.Point 120, 66
$cbInvert.AutoSize = $true
$form.Controls.Add($cbInvert)
$tipInv = New-Object System.Windows.Forms.ToolTip
$tipInv.SetToolTip($cbInvert, 'Если цвета как на негативе (фон светлый вместо тёмного) — поставь галочку. Модули одного типа бывают разные.')

$hint = New-Object System.Windows.Forms.Label
$hint.Text = 'У JC3248 экран уже стоит на плате, AXS15231B. Список закрыт.'
$hint.Location = New-Object System.Drawing.Point 16, 114
$hint.Size = New-Object System.Drawing.Size 388, 36
$hint.Visible = $false
$form.Controls.Add($hint)

$list = New-Object System.Windows.Forms.ListBox
$list.Location = New-Object System.Drawing.Point 16, 116
$list.Size = New-Object System.Drawing.Size 388, 124
foreach ($d in $Displays) { [void]$list.Items.Add($d.Title) }
$list.SelectedIndex = 0
$form.Controls.Add($list)

$lbl3 = New-Object System.Windows.Forms.Label
$lbl3.Text = '3. Внешний ЦАП'
$lbl3.Location = New-Object System.Drawing.Point 16, 252
$lbl3.AutoSize = $true
$form.Controls.Add($lbl3)

$dacBox = New-Object System.Windows.Forms.Panel
$dacBox.Location = New-Object System.Drawing.Point 16, 272
$dacBox.Size = New-Object System.Drawing.Size 388, 28
$rbDacNo = New-Object System.Windows.Forms.RadioButton
$rbDacNo.Text = 'Нет'
$rbDacNo.Location = New-Object System.Drawing.Point 16, 2
$rbDacNo.AutoSize = $true
$rbDacNo.Checked = $true
$rbDacYes = New-Object System.Windows.Forms.RadioButton
$rbDacYes.Text = 'Да'
$rbDacYes.Location = New-Object System.Drawing.Point 104, 2
$rbDacYes.AutoSize = $true
$dacBox.Controls.Add($rbDacNo)
$dacBox.Controls.Add($rbDacYes)
$form.Controls.Add($dacBox)

$dacNote = New-Object System.Windows.Forms.Label
$dacNote.Text = 'JC3248: Нет — динамик на плате. Да — внешний ЦАП: BCLK 9, DOUT 14, LRC 46.'
$dacNote.Location = New-Object System.Drawing.Point 16, 302
$dacNote.Size = New-Object System.Drawing.Size 388, 36
$form.Controls.Add($dacNote)

$lbl4 = New-Object System.Windows.Forms.Label
$lbl4.Text = '4. Энкодер'
$lbl4.Location = New-Object System.Drawing.Point 16, 344
$lbl4.AutoSize = $true
$form.Controls.Add($lbl4)

$encBox = New-Object System.Windows.Forms.Panel
$encBox.Location = New-Object System.Drawing.Point 16, 364
$encBox.Size = New-Object System.Drawing.Size 388, 28
$rbEncYes = New-Object System.Windows.Forms.RadioButton
$rbEncYes.Text = 'Да'
$rbEncYes.Location = New-Object System.Drawing.Point 16, 2
$rbEncYes.AutoSize = $true
$rbEncYes.Checked = $true
$rbEncNo = New-Object System.Windows.Forms.RadioButton
$rbEncNo.Text = 'Нет'
$rbEncNo.Location = New-Object System.Drawing.Point 104, 2
$rbEncNo.AutoSize = $true
$encBox.Controls.Add($rbEncYes)
$encBox.Controls.Add($rbEncNo)
$form.Controls.Add($encBox)

$script:fs = Load-FlashSettings
$cbInvert.Checked = [bool]$script:fs.Invert
$lbl5 = New-Object System.Windows.Forms.Label
$lbl5.Text = '5. Модули'
$lbl5.Location = New-Object System.Drawing.Point 16, 398
$lbl5.AutoSize = $true
$form.Controls.Add($lbl5)
$cbFm = New-Object System.Windows.Forms.CheckBox
$cbFm.Text = 'FM'
$cbFm.Location = New-Object System.Drawing.Point 32, 420
$cbFm.AutoSize = $true
$cbFm.Checked = $script:fs.Fm
$form.Controls.Add($cbFm)
$cbBtMod = New-Object System.Windows.Forms.CheckBox
$cbBtMod.Text = 'BT-компаньон'
$cbBtMod.Location = New-Object System.Drawing.Point 100, 420
$cbBtMod.AutoSize = $true
$cbBtMod.Checked = $script:fs.Bt
$form.Controls.Add($cbBtMod)
$cbUsb = New-Object System.Windows.Forms.CheckBox
$cbUsb.Text = 'USB-флешка'
$cbUsb.Location = New-Object System.Drawing.Point 236, 420
$cbUsb.AutoSize = $true
$cbUsb.Checked = $script:fs.Usb
$form.Controls.Add($cbUsb)
$tipMod = New-Object System.Windows.Forms.ToolTip
$tipMod.SetToolTip($cbFm, 'FM-приёмник RDA5807M по I2C')
$tipMod.SetToolTip($cbBtMod, 'BT-компаньон: второй ESP32 по UART')
$tipMod.SetToolTip($cbUsb, 'Выкл. — разъём USB остаётся портом компьютера: лог и прошивка без кнопок. Вкл. — флешка FAT32 в разъём USB платы; порт пропадает, прошивать с BOOT + RST.')

$cbErase = New-Object System.Windows.Forms.CheckBox
$cbErase.Text = 'Стереть всю флеш перед прошивкой (WiFi и настройки тоже)'
$lbl6 = New-Object System.Windows.Forms.Label
$lbl6.Text = '6. Кнопки (на GND) и ИК-пульт'
$lbl6.Location = New-Object System.Drawing.Point 16, 450
$lbl6.AutoSize = $true
$form.Controls.Add($lbl6)
$lblBn = New-Object System.Windows.Forms.Label
$lblBn.Text = 'Кнопок'
$lblBn.Location = New-Object System.Drawing.Point 32, 476
$lblBn.AutoSize = $true
$form.Controls.Add($lblBn)
$cmbBtnN = New-Object System.Windows.Forms.ComboBox
$cmbBtnN.DropDownStyle = 'DropDownList'
$cmbBtnN.Location = New-Object System.Drawing.Point 96, 472
$cmbBtnN.Size = New-Object System.Drawing.Size 50, 26
foreach ($i in 0..3) { [void]$cmbBtnN.Items.Add([string]$i) }
$cmbBtnN.SelectedIndex = [int]$script:fs.Btns
$form.Controls.Add($cmbBtnN)
$cbIr = New-Object System.Windows.Forms.CheckBox
$cbIr.Text = 'ИК-пульт NEC (VS1838)'
$cbIr.Location = New-Object System.Drawing.Point 170, 474
$cbIr.AutoSize = $true
$cbIr.Checked = $script:fs.Ir
$form.Controls.Add($cbIr)
$tipHw = New-Object System.Windows.Forms.ToolTip
$tipHw.SetToolTip($cbIr, 'Приёмник VS1838/TSOP: OUT на GPIO, VCC 3.3 В. Пульты NEC (почти все дешёвые): громкость, пред./след., play/pause.')
$tipHw.SetToolTip($cmbBtnN, 'Только DevKit. Кнопка между GPIO и GND, подтяжка внутренняя. Пины — справа.')
$script:actCmb = @()
for ($i = 0; $i -lt 3; $i++) {
    $c = New-Object System.Windows.Forms.ComboBox
    $c.DropDownStyle = 'DropDownList'
    $c.Location = New-Object System.Drawing.Point (32 + $i * 126), 504
    $c.Size = New-Object System.Drawing.Size 120, 26
    $c.DropDownWidth = 230
    foreach ($a in $BtnActs) { [void]$c.Items.Add($a.Text) }
    $sel = 0
    for ($k = 0; $k -lt $BtnActs.Count; $k++) { if ($BtnActs[$k].Id -eq $script:fs.Acts[$i]) { $sel = $k } }
    $c.SelectedIndex = $sel
    $tipHw.SetToolTip($c, ('Кнопка {0}' -f ($i + 1)))
    $form.Controls.Add($c)
    $script:actCmb += $c
}

$cbErase.Location = New-Object System.Drawing.Point 16, 542
$cbErase.AutoSize = $true
$cbErase.Checked = $false
$form.Controls.Add($cbErase)
$tipErase = New-Object System.Windows.Forms.ToolTip
$tipErase.SetToolTip($cbErase, 'Выкл. — WiFi, громкость, будильник и прочие настройки сохраняются. Вкл. — плата как новая: WiFi заново через точку доступа. Станции, hello и обои всё равно берутся из папки data.')

$lblPort = New-Object System.Windows.Forms.Label
$lblPort.Text = 'Порт'
$lblPort.Location = New-Object System.Drawing.Point 16, 578
$lblPort.AutoSize = $true
$form.Controls.Add($lblPort)

$combo = New-Object System.Windows.Forms.ComboBox
$combo.Location = New-Object System.Drawing.Point 70, 574
$combo.Size = New-Object System.Drawing.Size 334, 28
$combo.DropDownStyle = 'DropDownList'
$form.Controls.Add($combo)

$ports = @(Get-Ports)
$script:portList = @($ports)
if ($ports.Count -eq 0) {
    [void]$combo.Items.Add('плата не найдена')
    $combo.SelectedIndex = 0
    $combo.Enabled = $false
} else {
    foreach ($p in $ports) { [void]$combo.Items.Add((Get-PortLabel $p)) }
    $prefer = 0
    for ($i = 0; $i -lt $ports.Count; $i++) {
        if ($ports[$i].Kind -eq 'JC3248') { $prefer = $i }
    }
    $combo.SelectedIndex = $prefer
}

$pinPanel = New-Object System.Windows.Forms.Panel
$pinPanel.Location = New-Object System.Drawing.Point 424, 12
$pinPanel.Size = New-Object System.Drawing.Size 470, 670
$pinPanel.Visible = $false
$form.Controls.Add($pinPanel)
$pinTitle = New-Object System.Windows.Forms.Label
$pinTitle.Text = 'Пины DevKit (GPIO)'
$pinTitle.Location = New-Object System.Drawing.Point 0, 0
$pinTitle.AutoSize = $true
$pinPanel.Controls.Add($pinTitle)
$cbSd = New-Object System.Windows.Forms.CheckBox
$cbSd.Text = 'SD-карта'
$cbSd.Location = New-Object System.Drawing.Point 130, 24
$cbSd.AutoSize = $true
$cbSd.Checked = $script:fs.Sd
$pinPanel.Controls.Add($cbSd)
$cbSdBus = New-Object System.Windows.Forms.CheckBox
$cbSdBus.Text = 'SD на своей шине SPI'
$cbSdBus.Location = New-Object System.Drawing.Point 250, 24
$cbSdBus.AutoSize = $true
$cbSdBus.Checked = $script:fs.SdBus
$pinPanel.Controls.Add($cbSdBus)
$cbTouch = New-Object System.Windows.Forms.CheckBox
$cbTouch.Text = 'Тач XPT2046'
$cbTouch.Location = New-Object System.Drawing.Point 0, 24
$cbTouch.AutoSize = $true
$cbTouch.Checked = $script:fs.Touch
$pinPanel.Controls.Add($cbTouch)
$tipSd = New-Object System.Windows.Forms.ToolTip
$tipSd.SetToolTip($cbTouch, 'Сенсорная плёнка на экране 2.4" (T_CS, T_IRQ; T_CLK/DIN/DO — на шине экрана). Выкл. — тача нет, пины свободны (например, CS экрана на GPIO7, как в Universal).')
$tipSd.SetToolTip($cbSd, 'Выкл. — карты нет, её пины свободны.')
$tipSd.SetToolTip($cbSdBus, 'Выкл. — карта на шине экрана (SCK/MOSI/MISO общие, свой только CS). Вкл. — отдельные SCK/MOSI/MISO (SPI3).')
$script:pinNud = @{}
$script:pinLbl = @{}
# pin controls are NumericUpDown, or a ComboBox (index 0 = -1) for pins with a "None" choice
function Get-PinValue([string]$key) {
    $c = $script:pinNud[$key]
    if ($c -is [System.Windows.Forms.ComboBox]) { return [int]$c.SelectedIndex - 1 }
    return [int]$c.Value
}
function Set-PinValue([string]$key, [int]$v) {
    $c = $script:pinNud[$key]
    if ($c -is [System.Windows.Forms.ComboBox]) { $c.SelectedIndex = [Math]::Max(0, [Math]::Min(49, $v + 1)) }
    else { $c.Value = [decimal]$v }
}
$pinRows = [Math]::Ceiling($PinDefs.Count / 2)
$i = 0
foreach ($d in $PinDefs) {
    $col = [int][Math]::Floor($i / $pinRows)
    $px = $col * 236
    $py0 = 54 + ($i % $pinRows) * 28
    $l = New-Object System.Windows.Forms.Label
    $l.Text = $d.Title
    $l.Location = New-Object System.Drawing.Point $px, ($py0 + 3)
    $l.Size = New-Object System.Drawing.Size 140, 22
    $pinPanel.Controls.Add($l)
    $script:pinLbl[$d.Key] = $l
    if ($d.None) {
        # list: first the "no GPIO" choice (-1, e.g. display RST on the board EN pin), then GPIO 0..48
        $n = New-Object System.Windows.Forms.ComboBox
        $n.DropDownStyle = 'DropDownList'
        [void]$n.Items.Add($d.None)
        foreach ($g in 0..48) { [void]$n.Items.Add([string]$g) }
        $n.SelectedIndex = [Math]::Max(0, [Math]::Min(49, [int]$script:fs.Pins[$d.Key] + 1))
    } else {
        $n = New-Object System.Windows.Forms.NumericUpDown
        $n.Minimum = 0
        $n.Maximum = 48
        $n.Value = [decimal]$script:fs.Pins[$d.Key]
    }
    $n.Location = New-Object System.Drawing.Point ($px + 144), $py0
    $n.Size = New-Object System.Drawing.Size 70, 24
    $pinPanel.Controls.Add($n)
    $script:pinNud[$d.Key] = $n
    $i++
}
$py0 = 54 + $pinRows * 28
$pinReset = New-Object System.Windows.Forms.Button
$pinReset.Text = 'По умолчанию'
$pinReset.Location = New-Object System.Drawing.Point 0, ($py0 + 6)
$pinReset.Size = New-Object System.Drawing.Size 450, 30
$pinReset.Add_Click({ foreach ($d in $PinDefs) { Set-PinValue $d.Key $d.Def } })
$pinPanel.Controls.Add($pinReset)
$cbFmI2s = New-Object System.Windows.Forms.CheckBox
$cbFmI2s.Text = 'FM-звук в ЦАП по I2S (RDA5807FP)'
$cbFmI2s.Location = New-Object System.Drawing.Point 0, ($py0 + 46)
$cbFmI2s.AutoSize = $true
$cbFmI2s.Checked = [bool]$script:fs.FmI2s
$pinPanel.Controls.Add($cbFmI2s)
$tipSd.SetToolTip($cbFmI2s, 'Только чип RDA5807FP (у M нет I2S). Ножки чипа: GPIO3 (SCK) -> ЦАП BCK, GPIO1 (WS) -> ЦАП LCK, GPIO2 (SD) -> пин «FM I2S SD». Выкл. — аналоговый выход L/R, как у RDA5807M.')

# JC3248: only the header pins move; panel, touch, SD, backlight and speaker are on the board
$jcPanel = New-Object System.Windows.Forms.Panel
$jcPanel.Location = New-Object System.Drawing.Point 424, 12
$jcPanel.Size = New-Object System.Drawing.Size 470, 670
$jcPanel.Visible = $false
$form.Controls.Add($jcPanel)
$jcTitle = New-Object System.Windows.Forms.Label
$jcTitle.Text = 'Пины JC3248 (GPIO)'
$jcTitle.Location = New-Object System.Drawing.Point 0, 0
$jcTitle.AutoSize = $true
$jcPanel.Controls.Add($jcTitle)
$jcNote = New-Object System.Windows.Forms.Label
$jcNote.Text = 'Экран, тач, SD, подсветка и динамик разведены на плате, их пины не меняются.'
$jcNote.Location = New-Object System.Drawing.Point 0, 24
$jcNote.Size = New-Object System.Drawing.Size 460, 40
$jcPanel.Controls.Add($jcNote)
$script:jcNud = @{}
$script:jcLbl = @{}
$jcRows = [Math]::Ceiling($JcPinDefs.Count / 2)
$i = 0
foreach ($d in $JcPinDefs) {
    $col = [int][Math]::Floor($i / $jcRows)
    $px = $col * 236
    $py0 = 70 + ($i % $jcRows) * 28
    $l = New-Object System.Windows.Forms.Label
    $l.Text = $d.Title
    $l.Location = New-Object System.Drawing.Point $px, ($py0 + 3)
    $l.Size = New-Object System.Drawing.Size 140, 22
    $jcPanel.Controls.Add($l)
    $script:jcLbl[$d.Key] = $l
    $n = New-Object System.Windows.Forms.NumericUpDown
    $n.Minimum = 0
    $n.Maximum = 48
    $n.Value = [decimal][Math]::Max(0, [Math]::Min(48, [int]$script:fs.JcPins[$d.Key]))
    $n.Location = New-Object System.Drawing.Point ($px + 144), $py0
    $n.Size = New-Object System.Drawing.Size 70, 24
    $jcPanel.Controls.Add($n)
    $script:jcNud[$d.Key] = $n
    $i++
}
$jcReset = New-Object System.Windows.Forms.Button
$jcReset.Text = 'По умолчанию'
$jcReset.Location = New-Object System.Drawing.Point 0, (70 + $jcRows * 28 + 6)
$jcReset.Size = New-Object System.Drawing.Size 450, 30
$jcReset.Add_Click({ foreach ($d in $JcPinDefs) { $script:jcNud[$d.Key].Value = [decimal]$d.Def } })
$jcPanel.Controls.Add($jcReset)

function Get-PinGroups {
    $n = $cmbBtnN.SelectedIndex
    return @{
        enc = [bool]$rbEncYes.Checked
        fm  = [bool]$cbFm.Checked
        bt  = [bool]$cbBtMod.Checked
        b1  = ($n -ge 1)
        b2  = ($n -ge 2)
        b3  = ($n -ge 3)
        ir  = [bool]$cbIr.Checked
        fmi2s = ([bool]$cbFm.Checked -and [bool]$cbFmI2s.Checked)
        touch = [bool]$cbTouch.Checked
        sd  = [bool]$cbSd.Checked
        sdbus = ([bool]$cbSd.Checked -and [bool]$cbSdBus.Checked)
        dac = [bool]$rbDacYes.Checked
    }
}
function Sync-PinEnable {
    $g = Get-PinGroups
    foreach ($d in $PinDefs) {
        $script:pinNud[$d.Key].Enabled = ($d.Grp -eq '') -or [bool]$g[$d.Grp]
    }
    foreach ($d in $JcPinDefs) {
        $script:jcNud[$d.Key].Enabled = ($d.Grp -eq '') -or [bool]$g[$d.Grp]
    }
    $dv = -not $rbBt.Checked
    $cmbBtnN.Enabled = $dv
    $lblBn.Enabled = $dv
    for ($i = 0; $i -lt 3; $i++) {
        $script:actCmb[$i].Enabled = $dv -and ($cmbBtnN.SelectedIndex -gt $i)
    }
    $cbIr.Enabled = -not $rbBt.Checked
    $cbSdBus.Enabled = $cbSd.Checked
    $cbFmI2s.Enabled = $cbFm.Checked
    $cbIr.Text = (T 'ИК-пульт NEC (VS1838)' 'NEC IR remote (VS1838)')
}
$cbFm.Add_CheckedChanged({ Sync-PinEnable })
$cbBtMod.Add_CheckedChanged({
    # companion switched on: put it on the DevKit header pins marked TX / RX
    if ($cbBtMod.Checked) {
        $script:pinNud['BT_UART_TX'].Value = [decimal]$DvBtTx
        $script:pinNud['BT_UART_RX'].Value = [decimal]$DvBtRx
    }
    Sync-PinEnable
})
$rbEncYes.Add_CheckedChanged({ Sync-PinEnable })
$cmbBtnN.Add_SelectedIndexChanged({ Sync-PinEnable })
$cbIr.Add_CheckedChanged({ Sync-PinEnable })
$cbSd.Add_CheckedChanged({ Sync-PinEnable })
$cbTouch.Add_CheckedChanged({ Sync-PinEnable })
$cbSdBus.Add_CheckedChanged({ Sync-PinEnable })
$cbFmI2s.Add_CheckedChanged({ Sync-PinEnable })
$rbDacYes.Add_CheckedChanged({ Sync-PinEnable })

$start = New-Object System.Windows.Forms.Button
$start.Text = 'Старт'
$start.Location = New-Object System.Drawing.Point 16, 628
$start.Size = New-Object System.Drawing.Size 388, 36
$form.Controls.Add($start)
$form.AcceptButton = $start

$btnMerge = New-Object System.Windows.Forms.Button
$btnMerge.Text = 'Собрать merge-bin (полная прошивка)'
$btnMerge.Location = New-Object System.Drawing.Point 16, 670
$btnMerge.Size = New-Object System.Drawing.Size 388, 36
$form.Controls.Add($btnMerge)

$btnOta = New-Object System.Windows.Forms.Button
$btnOta.Text = 'Собрать bin для обновления'
$btnOta.Location = New-Object System.Drawing.Point 16, 712
$btnOta.Size = New-Object System.Drawing.Size 388, 36
$form.Controls.Add($btnOta)
$tipOta = New-Object System.Windows.Forms.ToolTip
$tipOta.SetToolTip($btnOta, 'Один bin для всех радио этого типа (JC3248 или DevKit): пины, дисплей, опции и язык радио берёт из своей памяти (их туда записала полная прошивка). Здесь выбери только тип модуля.')

function Update-BoardUi {
    $isJc = $rbJc.Checked
    $isBt = $rbBt.Checked
    $list.Enabled = -not $isJc -and -not $isBt
    $cbInvert.Enabled = $rbDv.Checked
    $hint.Visible = $isJc
    $dacBox.Enabled = -not $isBt
    $encBox.Enabled = -not $isBt
    $cbFm.Enabled = -not $isBt
    $cbBtMod.Enabled = -not $isBt
    $cbUsb.Enabled = -not $isBt
    $isDv = $rbDv.Checked
    $pinPanel.Visible = $isDv
    $jcPanel.Visible = $isJc
    $form.ClientSize = New-Object System.Drawing.Size $(if ($isDv -or $isJc) { 900 } else { 420 }), 780
    $btnMerge.Enabled = -not $isBt
    $btnOta.Enabled = -not $isBt
    Sync-PinEnable
    if ($isBt) {
        $dacNote.Text = (T 'BT-компаньон: второй ESP32 (не S3). Готовая прошивка из bt-companion. Экран, ЦАП и энкодер не нужны.' 'BT companion: a second ESP32 (not S3). Ready-made image from bt-companion. No display, DAC or encoder needed.')
        for ($i = 0; $i -lt $script:portList.Count; $i++) {
            if ($script:portList[$i].Kind -eq 'DevKit') { $combo.SelectedIndex = $i }
        }
        return
    }
    if ($isJc) {
        $dacNote.Text = (T 'JC3248: Нет — динамик на плате. Да — внешний ЦАП, пины справа (по умолчанию BCK 9, LCK 46, DIN 14).' 'JC3248: No = speaker on the board. Yes = external DAC, pins on the right (default BCK 9, LCK 46, DIN 14).')
        for ($i = 0; $i -lt $script:portList.Count; $i++) {
            if ($script:portList[$i].Kind -eq 'JC3248') { $combo.SelectedIndex = $i }
        }
    } else {
        $dacNote.Text = (T 'DevKit: ЦАП один, BCK 41, LCK 42, DIN 40. «Да» и «Нет» звук не глушат.' 'DevKit: one DAC, BCK 41, LCK 42, DIN 40. Both Yes and No keep the sound on.')
        for ($i = 0; $i -lt $script:portList.Count; $i++) {
            if ($script:portList[$i].Kind -eq 'DevKit') { $combo.SelectedIndex = $i }
        }
    }
}
$rbJc.Add_CheckedChanged({ Update-BoardUi })
$rbDv.Add_CheckedChanged({ Update-BoardUi })
$rbBt.Add_CheckedChanged({ Update-BoardUi })

# all window texts in the chosen language (the switch also selects the firmware language)
function Apply-Lang {
    $form.Text = (T 'NecRadio — прошивальщик' 'NecRadio — flasher')
    $tipLang.SetToolTip($rbRu, 'Язык экрана и веб-интерфейса прошивки (и этого окна)')
    $tipLang.SetToolTip($rbEn, 'Firmware display and web interface language (and this window)')
    $lbl1.Text = (T '1. Плата' '1. Board')
    $rbBt.Text = (T 'BT-компаньон' 'BT companion')
    $lbl2.Text = (T '2. Дисплей' '2. Display')
    $cbInvert.Text = (T 'Инверсия цветов' 'Invert colours')
    $tipInv.SetToolTip($cbInvert, (T 'Если цвета как на негативе (фон светлый вместо тёмного) — поставь галочку. Модули одного типа бывают разные.' 'Tick it if the colours look like a negative (light background instead of dark). Modules of the same type differ.'))
    $hint.Text = (T 'У JC3248 экран уже стоит на плате, AXS15231B. Список закрыт.' 'JC3248 has its panel on the board (AXS15231B). The list is locked.')
    $lbl3.Text = (T '3. Внешний ЦАП' '3. External DAC')
    $rbDacNo.Text = (T 'Нет' 'No')
    $rbDacYes.Text = (T 'Да' 'Yes')
    $lbl4.Text = (T '4. Энкодер' '4. Encoder')
    $rbEncYes.Text = (T 'Да' 'Yes')
    $rbEncNo.Text = (T 'Нет' 'No')
    $lbl5.Text = (T '5. Модули' '5. Modules')
    $cbBtMod.Text = (T 'BT-компаньон' 'BT companion')
    $cbUsb.Text = (T 'USB-флешка' 'USB drive')
    $tipMod.SetToolTip($cbFm, (T 'FM-приёмник RDA5807M по I2C' 'RDA5807M FM receiver on I2C'))
    $tipMod.SetToolTip($cbBtMod, (T 'BT-компаньон: второй ESP32 по UART' 'BT companion: a second ESP32 on UART'))
    $btTip = (T ('BT-компаньон на пинах DevKit с надписями TX (GPIO{0}) и RX (GPIO{1}). Провода крест-накрест: TX радио -> RX компаньона, RX радио -> TX компаньона, GND общий. Пока к разъёму UART подключён компьютер, компаньон отключай.' -f $DvBtTx, $DvBtRx) ('BT companion on the DevKit header pins marked TX (GPIO{0}) and RX (GPIO{1}). Cross the wires: radio TX -> companion RX, radio RX -> companion TX, common GND. Unplug the companion while a PC is on the UART connector.' -f $DvBtTx, $DvBtRx))
    foreach ($k in 'BT_UART_TX', 'BT_UART_RX') { $tipMod.SetToolTip($script:pinLbl[$k], $btTip); $tipMod.SetToolTip($script:pinNud[$k], $btTip) }
    $tipMod.SetToolTip($cbUsb, (T 'Выкл. — разъём USB остаётся портом компьютера: лог и прошивка без кнопок. Вкл. — флешка FAT32 в разъём USB платы; порт пропадает, прошивать с BOOT + RST.' 'Off = the USB connector stays a PC port: log and flashing without buttons. On = a FAT32 flash drive in the board USB connector; the port disappears, flash with BOOT + RST.'))
    $cbErase.Text = (T 'Стереть всю флеш перед прошивкой (WiFi и настройки тоже)' 'Erase the whole flash first (WiFi and settings too)')
    $tipErase.SetToolTip($cbErase, (T 'Выкл. — WiFi, громкость, будильник и прочие настройки сохраняются. Вкл. — плата как новая: WiFi заново через точку доступа. Станции, hello и обои всё равно берутся из папки data.' 'Off = WiFi, volume, alarm and other settings are kept. On = the board is like new: set up WiFi again via the access point. Stations, hello and wallpaper still come from the data folder.'))
    $lbl6.Text = (T '6. Кнопки (на GND) и ИК-пульт' '6. Buttons (to GND) and IR remote')
    $lblBn.Text = (T 'Кнопок' 'Buttons')
    $tipHw.SetToolTip($cbIr, (T 'Приёмник VS1838/TSOP: OUT на GPIO, VCC 3.3 В. Пульты NEC (почти все дешёвые): громкость, пред./след., play/pause.' 'VS1838/TSOP receiver: OUT to a GPIO, VCC 3.3 V. NEC remotes (almost all cheap ones): volume, prev/next, play/pause.'))
    $tipHw.SetToolTip($cmbBtnN, (T 'Кнопка между GPIO и GND, подтяжка внутренняя. Пины — справа. На JC3248 кнопка 1 по умолчанию — BOOT на плате (GPIO0).' 'Button between GPIO and GND, internal pull-up. Pins are on the right. On JC3248 button 1 defaults to the BOOT key on the board (GPIO0).'))
    for ($i = 0; $i -lt $script:actCmb.Count; $i++) {
        $c = $script:actCmb[$i]
        $sel = $c.SelectedIndex
        $c.Items.Clear()
        foreach ($a in $BtnActs) { [void]$c.Items.Add((Get-ActText $a)) }
        $c.SelectedIndex = [Math]::Max(0, $sel)
        $tipHw.SetToolTip($c, ((T 'Кнопка {0}' 'Button {0}') -f ($i + 1)))
    }
    $lblPort.Text = (T 'Порт' 'Port')
    $sel = $combo.SelectedIndex
    $combo.Items.Clear()
    if ($script:portList.Count -eq 0) {
        [void]$combo.Items.Add((T 'плата не найдена' 'no board found'))
        $combo.SelectedIndex = 0
    } else {
        foreach ($p in $script:portList) { [void]$combo.Items.Add((Get-PortLabel $p)) }
        $combo.SelectedIndex = [Math]::Max(0, $sel)
    }
    $pinTitle.Text = (T 'Пины DevKit (GPIO)' 'DevKit pins (GPIO)')
    $cbSd.Text = (T 'SD-карта' 'SD card')
    $cbSdBus.Text = (T 'SD на своей шине SPI' 'SD on its own SPI bus')
    $cbTouch.Text = (T 'Тач XPT2046' 'XPT2046 touch')
    $cbFmI2s.Text = (T 'FM-звук в ЦАП по I2S (RDA5807FP)' 'FM sound to the DAC via I2S (RDA5807FP)')
    $tipSd.SetToolTip($cbFmI2s, (T 'Только чип RDA5807FP (у M нет I2S). Ножки чипа: GPIO3 (SCK) -> ЦАП BCK, GPIO1 (WS) -> ЦАП LCK, GPIO2 (SD) -> пин «FM I2S SD». Выкл. — аналоговый выход L/R, как у RDA5807M.' 'RDA5807FP chip only (the M has no I2S). Chip pins: GPIO3 (SCK) -> DAC BCK, GPIO1 (WS) -> DAC LCK, GPIO2 (SD) -> the "FM I2S SD" pin. Off = analog L/R output, as on the RDA5807M.'))
    $tipSd.SetToolTip($cbTouch, (T 'Сенсорная плёнка на экране 2.4" (T_CS, T_IRQ; T_CLK/DIN/DO — на шине экрана). Выкл. — тача нет, пины свободны (например, CS экрана на GPIO7, как в Universal).' 'Touch film on the 2.4" display (T_CS, T_IRQ; T_CLK/DIN/DO share the display bus). Off = no touch, its pins are free (e.g. display CS on GPIO7, as in Universal).'))
    $tipSd.SetToolTip($cbSd, (T 'Выкл. — карты нет, её пины свободны.' 'Off = no card, its pins are free.'))
    $tipSd.SetToolTip($cbSdBus, (T 'Выкл. — карта на шине экрана (SCK/MOSI/MISO общие, свой только CS). Вкл. — отдельные SCK/MOSI/MISO (SPI3).' 'Off = the card shares the display bus (common SCK/MOSI/MISO, own CS only). On = separate SCK/MOSI/MISO (SPI3).'))
    foreach ($d in $PinDefs) { $script:pinLbl[$d.Key].Text = (Get-PinTitle $d) }
    $pinReset.Text = (T 'По умолчанию' 'Defaults')
    $jcTitle.Text = (T 'Пины JC3248 (GPIO)' 'JC3248 pins (GPIO)')
    $jcNote.Text = (T 'Экран, тач, SD, подсветка и динамик разведены на плате, их пины не меняются.' 'Display, touch, SD, backlight and speaker are wired on the board; their pins do not move.')
    foreach ($d in $JcPinDefs) { $script:jcLbl[$d.Key].Text = (Get-PinTitle $d) }
    $jcReset.Text = (T 'По умолчанию' 'Defaults')
    $start.Text = (T 'Старт' 'Start')
    $btnMerge.Text = (T 'Собрать merge-bin (полная прошивка)' 'Build merge-bin (full image)')
    $btnOta.Text = (T 'Собрать bin для обновления' 'Build update bin')
    $tipOta.SetToolTip($btnOta, (T 'Один bin для всех радио этого типа (JC3248 или DevKit): пины, дисплей, опции и язык радио берёт из своей памяти (их туда записала полная прошивка). Здесь выбери только тип модуля.' 'One bin for every radio of this type (JC3248 or DevKit): the radio keeps its own pins, display, options and language (saved there by the full flash). Only pick the module type here.'))
    Update-BoardUi
}
$rbEn.Add_CheckedChanged({ $script:LangEn = [bool]$rbEn.Checked; Apply-Lang })
Apply-Lang

function Close-WithJob([string]$job) {
    $needPort = $job -eq 'flash'
    if ($needPort -and $script:portList.Count -eq 0) {
        [System.Windows.Forms.MessageBox]::Show((T 'Подключи плату по USB.' 'Connect the board over USB.'), 'NecRadio')
        return
    }
    $board = 'DevKit'
    if ($rbJc.Checked) { $board = 'JC3248' }
    if ($rbBt.Checked) { $board = 'BT' }
    $disp = 'DISP_ILI9341'
    # update bin: universal (pins / display / options come from each radio's NVS), so
    # neither a display nor valid pins are required here
    $isOta = $job -eq 'ota'
    if ($board -eq 'DevKit' -and $isOta -and $list.SelectedIndex -ge 0) {
        $disp = $Displays[$list.SelectedIndex].Id
    } elseif ($board -eq 'DevKit' -and -not $isOta) {
        if ($list.SelectedIndex -lt 0) {
            [System.Windows.Forms.MessageBox]::Show((T 'Выбери дисплей.' 'Pick a display.'), 'NecRadio')
            return
        }
        $disp = $Displays[$list.SelectedIndex].Id
    }
    $port = $null
    if ($needPort) {
        $port = $script:portList[$combo.SelectedIndex]
        if ($port.Com -notmatch '^COM\d+$') {
            [System.Windows.Forms.MessageBox]::Show((T 'Порт не распознан. Закрой окно и открой прошивальщик снова.' 'Unknown port. Close the window and start the flasher again.'), 'NecRadio')
            return
        }
    }
    $expect = 'DevKit'
    if ($board -eq 'JC3248') { $expect = 'JC3248' }
    # BT companion is a classic ESP32 behind a CP210x/CH34x bridge, like most DevKits
    if ($needPort -and $port.Kind -ne 'unknown' -and $port.Kind -ne $expect) {
        $ask = [System.Windows.Forms.MessageBox]::Show(
            ((T 'В окне выбрана {0}, а {1} похож на {2}. Прошить всё равно?' '{0} is selected, but {1} looks like {2}. Flash anyway?') -f $board, $port.Com, $port.Kind),
            'NecRadio', 'YesNo')
        if ($ask -ne 'Yes') { return }
    }
    $pins = @{}
    foreach ($d in $PinDefs) { $pins[$d.Key] = Get-PinValue $d.Key }
    $jcPins = @{}
    foreach ($d in $JcPinDefs) { $jcPins[$d.Key] = [int]$script:jcNud[$d.Key].Value }
    if ($board -eq 'JC3248' -and -not $isOta) {
        $bad = Test-JcPins $jcPins (Get-PinGroups)
        if ($bad) {
            [System.Windows.Forms.MessageBox]::Show(((T 'Пины JC3248: {0}' 'JC3248 pins: {0}') -f $bad), 'NecRadio')
            return
        }
    }
    if ($board -eq 'DevKit' -and -not $isOta) {
        $bad = Test-DevkitPins $pins (Get-PinGroups)
        if ($bad) {
            [System.Windows.Forms.MessageBox]::Show(((T 'Пины DevKit: {0}' 'DevKit pins: {0}') -f $bad), 'NecRadio')
            return
        }
    }
    $hw = @{
        Btns = $(if ($board -ne 'BT') { [int]$cmbBtnN.SelectedIndex } else { 0 })
        Acts = @($script:actCmb | ForEach-Object { $BtnActs[$_.SelectedIndex].Id })
        Ir   = [bool]$cbIr.Checked
        Usb  = [bool]$cbUsb.Checked
        Sd   = [bool]$cbSd.Checked
        SdBus = [bool]$cbSdBus.Checked
        Touch = [bool]$cbTouch.Checked
        Invert = [bool]$cbInvert.Checked
        FmI2s = ($board -eq 'DevKit' -and [bool]$cbFmI2s.Checked)
        JcPins = $jcPins
    }
    if ($board -ne 'BT') {
        $hwSave = @{ Btns = [int]$cmbBtnN.SelectedIndex; Acts = $hw.Acts; Ir = $hw.Ir; Usb = $hw.Usb; Sd = $hw.Sd; SdBus = $hw.SdBus; Touch = $hw.Touch; Invert = $hw.Invert; FmI2s = [bool]$cbFmI2s.Checked; JcPins = $jcPins }
        Save-FlashSettings ([bool]$cbFm.Checked) ([bool]$cbBtMod.Checked) $pins $hwSave
    }
    $script:picked = @{
        Hw    = $hw
        Fm    = [bool]$cbFm.Checked
        BtMod = [bool]$cbBtMod.Checked
        Pins  = $pins
        Board = $board
        Disp  = $disp
        Dac   = [bool]$rbDacYes.Checked
        Enc   = [bool]$rbEncYes.Checked
        Erase = [bool]$cbErase.Checked
        Com   = $(if ($port) { $port.Com } else { '' })
        Job   = $job
    }
    $form.DialogResult = [System.Windows.Forms.DialogResult]::OK
    $form.Close()
}
$start.Add_Click({ Close-WithJob 'flash' })
$btnMerge.Add_Click({ Close-WithJob 'merge' })
$btnOta.Add_Click({ Close-WithJob 'ota' })

$dialog = $form.ShowDialog()
if ($dialog -ne [System.Windows.Forms.DialogResult]::OK -or -not $script:picked) {
    exit 0
}

$picked = $script:picked
Write-Host ''
Write-Host 'NecRadio' -ForegroundColor Cyan

function Enter-IdfEnv {
    $export = Join-Path $IdfPath 'export.ps1'
    if (Test-Path -LiteralPath $export) {
        . $export *> $null
    }
    $py = Get-IdfPython
    if (-not $py) {
        $py = Install-IdfPythonEnv
    }
    if (-not $py) {
        Write-Host (T 'Python IDF не найден. Это не python.org — нужна виртуалка Espressif.' 'IDF Python not found. Not python.org - the Espressif virtual env is needed.') -ForegroundColor Red
        Write-Host (T 'Пуск → ESP-IDF 5.5 PowerShell Environment. Если ярлыка нет — установка IDF без Tools.' 'Start -> ESP-IDF 5.5 PowerShell Environment. No shortcut = IDF was installed without Tools.') -ForegroundColor Yellow
        Write-Host (T 'Повтори Espressif Installer → Modify → ESP-IDF v5.5.6 + ESP-IDF Tools + Python + chip ESP32-S3.' 'Run the Espressif Installer again -> Modify -> ESP-IDF v5.5.6 + ESP-IDF Tools + Python + chip ESP32-S3.') -ForegroundColor Yellow
        Write-Host (T 'Проверь папки: C:\Espressif\tools\python_env  и  %USERPROFILE%\.espressif\python_env' 'Check the folders: C:\Espressif\tools\python_env  and  %USERPROFILE%\.espressif\python_env') -ForegroundColor Yellow
        Write-Host (T 'Либо поставь Python 3.11 с python.org (галочка Add python.exe to PATH) и:' 'Or install Python 3.11 from python.org (tick Add python.exe to PATH) and run:') -ForegroundColor Yellow
        Write-Host ('  python "{0}" install-python-env' -f (Join-Path $IdfPath 'tools\idf_tools.py')) -ForegroundColor Cyan
        exit 1
    }
    Use-IdfTools $py $IdfPath
    return $py
}

if ($picked.Board -eq 'BT') {
    # Bluetooth companion: classic ESP32, ready-made image, no build
    $img = Join-Path $PSScriptRoot 'bt-companion\NecRadioBT.merged.bin'
    if (-not (Test-Path -LiteralPath $img)) {
        Write-Host ((T 'Нет готовой прошивки компаньона: {0}' 'Companion image missing: {0}') -f $img) -ForegroundColor Red
        exit 1
    }
    Write-Host ((T 'BT-компаньон (ESP32)   {0}   стереть {1}' 'BT companion (ESP32)   {0}   erase {1}') -f $picked.Com, (YN $picked.Erase))
    $py = Enter-IdfEnv
    Stop-Monitor $picked.Com
    Start-Sleep -Milliseconds 800
    $esp = @('-m', 'esptool', '--chip', 'esp32', '-p', $picked.Com, '-b', '460800',
             '--before', 'default_reset', '--after', 'hard_reset')
    if ($picked.Erase) {
        Write-Host (T 'Стираю всю флеш компаньона...' 'Erasing the whole companion flash...') -ForegroundColor Yellow
        & $py @esp erase_flash
        if ($LASTEXITCODE -ne 0) {
            Write-Host (T 'Не стёрлась флеш. Закрой монитор порта и повтори.' 'Flash erase failed. Close the serial monitor and try again.') -ForegroundColor Red
            exit $LASTEXITCODE
        }
    }
    Write-Host ((T 'Прошиваю компаньон {0} ...' 'Flashing the companion on {0} ...') -f $picked.Com) -ForegroundColor Cyan
    & $py @esp write_flash 0x0 $img
    if ($LASTEXITCODE -ne 0) {
        Stop-Monitor $picked.Com
        Start-Sleep -Milliseconds 1000
        Write-Host (T 'Ещё раз...' 'Once more...') -ForegroundColor Yellow
        & $py @esp write_flash 0x0 $img
    }
    if ($LASTEXITCODE -ne 0) {
        Write-Host (T 'Прошивка компаньона не удалась. Это точно ESP32 (не S3)? Зажми BOOT при подключении.' 'Companion flashing failed. Is it really an ESP32 (not S3)? Hold BOOT while connecting.') -ForegroundColor Red
        exit $LASTEXITCODE
    }
    Write-Host ((T 'Готово, компаньон на {0} прошит.' 'Done, the companion on {0} is flashed.') -f $picked.Com) -ForegroundColor Green
    exit 0
}

Write-Host ((T 'Плата {0}   экран {1}   ЦАП {2}   энкодер {3}   {4}' 'Board {0}   display {1}   DAC {2}   encoder {3}   {4}') -f `
    $picked.Board, $(if ($picked.Board -eq 'JC3248') { 'AXS15231B' } else { $picked.Disp }), `
    (YN $picked.Dac), (YN $picked.Enc), $picked.Com)
Write-Host (T 'Язык экрана и веб-интерфейса: русский' 'Display and web interface language: English') -ForegroundColor Cyan

$universal = $picked.Job -eq 'ota'
Write-KitFiles $picked.Board $picked.Disp $picked.Dac $picked.Enc $picked.Fm $picked.BtMod $picked.Pins $picked.Hw $universal
# universal update bin: no console in sdkconfig (on some radios USB is a flash-drive host);
# the firmware sends its log to USB at run time where USB stays the PC port
Set-SdkConsole ([bool]$picked.Hw.Usb -or $universal)
if ($universal) {
    Write-Host ((T 'Универсальный bin обновления для {0}: пины, дисплей, опции и язык каждое радио берёт из своей памяти.' 'Universal update bin for {0}: every radio keeps its own pins, display, options and language.') -f $picked.Board) -ForegroundColor Cyan
} elseif ($picked.Hw.Usb) {
    Write-Host (T 'USB-флешка: вкл. После прошивки порт пропадёт; следующая прошивка — с BOOT + RST.' 'USB drive: on. After flashing the port disappears; next time flash with BOOT + RST.') -ForegroundColor Yellow
} else {
    Write-Host (T 'USB-флешка: выкл. Разъём USB остаётся портом (лог, прошивка без кнопок).' 'USB drive: off. The USB connector stays a port (log, flashing without buttons).') -ForegroundColor DarkGray
}
Write-Host ((T 'FM {0}   BT-компаньон {1}   кнопок {2}   ИК-пульт {3}' 'FM {0}   BT companion {1}   buttons {2}   IR remote {3}') -f (YN $picked.Fm), `
    (YN $picked.BtMod), $picked.Hw.Btns, (YN $picked.Hw.Ir))

Write-Host (T 'Собираю...' 'Building...') -ForegroundColor Cyan
$py = Enter-IdfEnv
$cmake = Get-Command cmake.exe -ErrorAction SilentlyContinue
if (-not $cmake) {
    Write-Host (T 'cmake не найден. В Espressif Installer поставь полный набор Tools (cmake, ninja).' 'cmake not found. Install the full Tools set (cmake, ninja) in the Espressif Installer.') -ForegroundColor Red
    exit 1
}
$gcc = Get-Command xtensa-esp32s3-elf-gcc.exe -ErrorAction SilentlyContinue
if (-not $gcc) {
    Write-Host (T 'Нет компилятора ESP32-S3 (xtensa-esp32s3-elf-gcc).' 'No ESP32-S3 compiler (xtensa-esp32s3-elf-gcc).') -ForegroundColor Red
    Write-Host (T 'В Espressif Installer отметь chip ESP32-S3. Или один раз в этой папке:' 'Tick chip ESP32-S3 in the Espressif Installer. Or run once in this folder:') -ForegroundColor Red
    Write-Host ("  {0} {1} install --targets esp32s3" -f $py, (Join-Path $IdfPath 'tools\idf_tools.py'))
    exit 1
}
Write-Host ("Python: {0}" -f $py) -ForegroundColor DarkGray
Write-Host ("cmake: {0}" -f $cmake.Source) -ForegroundColor DarkGray
Write-Host ("gcc: {0}" -f $gcc.Source) -ForegroundColor DarkGray
$idfPy = Join-Path $IdfPath 'tools\idf.py'
if (Test-StaleBuild $IdfPath) {
    Clear-BuildDir
}
& $py $idfPy build
if ($LASTEXITCODE -ne 0) {
    $logTxt = ''
    $logDir = Join-Path $PSScriptRoot 'build\log'
    if (Test-Path -LiteralPath $logDir) {
        Get-ChildItem -LiteralPath $logDir -File -ErrorAction SilentlyContinue | ForEach-Object {
            $logTxt += [IO.File]::ReadAllText($_.FullName)
        }
    }
    if ($logTxt -match 'does not match the source|different source directory') {
        Write-Host (T 'CMake cache битый — полная очистка и повтор...' 'Broken CMake cache - full clean and retry...') -ForegroundColor Yellow
        Clear-BuildDir
        & $py $idfPy build
    }
}
if ($LASTEXITCODE -ne 0) {
    $code = $LASTEXITCODE
    # the real cause is far above in the console: repeat the error lines from the build log
    $logDir = Join-Path $PSScriptRoot 'build\log'
    if (Test-Path -LiteralPath $logDir) {
        $errs = Get-ChildItem -LiteralPath $logDir -File -ErrorAction SilentlyContinue |
            ForEach-Object { Get-Content -LiteralPath $_.FullName -Encoding UTF8 -ErrorAction SilentlyContinue } |
            Where-Object { $_ -match 'error:|FAILED:|fatal error|undefined reference|No space left|Permission denied|being used by another process' -and $_ -notmatch 'ESP_ROM_ELF_DIR' } |
            Select-Object -Unique -First 20
        if ($errs) {
            Write-Host ''
            Write-Host (T 'Причина (из build\log):' 'Cause (from build\log):') -ForegroundColor Yellow
            foreach ($l in $errs) { Write-Host ('  ' + $l) -ForegroundColor Yellow }
        }
    }
    Write-Host (T 'Сборка не удалась.' 'Build failed.') -ForegroundColor Red
    Write-Host (T 'Если в это время шла другая сборка этого проекта (VS Code, второе окно) — дождись её конца и запусти снова.' 'If another build of this project was running at the same time (VS Code, a second window), wait for it and run again.') -ForegroundColor Yellow
    exit $code
}

if ($picked.Job -eq 'merge') {
    Write-Host (T 'Собираю merge-bin...' 'Building merge-bin...') -ForegroundColor Cyan
    & $py $idfPy merge-bin
    if ($LASTEXITCODE -ne 0) {
        Write-Host (T 'merge-bin не собрался.' 'merge-bin failed.') -ForegroundColor Red
        exit $LASTEXITCODE
    }
    $src = Join-Path $PSScriptRoot 'build\merged-binary.bin'
    $binDir = Join-Path $PSScriptRoot 'bin'
    New-Item -ItemType Directory -Force -Path $binDir | Out-Null
    $dst = Join-Path $binDir 'NecRadio-full.bin'
    Copy-Item -LiteralPath $src -Destination $dst -Force
    Write-Host ((T 'Готово: {0}' 'Done: {0}') -f $dst) -ForegroundColor Green
    Write-Host (T 'Полная прошивка. Шить с адреса 0x0.' 'Full image. Flash at address 0x0.') -ForegroundColor Green
    exit 0
}
if ($picked.Job -eq 'ota') {
    $src = Join-Path $PSScriptRoot 'build\NecRadio.bin'
    if (-not (Test-Path -LiteralPath $src)) {
        Write-Host ((T 'Нет {0}' 'Missing {0}') -f $src) -ForegroundColor Red
        exit 1
    }
    $binDir = Join-Path $PSScriptRoot 'bin'
    New-Item -ItemType Directory -Force -Path $binDir | Out-Null
    $dst = Join-Path $binDir 'NecRadio-update.bin'
    Copy-Item -LiteralPath $src -Destination $dst -Force
    Write-Host ((T 'Готово: {0}' 'Done: {0}') -f $dst) -ForegroundColor Green
    Write-Host (T 'Это файл для веб-обновления. Загрузчик и настройки не трогает.' 'This is the file for the web update. It does not touch the bootloader or settings.') -ForegroundColor Green
    Write-Host ((T 'Подходит любому радио {0} с любыми пинами и дисплеем: конфигурацию радио берёт из своей памяти.' 'Fits any {0} radio with any pins and display: the radio takes its configuration from its own memory.') -f $picked.Board) -ForegroundColor Green
    Write-Host (T 'Условие: радио хотя бы раз прошито полной прошивкой этой версии (Прошить или merge-bin) — она записывает конфигурацию в память.' 'Condition: the radio was flashed once with a full image of this version (Flash or merge-bin) - that writes the configuration into its memory.') -ForegroundColor Yellow
    exit 0
}

Stop-Monitor $picked.Com
Start-Sleep -Milliseconds 800
if ($picked.Erase) {
    Write-Host (T 'Стираю всю флеш (WiFi и настройки тоже)...' 'Erasing the whole flash (WiFi and settings too)...') -ForegroundColor Yellow
    & $py $idfPy -p $picked.Com erase-flash
    if ($LASTEXITCODE -ne 0) {
        Stop-Monitor $picked.Com
        Start-Sleep -Milliseconds 1000
        & $py $idfPy -p $picked.Com erase-flash
    }
    if ($LASTEXITCODE -ne 0) {
        Wait-BootMode $picked.Com
        & $py $idfPy -p $picked.Com erase-flash
    }
    if ($LASTEXITCODE -ne 0) {
        Write-Host (T 'Не стёрлась флеш. Закрой монитор порта и повтори.' 'Flash erase failed. Close the serial monitor and try again.') -ForegroundColor Red
        exit $LASTEXITCODE
    }
} else {
    Write-Host (T 'Без стирания: WiFi и настройки сохраняются.' 'No erase: WiFi and settings are kept.') -ForegroundColor DarkGray
}
Write-Host ((T 'Прошиваю {0} ...' 'Flashing {0} ...') -f $picked.Com) -ForegroundColor Cyan
& $py (Join-Path $IdfPath 'tools\idf.py') -p $picked.Com flash
if ($LASTEXITCODE -ne 0) {
    Stop-Monitor $picked.Com
    Start-Sleep -Milliseconds 1000
    Write-Host (T 'Порт был занят — ещё раз...' 'The port was busy - once more...') -ForegroundColor Yellow
    & $py (Join-Path $IdfPath 'tools\idf.py') -p $picked.Com flash
}
if ($LASTEXITCODE -ne 0) {
    Wait-BootMode $picked.Com
    & $py (Join-Path $IdfPath 'tools\idf.py') -p $picked.Com flash
}
if ($LASTEXITCODE -ne 0) {
    Write-Host ((T 'Прошивка {0} не удалась. Закрой монитор порта, зажми BOOT при нажатии RST и прошей снова.' 'Flashing {0} failed. Close the serial monitor, hold BOOT while pressing RST and flash again.') -f $picked.Com) -ForegroundColor Red
    exit $LASTEXITCODE
}
Write-Host ((T 'Готово, {0} прошит. Монитор не открываю.' 'Done, {0} is flashed. Not opening the monitor.') -f $picked.Com) -ForegroundColor Green
