#!/usr/bin/env python3
"""
Leitor do Detector de Gás (ESP32 + MQ-2) via porta serial.
Disciplina: Eletrônica 1
Autores: Gabriel Soares de Araújo e Nykollas de Souza Lima

O ESP32 envia linhas no formato "GAS:<valor>" (valor de 0 a 4095).
Este script lê essas linhas, classifica o nível de gás, mostra o resultado
no terminal e (opcionalmente) grava tudo em um arquivo CSV.

Instalação:   pip install pyserial
Uso:          python3 leitor_gas.py                       (detecta a porta sozinho)
              python3 leitor_gas.py -p /dev/ttyUSB0
              python3 leitor_gas.py -p /dev/ttyUSB0 --csv leituras.csv

Feche o Monitor Serial do Arduino IDE antes: só um programa usa a porta por vez.
"""

import argparse
import csv
import sys
import time
from datetime import datetime

import serial
from serial.tools import list_ports

BAUD = 115200

# Devem ser iguais aos limites do firmware (ou os que você salvou no dashboard)
LIMITE_BAIXO = 800
LIMITE_MEDIO = 2000

# Cores ANSI para o terminal
VERDE, AMARELO, VERMELHO, CINZA, RESET = "\033[92m", "\033[93m", "\033[91m", "\033[90m", "\033[0m"


def classificar(valor: int) -> tuple[str, str]:
    """Retorna (texto do status, cor) conforme a faixa da leitura."""
    if valor < LIMITE_BAIXO:
        return "Seguro", VERDE
    if valor < LIMITE_MEDIO:
        return "Atenção", AMARELO
    return "PERIGO - possível vazamento de gás!", VERMELHO


def barra(valor: int, largura: int = 30) -> str:
    """Barra de nível simples para visualizar a leitura no terminal."""
    cheio = round(largura * min(valor, 4095) / 4095)
    return "█" * cheio + "░" * (largura - cheio)


def detectar_porta() -> str | None:
    """Procura uma porta que pareça ser de um ESP32 (CP2102, CH340, etc.)."""
    candidatas = []
    for p in list_ports.comports():
        info = f"{p.device} {p.description} {p.manufacturer}".lower()
        if any(k in info for k in ("usb", "cp210", "ch340", "ch910", "uart", "acm")):
            candidatas.append(p.device)
    return candidatas[0] if candidatas else None


def main() -> int:
    ap = argparse.ArgumentParser(description="Leitor serial do detector de gás (ESP32 + MQ-2)")
    ap.add_argument("-p", "--porta", help='Porta serial, ex.: /dev/ttyUSB0 ou COM3')
    ap.add_argument("-b", "--baud", type=int, default=BAUD, help="Baud rate (padrão 115200)")
    ap.add_argument("--csv", metavar="ARQUIVO", help="Grava as leituras neste arquivo CSV")
    args = ap.parse_args()

    porta = args.porta or detectar_porta()
    if not porta:
        print("Nenhuma porta encontrada. Conecte o ESP32 ou informe com -p /dev/ttyUSB0")
        return 1

    try:
        esp = serial.Serial(porta, args.baud, timeout=2)
    except serial.SerialException as e:
        print(f"Não foi possível abrir {porta}: {e}")
        print("Dicas: feche o Monitor Serial do Arduino IDE; no Linux, adicione seu usuário "
              "ao grupo 'dialout' (sudo usermod -a -G dialout $USER) e reinicie a sessão.")
        return 1

    arquivo_csv = None
    escritor = None
    if args.csv:
        arquivo_csv = open(args.csv, "a", newline="", encoding="utf-8")
        escritor = csv.writer(arquivo_csv)
        if arquivo_csv.tell() == 0:
            escritor.writerow(["data_hora", "leitura", "status"])

    print(f"Lendo {porta} a {args.baud} baud. Pressione Ctrl+C para sair.\n")
    time.sleep(2)  # tempo para a conexão serial estabilizar

    try:
        while True:
            linha = esp.readline().decode("utf-8", errors="ignore").strip()
            if not linha:
                continue

            if not linha.startswith("GAS:"):
                # Mensagens do firmware (aquecimento, Wi-Fi, webhook...) aparecem em cinza
                print(f"{CINZA}{linha}{RESET}")
                continue

            try:
                valor = int(linha.split(":", 1)[1])
            except ValueError:
                continue  # linha corrompida: ignora

            status, cor = classificar(valor)
            agora = datetime.now().strftime("%H:%M:%S")
            print(f"{agora}  {valor:4d}  {barra(valor)}  {cor}{status}{RESET}")

            if escritor:
                escritor.writerow([datetime.now().isoformat(timespec="seconds"), valor, status])
                arquivo_csv.flush()

    except KeyboardInterrupt:
        print("\nEncerrado.")
    finally:
        esp.close()
        if arquivo_csv:
            arquivo_csv.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
