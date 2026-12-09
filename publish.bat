@echo off
setlocal EnableExtensions
rem Русские буквы в окне. Сам файл сохранён в UTF-8.
chcp 65001 >nul
rem Всегда работать из папки проекта, даже если файл открыли двойным щелчком.
cd /d "%~dp0"
title NecRadio: публикация
set "DIDCOMMIT=0"
set "TAG="
set "NECRADIO_DO="
set "NECRADIO_VER="

rem 1. Git установлен и это репозиторий.
where git >nul 2>&1
if errorlevel 1 (
  set "ERR=Git не найден. Установите Git для Windows и откройте этот файл снова."
  goto :fail
)
git rev-parse --is-inside-work-tree >nul 2>&1
if errorlevel 1 (
  set "ERR=Это не репозиторий Git. publish.bat должен лежать в корне NecRadio-IDF-EN-RU."
  goto :fail
)
git remote get-url origin >nul 2>&1
if errorlevel 1 (
  set "ERR=Нет удалённого репозитория origin. Публиковать некуда."
  goto :fail
)
set "BRANCH="
for /f "delims=" %%B in ('git branch --show-current') do set "BRANCH=%%B"
if not "%BRANCH%"=="main" (
  set "ERR=Сейчас ветка не main. Этот файл публикует только main. Перейдите: git checkout main"
  goto :fail
)

rem 2. Показать изменения. Коммит будет позже, если они есть.
echo.
echo --- Что изменено ---
git status --short
echo.

rem 3. Описание коммита. Просто Enter — «Обновление».
set "DESC=Обновление"
set /p "DESC=Коротко, что изменилось (Enter — Обновление): "

rem 4. Подтянуть свежий main. Свои правки git временно прячет сам (autostash).
echo Подтягиваю origin/main...
git pull --rebase --autostash origin main
if errorlevel 1 goto :pull_fail

rem 5. Закоммитить всё, что не спрятано в .gitignore, и отправить main.
echo.
git add -A
git diff --cached --quiet
if errorlevel 1 goto :do_commit
echo Коммитить нечего: новых изменений нет.
goto :ask_version

:do_commit
set "NECRADIO_DO=msg"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\publish_version.ps1"
if errorlevel 1 (
  set "ERR=Не удалось записать текст коммита."
  goto :fail
)
git commit -F "%TEMP%\necradio-commit.txt"
if errorlevel 1 (
  set "ERR=Коммит не создался. Посмотрите сообщение git выше."
  goto :fail
)
echo Отправляю main на GitHub...
git push origin main
if errorlevel 1 (
  set "ERR=Не удалось отправить main. Проверьте интернет и вход в GitHub."
  goto :fail
)
set "DIDCOMMIT=1"

rem 6. Релиз по желанию. Пустой ввод — без релиза.
rem    Тег v2.2 или v2.2.0 запускает сборку релиза в GitHub Actions.
rem    Старый publish_release.ps1 и его токен здесь не используются.
:ask_version
echo.
set "REL="
set /p "REL=Номер новой версии для релиза (Enter — без релиза): "
set "NECRADIO_DO=validate"
del "%TEMP%\necradio-ver.txt" 2>nul
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\publish_version.ps1"
if errorlevel 1 (
  set "ERR=Номер версии не подходит. Нужно как 2.2 или 2.2.0, без букв."
  goto :fail
)
if not exist "%TEMP%\necradio-ver.txt" goto :no_version
set "VER="
set /p "VER="<"%TEMP%\necradio-ver.txt"
if not defined VER goto :no_version
set "TAG=v%VER%"

rem Такой тег нельзя создавать второй раз: ни здесь, ни на GitHub.
git show-ref --verify --quiet "refs/tags/%TAG%"
set "RC=%ERRORLEVEL%"
if "%RC%"=="0" (
  set "ERR=Тег %TAG% уже есть на этом компьютере. Возьмите другой номер."
  goto :fail
)
rem Код 2 от ls-remote значит «такого тега нет» — это нормально. 0 — тег уже есть.
git ls-remote --exit-code --tags origin "refs/tags/%TAG%" >nul 2>&1
set "RC=%ERRORLEVEL%"
if "%RC%"=="0" (
  set "ERR=Тег %TAG% уже есть на GitHub. Возьмите другой номер."
  goto :fail
)
if not "%RC%"=="2" (
  set "ERR=Не удалось проверить теги на GitHub. Проверьте интернет."
  goto :fail
)

set "NECRADIO_DO=bump"
set "NECRADIO_VER=%VER%"
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\publish_version.ps1"
if errorlevel 1 (
  set "ERR=Не удалось записать номер версии в исходники."
  goto :fail
)
git add -- CMakeLists.txt components/app/include/app_features.h
git diff --cached --quiet
if errorlevel 1 (
  git commit -F "%TEMP%\necradio-commit.txt"
  if errorlevel 1 (
    set "ERR=Коммит с номером версии не создался."
    goto :fail
  )
  git push origin main
  if errorlevel 1 (
    set "ERR=Номер версии записан, но main не отправился."
    goto :fail
  )
  set "DIDCOMMIT=1"
) else (
  echo Номер в файлах уже %VER%.
)
git tag "%TAG%"
if errorlevel 1 (
  set "ERR=Не удалось создать тег %TAG%."
  goto :fail
)
echo Отправляю тег %TAG% — по нему GitHub соберёт релиз...
git push origin "%TAG%"
if errorlevel 1 (
  set "ERR=Тег %TAG% создан на компьютере, но не отправился. Повторите: git push origin %TAG%"
  goto :fail
)
goto :links

:no_version
if "%DIDCOMMIT%"=="0" (
  echo.
  echo Нечего публиковать: изменений нет и номер версии не задан.
)

:links
echo.
echo Сборка:  https://github.com/pet-nec/NecRadio-IDF-EN-RU/actions
echo Страница: https://pet-nec.github.io/NecRadio-IDF-EN-RU/
if defined TAG echo Релиз:   https://github.com/pet-nec/NecRadio-IDF-EN-RU/releases/tag/%TAG%
echo.
echo Готово. Сборка на GitHub занимает несколько минут.
echo.
pause
exit /b 0

:pull_fail
if exist ".git\rebase-merge" goto :conflict
if exist ".git\rebase-apply" goto :conflict
set "ERR=Не удалось подтянуть origin/main. Проверьте интернет. Если правили одни и те же строки — это конфликт."
goto :fail

:conflict
echo.
echo Конфликт с main. На GitHub ничего не отправлено.
echo Исправьте отмеченные файлы, затем в этой папке выполните:
echo   git add -A
echo   git rebase --continue
echo Чтобы отменить подтягивание и вернуть как было:
echo   git rebase --abort
echo.
pause
exit /b 1

:fail
echo.
echo %ERR%
echo.
pause
exit /b 1
