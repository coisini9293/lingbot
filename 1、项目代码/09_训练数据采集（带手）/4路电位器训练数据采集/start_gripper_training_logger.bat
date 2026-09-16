@echo off
chcp 65001 >nul
setlocal
pushd "%~dp0"

title 4-DOF Gripper Training Data Logger
set "VENV_DIR=%~dp0.venv"
set "PYTHON=%VENV_DIR%\Scripts\python.exe"
set "CODEX_PYTHON=C:\Users\JOJO\.cache\codex-runtimes\codex-primary-runtime\dependencies\python\python.exe"

echo ============================================================
echo   Dual-Arm Robot 4-DOF Gripper Training Data Logger
echo ============================================================
echo.

if not exist "%PYTHON%" (
  echo [FIRST RUN] Creating an isolated Python environment...

  if exist "%CODEX_PYTHON%" (
    echo [PYTHON] Using Codex Python runtime.
    "%CODEX_PYTHON%" -m venv "%VENV_DIR%"
  ) else (
    where py >nul 2>nul
    if not errorlevel 1 (
      echo [PYTHON] Using the Python launcher.
      py -3 -m venv "%VENV_DIR%"
    ) else (
      where python >nul 2>nul
      if errorlevel 1 (
        echo [ERROR] Python 3 was not found.
        echo Install Python 3 and enable Add Python to PATH.
        goto :failed
      )

      python -c "import sys; raise SystemExit(0 if sys.version_info.major == 3 else 1)" >nul 2>nul
      if errorlevel 1 (
        echo [ERROR] The python command is only a Microsoft Store placeholder.
        echo Install Python 3 from python.org and enable Add Python to PATH.
        goto :failed
      )

      echo [PYTHON] Using python from PATH.
      python -m venv "%VENV_DIR%"
    )
  )

  if not exist "%PYTHON%" (
    echo [ERROR] Failed to create the Python environment.
    echo Review the Python error printed above.
    goto :failed
  )
)

"%PYTHON%" --version
if errorlevel 1 (
  echo [ERROR] The project Python environment is damaged.
  echo Delete "%VENV_DIR%" and run this launcher again.
  goto :failed
)

"%PYTHON%" -c "import serial" >nul 2>nul
if errorlevel 1 (
  echo [FIRST RUN] Installing pyserial...
  "%PYTHON%" -m pip install -r "%~dp0requirements.txt"
  if errorlevel 1 (
    echo [ERROR] Failed to install pyserial. Check the network connection.
    goto :failed
  )
)

echo [READY]
echo 1. Connect the 4-DOF gripper sender ESP32 to this computer by USB.
echo 2. Close Arduino Serial Monitor and any program using the serial port.
echo 3. Keep the teleoperation gripper still for 3 seconds after starting.
echo 4. Start moving only after Baseline ready appears.
echo 5. Press Ctrl+C to stop an unlimited recording.
echo 6. CSV records every valid 10 Hz POT packet; terminal preview is 2 Hz.
echo.

"%PYTHON%" "%~dp0launch_gripper_logger.py"
set "RESULT=%ERRORLEVEL%"

echo.
if "%RESULT%"=="0" (
  echo [DONE] Data was saved in:
  echo %~dp0data
) else (
  echo [FAILED] Recording did not finish successfully.
  echo Read the error message above.
)
echo.
pause
popd
endlocal & exit /b %RESULT%

:failed
echo.
pause
popd
endlocal & exit /b 1
