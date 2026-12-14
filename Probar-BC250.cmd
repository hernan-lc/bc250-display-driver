@echo off
setlocal
title BC-250 - Prueba de memoria de video
echo Prueba de la BC-250 con el controlador actual, sin instalar ni reiniciar.
echo Guarda tu trabajo y cierra otras herramientas de GPU antes de continuar.
echo Se activa temporalmente el modo de desarrollador de la placa.
echo La inicializacion del firmware puede bloquear el equipo.
echo.
choice /C SN /M "Ejecutar la prueba de copia en memoria de video"
if errorlevel 2 exit /b 0
if not errorlevel 1 exit /b 1
set "BC250_PROBE=%~dp0scripts\test-gpu.ps1"
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -Command "try { $p = Start-Process -FilePath (Join-Path ([Environment]::SystemDirectory) 'WindowsPowerShell\v1.0\powershell.exe') -ArgumentList ('-NoProfile -ExecutionPolicy Bypass -File ' + [char]34 + $env:BC250_PROBE + [char]34 + ' -Interactive') -Wait -PassThru -Verb RunAs; exit $p.ExitCode } catch { Write-Host $_; exit 1 }"
if errorlevel 1 (
    echo No se pudo completar la prueba.
    pause
    exit /b 1
)
exit /b 0
