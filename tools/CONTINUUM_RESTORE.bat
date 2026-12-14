@echo off
rem HEM CounterWave - HEM CONTINUUM RESTORE (drag one or more WAV files onto this file).
rem Scans the whole song with every engine, repairs only where defects were found, and checks every stage against the
rem song's Musical DNA. Writes into <song>_CONTINUUM next to each song: CONTINUUM_RESTORED.wav,
rem CONTINUUM_REMOVED_DIFFERENCE.wav, one residual file per stage, the plan, the maps and the reports.
rem Nothing is uploaded anywhere; the original file is never changed.
setlocal
set CLI=%~dp0counterwave_cli.exe
if not exist "%CLI%" set CLI=%~dp0..\build\counterwave_cli.exe
if not exist "%CLI%" set CLI=%~dp0..\build\Release\counterwave_cli.exe
if not exist "%CLI%" (
  echo counterwave_cli.exe was not found next to this file or in ..\build.
  pause
  exit /b 1
)
if "%~1"=="" (
  echo Drag a WAV file onto this icon to restore it with HEM CONTINUUM.
  pause
  exit /b 0
)
:next
if "%~1"=="" goto done
echo.
echo === HEM CONTINUUM: %~nx1  (a 4-minute song takes several minutes)
"%CLI%" continuum "%~1" --out "%~dpn1_CONTINUUM" --approve all
shift
goto next
:done
echo.
echo Finished. Compare the original with CONTINUUM_RESTORED.wav in the _CONTINUUM folder; CONTINUUM_REMOVED_DIFFERENCE.wav is exactly what was taken out.
pause
