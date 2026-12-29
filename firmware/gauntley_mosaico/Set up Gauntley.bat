@echo off
cd /d "%~dp0tools"
set PY=C:\esp\t\python_env\idf6.2_py3.11_env\Scripts\python.exe
if not exist "%PY%" set PY=python
"%PY%" -B gauntley_setup.py
pause
