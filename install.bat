@echo off
rem Cai AppNetBlocker vao may (se hoi quyen Administrator). Can chay build.bat truoc.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0installer\install.ps1" %*
