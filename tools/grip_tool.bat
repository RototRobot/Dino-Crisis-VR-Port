@echo off
rem Starts the grip tool (tools\grip_tool.py) and opens it in the browser. Close this window to stop it.
python "%~dp0grip_tool.py" %*
if errorlevel 1 pause
