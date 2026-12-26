@echo off
rem 32-bit version: DJGPP with GCC (set DJGPP and PATH first)
gcc @BUILD.RSP
gcc -s -o PICVW32.EXE VIEWER.O
