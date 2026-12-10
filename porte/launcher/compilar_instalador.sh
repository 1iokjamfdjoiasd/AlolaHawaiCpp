#!/bin/sh
# compila a janela do instalador (Win32 + Direct2D, visual do Windows 11) -> bin/Instalador.exe   (uso: sh compilar_instalador.sh)
# O trabalho fica no instalador_motor.exe (instalador/instalador.py empacotado pelo PyInstaller), ao lado dele.
cd "$(dirname "$0")"; export PATH="/c/msys64/ucrt64/bin:$PATH"
windres instalador.rc -O coff -o instalador_rc.o && \
g++ -O2 -std=c++17 -municode -mwindows -static -s instalador.cpp instalador_rc.o -o "../../bin/Instalador.exe" -lcomdlg32 -lshell32 -lole32 -luuid -lgdi32 -luser32 -lversion -ld2d1 -ldwrite -ldwmapi -lwinhttp && \
rm -f instalador_rc.o && ls -la "../../bin/Instalador.exe"
